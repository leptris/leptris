/* rng/validate.c — core-subset validator (#878 phase 2).
 *
 * Matches an instance document against the pattern IR. Simplified
 * RELAX NG semantics sufficient for the core subset: element/
 * attribute/text/data/value/choice/group/interleave/repeats/ref.
 * Child-sequence matching is greedy left-to-right (a full hedge
 * automaton arrives in phase 3 with the official suite); the
 * attribute rule is exact: every instance attribute must be
 * consumed and every required attribute pattern satisfied.
 */
#include "rng_internal.h"
#include "../dom/element.h"
/* #2080: <data> content lexes through the engine's XSD builtin
 * library — one shared lexical space with the XSD validator. */
#include "../xsd/xsd_internal.h"
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <stdio.h>

typedef struct {
    RngGrammar* g;
    struct leptris_relaxng* r;  /* the public handle (for #878
                                    per-error list). */
    char err[512];
    int failed;
    int depth;   /* ref-recursion guard (cyclic defines) */
    /* #878 sub-fix #3: the verdict pass runs quiet (no error
     * recording — speculative backtracking would duplicate);
     * rng_diagnose walks the failure and emits the Jing-shaped
     * per-element list. */
    int quiet;
    void* diag_pool;  /* diagnose allocations, freed on exit */
    LeptrisElement diag_parent;  /* owns the attributes of nested choices */
} RngVal;

/* #1126: one kind-aware emitter through dom/diag. The KIND
 * selects the Jing reporting convention (which column, which
 * vocabulary family). The verdict pass stays quiet — speculative
 * backtracking must not record — so the diagnose walk is the only
 * recorder; the legacy first-message bookkeeping runs in both. */
static void diag(RngVal* v, LeptrisDiagKind kind, LeptrisElement e,
                 const char* fmt, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 4, 5)))
#endif
    ;

static void diag(RngVal* v, LeptrisDiagKind kind, LeptrisElement e,
                 const char* fmt, ...) {
    char msg[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);

    int line = 0;
    if (e) {
        LeptrisSourcePosition pos;
        leptris_node_source_position((LeptrisNodeRef)e, &pos);
        line = pos.line;
    }

    if (!v->quiet && v->r) {
        leptris_diag_emit(&v->r->diags, &v->r->diag_count,
                          &v->r->diag_cap, kind, (LeptrisNodeRef)e,
                          "%s", msg);
    }
    if (!v->failed) {
        v->failed = 1;
        snprintf(v->err, sizeof(v->err), "%d:0: error: %s", line, msg);
    }
}

/* #1137: SPECULATIVE probes (backtracking alternatives, optional
 * fallbacks) must never poison the matcher's v->failed short-circuit
 * — an omitted <optional> child probes, fails on the name, falls
 * back to zero-match, and the rest of the model must still run.
 * Record in the diagnose pass only; no verdict bookkeeping. */
static void diag_probe(RngVal* v, LeptrisDiagKind kind, LeptrisElement e,
                       const char* fmt, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 4, 5)))
#endif
    ;

static void diag_probe(RngVal* v, LeptrisDiagKind kind, LeptrisElement e,
                       const char* fmt, ...) {
    if (v->quiet || !v->r) return;
    char msg[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    leptris_diag_emit(&v->r->diags, &v->r->diag_count,
                      &v->r->diag_cap, kind, (LeptrisNodeRef)e,
                      "%s", msg);
}

/* "an integer" / "a string" — Jing's article. */
static const char* art(const char* dt) {
    if (!dt || !*dt) return "a";
    char c = (char)tolower((unsigned char)dt[0]);
    return (c == 'a' || c == 'e' || c == 'i' || c == 'o' || c == 'u')
               ? "an" : "a";
}

static RngDefine* find_define(RngGrammar* g, const char* name) {
    for (RngDefine* d = g->defines; d; d = d->next)
        if (strcmp(d->name, name) == 0) return d;
    return NULL;
}

/* --- data leaves + <param> facets ------------------------------- */

/* XSD length is in characters, not bytes. */
static size_t utf8_len(const char* s) {
    size_t n = 0;
    for (; *s; s++)
        if ((*s & 0xC0) != 0x80) n++;
    return n;
}

static int data_lexical_ok(const RngPattern* data, const char* t) {
    if (data->datatype && strcmp(data->datatype, "integer") == 0) {
        const char* q = t;
        if (*q == '-' || *q == '+') q++;
        if (!*q) return 0;
        for (; *q; q++)
            if (!isdigit((unsigned char)*q)) return 0;
    }
    /* leptris#2080: <data> content lexes through the XSD builtin
     * library — the engine's own lexical space (base64Binary admitted
     * "not-base64!!!" before this; the datatypeLibrary default is the
     * XSD datatypes). Unknown types stay permissive. */
    if (data->datatype && *data->datatype) {
        char qname[64];
        snprintf(qname, sizeof(qname), "xs:%s", data->datatype);
        if (xsd_builtin_known(qname))
            return xsd_builtin_valid(qname, t) == 1;
    }
    return 1;
}

static int param_ok(const RngPattern* prm, const char* t) {
    const char* name = prm->name ? prm->name : "";
    const char* val = prm->value ? prm->value : "";
    if (strcmp(name, "pattern") == 0)
        return rng_regex_matches(val, t);
    if (strcmp(name, "minLength") == 0)
        return utf8_len(t) >= (size_t)atol(val);
    if (strcmp(name, "maxLength") == 0)
        return utf8_len(t) <= (size_t)atol(val);
    if (strcmp(name, "length") == 0)
        return utf8_len(t) == (size_t)atol(val);
    if (strcmp(name, "minInclusive") == 0)
        return strtod(t, NULL) >= strtod(val, NULL);
    if (strcmp(name, "maxInclusive") == 0)
        return strtod(t, NULL) <= strtod(val, NULL);
    if (strcmp(name, "minExclusive") == 0)
        return strtod(t, NULL) > strtod(val, NULL);
    if (strcmp(name, "maxExclusive") == 0)
        return strtod(t, NULL) < strtod(val, NULL);
    return 1;
}

static char* rng_collapse_ws(const char* s);
static int rng_datatype_collapses(const RngPattern* p);

static int data_matches(const RngPattern* data, const char* t) {
    char* norm = NULL;
    const char* v = t;
    if (rng_datatype_collapses(data)) {
        norm = rng_collapse_ws(t);
        if (!norm) return 0;
        v = norm;
    }
    int ok = data_lexical_ok(data, v);
    if (ok) {
        for (const RngPattern* c = data->first_child; c; c = c->next)
            if (c->kind == RNG_PARAM && !param_ok(c, v)) { ok = 0; break; }
    }
    free(norm);
    return ok;
}

static int ws_only(const char* s) {
    for (; s && *s; s++)
        if (!isspace((unsigned char)*s)) return 0;
    return 1;
}

/* XSD whiteSpace=collapse: #x9/#xA/#xD/#x20 runs become one space,
 * leading/trailing whitespace is removed. */
static char* rng_collapse_ws(const char* s) {
    if (!s) return leptris_strdup("");
    size_t n = strlen(s);
    char* out = (char*)malloc(n + 1);
    if (!out) return NULL;
    size_t o = 0;
    int pending_space = 0, seen = 0;
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            if (seen) pending_space = 1;
        } else {
            if (pending_space) { out[o++] = ' '; pending_space = 0; }
            out[o++] = (char)c;
            seen = 1;
        }
    }
    out[o] = 0;
    return out;
}

static int rng_lib_is_xsd(const char* lib) {
    return !lib || !*lib ||
           strcmp(lib, "http://www.w3.org/2001/XMLSchema-datatypes") == 0;
}

static int rng_datatype_collapses(const RngPattern* p) {
    if (!p || !p->datatype || !*p->datatype) return 0;
    if (strcmp(p->datatype, "string") == 0 ||
        strcmp(p->datatype, "normalizedString") == 0 ||
        strcmp(p->datatype, "anyURI") == 0)
        return 0;
    if (!rng_lib_is_xsd(p->datatype_lib)) return 0;
    return 1;
}

/* <value> uses type=token by default when datatypeLibrary is empty or
 * XSD; type=string/normalizedString and custom libraries preserve. */
static int rng_value_collapses(const RngPattern* p) {
    if (p->datatype && *p->datatype) {
        if (strcmp(p->datatype, "string") == 0 ||
            strcmp(p->datatype, "normalizedString") == 0)
            return 0;
        return rng_lib_is_xsd(p->datatype_lib);
    }
    return rng_lib_is_xsd(p->datatype_lib);
}

static int rng_value_equal(const RngPattern* p, const char* a, const char* b) {
    if (!a) a = "";
    if (!b) b = "";
    if (!rng_value_collapses(p)) return strcmp(a, b) == 0;
    char* ca = rng_collapse_ws(a);
    char* cb = rng_collapse_ws(b);
    if (!ca || !cb) {
        free(ca); free(cb);
        return strcmp(a, b) == 0;
    }
    int eq = strcmp(ca, cb) == 0;
    free(ca); free(cb);
    return eq;
}

typedef struct ListFailure {
    RngPattern* leaf;
    char token[128];
} ListFailure;
static int list_ok(RngPattern* p, const char* t, ListFailure* failure);

static int all_text_ws(LeptrisElement e) {
    for (LeptrisNodeRef c = leptris_node_first_child((LeptrisNodeRef)e); c;
         c = leptris_node_next_sibling(c)) {
        switch (leptris_node_get_type(c)) {
            case LEPTRIS_NODE_TYPE_TEXT:
                if (!ws_only(leptris_text_node_get_content(c))) return 0;
                break;
            case LEPTRIS_NODE_TYPE_CDATA:
                if (!ws_only(leptris_cdata_node_get_content(c))) return 0;
                break;
            default:
                break;
        }
    }
    return 1;
}

/* Compare expanded names throughout validation and diagnosis. A choice
 * is a union, while the children of either wildcard are subtracted. */
static int name_class_matches(const RngPattern* p, const char* local,
                              const char* uri) {
    if (p->name_class) p = p->name_class;
    if (p->ns && strcmp(p->ns, uri ? uri : "") != 0) return 0;
    if (p->name) return strcmp(p->name, local) == 0;
    for (const RngPattern* c = p->first_child; c; c = c->next)
        if (name_class_matches(c, local, uri)) return p->kind == RNG_CHOICE;
    return p->kind == RNG_ANY_NAME || p->kind == RNG_NS_NAME;
}

static int names_match(const RngPattern* p, LeptrisElement e) {
    const char* local = leptris_element_name(e);
    return local && name_class_matches(p, local,
                                       leptris_element_get_namespace_uri(e));
}

static int attr_matches(const RngPattern* p, LeptrisAttribute a) {
    const char* name = attr_cname(a);
    const char* colon = strchr(name, ':');
    if (!colon) return name_class_matches(p, name, "");
    const char* uri = leptris_attribute_namespace_uri(a);
    return uri && name_class_matches(p, colon + 1, uri);
}

/* --- attribute matching (exact) ---------------------------------- */
static int match_attrs(RngVal* v, RngPattern* content, LeptrisElement e);
static int token_matches_leaf(const char* tok, RngPattern* leaf);

/* Does the attribute pattern's content (value/data leaves, also
 * behind refs and choices - metanorma's Alignments) accept the
 * instance value? Empty content implies <text/> (any value). */
static int attr_leaves_satisfied(RngVal* v, RngPattern* head,
                                 const char* value, int* has_leaf,
                                 int depth);
static int attr_content_satisfied(RngVal* v, RngPattern* attr,
                                  const char* value) {
    int has_leaf = 0;
    if (attr_leaves_satisfied(v, attr->first_child, value, &has_leaf, 0))
        return 1;
    return !has_leaf;
}

static int attr_leaves_satisfied(RngVal* v, RngPattern* head,
                                 const char* value, int* has_leaf,
                                 int depth) {
    if (depth > 32) return 0;
    for (RngPattern* c = head; c; c = c->next) {
        switch (c->kind) {
            case RNG_CHOICE:
                if (attr_leaves_satisfied(v, c->first_child, value,
                                          has_leaf, depth + 1))
                    return 1;
                continue;
            case RNG_VALUE:
            case RNG_DATA:
                *has_leaf = 1;
                if (token_matches_leaf(value, c)) return 1;
                continue;
            case RNG_TEXT:
                /* <text/> in an attribute's content matches ANY
                 * value (bDateAttributes: enum OR open text —
                 * leptris#1709's bipm half). */
                *has_leaf = 1;
                return 1;
            case RNG_LIST:
                *has_leaf = 1;
                if (list_ok(c, value, NULL)) return 1;
                continue;
            case RNG_REF: {
                RngDefine* d = c->define;
                if (d && d->body &&
                    attr_leaves_satisfied(v, d->body, value, has_leaf,
                                          depth + 1))
                    return 1;
                continue;
            }
            case RNG_ONE_OR_MORE: case RNG_ZERO_OR_MORE:
            case RNG_OPTIONAL: case RNG_GROUP:
                if (attr_leaves_satisfied(v, c->first_child, value,
                                          has_leaf, depth + 1))
                    return 1;
                continue;
            default:
                continue;
        }
    }
    return 0;
}

/* A define body is a sibling list, but a choice alternative is a
 * single node. Never follow ->next from an individual branch. */
static int node_consumes_attr(RngVal* v, RngPattern* c, LeptrisElement e,
                              LeptrisAttribute a);

static int list_consumes_attr(RngVal* v, RngPattern* head,
                              LeptrisElement e, LeptrisAttribute a) {
    for (RngPattern* c = head; c; c = c->next)
        if (node_consumes_attr(v, c, e, a)) return 1;
    return 0;
}

static int node_consumes_attr(RngVal* v, RngPattern* c, LeptrisElement e,
                              LeptrisAttribute a) {
    switch (c->kind) {
        case RNG_ATTRIBUTE: {
            if (!attr_matches(c, a)) return 0;
            const char* got = leptris_attribute_get_value(e, a);
            return attr_content_satisfied(v, c, got ? got : "");
        }
        case RNG_OPTIONAL: case RNG_ZERO_OR_MORE: case RNG_ONE_OR_MORE:
        case RNG_GROUP: case RNG_INTERLEAVE: case RNG_CHOICE: case RNG_MIXED:
            return list_consumes_attr(v, c->first_child, e, a);
        case RNG_REF: {
            RngDefine* d = c->define;
            return d && list_consumes_attr(v, d->body, e, a);
        }
        default:
            return 0;  /* A child element owns its own attributes. */
    }
}

/* An optional sequence can be omitted as a whole. Once an attribute
 * is present, check the body's attribute requirements in both passes,
 * even if the sequence also contains child elements. */
static int optional_attrs_present(RngVal* v, RngPattern* body,
                                  LeptrisElement e) {
    if (!e) return 0;
    for (struct leptris_attribute* a = leptris_element_get_first_attribute(e);
         a; a = leptris_attr_next(a)) {
        if (list_consumes_attr(v, body, e, a)) return 1;
    }
    return 0;
}

typedef enum {
    ATTR_REQUIRED, ATTR_OPTIONAL, ATTR_ONE_OR_MORE
} AttrRequirement;

/* Bare anyName permits arbitrary attributes in legacy schemas. An
 * enclosing oneOrMore gives the wildcard a minimum count of one. */
static int bare_any_name(const RngPattern* attr) {
    const RngPattern* nc = attr->name_class;
    return nc && nc->kind == RNG_ANY_NAME && !nc->first_child;
}

static int attr_required(RngPattern* attr, AttrRequirement req) {
    return bare_any_name(attr) ? req == ATTR_ONE_OR_MORE : req != ATTR_OPTIONAL;
}

static int check_required_node(RngVal* v, RngPattern* c, LeptrisElement e,
                               AttrRequirement req);

static int check_required_list(RngVal* v, RngPattern* head, LeptrisElement e,
                               AttrRequirement req) {
    for (RngPattern* c = head; c; c = c->next)
        if (!check_required_node(v, c, e, req)) return 0;
    return 1;
}

/* RELAX NG requires disjoint attribute names across grouped or
 * interleaved patterns. Each non-repeated choice can be checked locally:
 * one branch must cover every instance attribute consumed by this
 * choice (#2079), independently of the other choices (#2345). */
static int branch_covers_attrs(RngVal* v, RngPattern* choice,
                               RngPattern* branch, LeptrisElement e) {
    for (struct leptris_attribute* a = leptris_element_get_first_attribute(e);
         a; a = leptris_attr_next(a)) {
        if (list_consumes_attr(v, choice->first_child, e, a) &&
            !node_consumes_attr(v, branch, e, a))
            return 0;
    }
    return 1;
}

/* A single attribute with a choice of names consumes one attribute.
 * Stop once we know whether the class matches zero, one or many. */
static int attr_count(RngPattern* attr, LeptrisElement e) {
    if (attr->name)
        return leptris_element_has_attribute_ns(e, attr->ns, attr->name);
    int count = 0;
    for (LeptrisAttribute a = leptris_element_get_first_attribute(e);
         a; a = leptris_attr_next(a)) {
        if (attr_matches(attr, a) && ++count == 2) break;
    }
    return count;
}

static int branch_attrs_ok(RngVal* v, RngPattern* choice, RngPattern* branch,
                           LeptrisElement e, AttrRequirement req) {
    return check_required_node(v, branch, e, req) &&
           (req == ATTR_ONE_OR_MORE ||
            branch_covers_attrs(v, choice, branch, e));
}

/* Choice alternatives are speculative. Leave reporting to diagnose_attrs
 * so a failed alternative cannot poison a successful one. */
static int check_required_node(RngVal* v, RngPattern* c, LeptrisElement e,
                               AttrRequirement req) {
    switch (c->kind) {
        case RNG_ATTRIBUTE: {
            if (!attr_required(c, req)) return 1;
            int count = attr_count(c, e);
            return req == ATTR_ONE_OR_MORE ? count > 0 : count == 1;
        }
        case RNG_ONE_OR_MORE:
            return check_required_list(v, c->first_child, e, ATTR_ONE_OR_MORE);
        case RNG_OPTIONAL:
            if (!optional_attrs_present(v, c->first_child, e)) return 1;
            /* fall through */
        case RNG_GROUP: case RNG_INTERLEAVE: case RNG_MIXED:
            return check_required_list(v, c->first_child, e, req);
        case RNG_REF: {
            RngDefine* d = c->define;
            return !d || check_required_list(v, d->body, e, req);
        }
        case RNG_CHOICE:
            /* match_attrs checks each attribute's name and value. Under
             * oneOrMore each occurrence may choose a different branch,
             * but at least one alternative must still be satisfied. */
            for (RngPattern* alt = c->first_child; alt; alt = alt->next) {
                if (branch_attrs_ok(v, c, alt, e, req)) return 1;
            }
            return 0;
        default:
            return 1;
    }
}

static int match_attrs(RngVal* v, RngPattern* content, LeptrisElement e) {
    for (struct leptris_attribute* a = leptris_element_get_first_attribute(e);
         a; a = leptris_attr_next(a)) {
        if (!list_consumes_attr(v, content->first_child, e, a))
            return 0;
    }
    return check_required_list(v, content->first_child, e, ATTR_REQUIRED);
}

/* --- sequence matching ------------------------------------------- */

static int element_ok(RngVal* v, RngPattern* p, LeptrisElement e);
/* The parent supplies the attributes for every choice in this sequence,
 * including choices inside groups, references and interleaves. */
typedef struct {
    LeptrisElement parent;
    LeptrisElement* items;
    size_t count;
} RngChildren;

/* Try to match `p` against the element child window [idx, kids->count).
 * On success return the next index; on failure return (size_t)-1.
 * `repeated` is set inside zeroOrMore/oneOrMore: each iteration may
 * choose a different alternative, so an alternative matching content
 * need not also cover the element's attributes. */
static size_t match_seq(RngVal* v, RngPattern* p,
                        const RngChildren* kids, size_t idx, int repeated);
static int match_group_try(RngVal* v, RngPattern* p,
                           const RngChildren* kids, size_t idx, int repeated,
                           int require_full, size_t* end);

/* The interleave matcher (ruby#650): branches match NON-contiguously
 * — that is what interleaving IS — so a window matcher is wrong (a
 * group(base) branch fails atomically at the frontier even though its
 * second element matches two positions later, after another branch
 * consumes there). Each branch carries a CURSOR into its own child
 * chain; the search advances one branch's head pattern at the shared
 * frontier and backtracks on overall failure. Jing does
 * the same search over its interleave automaton. */
/* Only consuming moves change a cursor. A repeat that has already
 * consumed may stop even when it is a oneOrMore. */
typedef struct {
    RngPattern* cur;  /* NULL when exhausted */
    int unit;         /* a single pattern, not a group's child list */
    int repeated;
} IlvBranch;

/* leptris#2093: memoize by frontier and the remaining branch cursors. */
typedef struct {
    size_t hash;          /* 0 = empty slot */
    size_t i;
    size_t off;           /* this state's cursors in the pool */
    size_t val;
} IlvMemo;

typedef struct {
    IlvBranch* branches;
    size_t cn;
    unsigned long steps;
    IlvMemo* memo;
    size_t memo_cap, memo_len;
    IlvBranch* pool;
    size_t pool_len, pool_cap;
    int repeated;   /* this interleave sits inside a repeat */
} IlvState;

static size_t ilv_hash(const IlvState* st, size_t i) {
    size_t h = (size_t)1469598103u ^ i;
    for (size_t b = 0; b < st->cn; b++) {
        h = h * 1099511u ^ (size_t)st->branches[b].cur;
        h = h * 1099511u ^ (size_t)st->branches[b].repeated;
    }
    return h ? h : 1;
}

static const IlvMemo* ilv_lookup(const IlvState* st, size_t h, size_t i) {
    if (!st->memo) return NULL;
    for (size_t k = h & (st->memo_cap - 1);; k = (k + 1) & (st->memo_cap - 1)) {
        const IlvMemo* m = &st->memo[k];
        if (!m->hash) return NULL;
        if (m->hash != h || m->i != i) continue;
        const IlvBranch* rec = st->pool + m->off;
        size_t b;
        for (b = 0; b < st->cn; b++) {
            if (rec[b].cur != st->branches[b].cur ||
                rec[b].repeated != st->branches[b].repeated) break;
        }
        if (b == st->cn) return m;
    }
}

/* Best effort: on an allocation failure the state is simply not
 * memoized (the step budget still bounds the search). */
static void ilv_store(IlvState* st, size_t h, size_t i, size_t val) {
    if (st->memo_len * 2 >= st->memo_cap) {
        size_t cap = st->memo_cap ? st->memo_cap * 2 : 256;
        if (cap > ((size_t)1 << 22)) return;
        IlvMemo* t = (IlvMemo*)calloc(cap, sizeof(*t));
        if (!t) return;
        for (size_t k = 0; k < st->memo_cap; k++) {
            if (!st->memo[k].hash) continue;
            size_t j = st->memo[k].hash & (cap - 1);
            while (t[j].hash) j = (j + 1) & (cap - 1);
            t[j] = st->memo[k];
        }
        free(st->memo);
        st->memo = t;
        st->memo_cap = cap;
    }
    if (st->cn > st->pool_cap - st->pool_len) {
        size_t cap = st->pool_cap ? st->pool_cap : 64;
        while (cap - st->pool_len < st->cn) {
            if (cap > SIZE_MAX / sizeof(*st->pool) / 2) return;
            cap *= 2;
        }
        IlvBranch* p =
            (IlvBranch*)realloc(st->pool, cap * sizeof(*p));
        if (!p) return;
        st->pool = p;
        st->pool_cap = cap;
    }
    size_t off = st->pool_len;
    memcpy(st->pool + off, st->branches, st->cn * sizeof(*st->pool));
    st->pool_len += st->cn;
    size_t k = h & (st->memo_cap - 1);
    while (st->memo[k].hash) k = (k + 1) & (st->memo_cap - 1);
    st->memo[k].hash = h;
    st->memo[k].i = i;
    st->memo[k].off = off;
    st->memo[k].val = val;
    st->memo_len++;
}

/* Backtracking lives on the heap: the number of consuming moves can
 * be as large as the number of children even with only two branches.
 * Only one cursor changes per descent, so save just that cursor. */
typedef struct {
    size_t i, hash, next, best;
    int complete;
    IlvBranch saved;  /* old cursor of branch next - 1 */
} IlvFrame;

/* Skipping an absent optional in A and then in B is equivalent to
 * skipping them in the opposite order. Scan zero-width prefixes locally
 * and commit skips only in the branch that actually consumes a child. */
static size_t ilv_advance(RngVal* v, IlvState* st, const RngChildren* kids,
                          IlvFrame* frame) {
    while (frame->next < st->cn) {
        IlvBranch* branch = &st->branches[frame->next++];
        for (RngPattern* p = branch->cur; p; p = branch->unit ? NULL : p->next) {
            size_t r = match_seq(v, p, kids, frame->i, st->repeated);
            if (r == (size_t)-1) {
                v->failed = 0;
                v->err[0] = 0;
                if (p == branch->cur && branch->repeated) continue;
                frame->complete = 0;
                break;
            }
            if (r == frame->i) continue;

            frame->complete = 0;
            frame->saved = *branch;
            branch->repeated = p->kind == RNG_ZERO_OR_MORE ||
                               p->kind == RNG_ONE_OR_MORE;
            branch->cur = branch->repeated ? p : (branch->unit ? NULL : p->next);
            return r;
        }
    }
    return (size_t)-1;
}

static size_t rng_interleave_try(RngVal* v, IlvState* st,
                                 const RngChildren* kids, size_t i) {
    IlvFrame* stack = NULL;
    size_t depth = 0, cap = 0;
    IlvFrame frame = {0};
    frame.i = i;
    for (;;) {
        if (!frame.next) {
            frame.hash = ilv_hash(st, frame.i);
            const IlvMemo* seen = ilv_lookup(st, frame.hash, frame.i);
            frame.best = seen ? seen->val : (size_t)-1;
            if (seen || ++st->steps > 200000) goto unwind;
            frame.complete = 1;
        }
        size_t r = ilv_advance(v, st, kids, &frame);
        if (r != (size_t)-1) {
            if (depth == cap) {
                /* Depth is bounded by the search step budget. */
                cap = cap ? cap * 2 : 16;
                IlvFrame* grown = (IlvFrame*)realloc(stack, cap * sizeof(*stack));
                if (!grown) {
                    free(stack);
                    return (size_t)-1;
                }
                stack = grown;
            }
            stack[depth++] = frame;
            frame.i = r;
            frame.next = 0;
            continue;
        }
        if (frame.complete) frame.best = frame.i;
        if (frame.best != kids->count)
            ilv_store(st, frame.hash, frame.i, frame.best);

    unwind:
        /* Consuming the entire input is optimal for every ancestor. */
        if (!depth || frame.best == kids->count) break;
        size_t out = frame.best;
        frame = stack[--depth];
        st->branches[frame.next - 1] = frame.saved;
        if (out != (size_t)-1 && (frame.best == (size_t)-1 || out > frame.best))
            frame.best = out;
    }
    free(stack);
    return frame.best;
}

/* The attribute pass can accept a different branch. Only keep a
 * successful content match if this very branch covers the attributes.
 * Inside a repeat each iteration may pick a different alternative, so
 * attributes and content need not come from the same occurrence. */
static size_t match_alternative(RngVal* v, RngPattern* choice,
                                RngPattern* alt, const RngChildren* kids,
                                size_t idx, int repeated) {
    size_t r = match_seq(v, alt, kids, idx, repeated);
    if (r == (size_t)-1 ||
        (!repeated &&
         !branch_attrs_ok(v, choice, alt, kids->parent, ATTR_REQUIRED)))
        return (size_t)-1;
    return r;
}

static size_t match_seq(RngVal* v, RngPattern* p,
                        const RngChildren* kids, size_t idx, int repeated) {
    if (v->failed) return (size_t)-1;
    switch (p->kind) {
        case RNG_ELEMENT:
            if (idx >= kids->count || !element_ok(v, p, kids->items[idx]))
                return (size_t)-1;
            return idx + 1;
        case RNG_CHOICE: {
            /* Alternatives that CONSUME a child win over zero-width
             * ones (text/empty): a leading <text/> branch would
             * otherwise end the choice without consuming and starve
             * the element branches behind it (inline models:
             * TextElement). */
            size_t r0 = (size_t)-1;
            for (RngPattern* c = p->first_child; c; c = c->next) {
                size_t r = match_alternative(v, p, c, kids, idx, repeated);
                if (r != (size_t)-1) {
                    if (r > idx) return r;
                    if (r0 == (size_t)-1) r0 = r;
                }
                v->failed = 0;   /* try next alternative */
                v->err[0] = 0;
            }
            return r0;
        }
        case RNG_GROUP: {
            size_t end = idx;
            if (match_group_try(v, p->first_child, kids, idx, repeated,
                                0, &end))
                return end;
            return (size_t)-1;
        }
        case RNG_INTERLEAVE: {
            /* Any order; every branch must be satisfied. The cursor
             * machine above: branches match non-contiguously with
             * full backtracking. The earlier fixpoint walk could not
             * DEFER a branch — combine="interleave" merges wrap each
             * body in a GROUP (#2089), and group(base) as one branch
             * must be able to PAUSE mid-sequence while another branch
             * consumes at the frontier (ruby#650: the added element
             * may sit between any two base elements, §4.17). */
            IlvState st = {0};
            st.repeated = repeated;
            for (RngPattern* c = p->first_child; c; c = c->next) st.cn++;
            if (!st.cn) return idx;
            st.branches = (IlvBranch*)calloc(st.cn, sizeof(*st.branches));
            if (!st.branches) return (size_t)-1;
            size_t b = 0;
            for (RngPattern* c = p->first_child; c; c = c->next, b++) {
                /* A group - explicit or a ref to a multi-sibling define
                 * body (diskspec: optional driver, target, ...) - is a
                 * sequence branch whose cursor can pause between items
                 * while another interleave branch consumes at the
                 * frontier. Treating the ref as an atomic unit rejected
                 * a source/serial element interleaved inside it. */
                if (c->kind == RNG_REF && c->define &&
                    c->define->body && c->define->body->next) {
                    st.branches[b].unit = 0;
                    st.branches[b].cur = c->define->body;
                } else {
                    st.branches[b].unit = c->kind != RNG_GROUP;
                    st.branches[b].cur =
                        st.branches[b].unit ? c : c->first_child;
                }
            }
            size_t out = rng_interleave_try(v, &st, kids, idx);
            free(st.branches);
            free(st.memo);
            free(st.pool);
            if (out == (size_t)-1) {
                v->failed = 0;
                v->err[0] = 0;
            }
            return out;
        }
        case RNG_OPTIONAL: {
            /* ruby-adjacent leptris#2078: the XML form flattens a
             * multi-child wrapper body as siblings — an implicit
             * group (Jing §4.10). Walk the WHOLE child chain; the
             * old first_child-only hand dropped every sibling past
             * the first (openmath2.rng's OMATP). */
            size_t i = idx;
            for (RngPattern* c = p->first_child; c; c = c->next) {
                i = match_seq(v, c, kids, i, repeated);
                if (i == (size_t)-1) {
                    /* The branch is skippable: an inner mismatch is
                     * speculative, not a failure — clear the latch like
                     * ZERO_OR_MORE/CHOICE do, or the stuck failure
                     * poisons every later match (regression since the
                     * #878 vocabulary pass made silent mismatches
                     * loud; optional-omitted documents validated
                     * false). */
                    v->failed = 0;
                    v->err[0] = 0;
                    return idx;
                }
            }
            return i;
        }
        case RNG_ZERO_OR_MORE: {
            for (;;) {
                size_t i = idx;
                for (RngPattern* c = p->first_child; c; c = c->next) {
                    i = match_seq(v, c, kids, i, 1);
                    if (i == (size_t)-1) {
                        v->failed = 0;
                        v->err[0] = 0;
                        return idx;
                    }
                }
                if (i == idx) return idx;
                idx = i;
            }
        }
        case RNG_ONE_OR_MORE: {
            /* First iteration: the whole implicit-group body must
             * match (#2078). */
            size_t i = idx;
            for (RngPattern* c = p->first_child; c; c = c->next) {
                i = match_seq(v, c, kids, i, 1);
                if (i == (size_t)-1) return (size_t)-1;
            }
            /* Subsequent iterations: repeat the body while it makes
             * progress. */
            for (;;) {
                size_t j = i;
                for (RngPattern* c = p->first_child; c; c = c->next) {
                    j = match_seq(v, c, kids, j, 1);
                    if (j == (size_t)-1) {
                        v->failed = 0;
                        v->err[0] = 0;
                        return i;
                    }
                }
                if (j == i) return i;
                i = j;
            }
        }
        case RNG_EMPTY:
        case RNG_ATTRIBUTE:
            /* Attributes are consumed at the element level. */
            return idx;
        case RNG_TEXT: case RNG_DATA: case RNG_VALUE:
            /* Text leaves match the PARENT element's content — handled
             * at the element level in phase 2 (see rng_validate_doc). */
            return idx;
        case RNG_REF: {
            RngDefine* d = p->define;
            if (!d || !d->body) {
                diag(v, LEPTRIS_DIAG_INVALID, NULL,
                     "reference to undefined pattern '%s'", p->name);
                return (size_t)-1;
            }
            if (v->depth > 200) {
                diag(v, LEPTRIS_DIAG_INVALID,  NULL,
        "reference \"%s\" recursion too deep",
                     p->name, NULL);
                return (size_t)-1;
            }
            v->depth++;
            /* A define body is a sibling LIST (implicit group):
             * match every member, not just the head. */
            size_t i = idx;
            for (RngPattern* b = d->body; b; b = b->next) {
                i = match_seq(v, b, kids, i, repeated);
                if (i == (size_t)-1) {
                    v->depth--;
                    return (size_t)-1;
                }
            }
            v->depth--;
            return i;
        }
        case RNG_MIXED: {
            /* mixed = interleave(content, text*) — phase 2: any order. */
            return match_seq(v, p->first_child, kids, idx, repeated);
        }
        default:
            return (size_t)-1;
    }
}


/* Sequence matcher with repetition/optional backtracking: a greedy
 * zeroOrMore/oneOrMore (e.g. proofsystem's zeroOrMore antecedent
 * followed by consequent, both matching the same element) must yield
 * children to later siblings when needed. Returns 1 and writes the
 * end index on success. */
static int match_group_try(RngVal* v, RngPattern* p,
                           const RngChildren* kids, size_t idx, int repeated,
                           int require_full, size_t* end) {
    if (!p) {
        if (require_full && idx != kids->count) return 0;
        *end = idx;
        return 1;
    }
    if (p->kind == RNG_ZERO_OR_MORE || p->kind == RNG_ONE_OR_MORE) {
        size_t local_ends[128];
        size_t* ends = local_ends;
        size_t cap = sizeof(local_ends) / sizeof(*local_ends);
        int ne = 0;
        int body_zero = 0;
        if (p->kind == RNG_ZERO_OR_MORE && ne < (int)cap) ends[ne++] = idx;
        size_t cur = idx;
        size_t max_iter = kids->count + 1;
        if (max_iter > 65536) max_iter = 65536;
        for (size_t iter = 0; iter < max_iter; iter++) {
            size_t next = cur;
            int savequiet = v->quiet;
            v->quiet = 1;
            int ok = match_group_try(v, p->first_child, kids, cur, 1,
                                     0, &next);
            v->quiet = savequiet;
            if (!ok || next == cur) {
                if (ok && next == cur) body_zero = 1;
                v->failed = 0;
                v->err[0] = 0;
                break;
            }
            cur = next;
            if ((size_t)ne == cap) {
                size_t ncap = cap * 2;
                size_t* grow = (size_t*)malloc(ncap * sizeof(*grow));
                if (!grow) break;
                memcpy(grow, ends, (size_t)ne * sizeof(*grow));
                if (ends != local_ends) free(ends);
                ends = grow;
                cap = ncap;
            }
            ends[ne++] = cur;
        }
        if (p->kind == RNG_ONE_OR_MORE && ne == 0 && body_zero) {
            /* The body itself matched zero tokens (nullable pattern). */
            ends[ne++] = idx;
        }
        int found = 0;
        for (int k = ne - 1; k >= 0; k--) {
            int savequiet = v->quiet;
            v->quiet = 1;
            int ok = match_group_try(v, p->next, kids, ends[k], repeated,
                                     require_full, end);
            v->quiet = savequiet;
            if (ok) { found = 1; break; }
            v->failed = 0;
            v->err[0] = 0;
        }
        if (ends != local_ends) free(ends);
        return found;
    }
    if (p->kind == RNG_CHOICE) {
        /* Consuming alternatives win over zero-width ones (a leading
         * <text/>/attribute branch must not starve element branches):
         * try consuming alternatives with the continuation first, then
         * zero-width alternatives. */
        for (RngPattern* a = p->first_child; a; a = a->next) {
            size_t r = match_alternative(v, p, a, kids, idx, repeated);
            v->failed = 0;
            v->err[0] = 0;
            if (r != (size_t)-1 && r > idx &&
                match_group_try(v, p->next, kids, r, repeated, require_full,
                                end))
                return 1;
            v->failed = 0;
            v->err[0] = 0;
        }
        for (RngPattern* a = p->first_child; a; a = a->next) {
            size_t r = match_alternative(v, p, a, kids, idx, repeated);
            v->failed = 0;
            v->err[0] = 0;
            if (r == idx &&
                match_group_try(v, p->next, kids, r, repeated, require_full,
                                end))
                return 1;
            v->failed = 0;
            v->err[0] = 0;
        }
        return 0;
    }
    if (p->kind == RNG_OPTIONAL) {
        size_t mid = idx;
        int savequiet = v->quiet;
        v->quiet = 1;
        int ok = match_group_try(v, p->first_child, kids, idx, repeated,
                                 0, &mid);
        v->quiet = savequiet;
        if (ok && match_group_try(v, p->next, kids, mid, repeated,
                                  require_full, end))
            return 1;
        v->failed = 0;
        v->err[0] = 0;
        return match_group_try(v, p->next, kids, idx, repeated,
                               require_full, end);
    }
    size_t next = match_seq(v, p, kids, idx, repeated);
    if (next == (size_t)-1) return 0;
    return match_group_try(v, p->next, kids, next, repeated,
                           require_full, end);
}

/* Text from an alternative whose attributes do not match cannot
 * make a sibling element-only branch mixed. Inside a repeat the
 * attributes and the text may come from different iterations. */
static int content_allows_text(RngVal* v, RngPattern* content, LeptrisElement e,
                               int depth, int single, int repeated) {
    if (depth > 32) return 1;
    for (RngPattern* c = content; c; c = single ? NULL : c->next) {
        switch (c->kind) {
            case RNG_TEXT: case RNG_DATA: case RNG_VALUE:
            case RNG_LIST: case RNG_MIXED:
                return 1;
            case RNG_REF:
                if (c->define &&
                    content_allows_text(v, c->define->body, e, depth + 1, 0,
                                        repeated))
                    return 1;
                break;
            case RNG_CHOICE:
                for (RngPattern* a = c->first_child; a; a = a->next)
                    if (content_allows_text(v, a, e, depth + 1, 1, repeated) &&
                        (repeated ||
                         branch_attrs_ok(v, c, a, e, ATTR_REQUIRED))) return 1;
                break;
            case RNG_ZERO_OR_MORE: case RNG_ONE_OR_MORE:
                if (content_allows_text(v, c->first_child, e, depth + 1, 0, 1))
                    return 1;
                break;
            case RNG_INTERLEAVE: case RNG_GROUP: case RNG_OPTIONAL:
                if (content_allows_text(v, c->first_child, e, depth + 1, 0,
                                        repeated))
                    return 1;
                break;
            default:
                break;
        }
    }
    return 0;
}

static int attributes_only(RngGrammar* g, RngPattern* head, int depth);

/* Once match_attrs succeeds, these patterns consume no child content.
 * Explicit groups and the implicit groups in define bodies are equivalent. */
static int node_attributes_only(RngGrammar* g, RngPattern* c, int depth) {
    switch (c->kind) {
        case RNG_ATTRIBUTE: case RNG_EMPTY:
            return 1;
        case RNG_REF: {
            RngDefine* d = c->define;
            return d && attributes_only(g, d->body, depth + 1);
        }
        case RNG_GROUP: case RNG_INTERLEAVE: case RNG_CHOICE:
        case RNG_OPTIONAL: case RNG_ZERO_OR_MORE: case RNG_ONE_OR_MORE:
            return attributes_only(g, c->first_child, depth + 1);
        default:
            return 0;
    }
}

static int attributes_only(RngGrammar* g, RngPattern* head, int depth) {
    if (!head || depth > 32) return 0;
    for (RngPattern* c = head; c; c = c->next)
        if (!node_attributes_only(g, c, depth)) return 0;
    return 1;
}


/* match_attrs establishes that some branch accepts the attributes.
 * The branch accepting the text must also satisfy those same constraints.
 * Walk sibling lists inside a group or define, never across alternatives.
 * Inside a repeat (zeroOrMore/oneOrMore) each iteration may choose a
 * different alternative, so the text alternative need not cover the
 * attributes; they are matched by the attribute alternative.
 * During diagnosis, NULL e checks text independently of an attribute
 * error already reported on this element. */
static int text_pattern_ok(RngVal* v, RngPattern* p, LeptrisElement e,
                           const char* t, int depth, int repeated) {
    if (!p || depth > 32) return 0;
    switch (p->kind) {
        case RNG_OPTIONAL: case RNG_ZERO_OR_MORE:
            /* Either text or an attribute can select the whole body. */
            if (ws_only(t) && !optional_attrs_present(v, p->first_child, e))
                return 1;
            if (e && p->kind == RNG_OPTIONAL &&
                !check_required_list(v, p->first_child, e, ATTR_REQUIRED))
                return 0;
            /* A repeat may take zero occurrences, so attributes are not
             * required up front; attributes that are consumed still need
             * an alternative that accepts them. */
            if (e && p->kind == RNG_ZERO_OR_MORE &&
                !check_required_list(v, p->first_child, e, ATTR_OPTIONAL))
                return 0;
            /* fall through */
        case RNG_ONE_OR_MORE:
        case RNG_REF: case RNG_GROUP: case RNG_INTERLEAVE: {
            RngPattern* body = p->first_child;
            if (p->kind == RNG_REF) {
                if (!p->define || !p->define->body) return 0;
                body = p->define->body;
            }
            int child_repeated = repeated || p->kind == RNG_ZERO_OR_MORE ||
                                 p->kind == RNG_ONE_OR_MORE;
            int saw_text = 0;
            for (RngPattern* c = body; c; c = c->next) {
                if (node_attributes_only(v->g, c, depth + 1)) continue;
                if (!text_pattern_ok(v, c, e, t, depth + 1, child_repeated))
                    return 0;
                saw_text = 1;
            }
            return saw_text || ws_only(t);
        }
        case RNG_CHOICE:
            for (RngPattern* c = p->first_child; c; c = c->next)
                if ((!e || repeated ||
                     branch_attrs_ok(v, p, c, e, ATTR_REQUIRED)) &&
                    text_pattern_ok(v, c, e, t, depth + 1, repeated)) return 1;
            return 0;
        case RNG_EMPTY: case RNG_ATTRIBUTE:
            return ws_only(t);
        case RNG_LIST:
            return list_ok(p, t, NULL);
        case RNG_MIXED:
            return !e || check_required_list(v, p->first_child, e, ATTR_REQUIRED);
        case RNG_TEXT:
            return 1;
        case RNG_VALUE:
            return rng_value_equal(p, t, p->value ? p->value : "");
        case RNG_DATA:
            return data_matches(p, t);
        case RNG_NOT_ALLOWED:
        case RNG_ELEMENT: case RNG_EXTERNAL_REF:  /* matched by match_seq */
        case RNG_PARAM: case RNG_EXCEPT:         /* datatype constraints */
        case RNG_GRAMMAR: case RNG_DEFINE:       /* grammar declarations */
        case RNG_NAME: case RNG_NS_NAME: case RNG_ANY_NAME:  /* name classes */
            return 0;
    }
    return 0;
}

/* References and wrappers do not by themselves require a child sequence.
 * Stop at element and attribute boundaries. Unknown or cyclic content
 * stays on the sequence path with its reference guard. */
static int has_element_patterns(RngPattern* content, int depth) {
    if (depth > 32) return 1;
    for (RngPattern* c = content; c; c = c->next) {
        switch (c->kind) {
            case RNG_ELEMENT: case RNG_EXTERNAL_REF:
                return 1;
            case RNG_REF:
                if (!c->define || !c->define->body ||
                    has_element_patterns(c->define->body, depth + 1))
                    return 1;
                break;
            case RNG_CHOICE: case RNG_GROUP: case RNG_INTERLEAVE:
            case RNG_OPTIONAL: case RNG_ZERO_OR_MORE: case RNG_ONE_OR_MORE:
            case RNG_MIXED:
                if (has_element_patterns(c->first_child, depth + 1)) return 1;
                break;
            default:
                break;
        }
    }
    return 0;
}

/* <list>: the element text tokenizes on whitespace; every token
 * must match the child leaves (data/value), with oneOrMore/etc.
 * inside handled as at-least-one-token. */
static int token_matches_leaf(const char* tok, RngPattern* leaf) {
    if (!leaf) return 0;
    if (leaf->kind == RNG_TEXT) return 1;
    if (leaf->kind == RNG_VALUE)
        return rng_value_equal(leaf, tok, leaf->value ? leaf->value : "");
    if (leaf->kind == RNG_DATA)
        return data_matches(leaf, tok);
    return 0;
}

/* ---- <list> token matching (RNG list pattern) ------------------
 * A list value is a whitespace-separated token sequence; the list
 * pattern's content (data/value/text leaves, group sequences,
 * choice, optional, oneOrMore/zeroOrMore, refs) matches the whole
 * token sequence. Reachable end positions are computed per item so
 * ambiguous sequences and repeated groups (e.g. oneOrMore of two
 * doubles) backtrack correctly. */
typedef struct {
    char** items;
    int count;
    int cap;
} RngTokList;

static void rng_toklist_free(RngTokList* tl) {
    if (!tl) return;
    for (int i = 0; i < tl->count; i++) free(tl->items[i]);
    free(tl->items);
    tl->items = NULL;
    tl->count = 0;
    tl->cap = 0;
}

static int rng_tokenize(const char* t, RngTokList* tl) {
    memset(tl, 0, sizeof(*tl));
    const char* p = t ? t : "";
    while (*p) {
        while (*p && isspace((unsigned char)*p)) p++;
        if (!*p) break;
        const char* start = p;
        while (*p && !isspace((unsigned char)*p)) p++;
        size_t len = (size_t)(p - start);
        if (tl->count == tl->cap) {
            int nc = tl->cap ? tl->cap * 2 : 16;
            char** grow = (char**)realloc(tl->items,
                                          (size_t)nc * sizeof(char*));
            if (!grow) { rng_toklist_free(tl); return 0; }
            tl->items = grow;
            tl->cap = nc;
        }
        char* tok = (char*)malloc(len + 1);
        if (!tok) { rng_toklist_free(tl); return 0; }
        memcpy(tok, start, len);
        tok[len] = 0;
        tl->items[tl->count++] = tok;
    }
    return 1;
}

static unsigned char* rng_list_pos_item(const RngPattern* item,
                                        const RngTokList* tl,
                                        int start, int depth);
static unsigned char* rng_list_pos_body(const RngPattern* head,
                                        const RngTokList* tl,
                                        int start, int depth);

static unsigned char* rng_list_pos_body(const RngPattern* head,
                                        const RngTokList* tl,
                                        int start, int depth) {
    int n = tl->count;
    unsigned char* cur = (unsigned char*)calloc((size_t)n + 1, 1);
    if (!cur) return NULL;
    if (start < 0 || start > n) return cur;
    cur[start] = 1;
    for (const RngPattern* c = head; c; c = c->next) {
        unsigned char* nxt = (unsigned char*)calloc((size_t)n + 1, 1);
        if (!nxt) { free(cur); return NULL; }
        int any = 0;
        for (int i = 0; i <= n; i++) {
            if (!cur[i]) continue;
            unsigned char* pos = rng_list_pos_item(c, tl, i, depth + 1);
            if (!pos) continue;
            for (int j = 0; j <= n; j++)
                if (pos[j]) { nxt[j] = 1; any = 1; }
            free(pos);
        }
        free(cur);
        cur = nxt;
        if (!any) break;
    }
    return cur;
}

static unsigned char* rng_list_pos_item(const RngPattern* item,
                                        const RngTokList* tl,
                                        int start, int depth) {
    int n = tl->count;
    unsigned char* out = (unsigned char*)calloc((size_t)n + 1, 1);
    if (!out) return NULL;
    if (!item || depth > 64 || start < 0 || start > n) return out;
    switch (item->kind) {
        case RNG_EMPTY:
            out[start] = 1;
            break;
        case RNG_CHOICE:
            for (const RngPattern* c = item->first_child; c; c = c->next) {
                unsigned char* pos = rng_list_pos_item(c, tl, start,
                                                       depth + 1);
                if (!pos) continue;
                for (int j = 0; j <= n; j++) if (pos[j]) out[j] = 1;
                free(pos);
            }
            break;
        case RNG_GROUP:
        case RNG_INTERLEAVE: {
            unsigned char* pos = rng_list_pos_body(item->first_child, tl,
                                                   start, depth + 1);
            if (pos) { memcpy(out, pos, (size_t)n + 1); free(pos); }
            break;
        }
        case RNG_OPTIONAL: {
            out[start] = 1;
            unsigned char* pos = rng_list_pos_body(item->first_child, tl,
                                                   start, depth + 1);
            if (pos) {
                for (int j = 0; j <= n; j++) if (pos[j]) out[j] = 1;
                free(pos);
            }
            break;
        }
        case RNG_ZERO_OR_MORE:
        case RNG_ONE_OR_MORE: {
            unsigned char* cur = (unsigned char*)calloc((size_t)n + 1, 1);
            if (!cur) { free(out); return NULL; }
            if (item->kind == RNG_ZERO_OR_MORE) {
                cur[start] = 1;
            } else {
                unsigned char* first =
                    rng_list_pos_body(item->first_child, tl, start,
                                      depth + 1);
                if (first) {
                    for (int j = 0; j <= n; j++) if (first[j]) cur[j] = 1;
                    free(first);
                }
            }
            for (int iter = 0; iter < 256; iter++) {
                int changed = 0;
                for (int i = 0; i <= n; i++) {
                    if (!cur[i]) continue;
                    unsigned char* pos =
                        rng_list_pos_body(item->first_child, tl, i,
                                          depth + 1);
                    if (!pos) continue;
                    for (int j = 0; j <= n; j++)
                        if (pos[j] && !cur[j]) { cur[j] = 1; changed = 1; }
                    free(pos);
                }
                if (!changed) break;
            }
            memcpy(out, cur, (size_t)n + 1);
            free(cur);
            break;
        }
        case RNG_REF: {
            if (item->define && item->define->body) {
                unsigned char* pos =
                    rng_list_pos_body(item->define->body, tl, start,
                                      depth + 1);
                if (pos) { memcpy(out, pos, (size_t)n + 1); free(pos); }
            }
            break;
        }
        case RNG_DATA:
        case RNG_VALUE:
        case RNG_TEXT:
            if (start < n &&
                token_matches_leaf(tl->items[start], (RngPattern*)item))
                out[start + 1] = 1;
            break;
        default:
            break;
    }
    return out;
}

static RngPattern* first_list_leaf(RngPattern* p, int depth) {
    if (!p || depth > 64) return NULL;
    if (p->kind == RNG_DATA || p->kind == RNG_VALUE ||
        p->kind == RNG_TEXT)
        return p;
    for (RngPattern* c = p->first_child; c; c = c->next) {
        RngPattern* r = first_list_leaf(c, depth + 1);
        if (r) return r;
    }
    return NULL;
}

static int list_ok(RngPattern* p, const char* t, ListFailure* failure) {
    RngTokList tl;
    if (!rng_tokenize(t, &tl)) return 0;
    unsigned char* pos = rng_list_pos_body(p->first_child, &tl, 0, 0);
    int ok = pos && pos[tl.count];
    if (!ok && failure) {
        failure->leaf = first_list_leaf(p->first_child, 0);
        if (tl.count > 0) {
            snprintf(failure->token, sizeof(failure->token), "%s",
                     tl.items[tl.count - 1]);
        }
    }
    free(pos);
    rng_toklist_free(&tl);
    return ok;
}

/* Backtracking fold over the sibling pattern list: a CHOICE whose
 * trivially-succeeding alternative (empty) starves later patterns
 * retries its other alternatives (phase-3 correctness). */
static size_t fold_list(RngVal* v, RngPattern* p,
                        const RngChildren* kids, size_t idx) {
    if (!p) return idx == kids->count ? idx : (size_t)-1;
    size_t end = idx;
    if (!match_group_try(v, p, kids, idx, 0, 1, &end)) return (size_t)-1;
    return end;
}

static int element_ok(RngVal* v, RngPattern* p, LeptrisElement e) {
    if (!names_match(p, e)) {
        /* #878/#1137: surface the name mismatch in the diagnose
         * pass only — the verdict probe must not poison the
         * matcher's short-circuit. */
        diag_probe(v, LEPTRIS_DIAG_NOT_ALLOWED_HERE, e,
                   "element \"%s\" not allowed here",
                   leptris_element_name(e));
        return 0;
    }
    if (!match_attrs(v, p, e)) return 0;

    if (!has_element_patterns(p->first_child, 0)) {
        /* Text-level content: each non-attribute child is a leaf.
         * No leaf at all means empty content — wildcard elements
         * consumed their name class at parse, so non-ws text must
         * reject there too (#1153). */
        int saw_leaf = 0;
        for (RngPattern* c = p->first_child; c; c = c->next) {
            if (node_attributes_only(v->g, c, 0)) continue;
            saw_leaf = 1;
            const char* text = leptris_element_text(e);
            if (!text_pattern_ok(v, c, e, text ? text : "", 0, 0)) return 0;
        }
        LeptrisElement child = leptris_element_first_child_any(e);
        if (child) {
            diag(v, LEPTRIS_DIAG_NOT_ALLOWED_HERE, child,
                 "element \"%s\" not allowed here", leptris_element_name(child));
            return 0;
        }
        if (!saw_leaf && !all_text_ws(e)) {
            diag(v, LEPTRIS_DIAG_CHAR_CONTENT_INVALID, e,
                 "element \"%s\" must be empty",
                 leptris_element_name(e), NULL);
            return 0;
        }
        return 1;
    }

    /* Backtracking needs random access to the entire child sequence.
     * Keep short sequences on the stack and size larger ones exactly. */
    LeptrisElement local[64];
    size_t cap = sizeof(local) / sizeof(*local);
    RngChildren kids = {e, local, leptris_element_children(e, local, cap)};
    if (kids.count == cap) {
        for (LeptrisElement child = leptris_element_next_sibling_any(local[cap - 1]);
             child; child = leptris_element_next_sibling_any(child))
            kids.count++;
        if (kids.count > cap) {
            if (kids.count > SIZE_MAX / sizeof(*kids.items)) return 0;
            kids.items = (LeptrisElement*)malloc(kids.count * sizeof(*kids.items));
            if (!kids.items) return 0;
            leptris_element_children(e, kids.items, kids.count);
        }
    }
    size_t r = fold_list(v, p->first_child, &kids, 0);
    if (kids.items != local) free(kids.items);
    if (r != kids.count) return 0;
    /* Element-only content: stray character data rejects (#1153) —
     * unless the model also carries a text-accepting leaf (mixed
     * models, data choices) or allows it via a ref. */
    if (!all_text_ws(e) && !content_allows_text(v, p->first_child, e, 0, 0, 0)) {
        diag(v, LEPTRIS_DIAG_CHAR_CONTENT_INVALID, e,
             "element \"%s\" contains character data but the content "
             "model allows none",
             leptris_element_name(e), NULL);
        return 0;
    }
    return 1;
}

/* =====================================================================
 * #878 sub-fix #3 — Jing-parity failure diagnosis.
 *
 * The verdict pass above runs with v->quiet set: speculative
 * backtracking makes mid-match fail() calls duplicate and mis-
 * attribute. When validation fails, this pass walks the instance
 * against the content model with derivative-style semantics
 * (position state = list of remaining items) and emits Jing's
 * message vocabulary, in Jing's order:
 *
 *   element "X" not allowed anywhere; expected <set>   (name never valid)
 *   element "X" not allowed here; expected <set>       (wrong position)
 *   element "X" not allowed yet; missing required element "A"
 *   element "P" incomplete; missing required element "A"
 *   element "P" incomplete; expected <set>
 *   element "P" missing required attribute "A"
 *   found attribute "A", but no attributes allowed here
 *   value of attribute "A" is invalid; must be equal to "v"
 *   character content of element "P" invalid; must be an integer
 *   character content of element "P" invalid; must be equal to "v"
 *   character content of element "P" invalid; token "t" invalid; ...
 * ===================================================================== */

/* Diagnose allocations share a leading link pointer so one free
 * walk can release both cell and pattern nodes. */
typedef struct DiagAny {
    struct DiagAny* link;
} DiagAny;

/* A remaining-position item list. */
typedef struct DiagCell {
    struct DiagAny hdr;
    RngPattern* item;
    struct DiagCell* next;
} DiagCell;

/* Synthetic patterns: shallow copies / repeat wrappers. */
typedef struct DiagPat {
    struct DiagAny hdr;
    RngPattern p;
} DiagPat;

static DiagCell* dcell_new(RngVal* v, RngPattern* item, DiagCell* next) {
    DiagCell* c = (DiagCell*)calloc(1, sizeof(DiagCell));
    if (!c) return NULL;
    c->hdr.link = (DiagAny*)v->diag_pool;
    v->diag_pool = c;
    c->item = item;
    c->next = next;
    return c;
}

static RngPattern* dpat_new(RngVal* v, RngPatternKind kind,
                            RngPattern* child) {
    DiagPat* d = (DiagPat*)calloc(1, sizeof(DiagPat));
    if (!d) return NULL;
    d->hdr.link = (DiagAny*)v->diag_pool;
    v->diag_pool = d;
    d->p.kind = kind;
    d->p.first_child = child;
    return &d->p;
}

static RngPattern* dpat_copy(RngVal* v, const RngPattern* src) {
    RngPattern* p = dpat_new(v, src->kind, src->first_child);
    if (!p) return NULL;
    p->name = src->name;
    p->ns = src->ns;
    p->name_class = src->name_class;
    p->datatype = src->datatype;
    p->datatype_lib = src->datatype_lib;
    p->value = src->value;
    p->define = src->define;
    return p;
}

static void diag_pool_free(RngVal* v) {
    DiagAny* p = (DiagAny*)v->diag_pool;
    while (p) {
        DiagAny* next = p->link;
        free(p);
        p = next;
    }
    v->diag_pool = NULL;
}

/* A ref used as one diagnostic item still includes every member of
 * its define's implicit group, even inside a choice or interleave. */
static RngPattern* deref(RngVal* v, RngPattern* p) {
    int guard = 0;
    while (p && p->kind == RNG_REF && guard++ < 200) {
        if (!p->define) return NULL;
        p = p->define->body;
        if (p && p->next) return dpat_new(v, RNG_GROUP, p);
    }
    return p;
}

/* A choice nested inside a residual (e.g. an interleave) has the
 * same attribute constraints as one at the top of the element. */
static int diag_branch_ok(RngVal* v, RngPattern* choice, RngPattern* alt) {
    return branch_attrs_ok(v, choice, alt, v->diag_parent, ATTR_REQUIRED);
}

/* Nullable: can the item match zero occurrences? */
static int nullable_item(RngVal* v, RngPattern* p) {
    p = deref(v, p);
    if (!p) return 0;
    switch (p->kind) {
        case RNG_EMPTY: case RNG_TEXT: case RNG_OPTIONAL:
        case RNG_ZERO_OR_MORE: case RNG_LIST:
        case RNG_ATTRIBUTE:
            /* Attributes are matched at the element level; they
             * never make element CONTENT incomplete and never
             * block the content walk (Jing checks them at the
             * start-tag close, not in endTagDeriv). */
            return 1;
        case RNG_CHOICE: {
            for (RngPattern* c = p->first_child; c; c = c->next)
                if (diag_branch_ok(v, p, c) && nullable_item(v, c)) return 1;
            return 0;
        }
        case RNG_MIXED:
        case RNG_ONE_OR_MORE:
        case RNG_GROUP:
        case RNG_INTERLEAVE: {
            for (RngPattern* c = p->first_child; c; c = c->next)
                if (!nullable_item(v, c)) return 0;
            return 1;
        }
        default:
            return 0;
    }
}

static int nullable_state(RngVal* v, DiagCell* s) {
    for (DiagCell* c = s; c; c = c->next)
        if (!nullable_item(v, c->item)) return 0;
    return 1;
}

/* FIRST element names of an item (dedup not done here). */
static void first_names_item(RngVal* v, RngPattern* p,
                             const char* out[32], int* n) {
    p = deref(v, p);
    if (!p || *n >= 31) return;
    switch (p->kind) {
        case RNG_ELEMENT: case RNG_NAME:
            if (p->name) out[(*n)++] = p->name;
            else first_names_item(v, p->name_class, out, n);
            return;
        case RNG_ANY_NAME:
            out[(*n)++] = "*";
            return;
        case RNG_NS_NAME: {
            /* Keep the expanded wildcard alive until diagnosis ends. */
            size_t size = strlen(p->ns) + 4;
            DiagAny* label = (DiagAny*)malloc(sizeof(*label) + size);
            if (!label) return;
            label->link = (DiagAny*)v->diag_pool;
            v->diag_pool = label;
            char* text = (char*)(label + 1);
            snprintf(text, size, "{%s}*", p->ns);
            out[(*n)++] = text;
            return;
        }
        case RNG_CHOICE: case RNG_GROUP: case RNG_INTERLEAVE:
        case RNG_OPTIONAL: case RNG_ZERO_OR_MORE: case RNG_ONE_OR_MORE:
        case RNG_MIXED:
            for (RngPattern* c = p->first_child; c; c = c->next) {
                if (p->kind == RNG_CHOICE && !diag_branch_ok(v, p, c)) continue;
                first_names_item(v, c, out, n);
            }
            return;
        default:
            return;
    }
}

static void first_names_state(RngVal* v, DiagCell* s,
                              const char* out[32], int* n) {
    *n = 0;
    for (DiagCell* c = s; c; c = c->next)
        first_names_item(v, c->item, out, n);
    /* dedupe, keep first occurrence order */
    for (int i = 0; i < *n; i++)
        for (int j = i + 1; j < *n; j++)
            if (out[j] && out[i] && strcmp(out[i], out[j]) == 0) out[j] = NULL;
    int w = 0;
    for (int i = 0; i < *n; i++)
        if (out[i]) out[w++] = out[i];
    *n = w;
}

/* Render the Jing "expected" set for a position: "the element
 * end-tag", "text", then element names — ", " separated, " or "
 * before the last. */
static void render_expected(RngVal* v, DiagCell* s, int text_ok,
                            char* out, size_t cap) {
    const char* names[32];
    int n = 0;
    first_names_state(v, s, names, &n);
    out[0] = 0;
    const char* parts[40];
    int heap_part[40];
    int np = 0;
    if (nullable_state(v, s)) {
        parts[np] = "the element end-tag";
        heap_part[np++] = 0;
    }
    if (text_ok) {
        parts[np] = "text";
        heap_part[np++] = 0;
    }
    for (int i = 0; i < n && np < 38; i++) {
        char buf[128];
        /* Jing prefixes only the FIRST element NAME; later ones
         * are bare: element "a" or "b" (end-tag/text don't count). */
        if (i == 0)
            snprintf(buf, sizeof(buf), "element \"%s\"", names[i]);
        else
            snprintf(buf, sizeof(buf), "\"%s\"", names[i]);
        char* dup = (char*)malloc(strlen(buf) + 1);
        if (!dup) break;
        strcpy(dup, buf);
        parts[np] = dup;
        heap_part[np++] = 1;
    }
    size_t w = 0;
    for (int i = 0; i < np && w < cap - 1; i++) {
        const char* sep = i == 0 ? "" : (i == np - 1 ? " or " : ", ");
        int wrote = snprintf(out + w, cap - w, "%s%s", sep, parts[i]);
        if (wrote < 0) break;
        w += (size_t)wrote;
    }
    for (int i = 0; i < np; i++)
        if (heap_part[i]) free((void*)parts[i]);
}

/* Consume element `x` at position `s`. Returns the new state (which
 * may be NULL = end of content) or NULL-with-*ok=0 when not
 * consumable. Consuming item i requires items before it to be
 * nullable (matched zero times). Repeat wrappers stay active. */
static DiagCell* d_state(RngVal* v, DiagCell* s, LeptrisElement x, int* ok) {
    *ok = 0;
    for (DiagCell* c = s; c; c = c->next) {
        RngPattern* item = c->item;
        RngPattern* d = deref(v, item);
        if (!d) return NULL;
        RngPattern* repl = NULL;
        int consumed = 0;
        switch (d->kind) {
            case RNG_ELEMENT:
                consumed = names_match(d, x);
                break;
            case RNG_ATTRIBUTE:
                /* Attributes are matched at the element level
                 * (diagnose_attrs); they never consume children
                 * and never gate content order. */
                continue;
            case RNG_CHOICE:
                for (RngPattern* a = d->first_child; a; a = a->next) {
                    if (!diag_branch_ok(v, d, a)) continue;
                    int sub = 0;
                    DiagCell tmp; tmp.item = a; tmp.next = NULL;
                    DiagCell* rest = d_state(v, &tmp, x, &sub);
                    if (!sub) continue;
                    consumed = 1;
                    repl = rest ? rest->item : NULL;
                    break;
                }
                break;
            case RNG_ZERO_OR_MORE:
            case RNG_ONE_OR_MORE:
            case RNG_MIXED:
            case RNG_OPTIONAL:
            case RNG_GROUP: {
                /* Finish this occurrence's whole sequence before
                 * allowing another iteration or skipping an optional. */
                DiagCell* inner = NULL;
                DiagCell** next = &inner;
                for (RngPattern* ch = d->first_child; ch; ch = ch->next) {
                    *next = dcell_new(v, ch, NULL);
                    if (!*next) return NULL;
                    next = &(*next)->next;
                }
                int sub = 0;
                DiagCell* r = d_state(v, inner, x, &sub);
                if (sub) {
                    consumed = 1;
                    if (!r && d->kind == RNG_ZERO_OR_MORE)
                        repl = item;
                    else if (d->kind == RNG_ZERO_OR_MORE || d->kind == RNG_ONE_OR_MORE)
                        repl = dpat_new(v, RNG_ZERO_OR_MORE, d->first_child);
                    if (r) {
                        RngPattern* kids = NULL;
                        RngPattern** tail = &kids;
                        for (DiagCell* ic = r; ic; ic = ic->next) {
                            RngPattern* cp = dpat_copy(v, ic->item);
                            if (!cp) { consumed = 0; break; }
                            *tail = cp;
                            tail = &cp->next;
                        }
                        *tail = repl;
                        repl = kids && kids->next ? dpat_new(v, RNG_GROUP, kids) : kids;
                    }
                }
                break;
            }
            case RNG_INTERLEAVE: {
                /* Any child may consume; the others stay. */
                for (RngPattern* a = d->first_child; a; a = a->next) {
                    DiagCell tmp; tmp.item = a; tmp.next = NULL;
                    int sub = 0;
                    DiagCell* rest = d_state(v, &tmp, x, &sub);
                    if (!sub) continue;
                    consumed = 1;
                    /* Survivors = the other children plus the
                     * consuming child's RESIDUAL in its place: a
                     * group branch keeps its tail (leptris#2093), a
                     * repeat stays active; a used-up single drops. */
                    RngPattern* kids = NULL;
                    for (RngPattern* o = d->first_child; o; o = o->next) {
                        RngPattern* src = o;
                        if (o == a) {
                            if (!rest) continue;
                            src = rest->item;
                        }
                        RngPattern* cp = dpat_copy(v, src);
                        if (!cp) { consumed = 0; break; }
                        cp->next = kids; kids = cp;
                    }
                    RngPattern* ord = NULL;
                    for (RngPattern* k = kids; k; ) {
                        RngPattern* nx = k->next;
                        k->next = ord; ord = k; k = nx;
                    }
                    repl = ord ? dpat_new(v, RNG_INTERLEAVE, ord) : NULL;
                    break;
                }
                break;
            }
            default:
                break;
        }
        if (consumed) {
            *ok = 1;
            DiagCell* tail = c->next;
            DiagCell* head = tail;
            if (repl) head = dcell_new(v, repl, tail);
            return head;
        }
        if (!nullable_item(v, item)) return NULL;  /* blocked here */
    }
    return NULL;  /* nothing left to consume */
}

/* The first required (non-nullable) element name in the state. */
static const char* first_required_name(RngVal* v, DiagCell* s) {
    for (DiagCell* c = s; c; c = c->next) {
        if (nullable_item(v, c->item)) continue;
        const char* names[32];
        int n = 0;
        DiagCell tmp; tmp.item = c->item; tmp.next = NULL;
        first_names_state(v, &tmp, names, &n);
        if (n > 0) return names[0];
        return NULL;
    }
    return NULL;
}

/* Deep-walk the element's content and emit Jing-shaped errors. */
static void diagnose_element(RngVal* v, RngPattern* p, LeptrisElement e);

/* Find the ELEMENT pattern for name `x` reachable from a content
 * list - through refs (bodies are sibling lists) and containers,
 * depth-capped for recursive grammars. */
static RngPattern* find_element_pattern(RngVal* v, RngPattern* p,
                                        LeptrisElement x, int depth) {
    if (!p || depth > 64) return NULL;
    if (p->kind == RNG_REF) {
        RngDefine* d = p->define;
        if (!d || !d->body) return NULL;
        for (RngPattern* m = d->body; m; m = m->next) {
            RngPattern* r = find_element_pattern(v, m, x, depth + 1);
            if (r) return r;
        }
        return NULL;
    }
    if (p->kind == RNG_ELEMENT)
        return names_match(p, x) ? p : NULL;
    for (RngPattern* c = p->first_child; c; c = c->next) {
        RngPattern* r = find_element_pattern(v, c, x, depth + 1);
        if (r) return r;
    }
    return NULL;
}

static int collect_attr_patterns(RngVal* v, RngPattern* head, LeptrisElement e,
                                 RngPattern** out, int* optional,
                                 int n, int cap, AttrRequirement req,
                                 RngPattern** seen, int* nseen);

/* Element patterns named `x` inside `p`, NOT following refs (every
 * define is visited by the caller, so refs add nothing but cycles).
 * Collects up to `cap` hits into `out`. */
static int collect_named_elements(RngPattern* p, LeptrisElement x,
                                  RngPattern** out, int n, int cap,
                                  int depth) {
    for (; p && n < cap; p = p->next) {
        if (depth > 64) return n;
        if (p->kind == RNG_REF) continue;
        if (p->kind == RNG_ELEMENT && names_match(p, x))
            out[n++] = p;
        n = collect_named_elements(p->first_child, x, out, n, cap,
                                   depth + 1);
    }
    return n;
}

/* Does every attribute on `e` have a same-named attribute pattern in
 * element pattern `el`? */
static int attrs_named_in(RngVal* v, RngPattern* el, LeptrisElement e) {
    RngPattern* cands[64];
    int cand_opt[64];
    RngPattern* seen[128];
    int nseen = 0;
    int nc = collect_attr_patterns(v, el->first_child, e, cands, cand_opt,
                                   0, 64, ATTR_REQUIRED, seen, &nseen);
    for (struct leptris_attribute* a =
             leptris_element_get_first_attribute(e);
         a; a = leptris_attr_next(a)) {
        int found = 0;
        for (int i = 0; i < nc && !found; i++)
            if (attr_matches(cands[i], a))
                found = 1;
        if (!found) return 0;
    }
    return 1;
}

/* leptris#1704 recovery target for a misplaced element: the element
 * pattern(s) named `x` anywhere in the grammar, as Jing's recovery
 * does - grammars name the define after the role, not the element
 * (basicdoc: <define name="paragraph"><element name="p">). Prefer a
 * pattern that declares every attribute the instance carries, so the
 * value check runs against the definition that owns the attribute. */
static RngPattern* recovery_element_pattern(RngVal* v, LeptrisElement e) {
    RngPattern* hits[32];
    int n = collect_named_elements(v->g->start, e, hits, 0, 32, 0);
    for (RngDefine* d = v->g->defines; d && n < 32; d = d->next)
        n = collect_named_elements(d->body, e, hits, n, 32, 0);
    if (n == 0) return NULL;
    for (int i = 0; i < n; i++)
        if (attrs_named_in(v, hits[i], e)) return hits[i];
    return hits[0];
}

/* Diagnose a matched child element's own content (quiet verdict,
 * then recurse on failure). */
static void diagnose_child(RngVal* v, RngPattern* content,
                           LeptrisElement kid) {
    RngPattern* found = NULL;
    for (RngPattern* c = content; c && !found; c = c->next)
        found = find_element_pattern(v, c, kid, 0);
    if (!found) return;
    if (v->depth > 100) return;
    v->depth++;
    int saved_quiet = v->quiet;
    v->quiet = 1;
    int ok = element_ok(v, found, kid);
    v->quiet = saved_quiet;
    int saved_failed = v->failed;
    v->failed = 0;
    if (!ok) diagnose_element(v, found, kid);
    v->failed = saved_failed;
    v->depth--;
}

/* Collect attribute patterns reachable from `p`'s content list —
 * direct children plus define bodies behind refs (Root-Attributes)
 * and containers. `optional[i]` marks candidates reached through
 * inactive optional, zeroOrMore or choice wrappers.
 * Bounds: candidate list capped at 64; cycles cut by the
 * seen-set. */
static int collect_attr_patterns(RngVal* v, RngPattern* head, LeptrisElement e,
                                 RngPattern** out, int* optional,
                                 int n, int cap, AttrRequirement req,
                                 RngPattern** seen, int* nseen) {
    for (RngPattern* c = head; c && n < cap; c = c->next) {
        int visited = 0;
        for (int i = 0; i < *nseen; i++)
            if (seen[i] == c) { visited = 1; break; }
        if (visited) continue;
        if (*nseen < 128) seen[(*nseen)++] = c;
        if (c->kind == RNG_ATTRIBUTE) {
            out[n] = c;
            optional[n] = !attr_required(c, req);
            n++;
        } else if (c->kind == RNG_OPTIONAL ||
                   c->kind == RNG_ZERO_OR_MORE ||
                   c->kind == RNG_GROUP ||
                   c->kind == RNG_MIXED ||
                   c->kind == RNG_ONE_OR_MORE ||
                   c->kind == RNG_INTERLEAVE ||
                   c->kind == RNG_CHOICE) {
            AttrRequirement child_req = req;
            if (c->kind == RNG_ZERO_OR_MORE || c->kind == RNG_CHOICE ||
                (c->kind == RNG_OPTIONAL &&
                 !optional_attrs_present(v, c->first_child, e)))
                child_req = ATTR_OPTIONAL;
            else if (c->kind == RNG_ONE_OR_MORE && req != ATTR_OPTIONAL)
                child_req = ATTR_ONE_OR_MORE;
            n = collect_attr_patterns(v, c->first_child, e, out,
                                      optional, n, cap, child_req, seen, nseen);
        } else if (c->kind == RNG_REF) {
            RngDefine* d = c->define;
            if (d && d->body)
                n = collect_attr_patterns(v, d->body, e, out, optional,
                                          n, cap, req, seen, nseen);
        }
    }
    return n;
}

/* Jing formatDataDerivFailures: VALUE leaves reachable from an
 * attribute's content - through refs (Alignments), choices and
 * repeat wrappers - deduped, then sorted by the renderer. */
static void collect_value_leaves(RngVal* v, RngPattern* head,
                                 const char* out[], int* n, int cap,
                                 int depth) {
    if (depth > 32) return;
    for (RngPattern* c = head; c && *n < cap; c = c->next) {
        switch (c->kind) {
            case RNG_VALUE:
                if (!c->value) continue;
                {
                    int dup = 0;
                    for (int i = 0; i < *n; i++)
                        if (strcmp(out[i], c->value) == 0) { dup = 1; break; }
                    if (!dup) out[(*n)++] = c->value;
                }
                continue;
            case RNG_CHOICE: case RNG_ONE_OR_MORE:
            case RNG_ZERO_OR_MORE: case RNG_OPTIONAL:
            case RNG_GROUP:
                collect_value_leaves(v, c->first_child, out, n, cap,
                                     depth + 1);
                continue;
            case RNG_REF: {
                RngDefine* d = c->define;
                if (d && d->body)
                    collect_value_leaves(v, d->body, out, n, cap,
                                         depth + 1);
                continue;
            }
            default:
                continue;
        }
    }
}

/* Quoted, sorted, comma-joined with " or "/" and " before the
 * last item - Jing's formatList over quoteValue'd strings. */
static void render_quoted_list(const char* items[], int n,
                               const char* lastjoin, char* out,
                               size_t cap) {
    for (int i = 1; i < n; i++) {
        const char* k = items[i];
        int j = i - 1;
        while (j >= 0 && strcmp(items[j], k) > 0) {
            items[j + 1] = items[j];
            j--;
        }
        items[j + 1] = k;
    }
    size_t w = 0;
    for (int i = 0; i < n && w < cap - 1; i++) {
        const char* sep = i == 0 ? "" : (i == n - 1 ? " " : ", ");
        if (i == n - 1 && n > 1) {
            int wrote = snprintf(out + w, cap - w, "%s%s ", sep,
                                 lastjoin);
            if (wrote < 0) break;
            w += (size_t)wrote;
        } else {
            int wrote = snprintf(out + w, cap - w, "%s", sep);
            if (wrote < 0) break;
            w += (size_t)wrote;
        }
        if (w >= cap - 1) break;
        int wrote = snprintf(out + w, cap - w, "\"%s\"", items[i]);
        if (wrote < 0) break;
        w += (size_t)wrote;
    }
    out[w < cap ? w : cap - 1] = 0;
}

/* Jing RequiredElementsFunction: the required element names of a
 * position. Element -> its name; choice -> branch intersection
 * (empty if a branch has none); interleave/oneOrMore/mixed ->
 * descend (union); member lists (groups, ref bodies) take the
 * leftmost non-nullable member and stop. AnyName elements
 * contribute nothing. */
static int req_names(RngVal* v, RngPattern* p, const char* out[8],
                     int depth) {
    if (!p || depth > 64) return 0;
    if (p->kind == RNG_REF) {
        RngDefine* d = p->define;
        if (!d || !d->body) return 0;
        for (RngPattern* m = d->body; m; m = m->next)
            if (!nullable_item(v, m))
                return req_names(v, m, out, depth + 1);
        return 0;
    }
    switch (p->kind) {
        case RNG_ELEMENT:
            if (p->name) {
                out[0] = p->name;
                return 1;
            }
            return 0;
        case RNG_CHOICE: {
            const char* acc[8];
            int have = 0;
            for (RngPattern* c = p->first_child; c; c = c->next) {
                if (!diag_branch_ok(v, p, c)) continue;
                const char* tmp[8];
                int m = req_names(v, c, tmp, depth + 1);
                if (m == 0) return 0;
                if (!have) {
                    memcpy(acc, tmp, sizeof(acc));
                    have = m;
                    continue;
                }
                int w = 0;
                for (int i = 0; i < have; i++)
                    for (int j = 0; j < m; j++)
                        if (strcmp(acc[i], tmp[j]) == 0) {
                            acc[w++] = acc[i];
                            break;
                        }
                have = w;
                if (!have) return 0;
            }
            memcpy(out, acc, have * sizeof(*out));
            return have;
        }
        case RNG_INTERLEAVE: case RNG_ONE_OR_MORE: case RNG_MIXED: {
            int n = 0;
            for (RngPattern* c = p->first_child; c && n < 8;
                 c = c->next) {
                const char* tmp[8];
                int m = req_names(v, c, tmp, depth + 1);
                for (int i = 0; i < m && n < 8; i++) out[n++] = tmp[i];
            }
            return n;
        }
        case RNG_GROUP:
            for (RngPattern* c = p->first_child; c; c = c->next)
                if (!nullable_item(v, c))
                    return req_names(v, c, out, depth + 1);
            return 0;
        default:
            return 0;
    }
}

static void diagnose_attrs(RngVal* v, RngPattern* p, LeptrisElement e) {
    int before = v->r->diag_count;
    /* Attribute patterns include define bodies behind refs
     * (basicdoc's Root-Attributes) and containers - the verdict
     * path's list_consumes_attr semantics, mirrored here. */
    RngPattern* cands[64];
    int cand_opt[64];
    RngPattern* seen[128];
    int nseen = 0;
    int n_attr_patterns = collect_attr_patterns(
        v, p->first_child, e, cands, cand_opt, 0, 64, ATTR_REQUIRED, seen, &nseen);
    /* Extra attributes. */
    for (struct leptris_attribute* a = leptris_element_get_first_attribute(e);
         a; a = leptris_attr_next(a)) {
        const char* name = attr_cname(a);
        /* The diagnostic candidate list is bounded. Check all branches
         * before blaming a valid attribute absent from that list. */
        if (list_consumes_attr(v, p->first_child, e, a)) continue;
        int consumed = 0;
        for (int i = 0; i < n_attr_patterns && !consumed; i++)
            if (attr_matches(cands[i], a))
                consumed = 1;
        if (consumed) {
            /* Value constraint check. */
            for (int i = 0; i < n_attr_patterns; i++) {
                RngPattern* c = cands[i];
                if (!attr_matches(c, a)) continue;
                const char* got = leptris_attribute_get_value(e, a);
                if (!attr_content_satisfied(v, c, got ? got : "")) {
                    /* Jing formatDataDerivFailures: every VALUE
                     * leaf reachable (refs, choices), deduped,
                     * sorted, or-joined. */
                    const char* vals[24];
                    int nv = 0;
                    collect_value_leaves(v, c->first_child, vals, &nv,
                                         24, 0);
                    if (nv > 0) {
                        char buf[256];
                        render_quoted_list(vals, nv, "or", buf,
                                           sizeof(buf));
                        diag(v, LEPTRIS_DIAG_ATTR_VALUE_INVALID,  e,
        "value of attribute \"%s\" is invalid; must be "
                             "equal to %s", name, buf);
                    } else {
                        for (RngPattern* leaf = c->first_child; leaf;
                             leaf = leaf->next) {
                            if (leaf->kind == RNG_DATA) {
                                char dtb[64];
                                snprintf(dtb, sizeof(dtb), "%s %s",
                                         art(leaf->datatype),
                                         leaf->datatype
                                             ? leaf->datatype : "string");
                                diag(v, LEPTRIS_DIAG_ATTR_VALUE_INVALID,  e,
        "value of attribute \"%s\" is invalid; "
                                      "must be %s",
                                      name, dtb, NULL);
                                break;
                            }
                        }
                    }
                }
                break;
            }
        } else if (n_attr_patterns == 0) {
            diag(v, LEPTRIS_DIAG_ATTR_NOT_ALLOWED,  e,
        "found attribute \"%s\", but no attributes "
                       "allowed here", name, NULL);
        } else {
            diag(v, LEPTRIS_DIAG_ATTR_NOT_ALLOWED,  e,
        "attribute \"%s\" not allowed", name, NULL);
        }
    }
    /* Missing required attributes. One Jing message:
     * singular, or the plural and-joined list. */
    {
        const char* missing[24];
        int nm = 0;
        for (int i = 0; i < n_attr_patterns && nm < 24; i++) {
            RngPattern* c = cands[i];
            if (cand_opt[i] || attr_count(c, e)) continue;
            if (!c->name) {
                if (bare_any_name(c)) {
                    diag(v, LEPTRIS_DIAG_MISSING_REQUIRED_ATTR, e,
                         "element \"%s\" requires at least one attribute",
                         leptris_element_name(e));
                } else {
                    const char* names[32];
                    int n = 0;
                    char list[256];
                    first_names_item(v, c->name_class, names, &n);
                    render_quoted_list(names, n, "or", list, sizeof(list));
                    diag(v, LEPTRIS_DIAG_MISSING_REQUIRED_ATTR, e,
                         "element \"%s\" missing required attribute %s",
                         leptris_element_name(e), list);
                }
                continue;
            }
            missing[nm++] = c->name;
        }
        if (nm == 1) {
            diag(v, LEPTRIS_DIAG_MISSING_REQUIRED_ATTR,  e,
        "element \"%s\" missing required attribute \"%s\"",
                 leptris_element_name(e), missing[0]);
        } else if (nm > 1) {
            char list[256];
            render_quoted_list(missing, nm, "and", list, sizeof(list));
            diag(v, LEPTRIS_DIAG_MISSING_REQUIRED_ATTR,  e,
        "element \"%s\" missing required attributes %s",
                 leptris_element_name(e), list);
        }
    }
    /* Individually allowed attributes can still span incompatible
     * branches. Prefer the specific messages above when available. */
    if (n_attr_patterns && v->r->diag_count == before &&
        !check_required_list(v, p->first_child, e, ATTR_REQUIRED))
        diag(v, LEPTRIS_DIAG_ATTR_NOT_ALLOWED, e,
             "attribute combination matches no branch of the attribute choice");
}

/* Report only after the same test used by the verdict has failed. */
static void diagnose_text(RngVal* v, RngPattern* p, LeptrisElement e,
                          int attrs_ok) {
    const char* name = leptris_element_name(e);
    if (attributes_only(v->g, p->first_child, 0)) {
        if (!all_text_ws(e))
            diag(v, LEPTRIS_DIAG_CHAR_CONTENT_INVALID, e,
                 "element \"%s\" must be empty", name);
        return;
    }
    const char* t = leptris_element_text(e);
    if (!t) t = "";
    for (RngPattern* c = p->first_child; c; c = c->next) {
        if (node_attributes_only(v->g, c, 0) ||
            text_pattern_ok(v, c, attrs_ok ? e : NULL, t, 0, 0))
            continue;
        ListFailure failure = {0};
        if (c->kind == RNG_LIST) list_ok(c, t, &failure);
        RngPattern* leaf = failure.leaf ? failure.leaf : c;
        char detail[256] = "";
        if (leaf->kind == RNG_VALUE)
            snprintf(detail, sizeof(detail), "; must be equal to \"%s\"",
                     leaf->value ? leaf->value : "");
        else if (leaf->kind == RNG_DATA)
            snprintf(detail, sizeof(detail), "; must be %s %s",
                     art(leaf->datatype), leaf->datatype ? leaf->datatype : "string");
        if (failure.leaf)
            diag(v, LEPTRIS_DIAG_CHAR_CONTENT_INVALID, e,
                 "character content of element \"%s\" invalid; "
                 "token \"%s\" invalid%s", name, failure.token, detail);
        else
            diag(v, LEPTRIS_DIAG_CHAR_CONTENT_INVALID, e,
                 "character content of element \"%s\" invalid%s", name, detail);
        return;
    }
}

/* Push walk cells for one content item. Refs splice their define
 * body member by member — a body is a sibling LIST and the head
 * alone is not the body (Root-Attributes, DocumentBody). Attribute
 * members are element-level (diagnose_attrs) and never gate
 * content order. Bare groups flatten the same way (#878). Depth
 * caps recursive define splices. */
static DiagCell* cell_push(RngVal* v, RngPattern* item, DiagCell* state,
                           int depth) {
    if (!item || depth > 8) return state;
    if (item->kind == RNG_ATTRIBUTE) return state;
    if (item->kind == RNG_REF) {
        RngDefine* d = item->define;
        if (d && d->body)
            for (RngPattern* m = d->body; m; m = m->next)
                state = cell_push(v, m, state, depth + 1);
        return state;
    }
    /* When the attributes select a single branch, diagnose its entire
     * sequence. An incompatible text branch cannot make a required
     * child optional or contribute names to the expected set. */
    if (item->kind == RNG_CHOICE) {
        RngPattern* selected = NULL;
        for (RngPattern* a = item->first_child; a; a = a->next) {
            if (!diag_branch_ok(v, item, a)) continue;
            if (selected) return dcell_new(v, item, state);
            selected = a;
        }
        if (selected) return cell_push(v, selected, state, depth + 1);
    }
    if (item->kind == RNG_GROUP)
        for (RngPattern* c = item->first_child; c; c = c->next)
            state = cell_push(v, c, state, depth + 1);
    else
        state = dcell_new(v, item, state);
    return state;
}

static void diagnose_element(RngVal* v, RngPattern* p, LeptrisElement e) {
    if (!p || !e) return;
    int before = v->r->diag_count;
    diagnose_attrs(v, p, e);

    if (!has_element_patterns(p->first_child, 0)) {
        /* Text-level content. */
        LeptrisElement child = leptris_element_first_child_any(e);
        if (child) {
            diag(v, LEPTRIS_DIAG_NOT_ALLOWED_ANYWHERE,  child,
        "element \"%s\" not allowed anywhere; expected the "
                 "element end-tag or text",
                 leptris_element_name(child), NULL);
            return;
        }
        diagnose_text(v, p, e, v->r->diag_count == before);
        return;
    }

    /* Element-content walk. */
    LeptrisElement parent = v->diag_parent;
    v->diag_parent = e;
    DiagCell* state = NULL;
    /* Cells see individual members: define bodies behind refs (the
     * sibling list) and bare GROUP children flatten; attributes
     * stay with diagnose_attrs (#878). */
    for (RngPattern* c = p->first_child; c; c = c->next)
        state = cell_push(v, c, state, 0);
    {
        DiagCell* rev = NULL;
        for (DiagCell* c = state; c; ) {
            DiagCell* nx = c->next;
            c->next = rev; rev = c; c = nx;
        }
        state = rev;
    }
    int has_mixed = 0;
    for (RngPattern* c = p->first_child; c; c = c->next) {
        RngPattern* target = deref(v, c);
        if (target && target->kind == RNG_MIXED) {
            has_mixed = 1;
            break;
        }
    }

    for (LeptrisElement kid = leptris_element_first_child_any(e); kid;
         kid = leptris_element_next_sibling_any(kid)) {
        const char* x = leptris_element_name(kid);
        if (!x) continue;
        int ok = 0;
        DiagCell* ns = d_state(v, state, kid, &ok);
        if (ok) {
            state = ns;
            diagnose_child(v, p->first_child, kid);
            continue;
        }
        /* Not consumable here. Classify per Jing. */
        int in_model = 0;
        for (RngPattern* c = p->first_child; c && !in_model; c = c->next)
            in_model = find_element_pattern(v, c, kid, 0) != NULL;
        char expected[512];
        render_expected(v, state, has_mixed, expected, sizeof(expected));
        if (in_model) {
            /* Maybe it comes later — after a missing required
             * prefix ("not allowed yet"). */
            DiagCell* tmp = state;
            const char* req = NULL;
            DiagCell* hit = NULL;
            int hit_ok = 0;
            while (tmp) {
                if (!req) {
                    const char* r0 = first_required_name(v, tmp);
                    if (r0 && strcmp(r0, x) != 0) req = r0;
                }
                DiagCell* r = d_state(v, tmp, kid, &hit_ok);
                if (hit_ok) { hit = r; break; }
                tmp = tmp->next;
            }
            if (hit_ok && req) {
                diag(v, LEPTRIS_DIAG_NOT_ALLOWED_YET,  kid,
        "element \"%s\" not allowed yet; missing required "
                     "element \"%s\"", x, req);
                state = hit;  /* recovery: skip prefix, consume x */
                diagnose_child(v, p->first_child, kid);
                continue;
            }
            diag(v, LEPTRIS_DIAG_NOT_ALLOWED_HERE,  kid,
        "element \"%s\" not allowed here; expected %s",
                 x, expected);
        } else {
            diag(v, LEPTRIS_DIAG_NOT_ALLOWED_ANYWHERE,  kid,
        "element \"%s\" not allowed anywhere; expected %s",
                 x, expected);
        }
        /* leptris#1704 (Jing parity): the skipped element still
         * gets its attributes validated — against its OWN
         * definition — or schema-attribute constraints (align
         * enums) go invisible exactly where documents are most
         * broken. Jing reports both, position first. */
        {
            RngPattern* own_el = recovery_element_pattern(v, kid);
            if (own_el) {
                diagnose_attrs(v, own_el, kid);
            } else {
                RngDefine* own = find_define(v->g, x);
                if (own && own->body)
                    diagnose_attrs(v,
                                   dpat_new(v, RNG_ELEMENT, own->body),
                                   kid);
            }
        }
        /* Skip the offending child; position unchanged. */
    }
    if (v->r->diag_count == before && !all_text_ws(e) &&
        !content_allows_text(v, p->first_child, e, 0, 0, 0)) {
        diag(v, LEPTRIS_DIAG_CHAR_CONTENT_INVALID, e,
             "element \"%s\" contains character data but the content model allows none",
             leptris_element_name(e));
    } else if (!nullable_state(v, state)) {
        /* Jing matchEndTag: requiredElementNames() of the leftmost
         * non-nullable position - singular/plural "missing
         * required element(s)", else the expected-content set. */
        const char* req[8];
        int nr = 0;
        for (DiagCell* c = state; c; c = c->next) {
            if (nullable_item(v, c->item)) continue;
            nr = req_names(v, c->item, req, 0);
            break;
        }
        if (nr == 1) {
            diag(v, LEPTRIS_DIAG_INCOMPLETE,  e,
        "element \"%s\" incomplete; missing required "
                       "element \"%s\"", leptris_element_name(e), req[0]);
        } else if (nr > 1) {
            char list[256];
            render_quoted_list(req, nr, "and", list, sizeof(list));
            diag(v, LEPTRIS_DIAG_INCOMPLETE,  e,
        "element \"%s\" incomplete; missing required "
                       "elements %s", leptris_element_name(e), list);
        } else {
            char expected[512];
            render_expected(v, state, has_mixed, expected, sizeof(expected));
            diag(v, LEPTRIS_DIAG_INCOMPLETE,  e,
        "element \"%s\" incomplete; expected %s",
                 leptris_element_name(e), expected);
        }
    }
    v->diag_parent = parent;
}

/* Entry: the verdict pass failed — walk and report. */
static void rng_diagnose(RngVal* v, struct leptris_relaxng* rng,
                         LeptrisDocument doc) {
    LeptrisElement root = leptris_document_root(doc);
    if (!root) {
        diag(v, LEPTRIS_DIAG_INVALID,  NULL,
        "document has no root element", NULL, NULL);
        return;
    }
    RngPattern* start = rng->grammar->start;
    while (start) {
        RngPattern* d = deref(v, start);
        if (!d) break;
        if (d->kind == RNG_GROUP && d->first_child && !d->first_child->next) {
            start = d->first_child;
            continue;
        }
        start = d;
        break;
    }
    if (!start) return;
    if (start->kind == RNG_CHOICE || start->kind == RNG_ELEMENT) {
        RngPattern* match = find_element_pattern(v, start, root, 0);
        if (match) {
            diagnose_element(v, match, root);
        } else {
            DiagCell state = {{NULL}, start, NULL};
            char expected[512];
            render_expected(v, &state, 0, expected, sizeof(expected));
            diag(v, LEPTRIS_DIAG_NOT_ALLOWED_ANYWHERE, root,
                 "element \"%s\" not allowed anywhere; expected %s",
                 leptris_element_name(root), expected);
        }
        return;
    }
    /* Other shapes (ref at start was deref'd above). */
    diagnose_element(v, start, root);
}

int rng_validate_document(struct leptris_relaxng* rng, LeptrisDocument doc) {
    if (!rng || !rng->grammar || !rng->grammar->start || !doc) return 0;
    RngVal v;
    memset(&v, 0, sizeof(v));
    v.g = rng->grammar;
    v.r = rng;
    /* #878 sub-fix #3: the verdict pass is quiet (speculative
     * backtracking must not record); the diagnose pass reports. */
    v.quiet = 1;

    LeptrisElement root = leptris_document_root(doc);
    if (!root) {
        rng->error = leptris_strdup("0:0: error: document has no root "
                                    "element");
        return 0;
    }

    RngPattern* start = rng->grammar->start;
    /* Unwrap the implicit GROUP wrapper and follow REF chains. */
    while ((start->kind == RNG_GROUP && start->first_child &&
            !start->first_child->next) ||
           start->kind == RNG_REF) {
        if (start->kind == RNG_REF) {
            RngDefine* d = start->define;
            if (!d || !d->body) {
                v.quiet = 0;
                diag(&v, LEPTRIS_DIAG_INVALID, root,
                     "reference to undefined pattern '%s'",
                     start->name);
                rng->error = leptris_strdup(v.err);
                return 0;
            }
            start = d->body;
        } else {
            start = start->first_child;
        }
    }

    int ok = 0;
    if (start->kind == RNG_CHOICE) {
        /* Combined defines merge into a choice at start; every
         * element alternative gets a chance. */
        for (RngPattern* a = start->first_child; a; a = a->next) {
            RngPattern* alt = a;
            while ((alt->kind == RNG_GROUP && alt->first_child &&
                    !alt->first_child->next) ||
                   alt->kind == RNG_REF) {
                if (alt->kind == RNG_REF) {
                    RngDefine* d = alt->define;
                    if (!d || !d->body) break;
                    alt = d->body;
                } else {
                    alt = alt->first_child;
                }
            }
            if (alt->kind != RNG_ELEMENT) continue;
            if (element_ok(&v, alt, root)) {
                ok = 1;
                break;
            }
            v.failed = 0;
            v.err[0] = 0;
        }
    } else if (start->kind == RNG_ELEMENT) {
        ok = element_ok(&v, start, root);
    }

    if (!ok) {
        /* Diagnose with Jing's vocabulary (records into the
         * per-error list). */
        v.quiet = 0;
        v.failed = 0;
        v.err[0] = 0;
        rng_diagnose(&v, rng, doc);
        diag_pool_free(&v);
    }

    /* leptris_rng_error (back-compat) carries the FIRST accumulated
     * message in the "line:column: error: msg" shape — the column
     * picked by the record's kind (Jing convention). */
    if (v.r && v.r->diag_count > 0) {
        char back[512];
        LeptrisDiag* d0 = &v.r->diags[0];
        int col = leptris_diag_kind_uses_end_col(d0->kind)
                      ? d0->col_end : d0->col_start;
        snprintf(back, sizeof(back), "%d:%d: error: %s",
                 d0->line, col, d0->message);
        rng->error = leptris_strdup(back);
    } else {
        rng->error = v.failed ? leptris_strdup(v.err) : NULL;
    }
    return ok;
}
