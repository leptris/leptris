/* libleptris - Core Type Definitions
 * Copyright (c) 2024, Ribose Inc.
 * All rights reserved.
 *
 * This file contains opaque type definitions and enums used throughout
 * the libleptris API. Include this file when you need type definitions
 * without pulling in the entire API.
 */

#ifndef LEPTRIS_TYPES_H
#define LEPTRIS_TYPES_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * Opaque Types - Hide implementation details
 *
 * Guarded so re-including this header alongside leptris.h doesn't
 * produce a typedef-redefinition warning.  See TODO 12.
 * ============================================================================ */

#ifndef LEPTRIS_INTERNAL_TYPES_DEFINED
#define LEPTRIS_INTERNAL_TYPES_DEFINED
typedef struct leptris_node*            LeptrisNodeRef;
typedef struct leptris_document*     LeptrisDocument;
typedef struct leptris_element*      LeptrisElement;
typedef struct leptris_attribute*    LeptrisAttribute;
typedef struct leptris_doctype*      LeptrisDoctype;
typedef const char*                 LeptrisNamespace;
typedef struct leptris_xpath_result* LeptrisXPathResult;
typedef struct leptris_relaxng*    LeptrisRelaxNG;
/* #1075 XSD tier 1: opaque compiled W3C XML Schema handle. */
typedef struct leptris_xsd_schema*  LeptrisXsdSchema;
#endif

/* ============================================================================
 * Status Codes
 * ============================================================================ */

typedef enum {
    LEPTRIS_OK = 0,
    LEPTRIS_ERROR_MEMORY = -1,      /* Memory allocation failed */
    LEPTRIS_ERROR_PARSE = -2,       /* XML parsing error */
    LEPTRIS_ERROR_XPATH = -3,       /* XPath evaluation error */
    LEPTRIS_ERROR_NULL_ARG = -4,    /* NULL argument passed */
    LEPTRIS_ERROR_INVALID_ARG = -5, /* Invalid argument */
    LEPTRIS_ERROR_NOT_FOUND = -6,   /* Resource not found */
    LEPTRIS_ERROR_IO = -7,          /* I/O error (file not found, etc.) */
    LEPTRIS_ERROR_NOT_IMPLEMENTED = -8, /* Feature not yet implemented */
    LEPTRIS_ERROR_NOT_SUPPORTED = -9    /* Construct outside this API's subset (additive, #1298) */
} LeptrisStatus;

/* ============================================================================
 * XPath Result Types
 * ============================================================================ */

typedef enum {
    LEPTRIS_XPATH_NODESET,
    LEPTRIS_XPATH_BOOLEAN,
    LEPTRIS_XPATH_NUMBER,
    LEPTRIS_XPATH_STRING,
    /* XPath 3.0 function item: a closure or named function
     * reference. Internally carried as a single-member synthetic
     * nodeset; classified at this public boundary. Appended —
     * existing values keep their ABI numbers. */
    LEPTRIS_XPATH_FUNCTION
} LeptrisXPathResultType;

/* ============================================================================
 * XPath Language Version (lane 15: versioned eval)
 * ========================================================================== */

typedef enum {
    LEPTRIS_XPATH_10 = 1,   /* strict XPath 1.0: 2.0+ surface off */
    LEPTRIS_XPATH_20 = 2,   /* XPath 2.0 grammar: 3.0+ surface off */
    LEPTRIS_XPATH_31 = 3,   /* full 3.1 grammar (and 4.0 extensions) */
    LEPTRIS_XPATH_30 = 4    /* XPath 3.0 grammar: 3.1+/4.0 surface off
                               (value 4 keeps 3.1's ABI number) */
} LeptrisXPathVersion;

/* Kind of one item in the typed result view
 * (leptris_xpath_result_item_kind). */
typedef enum {
    LEPTRIS_XPATH_ITEM_NODE = 0,   /* real DOM or synthetic attribute/namespace node */
    LEPTRIS_XPATH_ITEM_ATOMIC,     /* atomic value (typed or untyped) */
    LEPTRIS_XPATH_ITEM_MAP,        /* XPath 3.1 map */
    LEPTRIS_XPATH_ITEM_ARRAY,      /* XPath 3.1 array */
    LEPTRIS_XPATH_ITEM_FUNCTION    /* function item (named/inline/partial/builtin) */
} LeptrisXPathItemKind;

/* Kind of an XPath 3.0/4.0 function item
 * (leptris_xpath_function_kind). Appended — existing values keep
 * their ABI numbers. */
typedef enum {
    LEPTRIS_XPATH_FN_NAMED = 0,    /* named function reference name#arity */
    LEPTRIS_XPATH_FN_INLINE,       /* inline function / closure */
    LEPTRIS_XPATH_FN_PARTIAL,      /* partial application (fn:partial-apply or ? hole) */
    LEPTRIS_XPATH_FN_BUILTIN       /* builtin closure (e.g. fn:parse-csv()?get) */
} LeptrisXPathFunctionKind;

/* Evaluation options for leptris_xpath_eval_with_options (append-only
 * ABI: pass struct_size = sizeof(LeptrisXPathEvalOptions)).
 *
 * Injected clock (moxml #136): when has_clock is set, the XPath
 * current-dateTime() / current-date() / current-time() functions and
 * fn:implicit-timezone() read this instant and offset instead of the
 * system clock. Without has_clock the engine keeps its default
 * (system UTC clock, implicit timezone PT0S). */
typedef struct LeptrisXPathEvalOptions {
    size_t struct_size;          /* sizeof(LeptrisXPathEvalOptions) */
    int has_clock;               /* 1 = injected clock below applies */
    long long current_time;      /* seconds since 1970-01-01T00:00:00Z */
    int has_timezone;            /* 1 = tz_offset_minutes applies */
    int tz_offset_minutes;       /* offset from UTC, e.g. 120 = +02:00 */
    unsigned flags;              /* reserved: 0 */
} LeptrisXPathEvalOptions;

/* ============================================================================
 * Node Kinds
 * ============================================================================ */

/* Kind of a tree node, as returned by leptris_node_get_type.
 * XPath RESULT nodes carry a separate internal tag space — use
 * LeptrisXPathNodeKind (below) for those. */
typedef enum {
    LEPTRIS_NODE_TYPE_ELEMENT = 0,
    LEPTRIS_NODE_TYPE_TEXT = 1,
    LEPTRIS_NODE_TYPE_COMMENT = 2,
    LEPTRIS_NODE_TYPE_CDATA = 3,
    LEPTRIS_NODE_TYPE_PI = 4,
    LEPTRIS_NODE_TYPE_DOCTYPE = 5,
    LEPTRIS_NODE_TYPE_ATTRIBUTE = 6, /* reserved; not produced by the parser */
    /* Document node (XPath root). Values 7/8 are reserved for the
     * XPath-synthetic internal kinds (namespace/text) — see
     * leptris_internal.h — so the public document node sits at 9. */
    LEPTRIS_NODE_TYPE_DOCUMENT = 9,
    /* Unexpanded entity reference (&name;) — produced by the parser
     * only under LEPTRIS_PARSE_KEEP_ENTITY_REFS (#1094), or created
     * via leptris_entity_ref_node_create. Serializes back as
     * &name;; text reads resolve it against the predefined entities
     * and the DTD entity table. */
    LEPTRIS_NODE_TYPE_ENTITY_REF = 10
} LeptrisNodeKind;

/* Kind of a node inside an XPath nodeset result. Nodesets are mixed:
 * element nodes alongside synthetic attribute nodes (from \@attr /
 * attribute:: axes). Consume with leptris_xpath_result_node_kind —
 * leptris_xpath_result_get returns elements only. */
typedef enum {
    LEPTRIS_XPATH_NODE_ELEMENT = 0,
    LEPTRIS_XPATH_NODE_ATTRIBUTE,
    LEPTRIS_XPATH_NODE_TEXT,
    LEPTRIS_XPATH_NODE_OTHER   /* comment, namespace, ... */
} LeptrisXPathNodeKind;

/* ============================================================================
 * Pull (StAX-style) Parsing (TODO.bindings/04)
 * ============================================================================ */

typedef enum {
    LEPTRIS_PULL_START_ELEMENT = 0,
    LEPTRIS_PULL_END_ELEMENT,
    LEPTRIS_PULL_TEXT,
    LEPTRIS_PULL_COMMENT,
    LEPTRIS_PULL_CDATA,
    LEPTRIS_PULL_PI,
    LEPTRIS_PULL_END_DOCUMENT,
    LEPTRIS_PULL_ERROR,
    LEPTRIS_PULL_START_PREFIX,
    LEPTRIS_PULL_END_PREFIX
} LeptrisPullEventType;

typedef struct {
    LeptrisPullEventType type;
    const char* name;   /* element name / PI target; NULL otherwise */
    const char* text;   /* text / comment / CDATA / PI data / error
                         * message; NULL otherwise (NUL-terminated) */
    size_t text_len;    /* text length in bytes */
} LeptrisPullEvent;

typedef struct leptris_pull_parser* LeptrisPullParser;

/* Structural index (flat, DOM-free array view of a document) — the
 * opaque handle; the records and accessors live in
 * leptris/index/index.h. */
typedef struct leptris_index LeptrisIndex;

/* ============================================================================
 * SAX event recorder (issue #585)
 * ============================================================================
 * Fixed-size records + a packed string arena, drained in bulk per fed
 * chunk — callback count becomes O(chunks), not O(events), for FFI
 * hosts (ffi's generic callback dispatch cost more per event than the
 * parse itself). */

typedef enum {
    LEPTRIS_SAX_EVENT_START_DOCUMENT = 0,
    LEPTRIS_SAX_EVENT_END_DOCUMENT,
    LEPTRIS_SAX_EVENT_START_ELEMENT,
    LEPTRIS_SAX_EVENT_END_ELEMENT,
    LEPTRIS_SAX_EVENT_CHARACTERS,
    LEPTRIS_SAX_EVENT_COMMENT,
    LEPTRIS_SAX_EVENT_CDATA,
    LEPTRIS_SAX_EVENT_PI,
    LEPTRIS_SAX_EVENT_START_PREFIX,
    LEPTRIS_SAX_EVENT_END_PREFIX,
    LEPTRIS_SAX_EVENT_ERROR
} LeptrisSaxEventKind;

/* One buffered event. Strings are NOT inline: name/text/attrs slice
 * the arena returned by leptris_sax_recorder_arena — the host reads
 * the whole arena in one bulk transfer, then slices in host code.
 *
 * START_ELEMENT: name = element name; attrs_off addresses
 * name\0value\0… pairs, attr_count pairs.
 * PI: name = target, text = data. START_PREFIX: name = prefix (may
 * be ""), text = URI. ERROR: text = message, line/column set.
 * All other kinds: only the fields their event carries. */
typedef struct LeptrisSaxEventRecord {
    uint8_t kind;
    uint8_t reserved[7];
    uint32_t name_off, name_len;
    uint32_t text_off, text_len;
    uint32_t attrs_off;
    uint32_t attr_count;
    uint32_t line, column;
} LeptrisSaxEventRecord;   /* fixed layout — FFI mirrors this */

typedef struct leptris_sax_recorder* LeptrisSaxRecorder;

/* ============================================================================
 * Incremental (iterparse) Parsing (TODO.bindings/02)
 * ============================================================================ */

typedef enum {
    LEPTRIS_ITERPARSE_TOP_LEVEL = 0,       /* v1: root's children only */
    LEPTRIS_ITERPARSE_FULL_DOCUMENT = 1    /* v2: every element */
} LeptrisIterparseMode;

typedef struct leptris_iterparse* LeptrisIterparse;

/* ============================================================================
 * Per-parse Options (TODO.bindings/05)
 * ============================================================================ */

/* Parse flags for leptris_parse_string_flags().
 *
 * LEPTRIS_PARSE_DROP_WS_TEXT discards whitespace-ONLY text nodes
 * (runs between tags that contain nothing but spaces/tabs/newlines).
 * This matches pugixml's default behavior (their parse_ws_pcdata is
 * opt-in) and libxml2's XML_PARSE_NOBLANKS. By default leptris KEEPS
 * these nodes — the faithful-DOM behavior of libxml2/Nokogiri and
 * the only way to round-trip pretty-printed XML byte-for-byte.
 * Pretty-printed documents carry one ws-only node per element;
 * dropping them removes ~6ns of create+wire per element and wins
 * the whitespace-heavy parse shapes outright. The SAX feed, pull
 * parser and SAX recorder accept the same bit through their flags
 * argument and apply the identical per-element classification
 * (#2593); the SAX feed then also emits an empty CDATA section as a
 * cdata("") event. */
/* LEPTRIS_PARSE_DTDATTR applies DTD ATTLIST default (and #FIXED)
 * attribute values to matching elements at parse time. OPT-IN, the
 * libxml2 XML_PARSE_DTDATTR default: without it a non-validating
 * parse leaves defaulted attributes out of the tree (XML 1.0 §5
 * permits either; the ecosystem compares against libxml2/Nokogiri,
 * and W3C C14N 1.1 example 3.3's canonical form excludes them —
 * issue #606). */
typedef enum {
    LEPTRIS_PARSE_DEFAULT     = 0,
    LEPTRIS_PARSE_DROP_WS_TEXT = 1u,
    LEPTRIS_PARSE_DTDATTR     = 2u,
    /* Keep &name; references unexpanded as ENTITY_REF nodes in the
     * tree (#1094): text runs split around them and reads resolve
     * them lazily (libxml2's default, pre-NOENT). */
    LEPTRIS_PARSE_KEEP_ENTITY_REFS = 4u,
    /* Lane-18 round 18 (leptris#1436 Door A): performance opt-outs
     * for callers that do not consume diagnostics features pugixml
     * does not carry. Defaults keep every feature ON — these bits
     * SKIP work:
     * - SKIP_DUP_DETECTION: duplicate attributes are admitted
     *   silently (first still wins for queries; no recover diag).
     * - SKIP_SOURCE_POSITIONS: element source columns degrade to
     *   zeros (line still resolves from the buffer). */
    LEPTRIS_PARSE_SKIP_DUP_DETECTION = 8u,
    LEPTRIS_PARSE_SKIP_SOURCE_POSITIONS = 16u,
    /* XML_PARSE_RECOVER parity (leptris#1660): structural errors
     * keep the best-effort tree — a close tag matching an open
     * ANCESTOR closes the intermediates implicitly, a stray close
     * is dropped, unclosed elements close at EOF. Each recovery
     * records a parse diagnostic (mismatched-tag / unclosed-element
     * kind). Without the bit the parse fails as before.
     * leptris#2548: a still-unrecoverable failure after a root
     * element was parsed salvages that partial tree (the options
     * entry returns it with status OK); the #547 rootless empty
     * document remains only when no tree could be started or for
     * fatal classes (entity-expansion limit, REJECT_DOCTYPE).
     * RECOVER also matches libxml2's malformed '/' start-tag
     * delimiter, malformed close-tag delimiter, missing-whitespace
     * attribute stop, non-whitespace PI separator, invalid '<!'
     * markup text, and recover-mode entity/char-ref decoding in
     * text, attributes and xmlns declarations. See README.adoc
     * "Recovery mode (LEPTRIS_PARSE_RECOVER)". */
    LEPTRIS_PARSE_RECOVER = 32u,
    /* leptris-ruby#1771: record the WHATWG §13.2.5 parse-error
     * token stream as diagnostics (code + line + column) on the
     * HTML parse — the lint layer validators need. Opt-in: the
     * tree construction stays exactly as fast without it. */
    LEPTRIS_PARSE_COLLECT_HTML_ERRORS = 64u,
    /* leptris#2281: lift the entity-expansion resource limits (the
     * "billion laughs" / CAPEC-197 guard) for trusted documents that
     * legitimately need huge expansion — libxml2's XML_PARSE_HUGE
     * posture. OFF by default; with the limits ON the parse FAILS
     * (status LEPTRIS_ERROR_PARSE, leptris_last_error naming the
     * limit) the moment an expansion breaches any of:
     *   - nesting depth      : 20 nested general entities (40 with
     *                          this flag) — libxml2's entity maxDepth;
     *   - one expanded text node / attribute value: 10,000,000 bytes
     *                          (XML_MAX_TEXT_LENGTH; lifted);
     *   - total expansion    : output bytes + 20 bytes per reference
     *                          may not exceed max(1,000,000 bytes,
     *                          5 x the input size) — XML_PARSER_
     *                          ALLOWED_EXPANSION / XML_MAX_AMPLIFI-
     *                          CATION_DEFAULT / XML_ENT_FIXED_COST
     *                          (lifted);
     *   - reference count    : the same budget at the 20-byte fixed
     *                          cost — 50,000 references for inputs
     *                          under 200 KB, scaling with the input
     *                          (lifted).
     * Predefined entities (&amp; &lt; ...) never count. The limits are
     * per parse: every text node and attribute value of the document
     * shares one budget. */
    LEPTRIS_PARSE_ALLOW_HUGE_EXPANSION = 128u,
    /* leptris#2386: reject DOCTYPE outright — the parse FAILS (status
     * LEPTRIS_ERROR_PARSE, leptris_last_error naming DOCTYPE) on any
     * <!DOCTYPE before the internal subset is processed, so no entity
     * expansion can even start. OFF by default (DOCTYPE parses as
     * before). Append-only flag bit. */
    LEPTRIS_PARSE_REJECT_DOCTYPE = 256u,
    /* leptris#2607: strict XML 1.0 well-formedness + Namespaces in XML
     * 1.0 pre-validation. When set, the parse FAILS (status
     * LEPTRIS_ERROR_PARSE; leptris_last_error() + position naming the
     * offending byte) on violations the lenient default lanes admit:
     *   - XML 1.0 §2.2 Char: C0 controls other than TAB/LF/CR,
     *     surrogates, U+FFFE/U+FFFF, out-of-range code points and
     *     invalid UTF-8;
     *   - XML 1.0 §2.3 Name / Namespaces §3 QName: a leading, trailing
     *     or repeated ':' in an element or attribute name;
     *   - Namespaces in XML 1.0 §2/§3: unbound element or attribute
     *     prefixes; the xml and xmlns prefixes reserved (xmlns:xmlns
     *     forbidden, xml: only bound to its own namespace, xmlns NS
     *     never bound, xmlns:p="" forbidden, default xmlns never the
     *     xml/xmlns NS, prefix xmlns never on an element or attribute);
     *   - Namespaces §6.3: duplicate expanded-name attributes (two
     *     attributes resolving to the same namespace URI + local name);
     *   - XML 1.0 §4.1: character references whose target is not a
     *     legal Char, and entity references to an undeclared entity
     *     when no external subset can supply it.
     * Runs before every parse lane, so RECOVER cannot soften it.
     * OFF by default — default parses are unchanged. Append-only bit. */
    LEPTRIS_PARSE_STRICT_WF = 512u
} LeptrisParseFlags;

/* ============================================================================
 * XML Diff (lane 17)
 * ========================================================================== */

/* Edit-script op kinds. */
typedef enum {
    LEPTRIS_DIFF_INSERT = 1,
    LEPTRIS_DIFF_DELETE = 2,
    LEPTRIS_DIFF_UPDATE_TEXT = 3,
    LEPTRIS_DIFF_UPDATE_ATTR = 4
} LeptrisDiffOpType;

typedef enum {
    LEPTRIS_DIFF_DEFAULT = 0,
    /* Whitespace-only text nodes are treated as absent. */
    LEPTRIS_DIFF_IGNORE_WS_TEXT = 1u
} LeptrisDiffFlags;

/* Unified narration record kinds (#1126). One structured record
 * per validation/recover event, shared by every validator (RNG
 * today; XSD/Schematron follow) and the DOM parse's recover
 * channel (#1200). The kind selects the reporting convention;
 * append-only. */
typedef enum {
    LEPTRIS_DIAG_INVALID = 0,
    LEPTRIS_DIAG_NOT_ALLOWED_ANYWHERE,   /* name never valid in model */
    LEPTRIS_DIAG_NOT_ALLOWED_HERE,       /* valid name, wrong position */
    LEPTRIS_DIAG_NOT_ALLOWED_YET,        /* later; missing required first */
    LEPTRIS_DIAG_INCOMPLETE,             /* content ends before required */
    LEPTRIS_DIAG_MISSING_REQUIRED_ATTR,
    LEPTRIS_DIAG_ATTR_NOT_ALLOWED,
    LEPTRIS_DIAG_ATTR_VALUE_INVALID,
    LEPTRIS_DIAG_CHAR_CONTENT_INVALID,   /* data/value/list mismatch */
    /* Recover-class parse event: the document is usable, the input
     * was not conformant (duplicate attribute, ...). Not a model
     * error; SAX-lane "recover" parity (#1200). */
    LEPTRIS_DIAG_RECOVER,
    /* leptris#1660: structural recoveries — a close tag did not
     * match the open element (dropped, or closed ancestors
     * implicitly), and an element still open at EOF. Append-only. */
    LEPTRIS_DIAG_MISMATCHED_TAG,
    LEPTRIS_DIAG_UNCLOSED_ELEMENT,
    /* leptris#1748: an unescaped '<' in text folded into the run —
     * RECOVERABLE-lane record of a STRICT-FATAL class (the strict
     * path fails the parse; severity mapping: fatal). Append-only. */
    LEPTRIS_DIAG_UNESCAPED_LT,
    /* leptris-ruby#759: a malformed entity reference dropped on the
     * recover lane (bare '&', unterminated &name;, broken &#..;,
     * undeclared entity) — RECOVERABLE-lane record of a STRICT-FATAL
     * class (severity mapping: fatal; libxml2 records its FATAL
     * xmlParseEntityRef/CharRef message and drops the same
     * characters). Append-only. */
    LEPTRIS_DIAG_MALFORMED_ENTITY_REF,
    LEPTRIS_DIAG_COUNT_
} LeptrisDiagKind;

/* Subtree digest flags (issue #869). The digest is content-defined
 * (no pointers/addresses — stable across processes); equality
 * implies subtree equivalence under the flag semantics. */
typedef enum {
    LEPTRIS_DIGEST_DEFAULT     = 0,
    /* Skip whitespace-only text nodes entirely (comparator's
     * strip-profile default). */
    LEPTRIS_DIGEST_DROP_WS_TEXT = 1u,
    /* Hash attributes in DOCUMENT order instead of the sorted
     * canonical order — documents differing only in attribute
     * order digest DIFFERENT under this flag (canon's verbose
     * diff gate, #1200). Equality under this flag additionally
     * implies attribute-order identity. */
    LEPTRIS_DIGEST_ATTR_ORDER  = 2u
} LeptrisDigestFlags;

typedef struct {
    LeptrisParseFlags flags;   /* passthrough to the parser */
    int strict_mode;           /* -1 = keep thread default (recommended),
                                * 0 = lenient, 1 = strict W3C */
    int max_depth;             /* 0 = engine default (256), >0 = cap */
    /* Issue #547: when non-zero, a parse failure returns an empty
     * document (with the failure recorded via leptris_last_error /
     * leptris_last_error_position) instead of returning NULL. Mirrors
     * the recovery semantics moxml + the libxml2 adapter emulate;
     * #2548: a failure after a root element was parsed salvages the
     * partial tree instead (status OK). Policy caps stay fatal (empty
     * document + PARSE): max_depth, max_entity_expansion,
     * REJECT_DOCTYPE, allocation failure. #2607: a
     * LEPTRIS_PARSE_STRICT_WF violation is a verdict, not recoverable —
     * it always returns NULL with status PARSE (never an empty or
     * partial document). */
    int recover;
    /* Issue #2386: total expanded-bytes budget for entity expansion.
     * 0 = engine default (max(1,000,000 bytes, 5 x the input size));
     * >0 = the caller's cap, charged by dtd/resolver.c exactly like
     * the default budget (same named limit error on breach).
     * LEPTRIS_PARSE_ALLOW_HUGE_EXPANSION still lifts it. */
    size_t max_entity_expansion;
} LeptrisParseOptions;

/* ============================================================================
 * Serialization Options
 * ============================================================================ */

/* ABI-FROZEN (issue #568): callers allocate this struct. The
 * 1.9.1 release appended fields here and every binding compiled
 * against the 1.9.0 layout segfaulted (the serializer read past
 * the caller's allocation). Layout is now pinned by static
 * assert; new options go through the internal extended-options
 * entry, never by growing this struct. */
typedef struct {
    int indent;              /* 0 = compact, >0 = pretty-print with N spaces */
    int xml_declaration;     /* 1 = include <?xml?>, 0 = omit */
    const char* encoding;    /* "UTF-8" or NULL for default */
} LeptrisSerializeOptions;
/* C89-portable size pin: a negative array type fails to compile on
 * every compiler (clang, gcc, MSVC C and C++) the moment the struct
 * grows. _Static_assert is C11-only and static_assert C++-only. */
typedef char leptris_serialize_options_abi_frozen_[
    sizeof(LeptrisSerializeOptions) ==
            2 * sizeof(int) + sizeof(void*)
        ? 1 : -1];

/* Post-1.9.x serialization extensions (issue #129): the frozen
 * options struct cannot grow, so newer knobs live here and ride the
 * leptris_document_serialize_ext entry. Zero-initialize; every field
 * defaults to the historical behavior. This struct MAY grow — pass
 * its size-correct allocation (sizeof this type at your compile
 * time) via leptris_document_serialize_ext. */
typedef struct {
    /* 1 = the formatter also indents TEXT and mixed content (the
     * pretty-printer normally keeps mixed elements on one line to
     * guarantee byte-exact round-trips — #534). Display-oriented:
     * output is NOT guaranteed to round-trip. */
    int indent_text;
    /* Indent unit string — one copy per depth level, replacing the
     * default spaces (issue #633; libxml2 xmlTreeIndentString /
     * Nokogiri indent_text). NULL = options->indent spaces per
     * level. Requires options->indent > 0. */
    const char* indent_unit;
    /* 1 = emit <a></a> for empty elements instead of the short form
     * <a/> (issue #882; the inverse of libxml2's XML_SAVE_NO_EMPTY).
     * Applies to the XML method only — HTML void elements keep
     * their HTML shapes. */
    int expand_empty;
    /* §16.2 HTML method control (#1309): 0 = document default
     * (HTML-parsed and create_html documents serialize as HTML),
     * 1 = force HTML on any document, -1 = force XML (to_xml on an
     * HTML document). XSLT method="html" maps to 1. */
    int html_method;
    /* 1 = the html-method layout NESTS with the indent machinery
     * (spaces / unit) like libxml2 htmlNodeDumpFormatOutput
     * format=1 (#1635): leads before block children and close tags,
     * mixed follows actual text children, raw text stays verbatim.
     * 0 = the historical §16.2 newline-only shape (XSLT
     * method="html"). Meaningful only with html_method=1 and
     * options->indent > 0. */
    int indent_html;
} LeptrisSerializeExtOptions;

/* ============================================================================
 * C14N (Canonical XML) Types
 * ============================================================================ */

typedef enum {
    LEPTRIS_C14N_1_0 = 0,      /* Canonical XML 1.0 */
    LEPTRIS_C14N_1_1 = 1       /* Canonical XML 1.1 (REC-xml-c14n11) */
} LeptrisC14NVersion;

/* C14N mode (issue #183).
 *
 * CANONICAL: standard Canonical XML 1.0/1.1 (the original algorithm).
 *   Keeps all namespace declarations visible in the output.
 *
 * EXCLUSIVE: Exclusive Canonical XML (http://www.w3.org/2001/10/xml-exc-c14n#).
 *   Drops namespace declarations that are not visibly used by the
 *   canonicalized subtree. Used by XML Digital Signature to avoid
 *   signature breakage when enveloped XML carries extra namespace
 *   context.
 *
 * Pair with `inclusive_ns_prefixes` on the `_ex` variants to add
 * prefixes to the visible-namespace set even when exclusive mode
 * would otherwise drop them. */
typedef enum {
    LEPTRIS_C14N_MODE_CANONICAL  = 0,
    LEPTRIS_C14N_MODE_EXCLUSIVE  = 1
} LeptrisC14NMode;

/* Node kinds reported to a C14N node-set visibility callback
 * (leptris_c14n_canonicalize_nodeset, issue #2499). */
typedef enum {
    LEPTRIS_C14N_NODE_ELEMENT = 0,
    LEPTRIS_C14N_NODE_ATTRIBUTE,
    LEPTRIS_C14N_NODE_TEXT, /* text and CDATA nodes */
    LEPTRIS_C14N_NODE_COMMENT,
    LEPTRIS_C14N_NODE_PI,
    LEPTRIS_C14N_NODE_NAMESPACE /* in-scope namespace node */
} LeptrisC14nNodeKind;

/* Visibility callback for a C14N document subset: return non-zero to
 * include the node, 0 to omit it.
 *
 * `node` is:
 *   - ELEMENT: the element node handle (LeptrisNodeRef, castable to
 *     LeptrisElement with leptris_node_as_element)
 *   - ATTRIBUTE: a LeptrisAttribute handle (leptris_attribute_*)
 *   - TEXT / COMMENT / PI: the node handle (LeptrisNodeRef)
 *   - NAMESPACE: the owning element node handle (LeptrisNodeRef)
 * `namespace_prefix` is the prefix name for NAMESPACE (NULL for the
 * default namespace) and the qualified-name prefix for ELEMENT /
 * ATTRIBUTE (NULL when unprefixed); NULL for the other kinds.
 * `user_data` is the caller's opaque context pointer. */
typedef int (*LeptrisC14nNodeFilterFn)(LeptrisC14nNodeKind kind, const void *node,
                                       const char *namespace_prefix, void *user_data);

/* ============================================================================
 * XPath Variable Types
 * ============================================================================ */

typedef enum {
    LEPTRIS_XPATH_VAR_TYPE_NONE = 0,      /* Invalid type */
    LEPTRIS_XPATH_VAR_TYPE_BOOLEAN,       /* Boolean value */
    LEPTRIS_XPATH_VAR_TYPE_NUMBER,        /* Floating-point number */
    LEPTRIS_XPATH_VAR_TYPE_STRING,        /* String value */
    LEPTRIS_XPATH_VAR_TYPE_NODE_SET       /* Node set */
} LeptrisXPathVariableType;

/* Opaque variable set type */
typedef struct leptris_xpath_variable_set* LeptrisXPathVariableSet;

/* Opaque item-sequence builder for external variable values
 * (leptris_xpath_seq_* / leptris_xpath_variable_set_sequence). */
typedef struct leptris_xpath_seq* LeptrisXPathSeq;

/* External namespace bindings for XPath/XPointer evaluation
 * (leptris_xpath_ns_set_* below). */
typedef struct leptris_xpath_ns_map* LeptrisXPathNsSet;

/* Compiled XPath expression handle (TODO.bindings/03). Opaque; created
 * by leptris_xpath_compile, freed by leptris_xpath_compiled_free. */
typedef struct leptris_xpath_compiled* LeptrisXPathCompiled;

/* Compiled XSLT stylesheet handle (TODO.transform). Opaque; created by
 * leptris_xslt_parse, freed by leptris_xslt_free. Immutable once
 * compiled — apply it to any number of documents, from any threads. */
typedef struct leptris_xslt* LeptrisXslt;

/* Per-invocation view of an XSLT-scoped extension function call
 * (leptris#2686). Opaque; valid only for the duration of the callback
 * — see leptris_xslt_register_function in leptris.h. */
typedef struct leptris_xslt_fn_call* LeptrisXsltFnCall;

/* Streaming XML writer handle (leptris-rs#215). Opaque; created by
 * leptris_xml_writer_new, freed by leptris_xml_writer_free (see
 * leptris/dom/serialize.h). */
typedef struct leptris_xml_writer* LeptrisXmlWriter;

/* ============================================================================
 * Capability Descriptor (leptris#1905)
 * ============================================================================ */

/* What this INSTALLED engine serves — one call, one versioned
 * bitset. Contract: new capabilities APPEND bits; a bit is never
 * removed, repurposed, or reordered — that is a descriptor-version
 * bump. Build-conditional faces (utf8proc/iconv/DUCET/AVX2) answer
 * honestly for the exact library a consumer linked. Bindings OR
 * this with their own wrapper knowledge; consumers stop maintaining
 * scattered version-gate constants. */
enum {
    LEPTRIS_CAP_PARSE = 1ULL << 0,
    LEPTRIS_CAP_DOM = 1ULL << 1,
    LEPTRIS_CAP_XPATH = 1ULL << 2,
    LEPTRIS_CAP_XQUERY = 1ULL << 3,
    LEPTRIS_CAP_DTD = 1ULL << 4,
    LEPTRIS_CAP_SAX = 1ULL << 5,
    LEPTRIS_CAP_HTML = 1ULL << 6,
    LEPTRIS_CAP_XINCLUDE = 1ULL << 7,
    LEPTRIS_CAP_DIFF = 1ULL << 8,
    LEPTRIS_CAP_DIGEST = 1ULL << 9,
    LEPTRIS_CAP_XSD = 1ULL << 10,
    LEPTRIS_CAP_XSD_SET = 1ULL << 11,
    LEPTRIS_CAP_RELAXNG = 1ULL << 12,
    LEPTRIS_CAP_SCHEMATRON = 1ULL << 13,
    LEPTRIS_CAP_XSLT = 1ULL << 14,
    LEPTRIS_CAP_DESCRIPTOR = 1ULL << 15,
    LEPTRIS_CAP_NS_SNAPSHOT_BULK = 1ULL << 16,
    LEPTRIS_CAP_CHILDREN_BATCH = 1ULL << 17,
    LEPTRIS_CAP_NAME_COMPARE = 1ULL << 18,
    LEPTRIS_CAP_VERSION = 1ULL << 19,
    /* build-conditional */
    LEPTRIS_CAP_COLLATION_DUCET = 1ULL << 20,
    LEPTRIS_CAP_UNICODE_UTF8PROC = 1ULL << 21,
    LEPTRIS_CAP_ENCODING_ICONV = 1ULL << 22,
    LEPTRIS_CAP_SIMD_AVX2 = 1ULL << 23,
    /* LEPTRIS_PARSE_KEEP_ENTITY_REFS yields entity references as
     * first-class ENTITY_REF nodes (segments split around the five
     * built-ins and custom named references; leptris#1904). */
    LEPTRIS_CAP_ENTITY_REF_NODES = 1ULL << 24,
    /* Batch subtree/tree construction (leptris#2609):
     * leptris_build_subtree / _packed and leptris_document_build /
     * _packed — flat preorder row table in one call. */
    LEPTRIS_CAP_BATCH_BUILD = 1ULL << 25,
    /* Streaming XSLT 3.0 (leptris#2684): xsl:mode streamable="yes",
     * the grounded-expression checker (leptris_xslt_check_streamable)
     * and the streamed event walker with chunked output
     * (leptris_xslt_apply_stream / leptris_xslt_apply_stream_file). */
    LEPTRIS_CAP_XSLT_STREAMING = 1ULL << 26,
    /* Schema-aware XSLT (leptris#2685): xsl:import-schema compiled
     * with the XSD engine, leptris_xslt_parse_ex compile options
     * (base URI + schema resolver), leptris_xslt_is_schema_aware and
     * leptris_xslt_validate_source. */
    LEPTRIS_CAP_XSLT_SCHEMA_AWARE = 1ULL << 27
};

/* Descriptor shape version: 1. Bump when the STRUCT changes or a
 * bit is retired (never expected — bits append). */
#define LEPTRIS_CAPS_DESCRIPTOR_VERSION 1u

typedef struct leptris_capabilities {
    unsigned long long caps;
    unsigned descriptor_version;
} LeptrisCapabilities;

/* ============================================================================
 * Memory Allocation Function Types
 * ============================================================================ */

typedef void* (*leptris_allocation_function)(size_t size);
typedef void (*leptris_deallocation_function)(void* ptr);

#ifdef __cplusplus
}
#endif

#endif /* LEPTRIS_TYPES_H */
