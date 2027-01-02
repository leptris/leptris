/* xslt/xslt_internal.h — XSLT 1.0 engine internals (TODO.transform).
 *
 * ARCHITECTURE (the board's design contract):
 *   COMPILE ONCE, EXECUTE MANY — stylesheets parse to an instruction
 *   forest; every select/test/name expression is compiled once via
 *   leptris_xpath_compile (the pinned-AST cache). Instruction
 *   execution dispatches through a function-pointer table (the
 *   node_vtable pattern): adding an instruction = writing a handler
 *   and registering it — no engine edits (OCP).
 *
 *   The XPath layer is SSOT: patterns and selects are XPath ASTs;
 *   the pattern matcher (xslt_pattern.c) is the only XSLT-specific
 *   semantics over them (ancestor-chain matching, §5.2).
 *
 *   Output is a DOM built through the public mutation API into a
 *   result document and serialized by the shared serializer (DRY).
 *   Result-tree-fragments are scratch documents whose TOP-LEVEL
 *   nodes are exposed as a nodeset (no fake document node needed). */
#ifndef LEPTRIS_XSLT_INTERNAL_H
#define LEPTRIS_XSLT_INTERNAL_H

#include "../dom/document_node.h"

#include "../leptris_internal.h"
#include "../xpath/xpath_internal.h"
#include "../xpath/parser.h"
#include "../xpath/evaluator_internal.h"
#include "../xpath/functions.h"
#include "../xpath/xpath_variables.h"
#include "../dom/element.h"
#include "../../include/leptris.h"
#include <string.h>

/* ---- Instruction kinds (extend by appending — never renumber) ---- */
typedef enum {
    XSLT_INSTR_RESULT_ELEM = 0,   /* literal result element */
    XSLT_INSTR_TEXT,              /* literal text / xsl:text */
    XSLT_INSTR_VALUE_OF,          /* xsl:value-of select */
    XSLT_INSTR_SEQUENCE,          /* xsl:sequence / xsl:perform-sort
                                     (select + optional sorts) */
    XSLT_INSTR_FOR_EACH,          /* xsl:for-each + sorts */
    XSLT_INSTR_IF,
    XSLT_INSTR_CHOOSE,            /* children: WHEN (test) ... ELSE */
    XSLT_INSTR_WHEN,
    XSLT_INSTR_OTHERWISE,
    XSLT_INSTR_VARIABLE,          /* declare + body */
    XSLT_INSTR_WITH_PARAM,        /* captured on call/apply */
    XSLT_INSTR_CALL_TEMPLATE,
    XSLT_INSTR_APPLY_TEMPLATES,
    XSLT_INSTR_COPY_OF,
    XSLT_INSTR_COPY,
    XSLT_INSTR_ELEMENT,
    XSLT_INSTR_ATTRIBUTE,
    XSLT_INSTR_COMMENT,
    XSLT_INSTR_PI,
    XSLT_INSTR_MESSAGE,
    XSLT_INSTR_NUMBER,
    XSLT_INSTR_ATTR_SET_REF,      /* use-attribute-sets expansion */
    XSLT_INSTR_APPLY_IMPORTS,     /* xsl:apply-imports (§5.6) */
    XSLT_INSTR_FUNC_RESULT,      /* EXSLT func:result — yields the
                                     user function's return value */
    XSLT_INSTR_ITERATE,          /* xsl:iterate (3.0 §12.5): sequential
                                     mapping with param chaining */
    XSLT_INSTR_NEXT_ITERATION,   /* xsl:next-iteration: rebind params,
                                     abandon the rest of the body */
    XSLT_INSTR_BREAK,            /* xsl:break: end the enclosing iterate */
    XSLT_INSTR_FOR_EACH_GROUP,   /* xsl:for-each-group (3.0 §14) */
    XSLT_INSTR_EVALUATE,         /* xsl:evaluate (3.0 §26): dynamic
                                     expression from a string */
    XSLT_INSTR_ANALYZE_STRING,   /* xsl:analyze-string (3.0 §18) */
    XSLT_INSTR_MATCHING_SUBSTRING,
    XSLT_INSTR_NONMATCHING_SUBSTRING,
    XSLT_INSTR_TRY,              /* xsl:try (3.0 §17): body until the
                                     first xsl:catch child */
    XSLT_INSTR_CATCH,            /* xsl:catch: runs on a dynamic error
                                     with $err:description bound */
    XSLT_INSTR_ON_NON_EMPTY,     /* 3.0 §26.4: Saxon-HE evaluates the
                                   content unconditionally (verified
                                   12.7 — the spec permits buffering;
                                   parity follows the oracle) */
    XSLT_INSTR_WHERE_POPULATED, /* 3.0 §26.2: drop wholly-empty
                                   content */
    XSLT_INSTR_NEXT_MATCH,       /* 3.0 §6.6: invoke the next-lower
                                    precedence matching rule */
    XSLT_INSTR_FORK,             /* 3.0 §14: sequential arms
                                    (non-streaming) */
    XSLT_INSTR_NAMESPACE,        /* 2.0 §11.7: namespace node */
    XSLT_INSTR_DOCUMENT,         /* 2.0 §11.8: document constructor */
    XSLT_INSTR_ON_COMPLETION,    /* 3.0 §12.5: post-iterate body */
    XSLT_INSTR_MERGE,            /* 3.0 §14.3: merge sources into groups */
    XSLT_INSTR_MERGE_SOURCE,     /* named source; children are merge-keys */
    XSLT_INSTR_MERGE_KEY,        /* key expression + sort order */
    XSLT_INSTR_MERGE_ACTION,     /* body run per merge group */
    XSLT_INSTR_MAP,              /* 3.0 §18: map constructor; children
                                    are xsl:map-entry */
    XSLT_INSTR_MAP_ENTRY,        /* @key expression + @select/content */
    XSLT_INSTR_RESULT_DOCUMENT,  /* 2.0/3.0 §11.8: serialize content
                                    to the href file; principal result
                                    unchanged */
    XSLT_INSTR_ON_EMPTY,         /* xsl:on-empty (3.0 §26.4): consumed
                                     by the enclosing result element —
                                     content runs only when the
                                     element's content came back empty */
    XSLT_INSTR_VALIDATE,          /* xsl:validate (#2692): validate
                                     element/attribute operands against
                                     the imported schema set and emit
                                     annotated copies */
    XSLT_INSTR_UNKNOWN_XSL,       /* forwards-compat container: executes
                                      its xsl:fallback children (§15) */
    XSLT_INSTR_EXTENSION          /* extension instruction (#2693):
                                      name + ns_uri + attrs + body child,
                                      fallback = §15 fallback children */
} XsltInstrKind;

struct xslt_styles;  /* fwd */

/* XSLT 3.0 §3.12 @validation codes (#2685 S3): 0 = absent or
 * "unspecified"; the rest are the declared validation modes. */
#define XSLT_VALID_STRICT 1
#define XSLT_VALID_LAX 2
#define XSLT_VALID_PRESERVE 3
#define XSLT_VALID_STRIP 4

/* One sort key (xsl:sort child of for-each/apply-templates). */
typedef struct xslt_sort {
    LeptrisXPathCompiled select;   /* NULL → string-value of node */
    int numeric;                    /* data-type="number" */
    int descending;
    int case_upper_first;           /* case-order="upper-first" (default);
                                       -1 = not given, 0 = lower-first */
    struct xslt_sort* next;
} XsltSort;

/* §16.1 named xsl:output declaration (name="..."). The unnamed
 * declaration stays on the sheet's out_* fields; named ones are
 * looked up by xsl:result-document/@format. Each field is a raw
 * attribute copy (NULL = not specified); the merge order is built-in
 * defaults -> unnamed xsl:output -> named declaration -> the
 * instruction's own attributes. */
typedef struct xslt_output_decl {
    char* name;
    char* method;
    char* version;
    char* encoding;
    char* omit_xml_decl;
    char* standalone;
    char* doctype_public;
    char* doctype_system;
    char* cdata;
    char* indent;
    char* media_type;
    char* use_character_maps;
    char* item_separator;
    struct xslt_output_decl* next;
} XsltOutputDecl;

/* §11.8 xsl:result-document attributes on a compiled instruction.
 * Every field is the raw attribute text (NULL absent); all are AVTs
 * evaluated at execution time, so the strings stay unexpanded until
 * op_result_document runs. */
typedef struct xslt_rd_spec {
    char* href;
    char* format;
    char* method;
    char* version;
    char* encoding;
    char* omit_xml_decl;
    char* standalone;
    char* doctype_public;
    char* doctype_system;
    char* cdata;
    char* indent;
    char* media_type;
    char* use_character_maps;
    char* item_separator;
} XsltRdSpec;

/* One compiled instruction. POD tree: siblings via next, children
 * via child. Payload union-ish fields by kind (kept flat + explicit
 * rather than a union so the tree stays trivially walkable). */
typedef struct xslt_instr {
    XsltInstrKind kind;
    struct xslt_instr* next;        /* sibling */
    struct xslt_instr* child;       /* first child (body / content) */
    struct xslt_instr* fallback;    /* EXTENSION: xsl:fallback body (§15) */

    /* Expressions (compiled once). */
    LeptrisXPathCompiled test;     /* IF / WHEN */
    LeptrisXPathCompiled select;   /* VALUE_OF / FOR_EACH / COPY_OF /
                                       VARIABLE / WITH_PARAM */

    /* Literal result element attributes (name, raw value with
     * possible {expr} templates) — evaluated at execution. */
    struct xslt_lattr* attrs;

    /* Literal data. */
    const char* name;               /* RESULT_ELEM qname / ELEMENT
                                       value / VARIABLE / PARAM /
                                       WITH_PARAM / CALL_TEMPLATE /
                                       PI target / mode name */
    const char* ns_uri;             /* RESULT_ELEM / ELEMENT namespace */
    const char* text;               /* TEXT content (owned copy) */

    /* Numeric-control (NUMBER) */
    int num_level;                  /* 0 single, 1 multiple, 2 any */
    LeptrisXPathCompiled num_value;
    LeptrisXPathCompiled num_count;
    LeptrisXPathCompiled num_from;
    const char* num_format;         /* "1", "a", "A", "i", "I" prefix */
    int num_group_size;
    long num_start_at;            /* §12.2 start-at (0 = default 1) */
    char num_group_sep;

    /* Sorts (FOR_EACH / APPLY_TEMPLATES). */
    XsltSort* sorts;

    /* FOR_EACH_GROUP (3.0 §14): group_by is an expression (string key
     * per item; group_adjacent only joins ADJACENT equal keys);
     * group_starting is a single-alternative match pattern (a match
     * OPENS a group); group_ending closes one (trailing non-matches
     * form the last group). At most one grouping control is set. */
    LeptrisXPathCompiled group_by;
    int group_adjacent;
    struct xslt_pattern* group_starting;
    struct xslt_pattern* group_ending;

    /* EVALUATE (3.0 §26): @xpath expression yields the STRING to
     * compile+run; context_item selects its context node (absent →
     * the document node anchors absolute paths). */
    LeptrisXPathCompiled context_item;

    /* ANALYZE_STRING (3.0 §18): regex/regex-flags raw strings (v1:
     * literal, no AVT); the exec regex-scans the selected string and
     * runs MATCHING/NONMATCHING_SUBSTRING children per segment. */
    const char* regex;
    const char* regex_flags;

    /* use-attribute-sets (RESULT_ELEM / ELEMENT / COPY): names
     * applied before the instruction's own attrs (§7.1.4). */
    char** attr_set_names;
    char** attr_set_uris;       /* parallel to attr_set_names */
    size_t attr_set_count;

    /* §4/§5.3: in-scope namespace bindings of the stylesheet
     * element carrying this instruction — prefixed name tests in
     * its expressions resolve through here. NULL when the sheet
     * declares no namespaces (the common case; hot path skips). */
    LeptrisXPathNsSet ns;

    /* §7.1.1 LRE namespace copy: in-scope bindings (minus XSLT)
     * re-declared on the result element; default ns separate. */
    char** ns_out_pfx;
    char** ns_out_uri;
    size_t ns_out_count;
    char* ns_out_default;
    size_t ns_out_default_pos;  /* index among ns_out entries where
                                   the default was declared ((size_t)-1
                                   = after the last entry) */

    /* CHOOSE arms are WHEN/OTHERWISE children with test set. */
    int terminate;                  /* MESSAGE terminate */
    int tunnel;                     /* with-param/param: tunnel="yes" */
    int is_param;                   /* VARIABLE came from xsl:param —
                                       template-parameter semantics
                                       (§11.6): default applies only when
                                       no with-param binds the name. */
    int select_is_dot;              /* VALUE_OF @select is exactly "."
                                       — the string-value fast path
                                       skips the eval machinery (#682). */
    int select_is_star;             /* APPLY_TEMPLATES @select is exactly
                                       "*" — child::* enumerates the
                                       child elements directly without
                                       an XPath evaluation (#2572). */
    const char* select_attr_name;  /* VALUE_OF @select is exactly
                                      "@name" (unprefixed) — direct
                                      lookup, no eval machinery (#682);
                                      points into the stylesheet
                                      element's select attribute. */

    /* TEXT (3.0 §10.4.2): the text carries {expr} value templates —
     * expand at execution (sheet-level expand-text="yes"). */
    int tvt;
    int doe;                        /* TEXT / VALUE_OF
                                       disable-output-escaping="yes" */
    const char* letter_value;      /* NUMBER: "alphabetic"|"traditional"
                                       (§7.7 disambiguator, stored raw) */
    /* #2685 S3: @validation / xsl:validation (XSLT_VALID_*, 0
     * absent) and @type / xsl:type resolved expanded type name
     * ("xs:integer", "Q{uri}local", or a bare local name) — result
     * construction validation (§3.12) on RESULT_ELEM, ELEMENT,
     * ATTRIBUTE, COPY and COPY_OF. */
    unsigned char validation;
    char* type_name;
    /* §11.8 xsl:result-document: raw @href/@format/serialization
     * attribute copies (AVTs, evaluated at execution). NULL for every
     * other instruction kind. */
    XsltRdSpec* rd;
} XsltInstr;

/* One literal result-element attribute (name, raw value with
 * possible {expr} templates — evaluated at execution). Shared by
 * literal elements and xsl:attribute-set entries. */
typedef struct xslt_lattr {
    const char* name;
    const char* value;      /* raw, may contain {xpath} templates */
    /* #2463: 1 when `value` carries an AVT (a brace). Decided once at
     * parse time so the exec path can hand a literal straight to the
     * serializer instead of re-scanning and re-copying it per element. */
    int has_avt;
    /* §7.1.4: an xsl:attribute inside xsl:attribute-set takes its
     * value from its CONTENT sequence constructor (value-of,
     * xsl:text, copy-of, literal text) evaluated at the use site —
     * NOT from the element's static text snapshot. Compiled once at
     * parse time; NULL for literal-result-element attributes. */
    struct xslt_instr* content;
    struct xslt_lattr* next;
} XsltLAttr;

/* Named attribute set (xsl:attribute-set, §7.1.4).
 *
 * Sets with the same expanded name UNION (§12.1.4): declarations
 * apply in document order, later ones overriding values in place
 * (positions follow first insertion — libxslt bug-189/217). The
 * attrsets list is prepend-ordered, so the walker reverses it.
 * use-attribute-sets chains expand at USE time (recursively, cycle
 * -guarded), never snapshotted at parse time. Names are QNames:
 * name_uri holds the expanded-name URI for prefixed sets (the
 * declaration and references may spell different prefixes). */
typedef struct xslt_attrset {
    const char* name;
    const char* name_uri;       /* expanded-name URI (prefixed sets) */
    int import_rank;            /* precedence level (lower = wins) */
    XsltLAttr* attrs;           /* evaluated AVTs applied at use sites */
    char** use_names;           /* use-attribute-sets (comma-split) */
    char** use_uris;            /* parallel to use_names (NULL rows
                                   for unprefixed references) */
    size_t use_count;
    struct xslt_attrset* next;
} XsltAttrSet;

/* Decimal format (xsl:decimal-format, §12.3). The sheet always has
 * an unnamed default entry first. */
typedef struct xslt_decformat {
    const char* name;           /* NULL = default */
    const char* uri;            /* resolved namespace (name qname) */
    const char* local;          /* local part of the name qname */
    const char* decimal_sep;      /* full string — any UTF-8 char */
    const char* grouping_sep;
    char minus_sign;
    char percent;
    char per_mille;             /* stored as bytes; multi-byte chars v1 truncated */
    char zero_digit;
    const char* infinity;
    const char* nan;
    struct xslt_decformat* next;
} XsltDecimalFormat;

/* One match pattern alternative (a pattern "a|b|c" is three alts). */
typedef struct xslt_pattern {
    LeptrisXPathCompiled expr;     /* full alternative expression */
    double priority;                /* computed default (§5.5) */
    /* Root-element fast path: set when the alternative is a single
     * bare name test or "*" (see xslt_pattern.c). */
    char expr_name[64];
    int expr_name_only;
    /* #866: the leaf's element Name test even when the alternative
     * carries predicates ("item[@k='N']" -> "item") — dispatch
     * sub-buckets candidates by it. Unset for "*", node(), prefixed
     * or multi-step shapes (those candidates match any element and
     * stay in the bucket's other-list). */
    char leaf_name[64];
    int leaf_named;
    /* #866: set when the alternative is leaf_named and its ONLY
     * predicate is a literal attribute equality ("item[@k='3']") —
     * the dispatch value-index shape. */
    char pred_attr[48];
    char pred_val[96];
    int pred_literal;
    /* Compiled step ladder (pattern-compiler fast path): the
     * alternative is a name/kind ladder over '/' and '//'
     * separators — prefixed name tests resolve through the
     * template's ns set, any step may carry a predicate (boolean
     * or positional numeric). Matching costs one predicate eval per
     * step plus an ancestor walk — never the ancestor-rung downward
     * scans of the general matcher. Any other shape (:: axes,
     * function patterns, brackets the parser does not model) leaves
     * steps_valid = 0 and keeps the general matcher. */
    struct xslt_pat_step* steps;
    int n_steps;
    int steps_valid;
    int steps_absolute;   /* leading '/' — chain anchors at the
                             document node's child axis */
    struct xslt_pattern* next;
} XsltPattern;

/* One step of the compiled pattern ladder. kind: 0 = name test
 * (name NULL = *, name "*" with a prefix = prefix:*), 1 = node(),
 * 2 = text(), 3 = comment(), 4 = processing-instruction(). */
typedef struct xslt_pat_step {
    char* name;
    char* prefix;                 /* qualified name-test prefix (NULL
                                     = unprefixed) */
    int is_attr;
    int kind;
    int desc_sep;                 /* 1: the separator BEFORE this
                                     step is '//' (descendant-or-
                                     self), 0 = '/' (child) */
    LeptrisXPathCompiled* preds;  /* optional [pred]... predicates
                                     on this step, in order */
    int n_preds;
    int preds_have_vars;          /* a predicate references a
                                     variable: the plain (variable-
                                     less) eval cannot bind it — the
                                     exec hook route must run */
} XsltPatStep;

typedef struct xslt_template {
    XsltPattern* matches;           /* NULL for named-only */
    /* #682 dispatch fast path: set when the pattern is exactly one
     * bare-Name (or "*") alternative — child::NAME matches by a
     * plain name + no-namespace check: no doc climb, no ladder. */
    const char* fast_name;          /* points into matches->expr_name */
    double fast_pri;
    /* per-select dedupe (#866): a template reachable through several
     * name keys. 64-bit and atomic: the generation is process-wide
     * (xslt_exec.c — a __thread counter let a Ruby Ractor worker's
     * call on a fresh OS thread skip a still-valid template). */
    unsigned long long dispatch_stamp;
    const char* name;               /* NULL for match-only */
    const char* mode;               /* NULL = default mode */
    XsltInstr* body;
    size_t order;                   /* position in the sheet list —
                                     * §5.5 tie-break ("last declared
                                     * wins") without rescanning */
    int import_rank;                /* 0 = this sheet, 1+ = imported */
    LeptrisXPathNsSet ns;           /* §5.3 in-scope bindings of the
                                       template element — prefixed
                                       name tests in its patterns
                                       resolve through here */
    struct xslt_template* next;     /* sheet order (imports first) */
} XsltTemplate;

/* Per-mode dispatch candidates in sheet order (the same relative
 * order as the full template list — §5.4 selection is unchanged,
 * only the candidate set narrows to the mode). NULL mode = the
 * default mode. */
/* #866 value-index key: "name\x1fattr\x1fvalue" (string owned). */
struct xslt_pkey {
    char* key;
    XsltTemplate** list;
    size_t n;
};

typedef struct xslt_name_key {
    const char* name;               /* borrowed: pattern leaf_name */
    XsltTemplate** list;
    size_t n;
} XsltNameKey;

typedef struct xslt_mode_bucket {
    const char* mode;               /* borrowed from the template */
    XsltTemplate** list;            /* all candidates, sheet order */
    size_t n;
    /* #866: candidates sub-bucketed by the pattern's element Name
     * test (open-addressed), plus the any-element remainder. */
    XsltNameKey* keys;
    size_t nkeys, keycap;
    XsltTemplate** other;
    size_t n_other;
        /* #866: literal @attr='value' predicate index (xslt_pkey). */
    struct xslt_pkey* pkeys;
    size_t npkeys, pkeycap;
} XsltModeBucket;

/* xsl:mode declaration (XSLT 3.0 §10.1), one entry per declared mode:
 * name NULL = the unnamed mode. Repeated xsl:mode declarations for the
 * same mode merge per §6.6.1 (attributes not specified are taken from
 * the other declaration; conflicting values at the same import
 * precedence are static error XTSE0545; a higher-precedence
 * declaration wins). Every int field uses -1 (or 0 for the enums whose
 * zero value is "unspecified") as "not declared". */
typedef struct xslt_mode_decl {
    char* name;                 /* owned; NULL = unnamed mode */
    int streamable;             /* -1 unset, 0 no, 1 yes */
    int on_no_match;            /* 0 unset; 2..7 (see mode_on_no_match) */
    int on_multiple_match;      /* 0 unset, 1 use-last, 2 fail */
    int warning_on_no_match;    /* -1 unset, 0 no, 1 yes */
    int warning_on_multiple_match; /* -1 unset, 0 no, 1 yes */
    int typed;                  /* -1 unset; 0 no, 1 yes, 2 strict,
                                   3 lax, 4 unspecified */
    int validation;             /* -1 unset; 0 strict, 1 lax, 2 preserve,
                                   3 strip, 4 unspecified */
    int visibility;             /* -1 unset; 0 public, 1 private,
                                   2 final, 3 abstract, 4 hidden */
    int import_rank;            /* import precedence of the winning
                                   declaration (0 = principal sheet) */
    /* use-accumulators (§18.2.2): "#all" or a QName list (raw string
     * kept for conflict comparison + parsed list for lookup). */
    char* use_acc_raw;          /* owned; NULL = not declared */
    char** use_acc_names;       /* owned names (non-#all) */
    size_t use_acc_count;
    int use_acc_all;
    struct xslt_mode_decl* next;
} XsltModeDecl;

/* EXSLT func:function (http://exslt.org/functions): a stylesheet-
 * defined extension function callable from XPath. Registered in the
 * per-eval bridge registry under its raw qname; the body runs with
 * the CALLER's context node and globals-only variable scope;
 * func:result yields the return value. */
typedef struct xslt_userfunc {
    const char* name;               /* raw qname attr (e.g. "myf:dup") */
    XsltInstr* body;
    struct xslt_userfunc* next;
} XsltUserFunc;

/* XSLT 2.0 §10.3 xsl:function: a stylesheet-defined function callable
 * from any expression by expanded QName + arity (#2703). The body is
 * a sequence constructor evaluated with the focus ABSENT (context
 * item, position() and last() are undefined inside the body);
 * argument values bind the leading xsl:param VARIABLE instructions in
 * order and unbound parameters take their @select default. */
typedef struct xslt_xsl_func {
    char* local;                    /* owned local name */
    char* ns_uri;                   /* owned expanded-name namespace URI */
    char* qname;                    /* owned lexical name (diagnostics) */
    char* as_type;                  /* owned canonical return type, NULL = any */
    XsltInstr* body;                /* leading is_param VARIABLEs + content */
    size_t param_count;             /* declared arity (max arguments) */
    size_t min_arity;               /* required arguments (trailing
                                       params with a default may be
                                       omitted: XSLT 3.0 / 4.0) */
    int import_rank;                /* 0 = principal sheet */
    int override_;                  /* @override="yes" */
    int visibility;                 /* 0 public .. 4 hidden */
    size_t order;                   /* declaration order (tie-break) */
    struct xslt_xsl_func* next;
} XsltXslFunc;

/* Key definition (xsl:key). */
typedef struct xslt_keydef {
    const char* name;
    XsltPattern pat;            /* compiled @match (expr + step
                                   ladder) — the index build
                                   matches every document node with
                                   it. */
    LeptrisXPathCompiled use;
    /* §5.3/§12.2: in-scope namespace bindings of the xsl:key
     * declaration — the @match pattern's prefixed QName node tests
     * resolve through these (NULL when no prefixes are declared). */
    LeptrisXPathNsSet ns;
    struct xslt_keydef* next;
} XsltKeyDef;

/* xsl:accumulator (3.0 §18.2): a per-tree state machine folded over
 * the document-order event stream (a start and an end event for
 * every non-attribute, non-namespace node). Per event only the LAST
 * rule in declaration order whose @match matches and whose @phase
 * equals the event phase fires; no matching rule leaves the value
 * unchanged. accumulator-before(N) folds through N's own start
 * event, accumulator-after(N) through N's end event. */
typedef struct xslt_acc_rule {
    LeptrisXPathCompiled match;
    LeptrisXPathCompiled select;    /* NULL = empty sequence */
    XsltInstr* body;                /* sequence-constructor form
                                       (select and body are mutually
                                       exclusive; §18.2.4) */
    int phase_end;                  /* 0 = "start" (default), 1 = "end" */
    struct xslt_acc_rule* next;
} XsltAccRule;

typedef struct xslt_accumulator {
    const char* name;
    LeptrisXPathCompiled initial;   /* NULL = empty sequence */
    XsltInstr* initial_body;        /* sequence-constructor form of
                                       initial-value (§18.2) */
    XsltAccRule* rules;
    struct xslt_accumulator* next;
} XsltAccumulator;

/* Namespace alias (§7.1.1 xsl:namespace-alias): stylesheet-prefix
 * → result-prefix; "#default" maps to/from the default namespace. */
typedef struct xslt_ns_alias {
    const char* stylesheet_prefix;   /* NULL = "#default" */
    const char* result_prefix;       /* NULL = "#default" */
    struct xslt_ns_alias* next;
} XsltNsAlias;

/* Character map (§16.1 xsl:character-map): character → replacement
 * string pairs, applied to text nodes and attribute values during
 * serialization of results that use-character-maps names. */
typedef struct {
    char* name;
    char** chars;      /* UTF-8 encoded single characters */
    char** repls;      /* replacement strings (may be empty) */
    size_t count;
} XsltCharMap;

/* xsl:import-schema (3.0 §3.11, leptris#2685): one imported schema
 * compiled with the XSD engine at stylesheet compile time. */
typedef struct xslt_imported_schema {
    char* target_ns;            /* @namespace, NULL = no namespace */
    char* location;             /* @schema-location, NULL = inline */
    LeptrisXsdSchema schema;    /* compiled by the XSD engine */
    struct xslt_imported_schema* next;
} XsltImportedSchema;

struct xslt_styles {
    /* Templates in source order; selection sorts by (import_rank,
     * priority, order) at apply time per §5.4/5.5. */
    XsltTemplate* templates;
    size_t template_count;

    /* Dispatch indexes, built once at parse (the sheet is immutable
     * at exec) — #682: template-heavy stylesheets paid an O(T) scan
     * per named call and per apply-templates dispatch. Named lookup:
     * open-addressed name -> template; inserts in sheet order
     * overwrite, so a hit is the LAST declaration, exactly the
     * §11.6 winner the linear scan produced. Mode buckets group the
     * candidates a dispatch actually considers. */
    XsltTemplate** named_slot;      /* hash table, NULL = empty */
    size_t named_cap;               /* power of two */
    struct xslt_mode_bucket* modes;
    size_t mode_count;

    /* xsl:mode declarations (3.0 §10.1), named + unnamed. The legacy
     * mode_acc_names/mode_acc_all/mode_on_no_match fields below stay
     * as a mirror of the unnamed mode's declaration. */
    XsltModeDecl* mode_decls;

    /* Named template lookup: linear over the same array (stylesheets
     * rarely have many named templates; revisit at scale). */
    XsltKeyDef* keys;

    /* xsl:accumulator declarations (3.0 §18.2). */
    XsltAccumulator* accs;

    /* xsl:import-schema declarations (3.0 §3.11, #2685): schemas
     * compiled with the XSD engine at stylesheet compile time. */
    XsltImportedSchema* schemas;
    size_t schema_count;

    /* xsl:mode typed="yes" (§10, #2685): the source document is
     * validated against the imported schema set at transform start. */
    int mode_typed;

    /* xsl:mode use-accumulators of the UNNAMED mode (3.0 §18.2.2
     * applicability gate): accumulator names applicable to the
     * principal source document, or #all. Empty = none applicable —
     * every accumulator-* call on the source doc is XTDE3362.
     * Named modes are not captured yet (mode dispatch is
     * string-based; on-no-match etc. land with full xsl:mode). */
    char** mode_acc_names;
    size_t mode_acc_count;
    int mode_acc_all;
    /* §6.7 on-no-match of the unnamed mode: 1 unspecified (runtime
     * resolves by version), 2 deep-copy, 3 shallow-copy,
     * 4 shallow-skip, 5 deep-skip, 6 text-only-copy, 7 fail. */
    int mode_on_no_match;

    /* Global variables (executed once per transform, before the
     * body: XSLT §11.4 top-level xsl:variable). */
    XsltInstr* globals;

    /* Output settings (xsl:output; defaults method=xml). */
    int out_method_text;
    int out_method_html;   /* §16.2 */
    int out_method_set;    /* xsl:output named a method — disables
                              the §16.1 html-root sniff */
    int out_indent;        /* -1 unspecified (html default yes,
                              xml no), 0 no, 1 yes */
    char** out_cdata;         /* §16.1 cdata-section-elements QNames */
    size_t out_cdata_count;
    int out_omit_decl;
    int can_stream;   /* #682: gate verdict for the stream emitters */
    const char* out_encoding;
    const char* out_version;
    const char* out_doctype_system;
    const char* out_doctype_public;
    char** out_cdata_elems;        /* NULL-terminated name list */

    /* §16.1 character maps: declared xsl:character-map tables; the
     * names xsl:output/@use-character-maps lists activate at
     * serialization (substitution in text and attribute values). */
    XsltCharMap* charmaps;
    size_t charmap_count;
    char** out_charmap_names;
    size_t out_charmap_name_count;

    /* xsl:decimal-format declarations; the head is the default. */
    XsltDecimalFormat* decformats;

    /* Named attribute sets (§7.1.4). */
    XsltAttrSet* attrsets;

    /* EXSLT func:function definitions (see XsltUserFunc). */
    XsltUserFunc* funcs;

    /* XSLT 2.0 §10.3 xsl:function declarations (#2703). */
    XsltXslFunc* xsl_funcs;
    size_t xsl_func_order;

    /* §3.4 whitespace handling on the SOURCE tree: preserve list
     * from xsl:preserve-space, strip list from xsl:strip-space
     * (strip wins on conflict — last declaration). Default (both
     * NULL): whitespace-only text nodes are stripped per §3.4. */
    char** ws_preserve;
    /* Combined 3.4 rules in DECLARATION order — the LAST matching
     * rule for a name decides (libxslt bug-82). */
    char** ws_rules;
    unsigned char* ws_rule_preserve;   /* 1 = preserve rule */
    size_t ws_rule_count;
    char** ws_strip;

    /* §7.1.1 xsl:namespace-alias table. */
    XsltNsAlias* ns_alias;

    /* §2.5 forwards-compatible processing (xsl:stylesheet version
     * != 1.0): unknown top-level elements are ignored instead of
     * erroring; unknown instructions fall back per §15. */
    int forwards_compat;

    /* xsl:stylesheet/@version major (default 1). 2.0+ changes
     * versioned behaviors — e.g. xsl:value-of selects a SEQUENCE and
     * prints every item, not just the first node. */
    int version_major;

    /* 3.0 §10.4.2 expand-text="yes": text value templates {expr}
     * expand in literal text (xsl:text content included). */
    int expand_text;

    /* Any non-xsl namespace declared on the stylesheet root — gates
     * per-instruction ns-context building (§4 prefixed tests). */
    int sheet_has_ns;

    /* §7.1.1 exclude-result-prefixes (+ extension-element-prefixes,
     * §14.1: extension prefixes never reach the result). */
    char** exclude_pfx;
    size_t exclude_count;

    /* §15 extension-element-prefixes ONLY (elements in these
     * namespaces are unknown extension elements — xsl:fallback
     * semantics). */
    char** ext_pfx;
    size_t ext_count;

    /* §16.1 xsl:output standalone (-1 absent, 0 no, 1 yes) and
     * media-type (advisory). */
    int out_standalone;
    const char* out_media_type;
    /* §16.1 item-separator of the unnamed xsl:output (NULL absent). */
    char* out_item_separator;
    /* §16.1 named xsl:output declarations (name="..."); the unnamed
     * declaration lives in the out_* fields above. */
    XsltOutputDecl* named_outputs;

    /* Stylesheet base URI from leptris_xslt_parse_ex/_parse_file_ex
     * (NULL when none). Relative redirect:write / result-document
     * targets resolve against its directory. */
    char* base_uri;

    /* XSLT-scoped extension function registry (#2686): a BORROWED
     * pointer to the LeptrisXslt wrapper's XsltHostFns (owned by the
     * wrapper, freed by leptris_xslt_free). NULL for stylesheets
     * parsed outside leptris_xslt_parse (internal callers). */
    void* host_fns;

    /* Extension-instruction and output-sink registries (#2693), also
     * BORROWED from the LeptrisXslt wrapper (NULL when unused). */
    void* host_ext_instrs;
    void* host_output_sinks;
};

typedef struct xslt_styles XsltStylesheet;

/* ---- XSLT-scoped extension function registry (#2686) ----
 * One registration on a compiled stylesheet handle: callable by
 * namespace URI + local name from every expression evaluated while a
 * transform of that handle is in flight. Entries are owned by the
 * wrapper (LeptrisXslt) and immutable while transforms run; `order` is
 * the slot index into each XsltExec's per-transform state array. */
typedef struct xslt_host_fn {
    char* ns_uri;                  /* owned; "" = no namespace */
    char* name;                    /* owned local name */
    int min_args;
    int max_args;                  /* -1 = unlimited */
    LeptrisXsltFnCallback callback;
    void* user_data;
    LeptrisXsltFnFreeUserData free_user_data;
    LeptrisXsltFnInitState init_state;
    LeptrisXsltFnFreeState free_state;
    size_t order;
    struct xslt_host_fn* next;
} XsltHostFn;

typedef struct xslt_host_fns {
    XsltHostFn* head;
    size_t count;
} XsltHostFns;

void xslt_host_fns_free(XsltHostFns* reg);

/* ---- Extension-instruction and output-sink registries (#2693) ---- */
typedef struct xslt_host_ext_instr {
    char* ns_uri;
    char* name;
    LeptrisXsltExtInstrCallback callback;
    void* user_data;
    LeptrisXsltFnFreeUserData free_user_data;
    struct xslt_host_ext_instr* next;
} XsltHostExtInstr;

typedef struct xslt_host_ext_instrs {
    XsltHostExtInstr* head;
    size_t count;
} XsltHostExtInstrReg;

typedef struct xslt_host_output_sink {
    char* scheme;
    LeptrisXsltOutputSinkWrite write;
    LeptrisXsltOutputSinkClose close_destination;
    void* user_data;
    LeptrisXsltFnFreeUserData free_user_data;
    struct xslt_host_output_sink* next;
} XsltHostOutputSink;

typedef struct xslt_host_output_sinks {
    XsltHostOutputSink* head;
    size_t count;
} XsltHostOutputSinkReg;

void xslt_host_ext_instrs_free(XsltHostExtInstrReg* reg);
void xslt_host_output_sinks_free(XsltHostOutputSinkReg* reg);

/* xslt_exec.c — §16.1 character-map substitution on a serialized
 * result string (NULL when no active map matches). Used by the
 * principal output path and xsl:result-document. */
char* xslt_apply_output_charmaps(const XsltStylesheet* sheet,
                                 const char* s);

/* §16.1 character maps restricted to an explicit name list (the
 * result-document use-character-maps override); NULL when no active
 * map matches. */
char* xslt_apply_charmaps_named(const XsltStylesheet* sheet,
                                const char* const* names, size_t count,
                                const char* s);

/* Transcode one serialized UTF-8 result to the requested output
 * encoding: us-ascii/ascii escape non-ASCII as numeric references,
 * other non-UTF-8 encodings go through iconv (or the latin-1
 * fallback without iconv). Returns a fresh string, or NULL when the
 * encoding is UTF-8 or unconvertible (caller keeps the input). */
char* xslt_transcode_output(const char* enc, const char* s);

/* Resolve a URI reference (document() href, xsl:include/import href,
 * output target) against a base URI: a file:// prefix is stripped,
 * absolute paths pass through, and a relative reference joins the
 * base's directory. `base` may be NULL/empty (returns the reference
 * minus any file:// prefix). Returns a fresh string or NULL. */
char* xslt_resolve_uri(const char* base, const char* href);

/* ---- Execution state ---- */

/* RTF fragment ownership entry (defined in xslt_exec.c): one
 * scratch document built by xslt_capture_content / op_func_result.
 * Frames own their entries and free them on scope pop unless the
 * entry was pinned (escaped) to the exec-lifetime chain. */
struct xslt_rtf_entry;

/* Variable frame chain — innermost shadows outer; materialized
 * newest-first into an XPathVariableSet per evaluation so lookup
 * (first-match scan) sees the innermost binding. */
typedef struct xslt_var {
    const char* name;
    struct leptris_xpath_result* value;   /* owned */
    struct xslt_rtf_entry* rtf_docs;      /* RTF fragments owned by
                                           * this binding — freed on
                                           * scope pop. */
    struct xslt_var* prev;
} XsltVar;

/* One xsl:merge-source's slice of the current merge group (§14.3):
 * name is borrowed from the merge-source instruction; items are
 * borrowed pointers into op_merge's sorted entry list. */
typedef struct xslt_merge_side {
    const char* name;
    LeptrisNodeRef* items;
    size_t n, cap;
} XsltMergeSide;

typedef struct xslt_exec {
    const XsltStylesheet* sheet;
    LeptrisDocument sheet_doc;      /* stylesheet document —
                                       document('') (§12.1) resolves
                                       to this tree. */
    LeptrisDocument source;
    LeptrisDocument result;        /* output tree (owned) */
    LeptrisDocument scratch;       /* RTF fragments live here (owned) */
    XsltVar* vars;                 /* frame chain */
    XsltVar* global_vars;          /* chain head AFTER globals ran —
                                      xsl:call-template resets the
                                      chain here (§11: callees see
                                      globals + own locals, never the
                                      caller's locals) */
    /* Caller-supplied top-level params (leptris_xslt_apply_params,
     * ruby#360): exec-owned dup of the pair names, consulted by the
     * globals loop so a declared xsl:param default does not shadow
     * the caller value. */
    char** caller_param_names;
    size_t caller_param_count;
    /* xslt_exec.c — §11.4 global-binding slots (opaque): per declared
     * top-level xsl:variable/xsl:param state (unresolved / evaluating /
     * resolved) driving dependency-ordered evaluation and circularity
     * detection. NULL when the sheet declares no globals. */
    void* globals_rt;
    int vars_dirty;                /* a frame changed since the last
                                      varset materialization — the
                                      next xslt_eval rebuilds the
                                      scratch set */
    XPathVariableSet* varset;      /* scratch set for evaluation */
    struct leptris_xpath_result* pending; /* with-params of the
                                             in-flight call */
    int terminated;                /* xsl:message terminate */
    int eval_error;                /* expression evaluation failed —
                                    * abort (issue 627: unknown
                                    * functions raise like plain XPath,
                                    * never silently empty) */
    char error[192];
    char* message;                 /* collected message text */
    LeptrisElement pending_parent;/* current output insertion point */
    void* frag_nodes;             /* pre-root fragment nodes */
    char* rtf_text;                /* RTF capture buffer: a variable
                                    * body that produces only text has
                                    * no element to chain nodes from —
                                    * accumulate here instead of the
                                    * fragment buffers. */
    size_t rtf_text_len, rtf_text_cap;
    int rtf_capturing;
    /* xslt_capture_content: 1 while building an RTF fragment — the
     * top-level text runs materialize as children of the fragment
     * DOCUMENT node (flushed before non-text top-level nodes and at
     * capture end); 0 for xslt_capture_children_text (string capture)
     * and outside captures. */
    int rtf_fragment;

    /* #682 parity: streaming result mode. sheet->can_stream admits
     * only result shapes the stream emitters cover byte-exactly
     * (Phase 1: ns-free literal elements, text/value-of, comment/
     * PI + control flow; everything else keeps the result tree). */
    struct SerializeBuffer* sbuf;
    int streaming;
    /* Dynamic html-method bail (bug-28-): set when the stream path
     * hits a fragment-level <html> root and the output method is
     * dynamic — the driver restarts on the result-tree path. */
    int stream_bail_html;

    /* current(): the node being processed by the template rule or
     * for-each in flight (§12.4) — distinct from the predicate
     * context, so save/restored around each xslt_eval. */
    LeptrisElement current_node;

    /* position() (§12.4): the 1-based position of current_node in
     * the node-list being processed (for-each/apply-templates
     * iteration). Set by the iterating ops; 1 outside them (the
     * XPath default). */
    size_t current_pos;
    size_t current_size;   /* last() (issue 628: pairs with pos) */

    /* The template rule currently executing (§5.6 apply-imports
     * resolves candidates against THIS rule's import rank). */
    const XsltTemplate* current_template;

    /* Recursion fence (hardening C1, nightly 44278536885): template
     * invocations in flight. apply-templates select="." identity
     * loops recurse unbounded and die on the C stack — the engine
     * fails the transform cleanly past the fence instead. The total
     * depth allows legitimately deep descending recursion (SRL ISO
     * collection presentation trees); repeated invocations on the
     * SAME node are still capped at the legacy 100 across the active
     * chain so a self-loop cannot exhaust the C stack. */
    int apply_depth;
    const void** apply_chain_t;   /* active (template, node) pairs */
    const void** apply_chain_n;
    size_t apply_chain_cap;

    /* §4: the in-scope ns bindings of the instruction in flight —
     * installed by the walker, consumed by xslt_eval. */
    LeptrisXPathNsSet current_ns;

    /* Frame-chain depth snapshot management for block scope: the
     * instruction walker saves/restores depth per sequence. */
    size_t var_depth;

    /* xslt_functions.c state (opaque here): the per-exec registry
     * carrying the XSLT function bridge, the lazy key indexes
     * (§12.2), and the document() cache. */
    void* bridge;
    void* keys;
    /* xslt_functions.c: per-(accumulator, tree) computed value maps
     * (3.0 §18.2) — see XsltAccMap. */
    void* accs;
    /* xslt_stream.c (#2684 S4): streaming accumulator state when the
     * transform runs through xslt_stream_apply — the live per-depth
     * snapshots replace the lazy whole-tree fold. NULL elsewhere. */
    void* stream_acc;
    void* docs;

    /* EXSLT func:function in flight: func:result stores the return
     * value here and flags the walker to unwind. */
    struct leptris_xpath_result* fn_result;
    int fn_yield;

    /* #2703: xsl:function calls in flight (recursion fence: XPDY0130
     * past 500 nested calls). */
    int fn_depth;

    /* xsl:iterate (3.0 §12.5): the signal unwinds nested instruction
     * sequences up to the innermost enclosing op_iterate — 1 = next
     * (with ex->iter_params rebindings), 2 = break. iter_params is
     * owned by the producing op_next_iteration and consumed (or
     * freed) by the enclosing op_iterate each pass. */
    int iterate_signal;
    int iterate_depth;
    XsltVar* iter_params;
    /* Frame-chain floor of the xsl:iterate iteration body in flight:
     * RTF docs owned by frames above this mark (body locals) may be
     * transferred into the next-iteration params list. */
    XsltVar* iterate_scope_floor;

    /* §11.7 tunnel parameters: xsl:with-param tunnel="yes" pushes
     * here (never popped by the call — flows to every template the
     * subtree processing reaches); xsl:param tunnel="yes" binds
     * from this chain into the regular frame for the body. */
    XsltVar* tunnel_vars;

    /* xsl:for-each-group (3.0 §14): the group in flight — an OWNED
     * nodeset of borrowed member pointers plus the string grouping
     * key, served by current-group() / current-grouping-key() through
     * the bridge. NULL outside a for-each-group body. */
    XPathNodeSet* cur_group;
    char* cur_group_key;

    /* xsl:merge (3.0 §14.3): the group in flight — per-source item
     * arrays (borrowed pointers; owned by op_merge's entry list) and
     * the composite key string, served by current-merge-group() /
     * current-merge-key() through the bridge. NULL/0 outside a
     * merge-action body. */
    char* merge_key;
    XsltMergeSide* merge_sides;
    size_t merge_side_count;

    /* xsl:analyze-string (3.0 §18): the match in flight — the source
     * string (owned for the duration of the matching-substring body)
     * and POSIX regmatch captures into it; regex-group(n) reads these.
     * NULL outside analyze-string. Captures are relative to
     * as_src + as_pos (regexec runs on the unscanned tail). */
    char* as_src;
    void* as_pmatch;             /* regmatch_t[as_nmatch] */
    size_t as_nmatch;
    size_t as_pos;

    /* xslt_functions.c: exec-owned func:function registry bindings
     * (see XsltUfnBinding). */
    void* ufn;

    /* xslt_functions.c: generate-id() sequential numbering map
     * (bug-224) — node identity → id, assigned in first-request
     * order (libxslt's deterministic per-transform counter). */
    void* gids;

    /* xslt_exec.c: AVT compiled-expression cache (#682) — {expr}
     * parts compile once per transform instead of once per
     * attribute/text evaluation (XsltAvtEntry chain, keyed by
     * expression text). Freed by xslt_exec_free. */
    void* avt_cache;

    /* xslt_exec.c: TRANSIENT compiled expressions promoted to
     * exec-lifetime (finding 6, hardening C1). The FN carrier's body is
     * borrowed from its enclosing compiled expression — the carrier
     * may survive in a variable binding past the borrowing expr's
     * natural scope (op_evaluate's dynamic compile, the
     * apply-imports caller-param loop, the @* pattern probe), so
     * those compiles move onto this chain and free at transform end
     * like the AVT cache. Freed by xslt_exec_free. */
    void* compiled_cache;

    /* RTF ownership chains: result-tree-fragment documents built by
     * <xsl:variable>/<xsl:param>/<xsl:with-param> bodies (§11.4).
     * Their lifetime is the binding's, unless pinned (escaped):
     *  - rtf_chain holds the exec-lifetime docs (globals, accumulators,
     *    xsl:function/EXSLT-function bodies, pinned escapees); freed
     *    at exec teardown.
     *  - each XsltVar frame / tunnel / iterate-param entry owns its
     *    own rtf_docs list, freed on scope pop.
     *  - rtf_all is the registry of every live entry (pinning moves an
     *    entry from its owner list to rtf_chain), and rtf_target is
     *    the capture sink the enclosing evaluation chose (NULL =
     *    rtf_chain). rtf_pin_depth > 0 pins every capture to
     *    rtf_chain (function bodies, whose result nodes may escape). */
    struct xslt_rtf_entry* rtf_chain;
    struct xslt_rtf_entry* rtf_all;
    struct xslt_rtf_entry** rtf_target;
    int rtf_pin_depth;

    /* Fragment-output tails (#682): fragment-level appends (no
     * pending parent) chain after the result root's sibling tail,
     * or onto the pre-root frag list — walking to that tail per
     * append is O(N) and a text-heavy fragment made the whole
     * transform O(N²) (~1.4 s for 50k value-of texts). Both tails
     * are cached here; the root-sibling entry self-validates via
     * next_sibling == NULL (result chains are append-only), the
     * frag-list tail is exact by construction. */
    LeptrisNodeRef root_sib_tail;
    void* frag_tail;
    /* #682 dispatch-heavy profile: elem_last_child sibling walks
     * under op_result_elem were the hottest transform leaf. The
     * same discipline for in-tree appends: a validated single-slot
     * (parent, last-child) memo — append_child_tail re-checks the
     * parent back-pointer + NULL next, so stale entries (result
     * swap, detach, address reuse) degrade to one rewalk, never a
     * wrong append. */
    LeptrisElement last_append_parent;
    LeptrisNodeRef last_append_child;

    /* XSLT-scoped extension functions (#2686): per-APPLY state slots,
     * one per registration on the stylesheet (xslt_host_states_init
     * fills them at transform start, xslt_host_states_free releases
     * them at exec free). A slot holds init_state(user_data) when the
     * registration installed an init_state hook, else the
     * registration's user_data. */
    void** host_states;
    size_t host_state_count;
    /* #2685: schema-aware type annotations of the source document
     * (xslt_types.c); NULL outside schema-aware transforms. */
    struct xslt_type_map* types;
    /* #2685 S3: 1 while a copy instruction propagates the source
     * nodes' schema-type annotations to the copied nodes (the default
     * for xsl:copy / xsl:copy-of unless validation="strip"). */
    int copy_preserve;
} XsltExec;

/* xslt_exec.c — public transform entry. xslt_transform_doc_params
 * additionally binds caller-supplied top-level params before the
 * globals loop (ruby#360): pairs is a flat name/expression array
 * (expressions are XPath strings, libxslt convention), count the
 * number of PAIRS. */
XsltExec* xslt_transform_doc_params(const XsltStylesheet* sheet,
                                    LeptrisDocument sheet_doc,
                                    LeptrisDocument source,
                                    const char* const* pairs,
                                    size_t count);
XsltExec* xslt_transform_doc(const XsltStylesheet* sheet,
                             LeptrisDocument sheet_doc,
                             LeptrisDocument source);
/* Streaming walker initialisation (#2684): evaluate the global
 * variables/params and set up the exec WITHOUT running the root
 * template against the placeholder document and without enabling the
 * result-side stream emitters. The streamed walker dispatches the root
 * template itself from the event stream. */
XsltExec* xslt_transform_doc_stream_init(const XsltStylesheet* sheet,
                                         LeptrisDocument sheet_doc,
                                         LeptrisDocument source);
#define xslt_transform(sheet, source) \
    xslt_transform_doc((sheet), NULL, (source))
void xslt_exec_free(XsltExec* ex);

/* xslt_parse.c — compilation. */
XsltStylesheet* xslt_stylesheet_parse(LeptrisDocument doc);
void xslt_sheet_build_dispatch(XsltStylesheet* sheet);
XsltTemplate* xslt_sheet_named(const XsltStylesheet* sheet,
                               const char* name);
const XsltModeBucket* xslt_sheet_mode(const XsltStylesheet* sheet,
                                      const char* mode);
/* xsl:mode declaration lookup (named or NULL/"" = unnamed mode). */
const XsltModeDecl* xslt_sheet_mode_decl(const XsltStylesheet* sheet,
                                         const char* mode);
/* Effective §6.7 on-no-match for a mode: the declaration's value, or
 * the unnamed mirror, or 0 (unspecified — runtime resolves). */
int xslt_sheet_on_no_match(const XsltStylesheet* sheet, const char* mode);
/* Effective on-multiple-match: 0 unspecified, 1 use-last, 2 fail. */
int xslt_sheet_on_multiple_match(const XsltStylesheet* sheet,
                                 const char* mode);
/* 1 when the mode is declared streamable="yes". */
int xslt_sheet_mode_streamable(const XsltStylesheet* sheet,
                               const char* mode);
const XsltNameKey* xslt_bucket_name_key(const XsltModeBucket* b,
                                        const char* name);
const struct xslt_pkey* xslt_bucket_pred_key(const XsltModeBucket* b,
                                             const char* elem,
                                             const char* attr,
                                             const char* val);
XsltStylesheet* xslt_stylesheet_parse_root(LeptrisDocument doc,
                                           LeptrisElement root);
/* #2685: compile with options (xsl:import-schema resolution). opts may
 * be NULL (identical to xslt_stylesheet_parse_root). */
XsltStylesheet* xslt_stylesheet_parse_root_ex(
    LeptrisDocument doc, LeptrisElement root,
    const LeptrisXsltCompileOptions* opts);
void xslt_stylesheet_free(XsltStylesheet* sheet);

/* xslt_types.c — schema-aware type annotations (#2685). */
typedef struct xslt_type_map XsltTypeMap;
XsltTypeMap* xslt_type_map_new(void);
void xslt_type_map_free(XsltTypeMap* m);
/* Drop annotations whose key nodes belong to an RTF document being
 * freed (the map outlives local frames in schema-aware transforms). */
void xslt_type_map_forget_doc(XsltTypeMap* m, LeptrisDocument doc);
void xslt_type_map_set(XsltTypeMap* m, const void* node,
                       const char* type_name);
const XsltImportedSchema* xslt_schema_for_doc(const XsltStylesheet* sheet,
                                              LeptrisDocument doc);
int xslt_annotate_source(const XsltStylesheet* sheet, LeptrisDocument doc,
                         XsltTypeMap* map);

/* #2685 S3: effective xsl:mode/@typed for the unnamed mode:
 *  0 = no (source stays untyped even with imported schemas),
 *  1 = validate and annotate (yes / lax / the default when schemas
 *      are imported),
 *  2 = strict (validate; an invalid source fails the transform). */
int xslt_sheet_typed_mode(const XsltStylesheet* sheet);
/* Validate a constructed result element against the imported schema
 * matching its namespace and annotate the validated nodes in `map`.
 * lax != 0 allows an element the schema does not declare to stay
 * untyped. Returns 1 valid, 0 invalid (*err filled), -1 no schema. */
int xslt_validate_result_element(const XsltStylesheet* sheet,
                                 LeptrisElement elem, XsltTypeMap* map,
                                 int lax, char* err, size_t errsz);
/* Validate a constructed element against an explicit @type name
 * ("xs:integer", "Q{uri}local", bare local). Returns 1 valid, 0
 * invalid, -2 unresolved/unsupported type. */
int xslt_validate_result_type(const XsltStylesheet* sheet,
                              LeptrisElement elem, const char* type_name,
                              XsltTypeMap* map, char* err, size_t errsz);
/* Validate an attribute value against an explicit @type name.
 * Returns 1 valid, 0 invalid, -2 unresolved/unsupported type. */
int xslt_validate_attr_type(const XsltStylesheet* sheet,
                            const char* type_name, const char* value,
                            char* err, size_t errsz);
/* Validate a constructed attribute (local name + namespace uri) against
 * the schema's attribute declaration (validation="strict"|"lax").
 * The declaration is looked up first among the attribute uses of the
 * owning element's declared complex type (element-type-scoped
 * attributes — #2685 S5), then among the schema's global attribute
 * declarations. `owner` may be NULL to consult globals only. When a
 * declaration matches, its assessed type name ("xs:…" spelling, or
 * "xs:anySimpleType") is copied to out_type (out_sz bytes; "" when
 * unmatched). Returns 1 valid, 0 invalid, -1 no matching
 * declaration/schema. */
int xslt_validate_result_attr(const XsltStylesheet* sheet,
                              LeptrisElement owner,
                              const char* local, const char* ns_uri,
                              const char* value, char* out_type,
                              size_t out_sz, char* err, size_t errsz);
/* Attribute annotations (S4): keyed by owner element pointer + local
 * attribute name (the XPath attribute node is synthetic per access). */
void xslt_type_map_set_attr(XsltTypeMap* m, const void* owner,
                            const char* local, const char* type_name);
const char* xslt_type_map_lookup_attr(const void* map, const void* owner,
                                      const char* local);
/* Schema-aware typed kind tests `element(name, T)` / `attribute(name, T)`
 * (#2784): does the assessed type name derive from the test's type QName
 * (base_local in base_uri)? */
int xslt_type_map_type_matches(const void* map, const char* assessed,
                               const char* base_local,
                               const char* base_uri);

/* xslt_pattern.c — pattern matching (§5.2). ns carries the owning
 * template's in-scope bindings so prefixed name tests resolve by
 * namespace URI, not prefix spelling (§5.3). */
int xslt_pattern_matches(const XsltPattern* p, LeptrisElement node,
                         LeptrisDocument doc, LeptrisXPathNsSet ns);

/* Pattern-compiler fast path (xslt_pattern.c): compile a
 * child-axis ladder alternative into per-step name/kind tests
 * with an optional last-step predicate; free with
 * xslt_pattern_steps_free at stylesheet teardown. */
void xslt_pattern_compile_steps(XsltPattern* p, const char* src);
void xslt_pattern_steps_free(XsltPattern* p);

/* Eval hook: lets the caller supply a richer evaluation route than
 * the plain ns-aware one — xsl:number count/from patterns evaluate
 * with the current variable frame (bug-214). NULL = default route. */
typedef struct leptris_xpath_result* (*XsltPatternEvalFn)(
    void* ud, LeptrisXPathCompiled expr, LeptrisDocument doc,
    LeptrisElement ctx);

int xslt_pattern_matches_ex(const XsltPattern* p, LeptrisElement node,
                            LeptrisDocument doc, LeptrisXPathNsSet ns,
                            XsltPatternEvalFn hook, void* ud);

/* Pattern match routed through the exec's variable frame and
 * namespace context: template dispatch, for-each-group and xsl:key
 * match patterns may reference variables in their predicates
 * (arrolio t1p: IALA/WMO `item/formattedref[...][$iala_*]`). `doc`
 * is the tree the node lives in (ex->source for dispatch). */
int xslt_pattern_matches_exec(XsltExec* ex, const XsltPattern* p,
                              LeptrisElement node, LeptrisDocument doc,
                              LeptrisXPathNsSet ns);

/* xslt_exec.c — pattern + execution helpers shared with
 * xslt_functions.c (the document-order walker reused for key-index
 * construction and the nodeset result identifier). */
LeptrisElement xslt_next_doc_order(LeptrisElement e);

/* Fragment chain (xslt_exec.c): the ordered pre-root result nodes.
 * apply_string walks this then the root sibling chain. */
typedef struct xslt_frag_node {
    LeptrisNodeRef node;
    struct xslt_frag_node* next;
} XsltFragNode;

/* xslt_exec.c — instruction dispatch (registration table). */
typedef int (*XsltInstrFn)(XsltExec* ex, const XsltInstr* in,
                           LeptrisElement node);
void xslt_register_op(XsltInstrKind kind, XsltInstrFn fn);
int xslt_exec_instrs(XsltExec* ex, const XsltInstr* list,
                     LeptrisElement node);

/* Shared helpers (xslt_exec.c). */
struct leptris_xpath_result* xslt_eval(XsltExec* ex,
                                       LeptrisXPathCompiled c,
                                       LeptrisElement node);
/* xslt_exec.c — evaluate an xsl:sequence-constructor body (an
 * xsl:accumulator / xsl:accumulator-rule content form, §18.2): a lone
 * xsl:sequence/@select (or atomic-producing instruction) yields its
 * value sequence directly; any other constructor captures an RTF
 * document (same value model as the content form of xsl:variable). */
struct leptris_xpath_result* xslt_eval_constructor(
    XsltExec* ex, const XsltInstr* body, LeptrisElement node);
/* xslt_exec.c — invoke a stylesheet-defined xsl:function (XSLT 2.0
 * §10.3): argv holds the evaluated argument values (borrowed; owned by
 * the caller); the body runs with the focus ABSENT and returns the
 * result sequence (a synthetic-text sequence nodeset, or an RTF for
 * node-constructing bodies), or NULL with ex->eval_error set. */
struct leptris_xpath_result* xslt_call_xsl_function(
    XsltExec* ex, const XsltXslFunc* fn,
    struct leptris_xpath_result* const* argv, size_t argc);
void xslt_push_var(XsltExec* ex, const char* name,
                   struct leptris_xpath_result* v);
/* Push a binding that owns RTF fragment documents (freed when the
 * frame pops unless an escape pinned them to exec lifetime). */
void xslt_push_var_owned(XsltExec* ex, const char* name,
                         struct leptris_xpath_result* v,
                         struct xslt_rtf_entry* rtf_docs);
void xslt_pop_var(XsltExec* ex, const char* name);
void xslt_pop_vars_to(XsltExec* ex, XsltVar* mark);
/* Pin RTF docs referenced by a node / result to exec lifetime (the
 * escape hatch for nodes handed to extension functions, tunnel
 * parameter values, and xsl:iterate next-iteration values). */
void xslt_rtf_pin_node(XsltExec* ex, LeptrisNodeRef node);
void xslt_rtf_pin_result(XsltExec* ex,
                         const struct leptris_xpath_result* r);
/* Owning document of a DOM / XPath-synthetic node (NULL if unknown). */
struct leptris_document* xslt_node_owner_doc(LeptrisNodeRef node);
struct leptris_xpath_result* xslt_copy_result(
    const struct leptris_xpath_result* r);

/* xslt_functions.c — the context-function bridge (phases 04/05):
 * XSLT functions (current, key, format-number, generate-id,
 * system-property, document) + EXSLT node-set/regexp/date, bound to
 * a per-exec registry so handlers reach this exec without touching
 * the (shared, read-only) source document. Built lazily; freed at
 * exec teardown. */
void xslt_register_bridge_handlers(XPathFunctionRegistry* r, void* exec);
XPathFunctionRegistry* xslt_bridge_registry(XsltExec* ex);
void xslt_bridge_free(XsltExec* ex);
void xslt_keys_free(XsltExec* ex);
void xslt_accs_free(XsltExec* ex);
/* Invalidate per-document caches (key indexes, accumulator maps,
 * generate-id groups) when an RTF fragment document is freed, so a
 * later document reusing the address never sees stale entries. */
void xslt_keys_forget_doc(XsltExec* ex, LeptrisDocument doc);
void xslt_accs_forget_doc(XsltExec* ex, LeptrisDocument doc);
void xslt_gids_forget_doc(XsltExec* ex, LeptrisDocument doc);
/* xslt_functions.c: snapshot copy of an accumulator value (shared with
 * the streaming accumulator state machine in xslt_stream.c). */
struct leptris_xpath_result* xslt_acc_result_copy(
    const struct leptris_xpath_result* r);
/* xslt_stream.c (#2684 S4): accumulator-before/after on a streamed
 * context node. Returns an OWNED snapshot result, or NULL with
 * ex->eval_error set and ex->error carrying the XTDE/XTSE code. Called
 * from xslt_functions.c's accumulator functions when the transform runs
 * in streaming mode (ex->stream_acc != NULL). */
struct leptris_xpath_result* xslt_stream_acc_value(XsltExec* ex,
                                                   const XsltAccumulator* a,
                                                   const void* ctx_node,
                                                   int after);
void xslt_docs_free(XsltExec* ex);
void xslt_ufn_free(XsltExec* ex);
void xslt_gids_free(XsltExec* ex);

/* xslt_functions.c — XSLT-scoped extension functions (#2686). */
void xslt_host_states_init(XsltExec* ex);
void xslt_host_states_free(XsltExec* ex);

/* format-number(§12.3) — shared by the bridge; returns an OWNED
 * string. df_name NULL/"" selects the default decimal-format. */
struct leptris_xpath_ns_map;
char* xslt_format_number(const XsltStylesheet* sheet, double value,
                         const char* pattern, const char* df_name,
                         const struct leptris_xpath_ns_map* ns);

/* Attribute-set application (xslt_exec.c): evaluates the set's AVT
 * attrs onto `target`; existing attributes are NOT overwritten
 * (§7.1.4 — later sets and explicit attrs win). */
void xslt_apply_attr_sets(XsltExec* ex, const XsltInstr* in,
                          LeptrisElement target, LeptrisElement node);

/* xslt_grounded.c — XSLT 3.0 §19.2/§19.8 streamability (grounded
 * expression) static check for templates in streamable modes
 * (#2684). Runs at the end of stylesheet compilation when a mode is
 * declared streamable="yes"; returns 0 when the stylesheet passes,
 * -1 (with an "XTSE3430: ..." message in errbuf) otherwise. */
int xslt_grounded_check(const XsltStylesheet* sheet, LeptrisDocument doc,
                        LeptrisElement root, char* errbuf, size_t errcap);

/* xslt_exec.c hooks shared with xslt_stream.c (#2684). */
const XsltTemplate* xslt_select_template(XsltExec* ex, LeptrisElement node,
                                         const char* mode, int min_rank);
char* xslt_eval_avt(XsltExec* ex, const char* tmpl, LeptrisElement node);
void xslt_stream_emit_text(struct SerializeBuffer* b, const char* t);
void xslt_stream_emit_attr_value(struct SerializeBuffer* b, const char* t);

/* xslt_stream.c — streaming XSLT 3.0 execution (#2684, §19).
 * Applies `sheet` in streamed mode over an XML source given either as
 * memory (xml/len) or as a file path, writing the serialized result
 * to `sink` in chunks. Returns LEPTRIS_OK or an error status with a
 * diagnostic in errbuf (XTSE3430 for streamability violations,
 * XTDE0500 for on-no-match="fail", the parser message for malformed
 * source XML). */
typedef size_t (*XsltStreamSink)(void* user_data, const char* data,
                                 size_t len);
LEPTRIS_API LeptrisStatus xslt_stream_apply(
    const XsltStylesheet* sheet, LeptrisDocument sheet_doc,
    const char* xml, size_t len, const char* path,
    XsltStreamSink sink, void* sink_ud,
    size_t output_chunk, size_t capture_limit, int require_streamable,
    char* errbuf, size_t errcap);

#endif /* LEPTRIS_XSLT_INTERNAL_H */
