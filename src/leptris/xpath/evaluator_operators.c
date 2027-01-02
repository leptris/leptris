/* evaluator_operators.c - XPath operator evaluation
 * Copyright (c) 2024, Ribose Inc.
 *
 * All XPath 1.0 operators: arithmetic, comparison, logical, union
 */

#include "evaluator_internal.h"
#include "functions.h"
#include "xpath_carrier.h"
#include "../leptris_internal.h"
#include "../dom/element.h"  /* For LeptrisElement structure */
#include "../dom/document_node.h"  /* document-node handle + ->doc */
#include "../dom/pi.h"       /* LeptrisPINode (PI ctor materialization) */
#include "../dom/comment.h"  /* LeptrisCommentNode (comment ctor) */
#include <math.h>
#include <ctype.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <limits.h>
#include <errno.h>
/* F&O 4.0 fn:op() operator function item helpers (defined below,
 * next to xpath_call_function_item). */
struct leptris_xpath_result* xpath_eval_op_item(XPathContext* ctx,
        const char* opname, XPathASTNode** kids, size_t nk);
/* Function-item carrier call (defined below): also used by the
 * partial-application branch of XPATH_OP_DYN_CALL (#2612 slice 13). */
struct leptris_xpath_result* xpath_call_function_item(
    XPathContext* ctx, const char* cc, char** argv, size_t argc);
/* Builtin closure dispatcher ("\x03FB" carriers, #2612 slice 26):
 * implemented beside the F&O 4.0 function registry in
 * functions_ext31.c (fn:parse-csv()'s get() function item). */
struct leptris_xpath_result* xpath_call_builtin_fn(
    XPathContext* ctx, const char* cc, char** argv, size_t argc);
/* ---- ISO 8601 dayTimeDuration value model (op:duration batch,
 * lever 6 stage-2). Durations ride the STRING lexicon; these
 * helpers give arithmetic and comparisons a typed view. Strictly
 * dayTime forms only — yearMonth ("P1Y2M") is rejected so it never
 * half-participates. */
/* yearMonthDuration / plain-duration months (Y and M components
 * only — the corpus's equality shapes are Y/M-only or zero). */
int leptris_dur_try_months(const char* s, double* out) {
    if (!s) return 0;
    const char* p = s;
    int neg = 0;
    if (*p == '-') { neg = 1; p++; }
    if (*p++ != 'P') return 0;
    double years = 0, months = 0;
    int any = 0;
    while (*p && *p != 'T') {
        char* end = NULL;
        double v = strtod(p, &end);
        if (end == p) return 0;
        if (*end == 'Y') { years = v; any = 1; }
        else if (*end == 'M') { months = v; any = 1; }
        else if (*end == 'D') { if (v != 0) return 0; }
        else return 0;
        p = end + 1;
    }
    /* zero time components are fine (P1Y12M0DT0H0M0S is pure);
     * nonzero ones make it a mixed duration, not months-comparable */
    if (*p == 'T') {
        while (*p) {
            char* end = NULL;
            double v = strtod(p, &end);
            if (end == p) return 0;
            if (v != 0) return 0;
            p = end + 1;
        }
    }
    if (!any) return 0;
    double total = years * 12 + months;
    if (neg) total = -total;
    *out = total;
    return 1;
}

int leptris_dur_try_seconds(const char* s, double* out) {
    if (!s) return 0;
    const char* p = s;
    int neg = 0;
    if (*p == '-') { neg = 1; p++; }
    if (*p++ != 'P') return 0;
    double days = 0, hours = 0, mins = 0, secs = 0;
    int any = 0, in_time = 0;
    while (*p) {
        if (*p == 'T') { in_time = 1; p++; continue; }
        char* end = NULL;
        double v = strtod(p, &end);
        if (end == p) return 0;
        char unit = *end;
        if (unit == 'Y' || unit == 'W') return 0;
        if (!in_time) {
            if (unit == 'M') return 0;        /* months: yearMonth */
            if (unit != 'D') return 0;
            days = v;
        } else {
            if (unit == 'H') hours = v;
            else if (unit == 'M') mins = v;
            else if (unit == 'S') secs = v;
            else return 0;
        }
        any = 1;
        p = end + 1;
    }
    if (!any) return 0;
    double total = days * 86400 + hours * 3600 + mins * 60 + secs;
    if (neg) total = -total;
    *out = total;
    return 1;
}

void leptris_dur_format(double secs, char* buf, size_t cap) {
    /* Defensive: out-of-range input formats as zero — the callers
     * range-check, this keeps the (long) casts below defined. */
    if (!isfinite(secs) || fabs(secs) > 8.0e22) secs = 0;
    int neg = signbit(secs);
    if (neg) secs = -secs;
    if (secs == 0) {
        snprintf(buf, cap, "%s", neg ? "-PT0S" : "PT0S");
        return;
    }
    /* long long: MSVC's long is 32-bit and the day count can
     * exceed it for guarded-but-huge durations. */
    long long days = (long long)(secs / 86400);
    double rem = secs - (double)days * 86400.0;
    long long hours = (long long)(rem / 3600);
    rem -= (double)hours * 3600.0;
    long long mins = (long long)(rem / 60);
    rem -= (double)mins * 60.0;
    char sec[32];
    if (rem == (double)(long)rem) {
        snprintf(sec, sizeof sec, "%lldS", (long long)rem);
    } else {
        long long ip = (long long)rem;
        double fr = rem - ip;
        char raw[32];
        snprintf(raw, sizeof raw, "%.9f", fr);
        char* dot = strchr(raw, '.');
        char* frac = dot + 1;
        char* last = frac + strlen(frac) - 1;
        while (last > frac && *last == '0') *last-- = '\0';
        if (*frac == '0' && frac[1] == '\0') frac = (char*)"";
        snprintf(sec, sizeof sec, "%lld.%sS", ip, frac);
    }
    char t[48] = "";
    if (hours) snprintf(t + strlen(t), sizeof t - strlen(t), "%lldH", hours);
    if (mins) snprintf(t + strlen(t), sizeof t - strlen(t), "%lldM", mins);
    /* canonical form drops a bare zero-seconds when a coarser
     * component exists ("PT1H", not "PT1H0S") */
    if (strcmp(sec, "0S") != 0 || (!hours && !mins && !days))
        strcat(t, sec);
    if (days && !hours && !mins && strcmp(sec, "0S") == 0)
        snprintf(buf, cap, "%sP%lldD", neg ? "-" : "", days);
    else if (days)
        snprintf(buf, cap, "%sP%lldDT%s", neg ? "-" : "", days, t);
    else
        snprintf(buf, cap, "%sPT%s", neg ? "-" : "", t);
}

/* Full-precision variant: the seconds field prints with %.17g so a
 * fractional value round-trips through strtod (the legacy formatter
 * above keeps %.9f for its QT3 lexical pins). */
void leptris_dur_format_precise(double secs, char* buf, size_t cap) {
    if (!isfinite(secs) || fabs(secs) > 8.0e22) secs = 0;
    int neg = signbit(secs) && secs != 0;
    double a = fabs(secs);
    long long days = (long long)floor(a / 86400.0);
    double rem = a - (double)days * 86400.0;
    long long hours = (long long)floor(rem / 3600.0);
    rem -= (double)hours * 3600.0;
    long long mins = (long long)floor(rem / 60.0);
    rem -= (double)mins * 60.0;
    char sec[48];
    if (rem == floor(rem))
        snprintf(sec, sizeof sec, "%lldS", (long long)llround(rem));
    else
        snprintf(sec, sizeof sec, "%.17gS", rem);
    char t[64] = "";
    if (hours) snprintf(t + strlen(t), sizeof t - strlen(t), "%lldH", hours);
    if (mins) snprintf(t + strlen(t), sizeof t - strlen(t), "%lldM", mins);
    if (strcmp(sec, "0S") != 0 || (!hours && !mins && !days))
        strncat(t, sec, sizeof t - strlen(t) - 1);
    if (days && !hours && !mins && strcmp(sec, "0S") == 0)
        snprintf(buf, cap, "%sP%lldD", neg ? "-" : "", days);
    else if (days)
        snprintf(buf, cap, "%sP%lldDT%s", neg ? "-" : "", days, t);
    else
        snprintf(buf, cap, "%sPT%s", neg ? "-" : "", t);
}



extern char* get_node_text(void* node);

/* functions_ext31.c — #691 source-document anchoring (#181 ctor docs). */
extern int xq_anchor_on_source(XPathContext* ctx,
                               struct leptris_document* anchored);
/* carrier-by-pointer decode (fold-left-009/016). */

/* ---- XQuery 4.0 element constructor content: an array returned by an
 * enclosed expression is flattened with array:flatten() before the
 * text/node construction (§4.7.3 Enclosed Expressions). Build the
 * markup/text contribution of one dense-array carrier ("\x03MAP" +
 * positional entries; "\x05" sequence-valued entries decoded, element
 * pointer carriers rendered as their markup). */
typedef struct {
    char* p;
    size_t len, cap;
} CtorBuf;

static void ctor_buf_add(CtorBuf* b, const char* s, size_t n) {
    if (!s || !n) return;
    if (b->len + n + 1 > b->cap) {
        size_t c = b->cap ? b->cap : 64;
        while (c < b->len + n + 1) c *= 2;
        char* g = (char*)realloc(b->p, c);
        if (!g) return;
        b->p = g;
        b->cap = c;
    }
    memcpy(b->p + b->len, s, n);
    b->len += n;
    b->p[b->len] = 0;
}

static void ctor_array_markup_into(CtorBuf* b, const char* item,
                                   int* prev_atomic);

static char* ctor_array_markup(const char* content) {
    char** mem = NULL;
    size_t mn = 0;
    if (!content || !xpath_carrier_is_array(content)) return NULL;
    if (!xpath_array_members_of(content, &mem, &mn)) return NULL;
    CtorBuf b = {0};
    int prev_atomic = 0;
    for (size_t i = 0; i < mn; i++)
        ctor_array_markup_into(&b, mem[i], &prev_atomic);
    for (size_t i = 0; i < mn; i++) free(mem[i]);
    free(mem);
    if (!b.p) return leptris_strdup("");
    return b.p;
}

static void ctor_array_markup_into(CtorBuf* b, const char* item,
                                   int* prev_atomic) {
    if (!item || !*item) return;
    if (item[0] == '\x03' && item[1] == 'P') {
        void* cn = xpath_carrier_node_of(item);
        if (cn) {
            char* m = ctor_member_markup(cn);
            if (m) {
                ctor_buf_add(b, m, strlen(m));
                free(m);
            }
            *prev_atomic = 0;
            return;
        }
    }
    if (item[0] == '\x03' && xpath_carrier_is_array(item)) {
        char* m = ctor_array_markup(item);
        if (m) {
            ctor_buf_add(b, m, strlen(m));
            free(m);
            *prev_atomic = 0;
            return;
        }
    }
    if (item[0] == '\x05') {
        char** its = NULL;
        size_t n = 0;
        if (xpath_map_seq_items(item, &its, &n)) {
            for (size_t i = 0; i < n; i++)
                ctor_array_markup_into(b, its[i], prev_atomic);
            for (size_t i = 0; i < n; i++) free(its[i]);
            free(its);
            return;
        }
    }
    /* Plain atom or typed marker: strip a leading 2-byte type mark
     * (\x03N/\x03D/\x03O/\x03F/\x03B/…) for the text contribution.
     * Adjacent atomic items join with a single space (XQuery 4.0
     * §4.7.3 enclosed-expression text-node construction). */
    const char* s = item;
    if (s[0] == '\x03' && s[1] && !xpath_carrier_is_agg(s) &&
        strncmp(s, "\x03SEQ", 4) != 0 && s[1] != 'P')
        s += 2;
    if (*prev_atomic) ctor_buf_add(b, " ", 1);
    ctor_buf_add(b, s, strlen(s));
    *prev_atomic = 1;
}

/* #181: a materialized ctor node splices its MARKUP into a
 * parent's serialized content — get_node_text would yield only its
 * string value and the element would vanish. Comment and PI nodes
 * (real nodes since the node-materializing PI/comment ctor) splice
 * their markup forms too. Other members keep the text fetch. Shared
 * with the collect-items family (functions_ext31.c). */
char* ctor_member_markup(void* node) {
    if (node && (int)XPATH_NODE_TYPE(node) ==
                    (int)LEPTRIS_NODE_TYPE_ELEMENT)
        return leptris_element_serialize((LeptrisElement)node, NULL);
    if (node && (int)XPATH_NODE_TYPE(node) ==
                    (int)LEPTRIS_NODE_TYPE_PI) {
        LeptrisPINode* p = (LeptrisPINode*)node;
        const char* t = leptris_pi_get_target(p);
        const char* d = leptris_pi_get_data(p);
        if (!t) t = "";
        if (!d) d = "";
        size_t tl = strlen(t), dl = strlen(d);
        char* out = (char*)malloc(tl + dl + 7);
        if (!out) return NULL;
        snprintf(out, tl + dl + 7, "<?%s%s%s?>", t, dl ? " " : "", d);
        return out;
    }
    if (node && (int)XPATH_NODE_TYPE(node) ==
                    (int)LEPTRIS_NODE_TYPE_COMMENT) {
        LeptrisCommentNode* c = (LeptrisCommentNode*)node;
        const char* d = leptris_comment_get_content(c);
        if (!d) d = "";
        size_t dl = strlen(d);
        char* out = (char*)malloc(dl + 8);
        if (!out) return NULL;
        snprintf(out, dl + 8, "<!--%s-->", d);
        return out;
    }
    return get_node_text(node);
}

/* Full markup of any node (document nodes concatenate their children);
 * other kinds delegate to ctor_member_markup. */
static char* ctor_tree_markup(void* node) {
    if (!node) return NULL;
    if ((int)XPATH_NODE_TYPE(node) == (int)LEPTRIS_NODE_TYPE_DOCUMENT) {
        CtorBuf b = {0};
        for (LeptrisNodeRef c = leptris_node_first_child((LeptrisNodeRef)node);
             c; c = leptris_node_next_sibling(c)) {
            char* m = ctor_member_markup(c);
            if (m) {
                ctor_buf_add(&b, m, strlen(m));
                free(m);
            }
        }
        return b.p ? b.p : leptris_strdup("");
    }
    return ctor_member_markup(node);
}

/* Emit one stored aggregate value into a lookup result nodeset:
 * sequence values expand, pointer carriers resolve to real nodes,
 * everything else becomes a synthetic text member. */
static void op_emit_lookup_buf(XPathContext* ctx, XPathNodeSet* out,
                               const char* buf) {
    (void)ctx;
    if (!out || !buf) return;
    {
        void* cn = xpath_carrier_node_of(buf);
        if (cn) {
            xpath_nodeset_add(out, (LeptrisNode*)cn);
            return;
        }
    }
    if (buf[0] == '\x05') {
        char** its = NULL;
        size_t n = 0;
        if (xpath_map_seq_items(buf, &its, &n)) {
            for (size_t i = 0; i < n; i++) {
                void* cn = xpath_carrier_node_of(its[i]);
                if (cn) {
                    xpath_nodeset_add(out, (LeptrisNode*)cn);
                } else {
                    XPathTextNode* tn =
                        xpath_synth_text(its[i] ? its[i] : "",
                                         its[i] ? strlen(its[i]) : 0);
                    if (tn) xpath_nodeset_add(out, tn);
                }
                free(its[i]);
            }
            free(its);
        }
        return;
    }
    XPathTextNode* tn = xpath_synth_text(buf, strlen(buf));
    if (tn) xpath_nodeset_add(out, tn);
}

/* ---- computed attribute constructors (static and dynamic) ---- */

/* Attribute-carrier helpers: the element-constructor evaluator
 * pre-evaluates every content item so attribute carriers and
 * attribute nodes produced by path steps alike join the start tag. */

static void attr_ctor_append(char** out, size_t* len, size_t* cap,
                             const char* s) {
    if (!s) return;
    size_t sl = strlen(s);
    while (*len + sl + 3 > *cap) {
        size_t nc = *cap ? *cap * 2 : 64;
        char* g = (char*)realloc(*out, nc);
        if (!g) return;
        *out = g;
        *cap = nc;
    }
    if (*len) (*out)[(*len)++] = ' ';
    memcpy(*out + *len, s, sl);
    *len += sl;
    (*out)[*len] = '\0';
}

/* Evaluate a computed attribute constructor (static name or the
 * "\x01DYN" dynamic-name form) into its "\x03A" name "\x01" value
 * carrier string (malloc'd), or NULL on evaluation error. */
static char* eval_attr_ctor_carrier(XPathContext* ctx, XPathASTNode* ast) {
    const char* name = ast->value ? ast->value : "";
    char dyn_name[256];
    size_t start = 0;
    if (ast->value && strcmp(ast->value, "\x01" "DYN") == 0) {
        dyn_name[0] = 0;
        if (ast->child_count >= 1) {
            struct leptris_xpath_result* nv =
                evaluate_expr(ctx, ast->children[0]);
            if (!nv) {
                if (ctx->error_code[0]) return NULL;
            } else {
                char* ns = xpath_to_string(nv);
                xpath_result_free_ctx(ctx, nv);
                if (ns) {
                    snprintf(dyn_name, sizeof dyn_name, "%s", ns);
                    free(ns);
                }
            }
        }
        if (!dyn_name[0]) {
            snprintf(ctx->error_code, sizeof(ctx->error_code), "XQDY0074");
            snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                     "attribute constructor: empty attribute name");
            return NULL;
        }
        name = dyn_name;
        start = 1;
    }
    char* val = NULL;
    size_t vlen = 0, vcap = 0;
    for (size_t i = start; i < ast->child_count; i++) {
        struct leptris_xpath_result* v =
            evaluate_expr(ctx, ast->children[i]);
        if (!v) {
            if (ctx->error_code[0]) { free(val); return NULL; }
            continue;
        }
        if (v->type == XPATH_RESULT_NODESET && v->value.nodeset_value) {
            XPathNodeSet* ns = v->value.nodeset_value;
            for (size_t k = 0; k < ns->count; k++) {
                char* t = get_node_text(ns->nodes[k]);
                attr_ctor_append(&val, &vlen, &vcap, t ? t : "");
                free(t);
            }
        } else {
            char* t = xpath_to_string(v);
            attr_ctor_append(&val, &vlen, &vcap, t ? t : "");
            free(t);
        }
        xpath_result_free_ctx(ctx, v);
    }
    if (!val) val = leptris_strdup("");
    size_t nl = strlen(name), vl = strlen(val);
    char* carrier = (char*)malloc(nl + vl + 4);
    if (!carrier) { free(val); return NULL; }
    carrier[0] = '\x03';
    carrier[1] = 'A';
    memcpy(carrier + 2, name, nl);
    carrier[2 + nl] = '\x01';
    memcpy(carrier + 3 + nl, val, vl + 1);
    free(val);
    return carrier;
}

/* Split an attribute carrier into name and value (malloc'd). */
static int attr_carrier_split(const char* s, char** name, char** value) {
    *name = NULL;
    *value = NULL;
    if (!s || s[0] != '\x03' || s[1] != 'A') return 0;
    const char* sep = strchr(s + 2, '\x01');
    if (!sep) return 0;
    size_t nl = (size_t)(sep - (s + 2));
    *name = (char*)malloc(nl + 1);
    if (!*name) return 0;
    memcpy(*name, s + 2, nl);
    (*name)[nl] = '\0';
    *value = leptris_strdup(sep + 1);
    return *value != NULL;
}

static void element_attr_append(char** buf, size_t* len, size_t* cap,
                                const char* name, const char* value) {
    size_t need = *len + strlen(name) + strlen(value) * 6 + 8;
    while (need + 1 > *cap) {
        size_t nc = *cap * 2;
        char* g = (char*)realloc(*buf, nc);
        if (!g) return;
        *buf = g;
        *cap = nc;
    }
    char* b = *buf;
    size_t l = *len;
    b[l++] = ' ';
    size_t nl = strlen(name);
    memcpy(b + l, name, nl);
    l += nl;
    b[l++] = '=';
    b[l++] = '"';
    for (const char* q = value; *q; q++) {
        if (*q == '&') { memcpy(b + l, "&amp;", 5); l += 5; }
        else if (*q == '<') { memcpy(b + l, "&lt;", 4); l += 4; }
        else if (*q == '"') { memcpy(b + l, "&quot;", 6); l += 6; }
        else b[l++] = *q;
    }
    b[l++] = '"';
    b[l] = '\0';
    *len = l;
}

/* ============================================================================
 * Operator Evaluation
 * ============================================================================ */

/* Synthetic sequence member (XSLT 3.0): a text node carrying one
 * member's string form. Freed via the nodeset's
 * owns_synthetic_text. */
XPathTextNode* xpath_synth_text(const char* content, size_t len) {
    XPathTextNode* tn = (XPathTextNode*)calloc(1, sizeof(*tn));
    if (!tn) return NULL;
    char* copy = (char*)malloc(len + 1);
    if (!copy) { free(tn); return NULL; }
    memcpy(copy, content, len);
    copy[len] = 0;
    tn->node_type = LEPTRIS_NODE_TEXT;
    tn->refs = 1;   /* the nodeset it is added to holds the first ref */
    tn->content = copy;
    return tn;
}
#define synth_text xpath_synth_text

/* Bind a FLWOR `count $c` clause variable (#2612 slice 24): the
 * 1-based position as a numeric-marked synthetic item (the same
 * carrier as the `at` positional variable). */
static void xp40_bind_count_var(XPathContext* ctx, const char* name,
                                size_t pos) {
    char nb[24];
    int nl = snprintf(nb, sizeof(nb), "\x03N%zu", pos);
    XPathNodeSet* pone = xpath_nodeset_new_ctx(ctx);
    if (!pone) return;
    pone->owns_synthetic_text = 1;
    XPathTextNode* ptn = synth_text(nb, (size_t)nl);
    if (ptn) xpath_nodeset_add(pone, ptn);
    XPathVariable* cvar = xpath_variable_set_add(
        ctx->variable_set, name, XPATH_VAR_TYPE_NODE_SET);
    if (cvar) xpath_variable_set_nodeset(cvar, pone);
    else xpath_nodeset_free_ctx(ctx, pone);
}

static void xp40_unbind_count_vars(XPathContext* ctx,
                                   const char* const* names, size_t n) {
    for (size_t i = 0; i < n; i++)
        xpath_variable_set_remove(ctx->variable_set, names[i]);
}

/* #2475: append one owned synthetic-text member to the sequence
 * under construction. When `out` is a copy-on-write tail (a shared
 * block that already owns synthetic text — the xsl:iterate carried
 * param), the member rides the tail claim (O(1) amortized: written
 * in place until the block's capacity doubles). A shared block that
 * does not own synthetic text is materialized into a private array
 * first so the flag invariant holds; a private set just takes the
 * flag and appends as before. */
/* The owns_synthetic_text flag asserts a fact about EVERY kind-8
 * (LEPTRIS_NODE_TEXT) member: the set owns it. Before an owned
 * synthetic scalar joins a set that still holds BORROWED kind-8
 * members (`.` / variable bindings returned as borrowed nodesets),
 * clone those borrowed members into private synthetic nodes and set
 * the flag — otherwise freeing the set parks members owned by the
 * source nodeset (`(1,2,3) ! (., 9)` lost the `.` items; generate-13).
 * Real DOM nodes and attributes are untouched (dispose skips them
 * unless the matching attribute/namespace flag is set). */
static int seq_out_claim_synthetics(XPathNodeSet* out) {
    if (!out || out->owns_synthetic_text) return 1;
    if (out->count == 0) return 1;
    if (out->share && !xpath_nodeset_unshare(out)) return 0;
    for (size_t i = 0; i < out->count; i++) {
        void* n = out->nodes[i];
        if (!n || (int)XPATH_NODE_TYPE(n) != (int)LEPTRIS_NODE_TEXT)
            continue;
        XPathTextNode* tn = (XPathTextNode*)n;
        const char* c = tn->content;
        XPathTextNode* cn =
            xpath_synth_text(c ? c : "", c ? strlen(c) : 0);
        if (!cn) return 0;
        out->nodes[i] = cn;
    }
    out->owns_synthetic_text = 1;
    return 1;
}

static void seq_out_add_text(XPathNodeSet* out, XPathTextNode* tn) {
    if (!out || !tn) return;
    if (out->share) {
        if (out->owns_synthetic_text) {
            xpath_nodeset_append_tail(out, tn);
            return;
        }
        if (!xpath_nodeset_unshare(out)) return;
    }
    if (!out->owns_synthetic_text && out->count > 0) {
        if (!seq_out_claim_synthetics(out)) return;
    }
    xpath_nodeset_add(out, tn);
    out->owns_synthetic_text = 1;
}

/* xs:QName-typed scalar result (fn:QName / xs:QName constructor). */
static int op40_is_qname_result(const struct leptris_xpath_result* r) {
    return r && r->type == XPATH_RESULT_STRING && r->atomic_type &&
           strcmp(r->atomic_type, "xs:QName") == 0;
}

/* True when an arithmetic operand is an array/map item (function
 * items, not numbers): `[1,2,3] + 1` is a TYPE ERROR (XPTY0004), not
 * NaN (for-member-010). */
static int op_operand_is_agg(struct leptris_xpath_result* r) {
    if (!r || r->type != XPATH_RESULT_NODESET || !r->value.nodeset_value)
        return 0;
    XPathNodeSet* ns = r->value.nodeset_value;
    if (ns->count != 1) return 0;
    void* nd = ns->nodes[0];
    if (!nd || (int)XPATH_NODE_TYPE(nd) != (int)LEPTRIS_NODE_TEXT)
        return 0;
    const char* c = ((XPathTextNode*)nd)->content;
    return c && xpath_carrier_is_agg(c);
}

/* functions_ext31.c — shared value-level map builder (08). */
void* xpath_map_builder_new(void);
void xpath_map_builder_add(void* b, const char* k, const char* v);
struct leptris_xpath_result* xpath_map_builder_finish(void* b);
/* Array carrier builder (#2612 slice 17): "\x03LST" magic. */
void* xpath_array_builder_new(void);
void xpath_array_builder_add(void* b, const char* k, const char* v);
struct leptris_xpath_result* xpath_array_builder_finish(void* b);
extern char* xpath_map_encode_value(struct leptris_xpath_result* vr);
extern char* xpath_array_encode_value(struct leptris_xpath_result* vr);
char* xpath_map_lookup_result(struct leptris_xpath_result* r,
                              const char* key);

/* Escape aggregate entry separators for a value nested inside another
 * aggregate entry (#2612 slice 17): byte-stuffing ESC \x0E (see
 * xpath_carrier.h). */
static char* xo_escape_agg_value(const char* raw) {
    if (!raw) return leptris_strdup("");
    if (!xpath_agg_needs_escape(raw))
        return leptris_strdup(raw);
    size_t n = strlen(raw);
    char* out = (char*)malloc(2 * n + 1);
    if (!out) return leptris_strdup("");
    size_t w = 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)raw[i];
        if (xpath_agg_is_special(c)) {
            out[w++] = XPATH_AGG_ESC;
            out[w++] = xpath_agg_esc_code(c);
        } else {
            out[w++] = (char)c;
        }
    }
    out[w] = '\0';
    return out;
}

/* Full-lifetime copy of a nodeset: pointers are shared for document
 * nodes, but synthetic text members are DEEP-copied when the source
 * owns them — the copy outlives the source's storage (let bindings
 * are unwound while results referencing them still live). */
/* Canonical lexical body for a NUMBER result: exact decimal lexicals
 * are canonicalized (negative zero and trailing fraction zeros
 * dropped), and a decimal value of zero never spells "-0" (IEEE -0 is
 * only meaningful for float/double). Other numbers follow the XQuery
 * shortest-round-trip spelling when the context asks for it. */
static char* xq_scalar_number_lexical(
    XPathContext* ctx, const struct leptris_xpath_result* item) {
    if (item->decimal_lex) {
        char* c = xpath_decimal_canonical(item->decimal_lex,
                                          strlen(item->decimal_lex));
        if (c) return c;
        return leptris_strdup(item->decimal_lex);
    }
    if (item->type == XPATH_RESULT_NUMBER && item->atomic_type &&
        strcmp(item->atomic_type, "xs:decimal") == 0) {
        if (item->value.number_value == 0.0)
            return leptris_strdup("0");
        if (ctx && ctx->xquery_spelling)
            return xpath_number_to_string_xq_typed(
                item->value.number_value, 0);
        return xpath_number_to_string(item->value.number_value);
    }
    if (ctx && ctx->xquery_spelling &&
        item->type == XPATH_RESULT_NUMBER && !item->is_int)
        return xpath_number_to_string_xq_typed(
            item->value.number_value,
            item->atomic_type &&
                strcmp(item->atomic_type, "xs:float") == 0);
    return xpath_to_string((struct leptris_xpath_result*)item);
}

/* Synthetic-text content for one scalar per-item result in a map /
 * fn-step (XPATH_OP_MAP, E/fn()): typed atoms keep their \x03<mark>
 * family (numeric N/D/O/F, boolean B, duration/QName/binary/calendar
 * marks). A QName becomes a dual carrier "\x03Z<lexical>\x1A<canonical>"
 * so display/string consumers see the lexical name while value
 * comparison and map keys compare the canonical {uri}local expanded
 * name (#2612 slice 30). */
static char* xpath_marked_scalar_content(
    XPathContext* ctx, struct leptris_xpath_result* item) {
    if (!item) return leptris_strdup("");
    if (item->type == XPATH_RESULT_STRING && item->atomic_type &&
        strcmp(item->atomic_type, "xs:QName") == 0) {
        const char* lex =
            item->value.string_value ? item->value.string_value : "";
        const char* canon = item->decimal_lex ? item->decimal_lex : lex;
        size_t ll = strlen(lex), cl = strlen(canon);
        char* out = (char*)malloc(ll + cl + 4);
        if (!out) return NULL;
        out[0] = '\x03';
        out[1] = 'Z';
        memcpy(out + 2, lex, ll);
        out[2 + ll] = '\x1A';
        memcpy(out + 3 + ll, canon, cl + 1);
        return out;
    }
    char mark = 0;
    if (item->type == XPATH_RESULT_NUMBER) {
        const char* at = item->atomic_type;
        mark = (at && strcmp(at, "xs:float") == 0)   ? 'F'
             : (at && strcmp(at, "xs:decimal") == 0) ? 'D'
             : (at && strcmp(at, "xs:double") == 0)  ? 'O' : 'N';
    } else if (item->type == XPATH_RESULT_BOOLEAN) {
        mark = 'B';
    } else if (item->type == XPATH_RESULT_STRING && item->atomic_type &&
               strcmp(item->atomic_type, "xs:string") != 0 &&
               strcmp(item->atomic_type, "xs:anyURI") != 0) {
        mark = xpath_atomic_mark_for_type(item->atomic_type);
    }
    char* body = NULL;
    if (item->type == XPATH_RESULT_BOOLEAN)
        /* shared short boolean carrier payload */
        body = leptris_strdup(item->value.boolean_value ? "t" : "f");
    else if (item->type == XPATH_RESULT_NUMBER)
        body = xq_scalar_number_lexical(ctx, item);
    else
        body = xpath_to_string(item);
    if (!body) body = leptris_strdup("");
    if (!mark) return body;
    size_t bl = strlen(body);
    char* out = (char*)malloc(bl + 3);
    if (!out) { free(body); return NULL; }
    out[0] = '\x03';
    out[1] = mark;
    memcpy(out + 2, body, bl + 1);
    free(body);
    return out;
}

/* Apply a zero/one-arg fn per nodeset member (`E/fn()` steps);
 * returns an owned synthetic-text sequence. Shared by the MAP
 * operator and the PATH_EXPR fn-step continuation. */
XPathNodeSet* xpath_map_fn_over(XPathContext* ctx, XPathNodeSet* ns,
                                XPathASTNode* fc) {
    XPathNodeSet* out = xpath_nodeset_new_ctx(ctx);
    if (!out) return NULL;
    out->owns_synthetic_text = 1;
    out->is_sequence = 1;
    size_t n = ns ? ns->count : 0;
    struct leptris_element* saved_node = ctx->context_node;
    size_t saved_pos = ctx->context_position;
    size_t saved_size = ctx->context_size;
    for (size_t i = 0; i < n; i++) {
        ctx->context_node = (struct leptris_element*)ns->nodes[i];
        ctx->context_position = i + 1;
        ctx->context_size = n;
        struct leptris_xpath_result* item =
            evaluate_expr(ctx, fc);
        if (!item) {
            ctx->context_node = saved_node;
            ctx->context_position = saved_pos;
            ctx->context_size = saved_size;
            xpath_nodeset_free_ctx(ctx,out);
            return NULL;
        }
        char* piece = xpath_marked_scalar_content(ctx, item);
        xpath_result_free_ctx(ctx,item);
        XPathTextNode* tn =
            synth_text(piece ? piece : "", piece ? strlen(piece) : 0);
        free(piece);
        if (tn) xpath_nodeset_add(out, tn);
    }
    ctx->context_node = saved_node;
    ctx->context_position = saved_pos;
    ctx->context_size = saved_size;
    return out;
}

XPathNodeSet* xpath_map_items_over(XPathContext* ctx, XPathNodeSet* ns,
                                   XPathASTNode* expr) {
    XPathNodeSet* out = xpath_nodeset_new_ctx(ctx);
    if (!out) return NULL;
    /* The owns flags assert facts about EVERY member of the kind —
     * this loop appends raw document nodes (the nodeset branch), so
     * the text flag moves to the synth-append branch below. An
     * eager flag over mixed members made apply_predicates' dispose
     * free document-owned text nodes (hardening C1, nightly
     * 44085294402). */
    size_t n = ns ? ns->count : 0;
    struct leptris_element* saved_node = ctx->context_node;
    size_t saved_pos = ctx->context_position;
    size_t saved_size = ctx->context_size;
    /* 4.0: a per-item focus replaces any outer sequence context
     * value (a simple map inside a pipeline RHS: `(1,2) -> . ! (…*2)`). */
    void* saved_cv = ctx->context_value;
    ctx->context_value = NULL;
    for (size_t i = 0; i < n; i++) {
        ctx->context_node = (struct leptris_element*)ns->nodes[i];
        ctx->context_position = i + 1;
        ctx->context_size = n;
        struct leptris_xpath_result* item =
            evaluate_expr(ctx, expr);
        if (!item) {
            ctx->context_node = saved_node;
            ctx->context_position = saved_pos;
            ctx->context_size = saved_size;
            ctx->context_value = saved_cv;
            xpath_nodeset_free_ctx(ctx,out);
            return NULL;
        }
        if (item->type == XPATH_RESULT_NODESET &&
            item->value.nodeset_value) {
            /* Nodes stay nodes: the mapped sequence appends ALL
             * members in order (simple-map semantics — the fn-step
             * string map keeps its own mapper). */
            XPathNodeSet* is = item->value.nodeset_value;
            /* #2475: an item copied from a variable binding can share
             * its copy-on-write item array — detach before the flags
             * (and their member refs) move to `out`. */
            if (is->share) xpath_nodeset_unshare(is);
            for (size_t m = 0; m < is->count; m++) {
                void* mem = is->nodes[m];
                /* A member that IS the input context item itself
                 * (`.` / identity-style passthrough, not owned by the
                 * item result): clone synthetic items so the mapped
                 * sequence outlives the input nodeset. */
                if (mem && !is->owns_synthetic_text &&
                    (int)XPATH_NODE_TYPE(mem) ==
                        (int)LEPTRIS_NODE_TEXT) {
                    int in_input = 0;
                    for (size_t q = 0; q < n; q++)
                        if (ns && ns->nodes[q] == mem) {
                            in_input = 1;
                            break;
                        }
                    if (in_input) {
                        const char* cc =
                            ((XPathTextNode*)mem)->content;
                        XPathTextNode* cn = synth_text(
                            cc ? cc : "", cc ? strlen(cc) : 0);
                        if (cn) {
                            xpath_nodeset_add(out, cn);
                            out->owns_synthetic_text = 1;
                            continue;
                        }
                    }
                }
                xpath_nodeset_add(out, mem);
            }
            /* Members the item result OWNS transfer to `out`:
             * freeing the item disposes owned members, which
             * would leave `out` referencing freed nodes. */
            if (is->owns_synthetic_text) out->owns_synthetic_text = 1;
            if (is->owns_attributes) out->owns_attributes = 1;
            if (is->owns_namespaces) out->owns_namespaces = 1;
            is->owns_synthetic_text = 0;
            is->owns_attributes = 0;
            is->owns_namespaces = 0;
        } else {
            char* piece = xpath_marked_scalar_content(ctx, item);
            XPathTextNode* tn =
                synth_text(piece ? piece : "", piece ? strlen(piece) : 0);
            free(piece);
            if (tn) {
                xpath_nodeset_add(out, tn);
                out->owns_synthetic_text = 1;
            }
        }
        xpath_result_free_ctx(ctx,item);
    }
    ctx->context_node = saved_node;
    ctx->context_position = saved_pos;
    ctx->context_size = saved_size;
    ctx->context_value = saved_cv;
    return out;
}

XPathNodeSet* xpath_nodeset_deep_copy(const XPathNodeSet* src) {
    if (!src) return NULL;
    /* #2475: copy-on-write item array. A heap-backed set that owns
     * only (refcounted) synthetic text or document members hands the
     * array to the copy in O(1): the block refcount goes up and the
     * first mutating add/filter/sort unshares (xpath_nodeset_unshare)
     * before writing. One block is the SINGLE owner of the members'
     * references regardless of how many sets share it — owned
     * synthetic text refs are not bumped here (the #2460 per-member
     * bump cost O(count) per copy). Sets that own attributes or
     * namespaces keep the per-member cloning path below (those kinds
     * have no member refcount), and an inline array lives inside the
     * source struct so it is copied member-wise. */
    if (!src->owns_attributes && !src->owns_namespaces &&
        src->nodes && src->nodes != src->inline_data) {
        XPathNodeSet* dst = xpath_nodeset_new();
        if (!dst) return NULL;
        XPathNodeSetShare* sh = src->share;
        if (!sh) {
            sh = (XPathNodeSetShare*)LEPTRIS_ALLOC(XPathNodeSetShare);
            if (!sh) {
                xpath_nodeset_free(dst);
                return NULL;
            }
            sh->refs = 1;
            sh->used = (uint32_t)src->count;
            sh->capacity = src->capacity;
            sh->owns_synthetic_text = src->owns_synthetic_text;
            sh->items = src->nodes;
            /* Attaching the block is a caching detail that does not
             * change the source's observable value. */
            ((XPathNodeSet*)src)->share = sh;
        }
        sh->refs++;
        dst->nodes = src->nodes;
        dst->count = src->count;
        dst->capacity = src->capacity;
        dst->share = sh;
        dst->owns_attributes = src->owns_attributes;
        dst->owns_namespaces = src->owns_namespaces;
        dst->owns_synthetic_text = src->owns_synthetic_text;
        return dst;
    }
    XPathNodeSet* dst = xpath_nodeset_new_with_capacity(src->count);
    if (!dst) return NULL;
    if (src->owns_attributes || src->owns_namespaces) {
        /* Owned attribute/namespace members are CLONED, not
         * shared: the copy can outlive the source (XQuery LET
         * bindings outlive the path result that produced them —
         * sharing left dangling attribute nodes, QT3 group-by
         * keys came out empty). Document nodes stay shared. */
        dst->owns_attributes = src->owns_attributes;
        dst->owns_namespaces = src->owns_namespaces;
        dst->owns_synthetic_text = src->owns_synthetic_text;
        for (size_t i = 0; i < src->count; i++) {
            void* n = src->nodes[i];
            if (!n) continue;
            int ty = XPATH_NODE_TYPE(n);
            if (ty == LEPTRIS_NODE_ATTRIBUTE) {
                LeptrisAttributeNode* a = (LeptrisAttributeNode*)n;
                LeptrisAttributeNode* c =
                    LEPTRIS_ALLOC(LeptrisAttributeNode);
                if (!c) continue;
                memset(c, 0, sizeof(*c));
                c->node_type = LEPTRIS_NODE_ATTRIBUTE;
                c->name = a->name ? leptris_strdup(a->name) : NULL;
                c->value = a->value ? leptris_strdup(a->value) : NULL;
                c->namespace_uri = a->namespace_uri
                                       ? leptris_strdup(a->namespace_uri)
                                       : NULL;
                c->owner = a->owner;
                xpath_nodeset_add(dst, c);
            } else if (ty == LEPTRIS_NODE_NAMESPACE) {
                LeptrisNamespaceNode* ns = (LeptrisNamespaceNode*)n;
                LeptrisNamespaceNode* c =
                    LEPTRIS_ALLOC(LeptrisNamespaceNode);
                if (!c) continue;
                memset(c, 0, sizeof(*c));
                c->node_type = LEPTRIS_NODE_NAMESPACE;
                c->prefix = ns->prefix ? leptris_strdup(ns->prefix)
                                       : NULL;
                c->uri = ns->uri ? leptris_strdup(ns->uri) : NULL;
                c->owner = ns->owner;
                xpath_nodeset_add(dst, c);
            } else if (ty == LEPTRIS_NODE_TEXT &&
                       src->owns_synthetic_text) {
                const char* cc = ((XPathTextNode*)n)->content;
                XPathTextNode* tn =
                    xpath_synth_text(cc ? cc : "", cc ? strlen(cc) : 0);
                if (tn) xpath_nodeset_add(dst, tn);
            } else {
                xpath_nodeset_add(dst, n);
            }
        }
        return dst;
    }
    if (!src->owns_synthetic_text) {
        for (size_t i = 0; i < src->count; i++)
            xpath_nodeset_add(dst, src->nodes[i]);
        return dst;
    }
    dst->owns_synthetic_text = 1;
    for (size_t i = 0; i < src->count; i++) {
        void* n = src->nodes[i];
        if (n && XPATH_NODE_TYPE(n) == LEPTRIS_NODE_TEXT) {
            XPathTextNode* st = (XPathTextNode*)n;
            if (st->refs > 0) {
                /* #2460: a refcounted member is SHARED, not cloned.
                 * The clone this replaces cost one 24-byte node plus
                 * one string copy per member, on every copy of every
                 * sequence — an xsl:iterate that threads a growing
                 * xs:string* param paid O(n^2) of them (10000 records
                 * = ~150M allocations, 8.8 s for a transform whose
                 * for-each twin runs in 23 ms). The node parks only
                 * when its last holder disposes it, so the copy
                 * outlives the source exactly as the clone did. */
                st->refs++;
                xpath_nodeset_add(dst, n);
                continue;
            }
            /* RAW content copy — the \x03N numeric marker is part
             * of the internal value (get_node_text strips it for
             * public string consumers; deep copies must not). */
            const char* c = st->content;
            XPathTextNode* tn =
                xpath_synth_text(c ? c : "", c ? strlen(c) : 0);
            if (tn) xpath_nodeset_add(dst, tn);
        } else {
            xpath_nodeset_add(dst, n);
        }
    }
    return dst;
}

/* Parse an xs:time lexical (hh:mm:ss[.fff][Z|(+|-)hh:mm]) into
 * timezone-normalized seconds. *cycle is the value mod 86400
 * (op:time-equal compares the cyclic value space); *linear is the
 * unbounded normalized value, where a tz-bearing time can land on
 * the previous UTC day (op:time-less-than, cbcl-distinct-values-007).
 * A timezone-less time uses UTC. Either out param may be NULL.
 * Returns 0 when s is not a pure time lexical. */
int leptris_time_norm_seconds(const char* s, double* cycle,
                              double* linear) {
    if (!s || s[0] < '0' || s[0] > '9') return 0;
    char* end;
    long hh = strtol(s, &end, 10);
    if (end == s || *end != ':' || hh < 0 || hh > 24) return 0;
    const char* p = end + 1;
    if (p[0] < '0' || p[0] > '9' || p[1] < '0' || p[1] > '9' ||
        p[2] != ':')
        return 0;
    long mm = (p[0] - '0') * 10 + (p[1] - '0');
    if (mm > 59) return 0;
    p += 3;
    if (p[0] < '0' || p[0] > '9' || p[1] < '0' || p[1] > '9') return 0;
    long ss = (p[0] - '0') * 10 + (p[1] - '0');
    if (ss > 60) return 0;
    p += 2;
    double secs = (hh % 24) * 3600.0 + mm * 60.0 + ss;
    if (*p == '.') {
        char* fend;
        double frac = strtod(p, &fend);
        if (fend == p) return 0;
        secs += frac;
        p = fend;
    }
    double off = 0;
    if (*p == 'Z') {
        p++;
    } else if (*p == '+' || *p == '-') {
        int sign = (*p == '-') ? -1 : 1;
        p++;
        if (p[0] < '0' || p[0] > '9' || p[1] < '0' || p[1] > '9' ||
            p[2] != ':' || p[3] < '0' || p[3] > '9' || p[4] < '0' ||
            p[4] > '9')
            return 0;
        long oh = (p[0] - '0') * 10 + (p[1] - '0');
        long om = (p[3] - '0') * 10 + (p[4] - '0');
        if (oh > 14 || om > 59) return 0;
        off = sign * (oh * 3600.0 + om * 60.0);
        p += 5;
    }
    if (*p) return 0;
    double v = secs - off;
    if (linear) *linear = v;
    if (cycle) {
        v = fmod(v, 86400.0);
        if (v < 0) v += 86400.0;
        *cycle = v;
    }
    return 1;
}

/* §3.4 relational compare over a double pair. */

/* Exact decimal-string comparison for two xs:decimal operands (F&O
 * 3.0: decimal-vs-decimal compares the exact mathematical values —
 * the double carrier cannot hold 30 significant digits). Returns
 * -1/0/1. Falls back to strtod when either string uses exponent
 * form. */
static int xq_dec_str_cmp(const char* a, const char* b) {
    if (!a || !b) return 0;
    /* exponent form: best-effort double compare */
    if (strchr(a, 'e') || strchr(a, 'E') ||
        strchr(b, 'e') || strchr(b, 'E')) {
        double da = strtod(a, NULL), db = strtod(b, NULL);
        return da < db ? -1 : da > db ? 1 : 0;
    }
    int sa = (a[0] == '-'), sb = (b[0] == '-');
    const char* pa = a + sa;
    const char* pb = b + sb;
    const char* ia = pa;
    const char* fa = strchr(pa, '.');
    size_t ila = fa ? (size_t)(fa - pa) : strlen(pa);
    const char* ib = pb;
    const char* fb = strchr(pb, '.');
    size_t ilb = fb ? (size_t)(fb - pb) : strlen(pb);
    /* strip leading zeros for the integer-length compare */
    while (*ia == '0' && (size_t)(ia - pa) < ila - 1 && ila > 1) { ia++; ila--; }
    while (*ib == '0' && (size_t)(ib - pb) < ilb - 1 && ilb > 1) { ib++; ilb--; }
    while (ila > 1 && ia[0] == '0') { ia++; ila--; }
    while (ilb > 1 && ib[0] == '0') { ib++; ilb--; }
    /* zero handling: all-zero magnitudes are equal regardless of sign */
    int za = 1, zb = 1;
    for (const char* q = ia; q < pa + ila + (fa ? 0 : 0); q++) {}
    for (const char* q = ia; *q && (*q != '.' ); q++)
        if (*q != '0') za = 0;
    if (fa) for (const char* q = fa + 1; *q; q++) if (*q != '0') za = 0;
    for (const char* q = ib; *q && (*q != '.'); q++)
        if (*q != '0') zb = 0;
    if (fb) for (const char* q = fb + 1; *q; q++) if (*q != '0') zb = 0;
    if (za && zb) return 0;
    if (sa != sb) return sa ? -1 : 1;
    int mag = 0;
    if (ila != ilb) mag = ila < ilb ? -1 : 1;
    else {
        int c = strncmp(ia, ib, ila);
        if (c) mag = c < 0 ? -1 : 1;
        else {
            const char* q1 = fa ? fa + 1 : "";
            const char* q2 = fb ? fb + 1 : "";
            while (*q1 || *q2) {
                char c1 = *q1 ? *q1 : '0';
                char c2 = *q2 ? *q2 : '0';
                if (c1 != c2) { mag = c1 < c2 ? -1 : 1; break; }
                if (*q1) q1++;
                if (*q2) q2++;
            }
        }
    }
    return sa ? -mag : mag;
}


/* eq-based atomic comparison over raw item strings: both-marked
 * compares numerically; both-plain compares by codepoint; number
 * vs string is false. nan_equal: distinct-values dedups NaN with
 * itself (F&O 3.1), fn:index-of's eq never matches it. 'F' markers
 * carry xs:float members (float32-exact values). F&O numeric
 * promotion: float vs decimal converts the decimal DOWN to float;
 * float vs double promotes the float UP (the double side is never
 * demoted — Bugzilla 5183). */
/* ---- XSD lexical validators for castable (cbcl-distinct-values-002:
 * each cast branch fires only when the lexical is legal for the
 * target type). ---- */
static int xq_valid_tz_opt(const char** pp) {
    const char* p = *pp;
    if (*p == 'Z') { *pp = p + 1; return 1; }
    if (*p == '+' || *p == '-') {
        const char* q = p + 1;
        if (q[0] < '0' || q[0] > '9' || q[1] < '0' || q[1] > '9' ||
            q[2] != ':' || q[3] < '0' || q[3] > '9' || q[4] < '0' ||
            q[4] > '9')
            return 0;
        if ((q[0] - '0') * 10 + (q[1] - '0') > 14) return 0;
        if ((q[3] - '0') * 10 + (q[4] - '0') > 59) return 0;
        *pp = q + 5;
        return 1;
    }
    return 1;   /* tz absent is fine */
}
static int xq_valid_date_part(const char** pp) {
    /* YYYY-MM-DD (year may carry a leading minus) */
    const char* p = *pp;
    if (*p == '-') p++;
    for (int i = 0; i < 4; i++)
        if (p[i] < '0' || p[i] > '9') return 0;
    p += 4;
    if (*p != '-') return 0;
    p++;
    if (p[0] < '0' || p[0] > '1' || p[1] < '0' || p[1] > '9') return 0;
    int mo = (p[0] - '0') * 10 + (p[1] - '0');
    if (mo < 1 || mo > 12) return 0;
    p += 2;
    if (*p != '-') return 0;
    p++;
    if (p[0] < '0' || p[0] > '3' || p[1] < '0' || p[1] > '9') return 0;
    int dy = (p[0] - '0') * 10 + (p[1] - '0');
    if (dy < 1 || dy > 31) return 0;
    *pp = p + 2;
    return 1;
}
static int xq_valid_gyear(const char* s) {
    const char* p = s;
    if (*p == '-') p++;
    int nd = 0;
    while (p[nd] >= '0' && p[nd] <= '9') nd++;
    if (nd != 4) return 0;
    p += nd;
    return xq_valid_tz_opt(&p) && *p == '\0';
}
static int xq_valid_gyearmonth(const char* s) {
    const char* p = s;
    if (*p == '-') p++;
    for (int i = 0; i < 4; i++)
        if (p[i] < '0' || p[i] > '9') return 0;
    p += 4;
    if (*p != '-') return 0;
    p++;
    if (p[0] < '0' || p[0] > '1' || p[1] < '0' || p[1] > '9') return 0;
    int mo = (p[0] - '0') * 10 + (p[1] - '0');
    if (mo < 1 || mo > 12) return 0;
    p += 2;
    return xq_valid_tz_opt(&p) && *p == '\0';
}
static int xq_valid_gmonthday(const char* s) {
    const char* p = s;
    if (p[0] != '-' || p[1] != '-') return 0;
    p += 2;
    if (p[0] < '0' || p[0] > '1' || p[1] < '0' || p[1] > '9') return 0;
    int mo = (p[0] - '0') * 10 + (p[1] - '0');
    if (mo < 1 || mo > 12) return 0;
    p += 2;
    if (*p != '-') return 0;
    p++;
    if (p[0] < '0' || p[0] > '3' || p[1] < '0' || p[1] > '9') return 0;
    int dy = (p[0] - '0') * 10 + (p[1] - '0');
    if (dy < 1 || dy > 31) return 0;
    p += 2;
    return xq_valid_tz_opt(&p) && *p == '\0';
}
static int xq_valid_gday(const char* s) {
    const char* p = s;
    if (p[0] != '-' || p[1] != '-' || p[2] != '-') return 0;
    p += 3;
    if (p[0] < '0' || p[0] > '3' || p[1] < '0' || p[1] > '9') return 0;
    int dy = (p[0] - '0') * 10 + (p[1] - '0');
    if (dy < 1 || dy > 31) return 0;
    p += 2;
    return xq_valid_tz_opt(&p) && *p == '\0';
}
static int xq_valid_gmonth(const char* s) {
    const char* p = s;
    if (p[0] != '-' || p[1] != '-') return 0;
    p += 2;
    if (p[0] < '0' || p[0] > '1' || p[1] < '0' || p[1] > '9') return 0;
    int mo = (p[0] - '0') * 10 + (p[1] - '0');
    if (mo < 1 || mo > 12) return 0;
    p += 2;
    return xq_valid_tz_opt(&p) && *p == '\0';
}
static int xq_valid_hex(const char* s) {
    size_t n = strlen(s);
    if (!n || (n % 2)) return 0;
    for (size_t i = 0; i < n; i++)
        if (!isxdigit((unsigned char)s[i])) return 0;
    return 1;
}
static int xq_valid_base64(const char* s) {
    size_t n = strlen(s);
    if (!n || (n % 4)) return 0;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        int ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                 (c >= '0' && c <= '9') || c == '+' || c == '/';
        if (!ok && c == '=')
            ok = (i + 1 == n) || (i + 2 == n);
        if (!ok) return 0;
    }
    return 1;
}
static int xq_valid_date(const char* s) {
    const char* p = s;
    if (!xq_valid_date_part(&p)) return 0;
    return xq_valid_tz_opt(&p) && *p == '\0';
}
static int xq_valid_datetime(const char* s) {
    const char* p = s;
    if (!xq_valid_date_part(&p)) return 0;
    if (*p != 'T') return 0;
    double c, l;
    return leptris_time_norm_seconds(p + 1, &c, &l) ? 1 : 0;
}

/* #2206: the XML Schema builtin datatype LOCAL names. An unprefixed
 * SequenceType name with NO default namespace in force (`castable
 * as double`, moxml#585's assertion spelling) resolves to none of
 * the evaluator's typed branches unless the name qualifies into the
 * XML Schema namespace — this is the qualification gate. Names
 * outside the table keep the permissive path (a schema-scope type
 * the engine cannot assess is never a rejection). */
static int builtin_local_name(const char* b) {
    static const char* const names[] = {
        "string",         "normalizedString", "token",
        "language",       "Name",             "NCName",
        "ID",             "IDREF",            "IDREFS",
        "ENTITY",         "ENTITIES",         "NMTOKEN",
        "NMTOKENS",       "boolean",          "float",
        "double",         "decimal",          "duration",
        "dateTime",       "dateTimeStamp",    "time",
        "date",           "gYearMonth",       "gYear",
        "gMonthDay",      "gDay",             "gMonth",
        "hexBinary",      "base64Binary",     "anyURI",
        "QName",          "NOTATION",         "integer",
        "nonPositiveInteger", "negativeInteger", "long",
        "int",            "short",            "byte",
        "nonNegativeInteger", "unsignedLong", "unsignedInt",
        "unsignedShort",  "unsignedByte",     "positiveInteger",
        "yearMonthDuration", "dayTimeDuration", "precisionDecimal",
        "anySimpleType",  "anyType",          "anyAtomicType",
        "untypedAtomic",  NULL};
    for (int i = 0; names[i]; i++)
        if (strcmp(b, names[i]) == 0) return 1;
    return 0;
}

/* XSD atomic families that ride typed carriers: the sequence
 * fold marks members "\x03<mark>" so equality and grouping keep
 * distinct families apart even at identical spellings
 * (cbcl-distinct-values-002, Saxon-verified grouping). mark 0
 * entries carry their type for instance-of only. */
static const struct { const char* type; char mark; } xq_family_table[] = {
    { "xs:dateTime", 'T' }, { "xs:date", 'E' }, { "xs:time", 't' },
    { "xs:gYear", 'Y' }, { "xs:gYearMonth", 'J' }, { "xs:gMonthDay", 'K' },
    { "xs:gDay", 'Q' }, { "xs:gMonth", 'H' },
    { "xs:hexBinary", 'X' }, { "xs:base64Binary", 'W' }, { "xs:QName", 'Z' },
    { "xs:duration", 'd' }, { "xs:yearMonthDuration", 'd' },
    { "xs:dayTimeDuration", 'd' },
    /* untypedAtomic rides its own family mark: F&O casts it to
     * the OTHER operand's type under eq (distinct-values dedups
     * untyped+typed pairs, cbcl-002), while a plain xs:string
     * never merges with a typed value (mixed-args-011/014). */
    { "xs:untypedAtomic", 'U' },
};

/* Lifetime-stable name for an atomic-type label: the family
 * table's static literals, else the numeric labels. atomic_type is
 * a BORROWED channel (xpath_result_free does not own it) — storing
 * the cast's stack `base` buffer there is a stack-use-after-return
 * once a later seq fold reads it (ASAN, cbcl-distinct-002). */
static const char* xq_atomic_type_stable(const char* t) {
    if (!t) return NULL;
    for (size_t i = 0;
         i < sizeof xq_family_table / sizeof xq_family_table[0];
         i++)
        if (strcmp(xq_family_table[i].type, t) == 0)
            return xq_family_table[i].type;
    static const char* const k_num[] = {
        "xs:float", "xs:decimal", "xs:double", "xs:integer", NULL
    };
    for (int i = 0; k_num[i]; i++)
        if (strcmp(k_num[i], t) == 0) return k_num[i];
    return NULL;
}

static char xq_atomic_family_mark(const char* t) {
    if (!t) return 0;
    for (size_t i = 0;
         i < sizeof xq_family_table / sizeof xq_family_table[0]; i++)
        if (strcmp(xq_family_table[i].type, t) == 0)
            return xq_family_table[i].mark;
    return 0;
}

/* #2685: the \x03 typed-atom mark for a builtin XSD type name — the
 * same letters the cast/constructor carriers use (numbers N/D/O/F,
 * boolean B, untypedAtomic U, and the family table's date/time/
 * binary/QName/duration marks). xs:string family names carry no mark
 * (plain string atoms); 0 means unmarked. */
char xpath_atomic_mark_for_type(const char* type) {
    if (!type || !type[0]) return 0;
    const char* b = type;
    if (strncmp(b, "xs:", 3) == 0) b += 3;
    else if (strncmp(b, "Q{http://www.w3.org/2001/XMLSchema}", 36) == 0)
        b += 36;
    if (strcmp(b, "integer") == 0 || strcmp(b, "int") == 0 ||
        strcmp(b, "long") == 0 || strcmp(b, "short") == 0 ||
        strcmp(b, "byte") == 0 ||
        strcmp(b, "nonPositiveInteger") == 0 ||
        strcmp(b, "negativeInteger") == 0 ||
        strcmp(b, "nonNegativeInteger") == 0 ||
        strcmp(b, "positiveInteger") == 0 ||
        strcmp(b, "unsignedLong") == 0 ||
        strcmp(b, "unsignedInt") == 0 ||
        strcmp(b, "unsignedShort") == 0 ||
        strcmp(b, "unsignedByte") == 0)
        return 'N';
    if (strcmp(b, "decimal") == 0) return 'D';
    if (strcmp(b, "double") == 0) return 'O';
    if (strcmp(b, "float") == 0) return 'F';
    if (strcmp(b, "boolean") == 0) return 'B';
    /* date/time/binary/QName/duration families: the family table. */
    static const struct { const char* local; char mark; } k_fam[] = {
        {"dateTime", 'T'}, {"date", 'E'}, {"time", 't'},
        {"gYear", 'Y'}, {"gYearMonth", 'J'}, {"gMonthDay", 'K'},
        {"gDay", 'Q'}, {"gMonth", 'H'},
        {"hexBinary", 'X'}, {"base64Binary", 'W'}, {"QName", 'Z'},
        {"duration", 'd'}, {"yearMonthDuration", 'd'},
        {"dayTimeDuration", 'd'}, {"untypedAtomic", 'U'},
    };
    for (size_t i = 0; i < sizeof k_fam / sizeof k_fam[0]; i++)
        if (strcmp(k_fam[i].local, b) == 0) return k_fam[i].mark;
    return 0;
}

/* One-item atomic carrier (XPath 4.0 filter expressions over atomic
 * sequences: `1[. = 1]`, `'a'[. = 'a']`). Mirrors the synthetic
 * \x03-marked text node the sequence folds materialize for an atomic
 * result, so the predicate's focus `.` binds the atom itself with
 * its type marker intact. Returns NULL for non-atomic results. */
XPathTextNode* xpath_atomic_carrier(XPathContext* ctx,
                                    const struct leptris_xpath_result* r) {
    if (!r) return NULL;
    char* piece =
        r->decimal_lex
            ? leptris_strdup(r->decimal_lex)
            : (ctx && ctx->xquery_spelling &&
               r->type == XPATH_RESULT_NUMBER && !r->is_int)
                  ? xpath_number_to_string_xq_typed(
                        r->value.number_value,
                        r->atomic_type &&
                            strcmp(r->atomic_type, "xs:float") == 0)
                  : xpath_to_string((struct leptris_xpath_result*)r);
    if (!piece) return NULL;
    if (r->type == XPATH_RESULT_NUMBER) {
        size_t pl = strlen(piece);
        char* marked = (char*)malloc(pl + 3);
        XPathTextNode* tn = NULL;
        if (marked) {
            marked[0] = '\x03';
            marked[1] = (r->atomic_type &&
                         strcmp(r->atomic_type, "xs:float") == 0)
                            ? 'F'
                        : (r->atomic_type &&
                           strcmp(r->atomic_type, "xs:decimal") == 0)
                            ? 'D'
                        : (r->atomic_type &&
                           strcmp(r->atomic_type, "xs:double") == 0)
                            ? 'O' : 'N';
            if (pl) memcpy(marked + 2, piece, pl);
            marked[2 + pl] = 0;
            tn = xpath_synth_text(marked, pl + 2);
            free(marked);
        }
        free(piece);
        return tn;
    }
    if (r->type == XPATH_RESULT_BOOLEAN) {
        const char* bp = r->value.boolean_value ? "t" : "f";
        char marked[8];
        marked[0] = '\x03';
        marked[1] = 'B';
        memcpy(marked + 2, bp, strlen(bp) + 1);
        free(piece);
        return xpath_synth_text(marked, strlen(bp) + 2);
    }
    if (r->type == XPATH_RESULT_STRING) {
        char fam = r->atomic_type
            ? xq_atomic_family_mark(r->atomic_type) : 0;
        XPathTextNode* tn;
        if (fam == 'Z' && r->decimal_lex && r->value.string_value) {
            const char* lex = r->value.string_value;
            size_t ll = strlen(lex), cl = strlen(piece);
            char* marked = (char*)malloc(ll + cl + 4);
            tn = NULL;
            if (marked) {
                marked[0] = '\x03';
                marked[1] = 'Z';
                memcpy(marked + 2, lex, ll);
                marked[2 + ll] = '\x1A';
                memcpy(marked + 3 + ll, piece, cl + 1);
                tn = xpath_synth_text(marked, ll + cl + 3);
                free(marked);
            }
        } else if (fam) {
            size_t pl = strlen(piece);
            char* marked = (char*)malloc(pl + 3);
            tn = NULL;
            if (marked) {
                marked[0] = '\x03';
                marked[1] = fam;
                memcpy(marked + 2, piece, pl + 1);
                tn = xpath_synth_text(marked, pl + 2);
                free(marked);
            }
        } else {
            tn = xpath_synth_text(piece, strlen(piece));
        }
        free(piece);
        return tn;
    }
    free(piece);
    return NULL;
}

int leptris_atom_seq_eq_n(const char* a, const char* b, int nan_equal) {
    int ka = (a[0] == '\x03' && (a[1] == 'N' || a[1] == 'O')) ? 'N'
             : (a[0] == '\x03' && a[1] == 'F') ? 'F'
             : (a[0] == '\x03' && a[1] == 'D') ? 'D'
             : (a[0] == '\x03' && a[1] == 'B') ? 'B'
             : (a[0] == '\x03' && a[1] && a[1] != 'A' && a[1] != 'M' &&
               a[1] != 'L')
                   ? a[1] : 0;
    int kb = (b[0] == '\x03' && (b[1] == 'N' || b[1] == 'O')) ? 'N'
             : (b[0] == '\x03' && b[1] == 'F') ? 'F'
             : (b[0] == '\x03' && b[1] == 'D') ? 'D'
             : (b[0] == '\x03' && b[1] == 'B') ? 'B'
             : (b[0] == '\x03' && b[1] && b[1] != 'A' && b[1] != 'M' &&
               b[1] != 'L')
                   ? b[1] : 0;
    if (!ka != !kb) return 0;
    if (ka == 'B' && kb == 'B') {
        int va = a[2] == 't' || a[2] == 'T' || a[2] == '1';
        int vb = b[2] == 't' || b[2] == 'T' || b[2] == '1';
        return va == vb;
    }
    /* Typed families (calendar/binary/QName) are comparable only
     * within the same family; mixed marked pairs (family vs
     * numeric) never eq — both sides strtod to 0.0 otherwise.
     * xs:hexBinary and xs:base64Binary share the binary value space
     * (PR2168) and compare by octets across the two families. */
    if (ka && kb && ka != kb) {
        int a_bin = (ka == 'X' || ka == 'W');
        int b_bin = (kb == 'X' || kb == 'W');
        if (a_bin && b_bin)
            return xpath_binary_lexical_equal(ka == 'W', a + 2,
                                              kb == 'W', b + 2);
        int na_num = (ka == 'N' || ka == 'F' || ka == 'D');
        int nb_num = (kb == 'N' || kb == 'F' || kb == 'D');
        if (!(na_num && nb_num)) return 0;
    }
    if (ka && ka == kb && strchr("ETtYJKQHXWZdU", ka)) {
        if (ka == 'X' || ka == 'W')
            return xpath_binary_lexical_equal(ka == 'W', a + 2,
                                              kb == 'W', b + 2);
        if (ka == 'Z') {
            /* QName eq is namespace+local; a dual carrier embeds
             * "<lexical>\x1A{uri}local", a stored key is canonical-only.
             * Compare the canonical expanded-name part. */
            const char* za = strchr(a + 2, '\x1A');
            const char* zb = strchr(b + 2, '\x1A');
            za = za ? za + 1 : a + 2;
            zb = zb ? zb + 1 : b + 2;
            return strcmp(za, zb) == 0;
        }
        if (ka == 't') {
            /* xs:time eq is cyclic across timezones */
            double ta, tb;
            if (leptris_time_norm_seconds(a + 2, &ta, NULL) &&
                leptris_time_norm_seconds(b + 2, &tb, NULL))
                return ta == tb;
        }
        if (ka == 'd') {
            /* duration family (all subtypes) eq by value space;
             * each side values as months when it is a Y/M form,
             * else seconds — zero-duration cross-forms merge
             * (cbcl-distinct-values-013). */
            double va = 0, vb = 0, t;
            va = leptris_dur_try_months(a + 2, &t) ? t
                 : leptris_dur_try_seconds(a + 2, &t) ? t : 0;
            vb = leptris_dur_try_months(b + 2, &t) ? t
                 : leptris_dur_try_seconds(b + 2, &t) ? t : 0;
            return va == vb;
        }
        return strcmp(a + 2, b + 2) == 0;
    }
    if (!ka) {
        /* both untyped strings: timezone-normalized time values
         * compare by instant (cbcl-distinct-values-007) */
        double ta, tb;
        if (leptris_time_norm_seconds(a, &ta, NULL) &&
            leptris_time_norm_seconds(b, &tb, NULL))
            return ta == tb;
        return strcmp(a, b) == 0;
    }
    /* xs:decimal eq is exact — the double carrier cannot hold 30
     * significant digits, so same-type decimals compare lexically
     * (equal-value canonical decimals share their spelling). */
    if (ka == 'D' && kb == 'D') return strcmp(a + 2, b + 2) == 0;
    double da = strtod(a + 2, NULL);
    double db = strtod(b + 2, NULL);
    int na = isnan(da), nb = isnan(db);
    /* NaN eq nothing (distinct-values dedups NaN with itself) */
    if (na || nb) return na && nb ? nan_equal : 0;
    /* The F item's lexical is the float32 exact spelling — re-parse
     * it through float to recover the float's actual value. */
    if (ka == 'F' || kb == 'F') {
        if (ka == 'F') da = (double)(float)da;
        if (kb == 'F') db = (double)(float)db;
        if (ka == 'D') da = (double)(float)da;
        if (kb == 'D') db = (double)(float)db;
    }
    return da == db;
}

/* Raw synthetic-text fetch for equality compares: unlike
 * get_node_text, the \x03 typed-atom marker stays — the marker is
 * part of the internal value and leptris_atom_seq_eq_n needs the
 * type to apply F&O promotion. */
static char* op_node_raw_text(void* node) {
    if (node && XPATH_NODE_TYPE(node) == LEPTRIS_NODE_TEXT) {
        const char* c = ((XPathTextNode*)node)->content;
        return leptris_strdup(c ? c : "");
    }
    return get_node_text(node);
}

/* Order-by key compare: time-shaped keys order by the
 * timezone-normalized instant (cbcl-distinct-values-007). */
static int ob_key_cmp(const char* ka, const char* kb) {
    /* binary keys ride a \x03X / \x03W mark: order by octets, not
     * by lexical text (hexBinary-lt-15 / base64Binary-lt-15). */
    if (ka && kb && ka[0] == '\x03' && (ka[1] == 'X' || ka[1] == 'W') &&
        kb[0] == '\x03' && (kb[1] == 'X' || kb[1] == 'W')) {
        int bc = xpath_binary_compare(ka[1] == 'W', ka + 2,
                                      kb[1] == 'W', kb + 2);
        if (bc != -2) return bc;
    }
    double ta, tb;
    if (leptris_time_norm_seconds(ka, NULL, &ta) &&
        leptris_time_norm_seconds(kb, NULL, &tb))
        return ta < tb ? -1 : ta > tb ? 1 : 0;
    return strcmp(ka, kb);
}

static int op_relational_cmp(XPathOperatorType op, double a, double b) {
    switch (op) {
        case XPATH_OP_LESS:          return a <  b;
        case XPATH_OP_LESS_EQUAL:    return a <= b;
        case XPATH_OP_GREATER:       return a >  b;
        case XPATH_OP_GREATER_EQUAL: return a >= b;
        default: return 0;
    }
}

/* ---- XPath 4.0 numeric comparison helpers (§4.11.1 value comparisons:
 * a floating operand is converted to a decimal without loss of
 * precision, so numeric comparisons are transitive — 3.1 ≠ 3.1e0).
 * Marked carrier atoms ("\x03D…" decimal, "\x03O…" double, "\x03F…"
 * float, "\x03N…" integer-or-double) and untyped node text compare
 * through xpath_num40_cmp (functions_ext31.c). */

static int op_cmp_bool(XPathOperatorType op, int c) {
    switch (op) {
        case XPATH_OP_EQUAL:         return c == 0;
        case XPATH_OP_NOT_EQUAL:     return c != 0;
        case XPATH_OP_LESS:          return c < 0;
        case XPATH_OP_LESS_EQUAL:    return c <= 0;
        case XPATH_OP_GREATER:       return c > 0;
        case XPATH_OP_GREATER_EQUAL: return c >= 0;
        default: return 0;
    }
}

/* xs:decimal lexical: [+-]? digits ('.' digits?)? — no exponent. */
static int op_is_decimal_lex(const char* s) {
    if (!s) return 0;
    const char* p = s;
    if (*p == '+' || *p == '-') p++;
    int any = 0;
    while (*p >= '0' && *p <= '9') { p++; any = 1; }
    if (*p == '.') {
        p++;
        while (*p >= '0' && *p <= '9') { p++; any = 1; }
    }
    return any && *p == 0;
}

/* Parse a typed numeric carrier atom: returns the xpath_num40_cmp kind
 * ('D' decimal/integer, 'O' double, 'F' float) or 0 when the atom is
 * not a numeric carrier. dval/lex are set for the comparison. */
static char op_num40_parse(const char* s, double* dval, const char** lex) {
    *dval = 0.0;
    *lex = NULL;
    if (!s || s[0] != '\x03') return 0;
    char mk = s[1];
    if (mk == 'F' && (s[2] == 'R' || (s[2] == 'N' && s[3] == '\x02')))
        return 0;   /* \x03FN / \x03FR closures, not floats */
    if (mk != 'D' && mk != 'O' && mk != 'F' && mk != 'N') return 0;
    const char* t = s + 2;
    if (*t == '\x02') t++;
    if (mk == 'D') {
        *dval = strtod(t, NULL);
        *lex = t;
        return 'D';
    }
    if (mk == 'O') {
        *dval = strtod(t, NULL);
        return 'O';
    }
    if (mk == 'F') {
        *dval = strtod(t, NULL);
        return 'F';
    }
    /* 'N': an all-digit integer lexical is exact; anything else is a
     * double carrier. */
    const char* q = t;
    if (*q == '+' || *q == '-') q++;
    int isint = (*q != 0);
    for (; *q; q++)
        if (!(*q >= '0' && *q <= '9')) { isint = 0; break; }
    *dval = strtod(t, NULL);
    if (isint) {
        *lex = t;
        return 'D';
    }
    return 'O';
}

/* Compare one atom text (numeric carrier or untyped node text) with a
 * numeric scalar. Returns -2 for NaN (unordered), -3 when the atom is
 * a non-numeric typed carrier (caller keeps its fallback), else -1/0/1. */
static int op_num40_vs_scalar(const char* a, double sd, const char* slex,
                              char sk) {
    double da;
    const char* alex = NULL;
    char ak = op_num40_parse(a, &da, &alex);
    if (ak) return xpath_num40_cmp(da, alex, ak, sd, slex, sk);
    if (!a || a[0] == '\x03') return -3;
    /* untypedAtomic node value: cast to the numeric operand's type
     * (§4.11.2: first the primitive base type of T, else xs:double) */
    if (sk == 'D') {
        if (op_is_decimal_lex(a))
            return xpath_num40_cmp(0.0, a, 'D', sd, slex, sk);
        double v = strtod(a, NULL);
        return xpath_num40_cmp(v, NULL, 'O', sd, slex, sk);
    }
    double v = strtod(a, NULL);
    return xpath_num40_cmp(v, NULL, sk, sd, slex, sk);
}

/* Compare two carrier/atom texts numerically under the 4.0 rules.
 * Returns -3 when neither side is a numeric carrier. */
static int op_num40_cmp2(const char* a, const char* b) {
    double da, db;
    const char *la, *lb;
    char ka = op_num40_parse(a, &da, &la);
    char kb = op_num40_parse(b, &db, &lb);
    if (ka && kb) return xpath_num40_cmp(da, la, ka, db, lb, kb);
    if (ka) {
        int c = op_num40_vs_scalar(b, da, la, ka);
        return c == -3 ? -3 : -c;
    }
    if (kb) return op_num40_vs_scalar(a, db, lb, kb);
    return -3;
}

/* Per-member SequenceType classification — shared by
 * `instance of` and XQuery typeswitch. */
static int xp_schema_kind_instance(XPathContext* ctx, void* n,
                                   const char* base);
int xpath_result_matches_type(XPathContext* ctx,
                              struct leptris_xpath_result* v,
                              const char* base) {
    int is_schema_kind = strncmp(base, "schema-element(", 15) == 0 ||
                          strncmp(base, "schema-attribute(", 17) == 0;
    int is_string_ty = strcmp(base, "xs:string") == 0 ||
                       strcmp(base, "xs:anyURI") == 0 ||
                       strncmp(base, "xs:date", 7) == 0 ||
                       strcmp(base, "xs:time") == 0 ||
                       strcmp(base, "xs:duration") == 0;
    int is_bool_ty = strcmp(base, "xs:boolean") == 0;
    int is_num_ty = !is_string_ty && !is_bool_ty && !is_schema_kind &&
                    strcmp(base, "node()") != 0 &&
                    strcmp(base, "item()") != 0 &&
                    strcmp(base, "element()") != 0 &&
                    strncmp(base, "element(", 8) != 0 &&
                    strcmp(base, "attribute()") != 0 &&
                    strncmp(base, "attribute(", 10) != 0 &&
                    strcmp(base, "text()") != 0 &&
                    strcmp(base, "comment()") != 0 &&
                    strcmp(base, "processing-instruction()") != 0;
    if (v->type == XPATH_RESULT_NODESET && v->value.nodeset_value) {
        XPathNodeSet* ns = v->value.nodeset_value;
        for (size_t i = 0; i < ns->count; i++) {
            void* n = ns->nodes[i];
            int tag = n ? (int)XPATH_NODE_TYPE(n) : -1;
            const char* mc =
                (tag == (int)LEPTRIS_NODE_TEXT && n)
                    ? ((XPathTextNode*)n)->content : NULL;
            int is_num_member = mc && mc[0] == '\x03' &&
                                (mc[1] == 'N' || mc[1] == 'O' ||
                                 mc[1] == 'D' ||
                                 (mc[1] == 'F' &&
                                  !((mc[2] == 'N' && mc[3] == '\x02') ||
                                    mc[2] == 'R' || mc[2] == 'P')));
            if (strcmp(base, "item()") == 0) {
                /* every member is an item */
            } else if (strcmp(base, "node()") == 0) {
                if (!(tag >= 0 && tag <= 7)) return 0;
            } else if (strcmp(base, "element()") == 0) {
                if (tag != (int)LEPTRIS_NODE_ELEMENT) return 0;
            } else if (strncmp(base, "element(", 8) == 0) {
                /* ElementTest: element(id), element(*), or
                 * element(*, xs:untyped) / element(name, type). */
                size_t bl = strlen(base);
                if (tag != (int)LEPTRIS_NODE_ELEMENT || bl < 10 ||
                    base[bl - 1] != ')')
                    return 0;
                const char* inner = base + 8;
                size_t il = bl - 9;
                if (!(il >= 1 && inner[0] == '*')) {
                    size_t nl = 0;
                    while (nl < il && inner[nl] != ',') nl++;
                    const char* en =
                        leptris_element_get_name((LeptrisElement)n);
                    if (!en || strlen(en) != nl ||
                        strncmp(en, inner, nl) != 0)
                        return 0;
                }
            } else if (strncmp(base, "attribute(", 10) == 0) {
                size_t bl = strlen(base);
                if (tag != (int)LEPTRIS_NODE_ATTRIBUTE || bl < 12 ||
                    base[bl - 1] != ')')
                    return 0;
            } else if (strcmp(base, "attribute()") == 0) {
                if (tag != (int)LEPTRIS_NODE_ATTRIBUTE) return 0;
            } else if (strcmp(base, "text()") == 0) {
                if (!(tag == 1 || tag == 3)) return 0;
            } else if (strcmp(base, "comment()") == 0) {
                if (tag != 2) return 0;
            } else if (strcmp(base, "processing-instruction()") == 0) {
                if (tag != 4) return 0;
            } else if (is_schema_kind) {
                if (!xp_schema_kind_instance(ctx, n, base)) return 0;
            } else if (is_string_ty) {
                if (!(tag == (int)LEPTRIS_NODE_TEXT && !is_num_member))
                    return 0;
            } else if (is_bool_ty) {
                return 0;
            } else if (is_num_ty) {
                if (!is_num_member) return 0;
            } else {
                return 0;
            }
        }
        return 1;
    }
    if (is_string_ty) return v->type == XPATH_RESULT_STRING;
    if (is_bool_ty) return v->type == XPATH_RESULT_BOOLEAN;
    if (is_num_ty) {
        if (v->type != XPATH_RESULT_NUMBER) return 0;
        /* A labeled numeric result discriminates its subtype for
         * typeswitch / instance of (fn-min/max-10). Unlabeled
         * numbers keep the historical any-numeric match. XDM
         * derivation: xs:integer matches a xs:decimal test. */
        if (v->atomic_type &&
            strncmp(v->atomic_type, "xs:", 3) == 0) {
            const char* at = v->atomic_type + 3;
            int at_num =
                strcmp(at, "integer") == 0 ||
                strcmp(at, "decimal") == 0 ||
                strcmp(at, "float") == 0 ||
                strcmp(at, "double") == 0;
            int b_num =
                strcmp(base, "xs:integer") == 0 ||
                strcmp(base, "xs:decimal") == 0 ||
                strcmp(base, "xs:float") == 0 ||
                strcmp(base, "xs:double") == 0;
            if (at_num && b_num)
                return strcmp(at, base + 3) == 0 ||
                       (strcmp(base, "xs:decimal") == 0 &&
                        strcmp(at, "integer") == 0);
        }
        return 1;
    }
    if (strcmp(base, "item()") == 0) return 1;
    return 0;   /* node kinds: a scalar is not a node */
}

/* XSD numeric lexical check: trimmed, converts whole (integer
 * targets additionally reject '.'-bearing forms via the caller's
 * truncation). Used by the cast operator (#790). */
static int xq_numeric_lexical(const char* s) {
    while (isspace((unsigned char)*s)) s++;
    const char* e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1])) e--;
    if (e <= s) return 0;
    char* endp = NULL;
    strtod(s, &endp);
    return endp == e;
}

/* #2154 (XSD assertion facets): compare two temporal LEXICALS —
 * durations by their value spaces (seconds / months, zero-duration
 * cross-forms equal, mixed nonzero families incomparable), ISO
 * calendar forms chronologically (times timezone-normalized,
 * 24:00:00 folded to midnight). Returns the boolean verdict, or -2
 * when the pair is not a temporal comparison (the caller falls
 * through to its own rules). Shared by the string-string block and
 * the nodeset-vs-typed-temporal-scalar branch: the assertion-facet
 * $value channel binds the typed lexical, so a
 * `$value lt current-date()`-shaped comparison must see the
 * value-space order, not the numeric NaN coercion. */
static int xq_temporal_lex_cmp(int op, const char* lvs, const char* rvs) {
    if (!lvs || !rvs) return -2;
    double lsec = 0, rsec = 0, lmo = 0, rmo = 0;
    int ldt = leptris_dur_try_seconds(lvs, &lsec);
    int rdt = leptris_dur_try_seconds(rvs, &rsec);
    int lmo_ok = leptris_dur_try_months(lvs, &lmo);
    int rmo_ok = leptris_dur_try_months(rvs, &rmo);
    int eqop = (op == XPATH_OP_EQUAL || op == XPATH_OP_NOT_EQUAL);
    int lzero = (ldt && lsec == 0) || (lmo_ok && lmo == 0);
    int rzero = (rdt && rsec == 0) || (rmo_ok && rmo == 0);
    if (ldt && rdt) {
        return op == XPATH_OP_EQUAL ? lsec == rsec
               : op == XPATH_OP_NOT_EQUAL ? lsec != rsec
               : op == XPATH_OP_LESS ? lsec < rsec
               : op == XPATH_OP_LESS_EQUAL ? lsec <= rsec
               : op == XPATH_OP_GREATER ? lsec > rsec
               : lsec >= rsec;
    }
    if (lmo_ok && rmo_ok) {
        return op == XPATH_OP_EQUAL ? lmo == rmo
               : op == XPATH_OP_NOT_EQUAL ? lmo != rmo
               : op == XPATH_OP_LESS ? lmo < rmo
               : op == XPATH_OP_LESS_EQUAL ? lmo <= rmo
               : op == XPATH_OP_GREATER ? lmo > rmo
               : lmo >= rmo;
    }
    if (lzero && rzero) {
        return op == XPATH_OP_EQUAL || op == XPATH_OP_LESS_EQUAL ||
               op == XPATH_OP_GREATER_EQUAL;
    }
    if ((ldt || lmo_ok) && (rdt || rmo_ok)) {
        /* mixed nonzero duration families: never equal */
        if (eqop) return (op == XPATH_OP_NOT_EQUAL);
        return -2;
    }
    /* ISO date/time shape: digit-start with a date (dddd-dd-dd) or
     * time (contains ':') skeleton */
    int lok = lvs[0] >= '0' && lvs[0] <= '9' &&
              (strchr(lvs, ':') ||
               (strlen(lvs) >= 8 && lvs[4] == '-' && lvs[7] == '-'));
    int rok = rvs[0] >= '0' && rvs[0] <= '9' &&
              (strchr(rvs, ':') ||
               (strlen(rvs) >= 8 && rvs[4] == '-' && rvs[7] == '-'));
    if (lok && rok) {
        /* time-shaped pairs compare timezone-normalized (mod 24h) —
         * lexical order is wrong across zones
         * (01:00:00+12:00 == 13:00:00Z) */
        if (strchr(lvs, ':') && strchr(rvs, ':')) {
            double lc, ll, rc, rl;
            if (leptris_time_norm_seconds(lvs, &lc, &ll) &&
                leptris_time_norm_seconds(rvs, &rc, &rl)) {
                int eqop2 = (op == XPATH_OP_EQUAL ||
                             op == XPATH_OP_NOT_EQUAL);
                double lv = eqop2 ? lc : ll;
                double rv = eqop2 ? rc : rl;
                int c = lv < rv ? -1 : lv > rv ? 1 : 0;
                return op == XPATH_OP_EQUAL ? c == 0
                       : op == XPATH_OP_NOT_EQUAL ? c != 0
                       : op == XPATH_OP_LESS ? c < 0
                       : op == XPATH_OP_LESS_EQUAL ? c <= 0
                       : op == XPATH_OP_GREATER ? c > 0
                       : c >= 0;
            }
        }
        /* time lexical 24:00:00 == 00:00:00 — fold the hour before
         * comparing (xs:time midnight form) */
        char lfold[48], rfold[48];
        if (lvs[2] == ':' && lvs[0] == '2' && lvs[1] == '4') {
            snprintf(lfold, sizeof lfold, "00%s", lvs + 2);
            lvs = lfold;
        }
        if (rvs[2] == ':' && rvs[0] == '2' && rvs[1] == '4') {
            snprintf(rfold, sizeof rfold, "00%s", rvs + 2);
            rvs = rfold;
        }
        int c = strcmp(lvs, rvs);
        return op == XPATH_OP_EQUAL ? c == 0
               : op == XPATH_OP_NOT_EQUAL ? c != 0
               : op == XPATH_OP_LESS ? c < 0
               : op == XPATH_OP_LESS_EQUAL ? c <= 0
               : op == XPATH_OP_GREATER ? c > 0
               : c >= 0;
    }
    return -2;
}

/* xs:hexBinary / xs:base64Binary result classifier for value
 * comparisons (1 = hexBinary, 2 = base64Binary, 0 = other). */
static int xp40_binary_kind(const struct leptris_xpath_result* r) {
    if (!r || r->type != XPATH_RESULT_STRING || !r->atomic_type) return 0;
    if (strcmp(r->atomic_type, "xs:hexBinary") == 0) return 1;
    if (strcmp(r->atomic_type, "xs:base64Binary") == 0) return 2;
    return 0;
}

/* ---- XPath 4.0 (QT4CG drafts) helpers ---- */

/* 1 when the result is the empty sequence: an empty nodeset, or no
 * result at all. Any scalar (string/number/boolean) is one item. */
static int xp40_result_is_empty(const struct leptris_xpath_result* r) {
    if (!r) return 1;
    if (r->type == XPATH_RESULT_NODESET) {
        XPathNodeSet* ns = r->value.nodeset_value;
        return !ns || ns->count == 0;
    }
    return 0;
}

/* The empty-sequence result (an empty is_sequence nodeset), as the
 * sequence operators build it. */
static struct leptris_xpath_result* xp40_empty_sequence(XPathContext* ctx) {
    struct leptris_xpath_result* empty =
        xpath_result_new_ctx(ctx, XPATH_RESULT_NODESET);
    if (!empty) return NULL;
    empty->value.nodeset_value = xpath_nodeset_new_ctx(ctx);
    if (!empty->value.nodeset_value) return empty;
    empty->value.nodeset_value->is_sequence = 1;
    return empty;
}

/* String-template variable-part expansion: atomization, each atomic
 * item cast to string, joined with single spaces; empty -> "".
 * Dense arrays atomize to their flattened members; a map cannot be
 * atomized — FOTY0013 (XPath 4.0 4.3 String Templates). */
static char* xp40_template_expand(XPathContext* ctx,
                                  struct leptris_xpath_result* r) {
    if (!r) return leptris_strdup("");
    if (r->type == XPATH_RESULT_NODESET) {
        XPathNodeSet* ns = r->value.nodeset_value;
        size_t cnt = (ns) ? ns->count : 0;
        if (cnt == 0) return leptris_strdup("");
        char** parts = NULL;
        size_t nparts = 0, pcap = 0;
        for (size_t i = 0; i < cnt; i++) {
            char* s = get_node_text(ns->nodes[i]);
            if (!s) s = leptris_strdup("");
            if (xpath_carrier_is_agg(s)) {
                if (!xpath_carrier_is_array(s)) {
                    free(s);
                    for (size_t k = 0; k < nparts; k++) free(parts[k]);
                    free(parts);
                    snprintf(ctx->error_code, sizeof(ctx->error_code),
                             "FOTY0013");
                    snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                             "maps cannot be atomized");
                    return NULL;
                }
                /* Array item: its string value is the space-joined
                 * member string values (type marks stripped, nested
                 * sequences expanded). */
                char* flat = xpath_array_string_value(s);
                free(s);
                if (!flat) {
                    for (size_t k = 0; k < nparts; k++) free(parts[k]);
                    free(parts);
                    return NULL;
                }
                if (nparts == pcap) {
                    size_t nc = pcap ? pcap * 2 : 8;
                    char** grown =
                        (char**)realloc(parts, nc * sizeof(char*));
                    if (!grown) {
                        free(flat);
                        for (size_t k = 0; k < nparts; k++)
                            free(parts[k]);
                        free(parts);
                        return NULL;
                    }
                    parts = grown;
                    pcap = nc;
                }
                parts[nparts++] = flat;
                continue;
            }
            if (nparts == pcap) {
                size_t nc = pcap ? pcap * 2 : 8;
                char** grown = (char**)realloc(parts, nc * sizeof(char*));
                if (!grown) {
                    free(s);
                    for (size_t k = 0; k < nparts; k++) free(parts[k]);
                    free(parts);
                    return NULL;
                }
                parts = grown;
                pcap = nc;
            }
            parts[nparts++] = s;
        }
        if (nparts == 0) {
            free(parts);
            return leptris_strdup("");
        }
        size_t total = 1;
        for (size_t i = 0; i < nparts; i++) total += strlen(parts[i]) + 1;
        char* out = (char*)malloc(total);
        if (out) {
            size_t o = 0;
            for (size_t i = 0; i < nparts; i++) {
                if (i) out[o++] = ' ';
                size_t l = strlen(parts[i]);
                if (l) memcpy(out + o, parts[i], l);
                o += l;
            }
            out[o] = '\0';
        }
        for (size_t i = 0; i < nparts; i++) free(parts[i]);
        free(parts);
        return out ? out : leptris_strdup("");
    }
    return xpath_to_string(r);
}

/* ====================================================================
 * XPath 4.0 P3 item types (#2612): enum("a","b"), record(a as T, b?),
 * and parenthesised choice types (T1 | T2). The type strings are the
 * parser's canonical spelling (parse_sequence_type).
 * ==================================================================== */

/* enum("a","b",...) membership test (parser escapes `"` and `\`). */
static int xp40_enum_matches(const char* base, const char* value) {
    if (!base || strncmp(base, "enum(", 5) != 0) return 0;
    const char* p = base + 5;
    size_t vlen = value ? strlen(value) : 0;
    while (*p && *p != ')') {
        if (*p != '"') return 0;
        p++;
        size_t i = 0;
        int eq = 1;
        while (*p && *p != '"') {
            if (*p == '\\' && p[1]) p++;
            if (i >= vlen || !value || value[i] != *p) eq = 0;
            i++;
            p++;
        }
        if (*p != '"') return 0;
        p++;
        if (eq && i == vlen) return 1;
        if (*p == ',') p++;
    }
    return 0;
}

/* Split `(A|B|...)` (outer parens present) at top-level `|`. */
static int xp40_split_choice(const char* base, char*** out, size_t* out_n) {
    *out = NULL;
    *out_n = 0;
    size_t bl = base ? strlen(base) : 0;
    if (bl < 2 || base[0] != '(' || base[bl - 1] != ')') return 0;
    const char* end = base + bl - 1;
    char** arr = NULL;
    size_t n = 0, cap = 0;
    const char* start = base + 1;
    int depth = 0, inq = 0;
    for (const char* q = base + 1; q <= end; q++) {
        char c = (q < end) ? *q : '|';
        if (inq) {
            if (c == '\\' && q + 1 < end) { q++; continue; }
            if (c == '"') inq = 0;
            continue;
        }
        if (c == '"') { inq = 1; continue; }
        if (c == '(') { depth++; continue; }
        if (c == ')') { depth--; continue; }
        if (c == '|' && depth == 0) {
            size_t l = (size_t)(q - start);
            if (l == 0) {
                for (size_t i = 0; i < n; i++) free(arr[i]);
                free(arr);
                return 0;
            }
            if (n == cap) {
                size_t nc = cap ? cap * 2 : 4;
                char** grown = (char**)realloc(arr, nc * sizeof(char*));
                if (!grown) {
                    for (size_t i = 0; i < n; i++) free(arr[i]);
                    free(arr);
                    return 0;
                }
                arr = grown;
                cap = nc;
            }
            arr[n] = (char*)malloc(l + 1);
            if (!arr[n]) {
                for (size_t i = 0; i < n; i++) free(arr[i]);
                free(arr);
                return 0;
            }
            memcpy(arr[n], start, l);
            arr[n][l] = '\0';
            n++;
            start = q + 1;
        }
    }
    *out = arr;
    *out_n = n;
    return n > 0;
}

/* One item of a result under the 4.0 type tests. */
typedef struct {
    int kind;      /* 0 atomic string, 1 number, 2 boolean, 3 node */
    int node_tag;  /* kind 3: XPATH_NODE_TYPE value */
    int seq;       /* 1 when the item rode a nodeset (sequence) */
    int is_int;
    double num;
    const char* raw; /* kind 0: borrowed content */
    void* node;      /* kind 3: the node pointer */
} Xp40Item;

static void xp40_classify_atomic_raw(Xp40Item* it, const char* raw, int seq) {
    memset(it, 0, sizeof(*it));
    it->seq = seq;
    if (!raw) raw = "";
    it->raw = raw;
    if (raw[0] == '\x03') {
        char c1 = raw[1];
        if (c1 == 'N' || c1 == 'O' || c1 == 'D' ||
            (c1 == 'F' &&
             !((raw[2] == 'N' && raw[3] == '\x02') || raw[2] == 'R' ||
               raw[2] == 'P'))) {
            it->kind = 1;
            it->num = raw[2] ? strtod(raw + 2, NULL) : 0.0;
            it->is_int = it->num == floor(it->num) && !isnan(it->num);
            return;
        }
        if (c1 == 'B') {
            it->kind = 2;
            return;
        }
    }
    it->kind = 0;
}

/* Element-valued map entries ride their serialized markup
 * (xpath_map_encode_value's element branch); for the element() kind
 * test classify such a value as an element item (no live pointer, so
 * element(name) still needs a node). */
static void xp40_classify_markup_item(Xp40Item* it, const char* raw) {
    if (it->kind == 0 && raw && raw[0] == '<' && raw[1] &&
        raw[1] != '/' && raw[1] != '!' && raw[1] != '?') {
        it->kind = 3;
        it->node_tag = (int)LEPTRIS_NODE_ELEMENT;
    }
}

static int xp40_collect_items(struct leptris_xpath_result* v, Xp40Item** out,
                              size_t* out_n) {
    *out = NULL;
    *out_n = 0;
    if (!v) return 0;
    if (v->type == XPATH_RESULT_NODESET && v->value.nodeset_value) {
        XPathNodeSet* ns = v->value.nodeset_value;
        Xp40Item* arr = ns->count
                            ? (Xp40Item*)calloc(ns->count, sizeof(Xp40Item))
                            : NULL;
        if (ns->count && !arr) return 0;
        size_t n = 0;
        for (size_t i = 0; i < ns->count; i++) {
            void* nd = ns->nodes[i];
            int tag = nd ? (int)XPATH_NODE_TYPE(nd) : -1;
            Xp40Item it;
            memset(&it, 0, sizeof(it));
            if (tag == (int)LEPTRIS_NODE_TEXT && nd) {
                const char* mc = ((XPathTextNode*)nd)->content;
                if (mc && mc[0] == '\x03' && mc[1] == 'E' &&
                    (mc[2] == '\0' || mc[2] == '\x01' || mc[2] == '\x02'))
                    continue;   /* empty-sequence marker member */
                xp40_classify_atomic_raw(&it, mc, 1);
            } else if (tag >= 0) {
                it.kind = 3;
                it.seq = 1;
                it.node_tag = tag;
                it.node = nd;
            } else {
                continue;
            }
            arr[n++] = it;
        }
        *out = arr;
        *out_n = n;
        return 1;
    }
    Xp40Item* arr = (Xp40Item*)calloc(1, sizeof(Xp40Item));
    if (!arr) return 0;
    if (v->type == XPATH_RESULT_STRING) {
        arr[0].kind = 0;
        arr[0].raw = v->value.string_value ? v->value.string_value : "";
    } else if (v->type == XPATH_RESULT_NUMBER) {
        arr[0].kind = 1;
        arr[0].num = v->value.number_value;
        arr[0].is_int =
            arr[0].num == floor(arr[0].num) && !isnan(arr[0].num);
    } else if (v->type == XPATH_RESULT_BOOLEAN) {
        arr[0].kind = 2;
    } else {
        arr[0].kind = 0;
        arr[0].raw = "";
    }
    *out = arr;
    *out_n = 1;
    return 1;
}

/* Decode a map-field value (raw encoding) into items.  `*out_arena`
 * owns the item strings (single block, freed by the caller). */
static int xp40_items_from_raw(const char* raw, Xp40Item** out,
                               size_t* out_n, char** out_arena) {
    *out = NULL;
    *out_n = 0;
    if (out_arena) *out_arena = NULL;
    if (!raw) raw = "";
    if (raw[0] == '\x05') {
        char** arr = NULL;
        size_t n = 0;
        if (!xpath_map_seq_items(raw, &arr, &n)) return 0;
        size_t total = 1;
        for (size_t i = 0; i < n; i++) total += strlen(arr[i]) + 1;
        char* arena = (char*)malloc(total);
        Xp40Item* items =
            n ? (Xp40Item*)calloc(n, sizeof(Xp40Item)) : NULL;
        if (!arena || (n && !items)) {
            free(arena);
            free(items);
            for (size_t i = 0; i < n; i++) free(arr[i]);
            free(arr);
            return 0;
        }
        size_t o = 0;
        for (size_t i = 0; i < n; i++) {
            size_t l = strlen(arr[i]);
            memcpy(arena + o, arr[i], l + 1);
            xp40_classify_atomic_raw(&items[i], arena + o, 1);
            xp40_classify_markup_item(&items[i], arena + o);
            o += l + 1;
            free(arr[i]);
        }
        free(arr);
        *out = items;
        *out_n = n;
        if (out_arena) *out_arena = arena;
        return 1;
    }
    Xp40Item* items = (Xp40Item*)calloc(1, sizeof(Xp40Item));
    if (!items) return 0;
    xp40_classify_atomic_raw(&items[0], raw, 1);
    xp40_classify_markup_item(&items[0], raw);
    *out = items;
    *out_n = 1;
    return 1;
}

static int xp40_item_matches_type(const Xp40Item* it, const char* type);
static int xp40_seqtype_matches_items(const Xp40Item* items, size_t n,
                                      const char* ty);

/* Check a raw callback argument string (single item, "\x03SEQ"
 * multi-item carrier, or "\x03E" empty sequence) against a declared
 * parameter SequenceType (builtin or P3). Used by the function-item
 * call path to enforce declared parameter types on callbacks. */
static int xp40_raw_argv_matches_type(const char* raw, const char* ty) {
    if (!ty || !*ty) return 1;
    const char* r = raw ? raw : "";
    Xp40Item* items = NULL;
    size_t n = 0, cap = 0, na = 0;
    char** arenas = NULL;
    char** seqmem = NULL;
    size_t mn = 0;
    int okalloc = 1;
    if (strncmp(r, "\x03SEQ", 4) == 0 &&
        xpath_seq_members_of(r, &seqmem, &mn)) {
        cap = mn ? mn : 1;
        items = (Xp40Item*)calloc(cap, sizeof(Xp40Item));
        arenas = (char**)calloc(cap, sizeof(char*));
        if (!items || !arenas) okalloc = 0;
        for (size_t j = 0; okalloc && j < mn; j++) {
            Xp40Item* it = NULL;
            size_t inn = 0;
            char* ar = NULL;
            if (!xp40_items_from_raw(seqmem[j], &it, &inn, &ar)) {
                okalloc = 0;
                break;
            }
            for (size_t q = 0; q < inn && n < cap; q++) items[n++] = it[q];
            free(it);
            if (ar) arenas[na++] = ar;
        }
    } else if (r[0] == '\x03' && r[1] == 'E' && r[2] == '\0') {
        /* empty sequence: zero items */
    } else {
        char* ar = NULL;
        if (!xp40_items_from_raw(r, &items, &n, &ar)) return 0;
        arenas = (char**)calloc(1, sizeof(char*));
        if (!arenas) {
            free(items);
            return 0;
        }
        if (ar) arenas[na++] = ar;
    }
    int ok = okalloc && xp40_seqtype_matches_items(items, n, ty);
    free(items);
    for (size_t j = 0; j < na; j++) free(arenas[j]);
    free(arenas);
    if (seqmem) {
        for (size_t j = 0; j < mn; j++) free(seqmem[j]);
        free(seqmem);
    }
    return ok;
}

typedef struct {
    char name[96];
    char type[512];
    int optional;
    int seen;
} Xp40Field;

/* record(...) match against a map carrier ("\x03MAP" + entries). */
static int xp40_record_matches(const char* base, const char* raw) {
    size_t bl = strlen(base);
    if (bl < 8 || strncmp(base, "record(", 7) != 0 || base[bl - 1] != ')')
        return 0;
    if (!raw || strncmp(raw, "\x03MAP", 4) != 0) return 0;
    if (bl == 9 && base[7] == '*') return 1;
    const char* inner = base + 7;
    size_t ilen = bl - 8;
    Xp40Field fields[64];
    int nf = 0;
    size_t i = 0;
    while (i < ilen) {
        while (i < ilen && inner[i] == ' ') i++;
        if (i >= ilen) break;
        if (nf >= 64) return 0;
        Xp40Field* f = &fields[nf];
        memset(f, 0, sizeof(*f));
        size_t nl = 0;
        while (i < ilen && inner[i] != ' ' && inner[i] != ',' &&
               inner[i] != '?' && nl + 1 < sizeof(f->name))
            f->name[nl++] = inner[i++];
        f->name[nl] = '\0';
        if (nl == 0) return 0;
        if (i < ilen && inner[i] == '?') { f->optional = 1; i++; }
        if (i + 3 < ilen && inner[i] == ' ' && inner[i + 1] == 'a' &&
            inner[i + 2] == 's' && inner[i + 3] == ' ') {
            i += 4;
            size_t ts = i;
            int depth = 0, inq = 0;
            while (i < ilen) {
                char c = inner[i];
                if (inq) {
                    if (c == '\\' && i + 1 < ilen) { i += 2; continue; }
                    if (c == '"') inq = 0;
                    i++;
                    continue;
                }
                if (c == '"') { inq = 1; i++; continue; }
                if (c == '(') { depth++; i++; continue; }
                if (c == ')') { depth--; i++; continue; }
                if (c == ',' && depth == 0) break;
                i++;
            }
            size_t te = i;
            while (te > ts && inner[te - 1] == ' ') te--;
            size_t tl = te - ts;
            if (tl >= sizeof(f->type)) tl = sizeof(f->type) - 1;
            memcpy(f->type, inner + ts, tl);
            f->type[tl] = '\0';
            if (tl && (f->type[tl - 1] == '?' || f->type[tl - 1] == '*'))
                f->optional = 1;
        } else {
            snprintf(f->type, sizeof(f->type), "item()*");
        }
        nf++;
        if (i < ilen && inner[i] == ',') { i++; continue; }
        if (i < ilen) return 0;
    }
    const char* p = raw + 4;
    while (*p == '\x02') {
        const char* ke = strchr(p + 1, '\x01');
        if (!ke) return 0;
        size_t klen = (size_t)(ke - (p + 1));
        const char* ve = ke + 1;
        const char* en = ve;
        while (*en && *en != '\x02') en++;
        int found = -1;
        for (int f = 0; f < nf; f++) {
            if (strlen(fields[f].name) == klen &&
                memcmp(fields[f].name, p + 1, klen) == 0) {
                found = f;
                break;
            }
        }
        if (found < 0) return 0;   /* entry for an undeclared field */
        fields[found].seen = 1;
        size_t vn = (size_t)(en - ve);
        char* vcopy = (char*)malloc(vn + 1);
        if (!vcopy) return 0;
        memcpy(vcopy, ve, vn);
        vcopy[vn] = '\0';
        xpath_agg_unescape_inplace(vcopy);
        Xp40Item* vitems = NULL;
        size_t vinn = 0;
        char* varena = NULL;
        int ok = 0;
        if (xp40_items_from_raw(vcopy, &vitems, &vinn, &varena)) {
            ok = xp40_seqtype_matches_items(vitems, vinn,
                                            fields[found].type);
            free(vitems);
            free(varena);
        }
        free(vcopy);
        if (!ok) return 0;
        p = en;
    }
    for (int f = 0; f < nf; f++)
        if (!fields[f].seen && !fields[f].optional) return 0;
    return 1;
}

/* Element name-test match for kind tests `element(name)` /
 * document-node(element(name)) (#2612 slice 26): supports `*`, a
 * lexical `local` / `prefix:local` (local-part compare) and the
 * XPath 4.0 EQName `Q{uri}local` (namespace URI + local name). */
static int xp40_element_name_matches(LeptrisElement el, const char* nt,
                                     size_t nl) {
    if (!el) return 0;
    if (nl == 1 && nt[0] == '*') return 1;
    const char* nm = leptris_element_name(el);
    if (!nm) return 0;
    if (nl >= 2 && nt[0] == 'Q' && nt[1] == '{') {
        size_t i = 2;
        while (i < nl && nt[i] != '}') i++;
        if (i >= nl) return 0;
        size_t ulen = i - 2;
        const char* local = nt + i + 1;
        size_t llen = nl - (i + 1);
        const char* uri = leptris_element_get_namespace_uri(el);
        if (!uri) uri = "";
        if (strlen(uri) != ulen || strncmp(uri, nt + 2, ulen) != 0)
            return 0;
        const char* c = strrchr(nm, ':');
        const char* nm_local = c ? c + 1 : nm;
        return strlen(nm_local) == llen &&
               strncmp(nm_local, local, llen) == 0;
    }
    const char* colon = memchr(nt, ':', nl);
    const char* want = colon ? colon + 1 : nt;
    size_t wlen = colon ? nl - (size_t)(colon + 1 - nt) : nl;
    const char* c = strrchr(nm, ':');
    const char* nm_local = c ? c + 1 : nm;
    return strlen(nm_local) == wlen && strncmp(nm_local, want, wlen) == 0;
}

/* Name-test slice of an `element(name, type?)` / kind-test text:
 * returns the name portion before a top-level comma. */
static size_t xp40_kind_name_len(const char* s, size_t n) {
    int depth = 0;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (c == '(') depth++;
        else if (c == ')') { if (depth) depth--; }
        else if (c == '{' && i > 0 && s[i - 1] == 'Q') {
            /* EQName URI: `}` ends it; commas inside are URI chars */
            while (i < n && s[i] != '}') i++;
        } else if (c == ',' && depth == 0) return i;
    }
    return n;
}

static int xp40_item_matches_base(const Xp40Item* it, const char* base) {
    if (base[0] == '(') {
        char** alts = NULL;
        size_t na = 0;
        if (!xp40_split_choice(base, &alts, &na)) return 0;
        int m = 0;
        for (size_t i = 0; i < na && !m; i++)
            m = xp40_item_matches_type(it, alts[i]);
        for (size_t i = 0; i < na; i++) free(alts[i]);
        free(alts);
        return m;
    }
    if (strncmp(base, "enum(", 5) == 0)
        return it->kind == 0 && xp40_enum_matches(base, it->raw);
    if (strncmp(base, "record(", 7) == 0)
        return it->kind == 0 && it->raw && xp40_record_matches(base, it->raw);
    if (strcmp(base, "item()") == 0) return 1;
    if (strcmp(base, "node()") == 0)
        return it->kind == 3 && it->node_tag >= 0 && it->node_tag <= 7;
    if (strcmp(base, "element()") == 0)
        return it->kind == 3 && it->node_tag == (int)LEPTRIS_NODE_ELEMENT;
    if (strncmp(base, "element(", 8) == 0) {
        if (!(it->kind == 3 &&
              it->node_tag == (int)LEPTRIS_NODE_ELEMENT))
            return 0;
        size_t bl = strlen(base);
        if (bl < 10 || base[bl - 1] != ')') return 0;
        size_t nl = bl - 9;
        const char* want = base + 8;
        if (nl == 1 && want[0] == '*') return 1;
        if (!it->node) return 0;
        const char* nm = leptris_element_name((LeptrisElement)it->node);
        if (!nm) return 0;
        const char* wc = memchr(want, ':', nl);
        const char* wlp = wc ? wc + 1 : want;
        size_t wlen = wc ? (size_t)(want + nl - (wc + 1)) : nl;
        const char* nlocal = strrchr(nm, ':');
        nlocal = nlocal ? nlocal + 1 : nm;
        return strlen(nlocal) == wlen && strncmp(nlocal, wlp, wlen) == 0;
    }
    if (strcmp(base, "document-node()") == 0)
        return it->kind == 3 &&
               it->node_tag == (int)LEPTRIS_NODE_TYPE_DOCUMENT;
    if (strncmp(base, "document-node(", 14) == 0) {
        if (!(it->kind == 3 &&
              it->node_tag == (int)LEPTRIS_NODE_TYPE_DOCUMENT))
            return 0;
        size_t bl = strlen(base);
        if (bl < 16 || base[bl - 1] != ')') return 0;
        size_t il = bl - 15;
        if (il == 0) return 1;
        char inner[256];
        if (il >= sizeof(inner)) return 0;
        memcpy(inner, base + 14, il);
        inner[il] = '\0';
        if (strncmp(inner, "element(", 8) != 0) return 0;
        size_t wl = il - 9;
        const char* want = inner + 8;
        if (wl == 1 && want[0] == '*') return 1;
        if (!it->node) return 0;
        LeptrisDocument doc = ((LeptrisDocumentNode*)it->node)->doc;
        if (!doc) return 0;
        LeptrisElement root = leptris_document_root(doc);
        if (!root) return 0;
        const char* nm = leptris_element_name(root);
        if (!nm) return 0;
        const char* wc = memchr(want, ':', wl);
        const char* nlocal = strrchr(nm, ':');
        wl = wc ? (size_t)(want + wl - (wc + 1)) : wl;
        const char* wlp = wc ? wc + 1 : want;
        nlocal = nlocal ? nlocal + 1 : nm;
        return strlen(nlocal) == wl && strncmp(nlocal, wlp, wl) == 0;
    }
    if (strcmp(base, "attribute()") == 0 ||
        strncmp(base, "attribute(", 10) == 0)
        return it->kind == 3 && it->node_tag == (int)LEPTRIS_NODE_ATTRIBUTE;
    if (strcmp(base, "text()") == 0)
        return it->kind == 3 && (it->node_tag == 1 || it->node_tag == 3);
    if (strcmp(base, "comment()") == 0)
        return it->kind == 3 && it->node_tag == 2;
    if (strcmp(base, "processing-instruction()") == 0)
        return it->kind == 3 && it->node_tag == 4;
    if (strncmp(base, "map(", 4) == 0 && strcmp(base, "map(*)") != 0) {
        /* typed map(K, V) (XPath 4.0 / 3.1 map test) */
        if (!(it->kind == 0 && it->raw &&
              strncmp(it->raw, "\x03MAP", 4) == 0))
            return 0;
        size_t bl = strlen(base);
        if (bl < 8 || base[bl - 1] != ')') return 0;
        const char* inner = base + 4;
        size_t il = bl - 5;
        int depth = 0, inq = 0;
        size_t comma = (size_t)-1;
        for (size_t i = 0; i < il; i++) {
            char c = inner[i];
            if (inq) {
                if (c == '\\' && i + 1 < il) { i++; continue; }
                if (c == '"') inq = 0;
                continue;
            }
            if (c == '"') { inq = 1; continue; }
            if (c == '(') { depth++; continue; }
            if (c == ')') { depth--; continue; }
            if (c == ',' && depth == 0) { comma = i; break; }
        }
        if (comma == (size_t)-1 || comma >= 256 ||
            il - comma - 1 >= 256)
            return 0;
        char ktype[256], vtype[256];
        memcpy(ktype, inner, comma);
        ktype[comma] = '\0';
        memcpy(vtype, inner + comma + 1, il - comma - 1);
        vtype[il - comma - 1] = '\0';
        const char* p = it->raw + 4;
        while (*p == '\x02') {
            const char* ke = strchr(p + 1, '\x01');
            if (!ke) return 0;
            const char* ve = ke + 1;
            const char* en = ve;
            while (*en && *en != '\x02') en++;
            size_t kl = (size_t)(ke - (p + 1));
            if (kl >= 256) return 0;
            char kbuf[256];
            memcpy(kbuf, p + 1, kl);
            kbuf[kl] = '\0';
            Xp40Item kit;
            xp40_classify_atomic_raw(&kit, kbuf, 1);
            if (!xp40_item_matches_type(&kit, ktype)) return 0;
            size_t vn = (size_t)(en - ve);
            char* vcopy = (char*)malloc(vn + 1);
            if (!vcopy) return 0;
            memcpy(vcopy, ve, vn);
            vcopy[vn] = '\0';
            Xp40Item* vitems = NULL;
            size_t vinn = 0;
            char* varena = NULL;
            int ok = 0;
            if (xp40_items_from_raw(vcopy, &vitems, &vinn, &varena)) {
                ok = xp40_seqtype_matches_items(vitems, vinn, vtype);
                free(vitems);
                free(varena);
            }
            free(vcopy);
            if (!ok) return 0;
            p = en;
        }
        return 1;
    }
    if (strncmp(base, "array(", 6) == 0 && strcmp(base, "array(*)") != 0) {
        /* typed array(T) (XQuery 4.0 destructuring let `as` / instance
         * of): the array carrier's every member sequence matches T. */
        if (!(it->kind == 0 && it->raw &&
              xpath_carrier_is_array(it->raw)))
            return 0;
        size_t bl = strlen(base);
        if (bl < 8 || base[bl - 1] != ')') return 0;
        char mtype[512];
        size_t ml = bl - 7;
        if (ml >= sizeof(mtype)) return 0;
        memcpy(mtype, base + 6, ml);
        mtype[ml] = '\0';
        {
            size_t a = 0, b = ml;
            while (a < b && mtype[a] == ' ') a++;
            while (b > a && mtype[b - 1] == ' ') b--;
            memmove(mtype, mtype + a, b - a);
            mtype[b - a] = '\0';
        }
        char** ks = NULL;
        char** vs = NULL;
        size_t n = 0;
        if (!xpath_agg_entries_raw(it->raw, &ks, &vs, &n)) return 0;
        int ok = 1;
        for (size_t i = 0; i < n && ok; i++) {
            Xp40Item* vitems = NULL;
            size_t vinn = 0;
            char* varena = NULL;
            if (xp40_items_from_raw(vs[i], &vitems, &vinn, &varena)) {
                ok = xp40_seqtype_matches_items(vitems, vinn, mtype);
                free(vitems);
                free(varena);
            } else {
                ok = 0;
            }
        }
        for (size_t i = 0; i < n; i++) {
            free(ks[i]);
            free(vs[i]);
        }
        free(ks);
        free(vs);
        return ok;
    }
    if (strcmp(base, "array(*)") == 0 || strcmp(base, "map(*)") == 0) {
        /* XPath 4.0 map(*) / array(*): the carrier magic decides
         * (#2612 slice 17 — maps "\x03MAP", arrays "\x03LST"; the old
         * dense-nonempty heuristic could not tell empty [] from
         * map{} and misread dense-keyed maps as arrays). */
        const char* raw = (it->kind == 0) ? it->raw : NULL;
        if (!raw || raw[0] != '\x03') return 0;
        return base[0] == 'a' ? xpath_carrier_is_array(raw)
                              : xpath_carrier_is_map(raw);
    }
    if (strcmp(base, "xs:numeric") == 0) return it->kind == 1;
    {
        /* typed atomics may ride a 2-byte marker ("\x03X…") — strip it
         * for the lexical validators. A bare "\x03E" (no payload) is
         * the empty-sequence marker, not an xs:date carrier. */
        const char* atext = it->raw ? it->raw : "";
        if (atext[0] == '\x03' && atext[1] && atext[2] &&
            !xpath_carrier_is_agg(atext) &&
            strncmp(atext, "\x03SEQ", 4) != 0)
            atext += 2;
        /* QName keys/items ride the \x03Z canonical-expanded mark. */
        if (strcmp(base, "xs:QName") == 0)
            return it->kind == 0 && it->raw && it->raw[0] == '\x03' &&
                   it->raw[1] == 'Z';
        int is_string_ty = strcmp(base, "xs:string") == 0 ||
                           strcmp(base, "xs:anyURI") == 0 ||
                           strcmp(base, "xs:untypedAtomic") == 0;
        int is_bool_ty = strcmp(base, "xs:boolean") == 0;
        int is_int_ty =
            strcmp(base, "xs:integer") == 0 || strcmp(base, "xs:int") == 0 ||
            strcmp(base, "xs:long") == 0 || strcmp(base, "xs:short") == 0 ||
            strcmp(base, "xs:byte") == 0 ||
            strcmp(base, "xs:nonNegativeInteger") == 0 ||
            strcmp(base, "xs:nonPositiveInteger") == 0 ||
            strcmp(base, "xs:positiveInteger") == 0 ||
            strcmp(base, "xs:negativeInteger") == 0 ||
            strcmp(base, "xs:unsignedLong") == 0 ||
            strcmp(base, "xs:unsignedInt") == 0 ||
            strcmp(base, "xs:unsignedShort") == 0 ||
            strcmp(base, "xs:unsignedByte") == 0;
        int is_num_ty = strcmp(base, "xs:decimal") == 0 ||
                        strcmp(base, "xs:double") == 0 ||
                        strcmp(base, "xs:float") == 0 || is_int_ty;
        if (is_string_ty) return it->kind == 0;
        if (is_bool_ty)
            return it->kind == 2 ||
                   (it->kind == 0 &&
                    (strcmp(atext, "true") == 0 ||
                     strcmp(atext, "false") == 0));
        if (strcmp(base, "xs:date") == 0)
            return it->kind == 0 && xq_valid_date(atext);
        if (strcmp(base, "xs:dateTime") == 0)
            return it->kind == 0 && xq_valid_datetime(atext);
        if (strcmp(base, "xs:time") == 0) {
            double c;
            return it->kind == 0 &&
                   leptris_time_norm_seconds(atext, &c, NULL);
        }
        if (strcmp(base, "xs:hexBinary") == 0)
            return it->kind == 0 && xq_valid_hex(atext);
        if (strcmp(base, "xs:base64Binary") == 0)
            return it->kind == 0 && xq_valid_base64(atext);
        if (strcmp(base, "xs:gYear") == 0)
            return it->kind == 0 && xq_valid_gyear(atext);
        if (strcmp(base, "xs:gYearMonth") == 0)
            return it->kind == 0 && xq_valid_gyearmonth(atext);
        if (strcmp(base, "xs:gMonthDay") == 0)
            return it->kind == 0 && xq_valid_gmonthday(atext);
        if (strcmp(base, "xs:gDay") == 0)
            return it->kind == 0 && xq_valid_gday(atext);
        if (strcmp(base, "xs:gMonth") == 0)
            return it->kind == 0 && xq_valid_gmonth(atext);
        if (strcmp(base, "xs:yearMonthDuration") == 0) {
            double m;
            return it->kind == 0 && leptris_dur_try_months(atext, &m);
        }
        if (strcmp(base, "xs:dayTimeDuration") == 0) {
            double x;
            return it->kind == 0 && leptris_dur_try_seconds(atext, &x);
        }
        if (strcmp(base, "xs:duration") == 0) {
            double m, x;
            return it->kind == 0 &&
                   (leptris_dur_try_months(atext, &m) ||
                    leptris_dur_try_seconds(atext, &x));
        }
        /* Map field values and literal atoms ride plain lexicals (a
         * scalar `3` in a map is stored as "3"), so a numeric target
         * accepts a numeric lexical. */
        if (is_int_ty) {
            if (it->kind == 1) return it->is_int;
            if (it->kind == 0 && it->raw && it->raw[0] &&
                it->raw[0] != '\x03')
                return xq_numeric_lexical(it->raw) &&
                       !strchr(it->raw, '.') && !strchr(it->raw, 'e') &&
                       !strchr(it->raw, 'E');
            return 0;
        }
        if (is_num_ty) {
            if (it->kind == 1) return 1;
            if (it->kind == 0 && it->raw && it->raw[0] &&
                it->raw[0] != '\x03')
                return xq_numeric_lexical(it->raw);
            return 0;
        }
    }
    return 0;
}

static int xp40_item_matches_type(const Xp40Item* it, const char* type) {
    if (!type) return 0;
    size_t tl = strlen(type);
    while (tl > 0 && (type[tl - 1] == '?' || type[tl - 1] == '*' ||
                      type[tl - 1] == '+'))
        tl--;
    char buf[1024];
    if (tl >= sizeof(buf)) tl = sizeof(buf) - 1;
    memcpy(buf, type, tl);
    buf[tl] = '\0';
    return xp40_item_matches_base(it, buf);
}

static int xp40_seqtype_matches_items(const Xp40Item* items, size_t n,
                                      const char* ty) {
    if (!ty) return 0;
    if (strcmp(ty, "empty-sequence()") == 0) return n == 0;
    size_t tl = strlen(ty);
    char occ = 0;
    if (tl > 0 && (ty[tl - 1] == '?' || ty[tl - 1] == '*' ||
                   ty[tl - 1] == '+')) {
        occ = ty[tl - 1];
        tl--;
    }
    int card = occ == 0 ? (n == 1)
               : occ == '?' ? (n <= 1)
               : occ == '+' ? (n >= 1) : 1;
    if (!card) return 0;
    char buf[1024];
    if (tl >= sizeof(buf)) tl = sizeof(buf) - 1;
    memcpy(buf, ty, tl);
    buf[tl] = '\0';
    for (size_t i = 0; i < n; i++)
        if (!xp40_item_matches_base(&items[i], buf)) return 0;
    return 1;
}

static int xp40_complex_instance_of(struct leptris_xpath_result* v, char occ,
                                    const char* base) {
    Xp40Item* items = NULL;
    size_t n = 0;
    if (!xp40_collect_items(v, &items, &n)) return 0;
    int card = occ == 0 ? (n == 1)
               : occ == '?' ? (n <= 1)
               : occ == '+' ? (n >= 1) : 1;
    int m = card;
    for (size_t i = 0; i < n && m; i++)
        if (!xp40_item_matches_base(&items[i], base)) m = 0;
    free(items);
    return m;
}

/* ---- castable / cast for enum(...) and choice (T1|T2|…) ---- */

static int xp40_alt_castable(struct leptris_xpath_result* v,
                             const char* base) {
    if (strncmp(base, "enum(", 5) == 0) {
        char* s = xpath_to_string(v);
        int ok = s && xp40_enum_matches(base, s);
        free(s);
        return ok;
    }
    if (strcmp(base, "xs:string") == 0 || strcmp(base, "xs:anyURI") == 0 ||
        strcmp(base, "xs:untypedAtomic") == 0)
        return 1;
    if (strcmp(base, "xs:boolean") == 0) {
        char* s = xpath_to_string(v);
        int ok = s && (strcmp(s, "true") == 0 || strcmp(s, "false") == 0 ||
                       strcmp(s, "1") == 0 || strcmp(s, "0") == 0);
        free(s);
        return ok;
    }
    if (strcmp(base, "xs:date") == 0) {
        char* s = xpath_to_string(v);
        int ok = s && xq_valid_date(s);
        free(s);
        return ok;
    }
    if (strcmp(base, "xs:dateTime") == 0) {
        char* s = xpath_to_string(v);
        int ok = s && xq_valid_datetime(s);
        free(s);
        return ok;
    }
    if (strcmp(base, "xs:time") == 0) {
        char* s = xpath_to_string(v);
        double c;
        int ok = s && leptris_time_norm_seconds(s, &c, NULL);
        free(s);
        return ok;
    }
    if (strcmp(base, "xs:hexBinary") == 0) {
        char* s = xpath_to_string(v);
        int ok = s && xq_valid_hex(s);
        free(s);
        return ok;
    }
    if (strcmp(base, "xs:base64Binary") == 0) {
        char* s = xpath_to_string(v);
        int ok = s && xq_valid_base64(s);
        free(s);
        return ok;
    }
    if (strcmp(base, "xs:gYear") == 0) {
        char* s = xpath_to_string(v);
        int ok = s && xq_valid_gyear(s);
        free(s);
        return ok;
    }
    if (strcmp(base, "xs:gYearMonth") == 0) {
        char* s = xpath_to_string(v);
        int ok = s && xq_valid_gyearmonth(s);
        free(s);
        return ok;
    }
    if (strcmp(base, "xs:gMonthDay") == 0) {
        char* s = xpath_to_string(v);
        int ok = s && xq_valid_gmonthday(s);
        free(s);
        return ok;
    }
    if (strcmp(base, "xs:gDay") == 0) {
        char* s = xpath_to_string(v);
        int ok = s && xq_valid_gday(s);
        free(s);
        return ok;
    }
    if (strcmp(base, "xs:gMonth") == 0) {
        char* s = xpath_to_string(v);
        int ok = s && xq_valid_gmonth(s);
        free(s);
        return ok;
    }
    if (strcmp(base, "xs:integer") == 0 || strcmp(base, "xs:double") == 0 ||
        strcmp(base, "xs:decimal") == 0 || strcmp(base, "xs:float") == 0 ||
        strcmp(base, "xs:long") == 0 || strcmp(base, "xs:int") == 0 ||
        strcmp(base, "xs:short") == 0 || strcmp(base, "xs:byte") == 0 ||
        strncmp(base, "xs:unsigned", 11) == 0 ||
        strstr(base, "Integer") != NULL) {
        int integral_ty = strcmp(base, "xs:double") != 0 &&
                          strcmp(base, "xs:float") != 0 &&
                          strcmp(base, "xs:decimal") != 0;
        char* s = xpath_to_string(v);
        int ok = 0;
        if (s) {
            char* end = NULL;
            strtod(s, &end);
            while (end && *end == ' ') end++;
            ok = end && *end == '\0' && s[0] != '\0';
            if (ok && integral_ty && v->type == XPATH_RESULT_STRING) {
                const char* q = s + (s[0] == '-');
                if (!*q) ok = 0;
                for (; *q && ok; q++)
                    if (*q < '0' || *q > '9') ok = 0;
            }
            free(s);
        }
        return ok;
    }
    if (xq_atomic_family_mark(base)) {
        char* s = xpath_to_string(v);
        int ok = s != NULL;
        free(s);
        return ok;
    }
    return 0;
}

/* Common cast error helper for the 4.0 P3 types. */
static struct leptris_xpath_result* xp40_cast_error(XPathContext* ctx,
                                                   const char* base) {
    snprintf(ctx->error_code, sizeof(ctx->error_code), "FORG0001");
    snprintf(ctx->error_msg, sizeof(ctx->error_msg), "Cannot cast to %s",
             base);
    return NULL;
}

/* Cast one value to `base` (consumes v). */
static struct leptris_xpath_result* xp40_alt_cast(XPathContext* ctx,
                                                 struct leptris_xpath_result* v,
                                                 const char* base) {
    if (strncmp(base, "enum(", 5) == 0) {
        char* s = xpath_to_string(v);
        xpath_result_free_ctx(ctx, v);
        if (!s || !xp40_enum_matches(base, s)) {
            free(s);
            return xp40_cast_error(ctx, base);
        }
        struct leptris_xpath_result* out =
            xpath_result_new_ctx(ctx, XPATH_RESULT_STRING);
        if (!out) { free(s); return NULL; }
        out->value.string_value = s;
        return out;
    }
    if (strcmp(base, "xs:string") == 0 || strcmp(base, "xs:anyURI") == 0 ||
        strcmp(base, "xs:untypedAtomic") == 0) {
        struct leptris_xpath_result* out =
            xpath_result_new_ctx(ctx, XPATH_RESULT_STRING);
        if (out) out->value.string_value = xpath_to_string(v);
        xpath_result_free_ctx(ctx, v);
        return out;
    }
    if (xq_atomic_family_mark(base)) {
        struct leptris_xpath_result* out =
            xpath_result_new_ctx(ctx, XPATH_RESULT_STRING);
        if (out) {
            out->value.string_value = xpath_to_string(v);
            out->atomic_type = xq_atomic_type_stable(base);
        }
        xpath_result_free_ctx(ctx, v);
        return out;
    }
    if (strcmp(base, "xs:boolean") == 0) {
        char* bs = xpath_to_string(v);
        struct leptris_xpath_result* out =
            xpath_result_new_ctx(ctx, XPATH_RESULT_BOOLEAN);
        if (out)
            out->value.boolean_value =
                bs && (strcmp(bs, "true") == 0 || strcmp(bs, "1") == 0);
        free(bs);
        xpath_result_free_ctx(ctx, v);
        return out;
    }
    {
        char* s = xpath_to_string(v);
        if (v->type == XPATH_RESULT_STRING &&
            !xq_numeric_lexical(s ? s : "")) {
            free(s);
            xpath_result_free_ctx(ctx, v);
            return xp40_cast_error(ctx, base);
        }
        free(s);
        double d = xpath_to_number(v);
        if (strcmp(base, "xs:integer") == 0 || strstr(base, "Integer") ||
            strcmp(base, "xs:long") == 0 || strcmp(base, "xs:int") == 0 ||
            strcmp(base, "xs:short") == 0 || strcmp(base, "xs:byte") == 0 ||
            strncmp(base, "xs:unsigned", 11) == 0)
            d = (d < 0) ? ceil(d) : floor(d);
        if (strcmp(base, "xs:float") == 0) d = (double)(float)d;
        struct leptris_xpath_result* out =
            xpath_result_new_ctx(ctx, XPATH_RESULT_NUMBER);
        if (out) {
            out->value.number_value = d;
            if (strcmp(base, "xs:float") == 0)
                out->atomic_type = "xs:float";
            else if (strcmp(base, "xs:decimal") == 0) {
                out->atomic_type = "xs:decimal";
                out->decimal_lex = xpath_number_to_string_xq_typed(d, 0);
            }
        }
        xpath_result_free_ctx(ctx, v);
        return out;
    }
}

/* First castable alternative of a choice type (malloc'd base name). */
static char* xp40_choice_pick(struct leptris_xpath_result* v,
                              const char* base) {
    char** alts = NULL;
    size_t na = 0;
    if (!xp40_split_choice(base, &alts, &na)) return NULL;
    char* chosen = NULL;
    for (size_t i = 0; i < na; i++) {
        /* strip an alternative's own occurrence indicator */
        size_t al = strlen(alts[i]);
        char occ = 0;
        if (al > 0 && (alts[i][al - 1] == '?' || alts[i][al - 1] == '*' ||
                       alts[i][al - 1] == '+')) {
            occ = alts[i][al - 1];
            alts[i][al - 1] = '\0';
        }
        (void)occ;
        if (alts[i][0] != '(' && xp40_alt_castable(v, alts[i])) {
            chosen = leptris_strdup(alts[i]);
            break;
        }
    }
    for (size_t i = 0; i < na; i++) free(alts[i]);
    free(alts);
    return chosen;
}

/* ---- closure parameter/return type annotations (#2612) ----
 * The inline-fn parser stores a parameter as "name" or "name\x0Btype"
 * and appends "\x0D" + return type to the params string. Only the P3
 * types (enum/record/choice) are enforced; builtin annotations stay
 * advisory (dynamic typing). */
static void xp40_param_name(const char* param, const char* ne, char* out,
                            size_t cap) {
    const char* e = param;
    while (e < ne && *e != '\x0B' && *e != '\x0D') e++;
    size_t n = (size_t)(e - param);
    if (n >= cap) n = cap - 1;
    memcpy(out, param, n);
    out[n] = '\0';
}

static void xp40_param_type(const char* param, const char* ne, char* out,
                            size_t cap) {
    out[0] = '\0';
    const char* ts = NULL;
    for (const char* q = param; q < ne; q++) {
        if (*q == '\x0B') { ts = q + 1; break; }
        if (*q == '\x0D') break;
    }
    if (!ts) return;
    const char* te = ts;
    while (te < ne && *te != '\x0D') te++;
    size_t n = (size_t)(te - ts);
    if (n >= cap) n = cap - 1;
    memcpy(out, ts, n);
    out[n] = '\0';
}

static void xp40_return_type(const char* p, const char* pe, char* out,
                             size_t cap) {
    out[0] = '\0';
    const char* rs = NULL;
    for (const char* q = p; q < pe; q++) {
        if (*q == '\x0D') { rs = q + 1; break; }
    }
    if (!rs) return;
    size_t n = (size_t)(pe - rs);
    if (n >= cap) n = cap - 1;
    memcpy(out, rs, n);
    out[n] = '\0';
}

static int xp40_type_is_enforced(const char* ty) {
    return ty && ty[0] &&
           (ty[0] == '(' || strncmp(ty, "enum(", 5) == 0 ||
            strncmp(ty, "record(", 7) == 0);
}

static int xp40_result_matches_type(struct leptris_xpath_result* v,
                                    const char* ty) {
    Xp40Item* items = NULL;
    size_t n = 0;
    if (!xp40_collect_items(v, &items, &n)) return 0;
    int ok = xp40_seqtype_matches_items(items, n, ty);
    free(items);
    return ok;
}

/* #2612 slice 17: exported sequence-type check for XQuery FLWOR `as`
 * declarations (for member/key/value type declarations). */
int xpath_result_matches_sequence_type(struct leptris_xpath_result* v,
                                       const char* ty) {
    if (!v || !ty || !*ty) return 0;
    return xp40_result_matches_type(v, ty);
}

/* ---- XQuery 4.0 `let … as` type checks and destructuring bindings
 * (#2612 slice 29) ----
 *
 * Shared by the XQuery FLWOR clause evaluator (xquery.c) and the
 * XPath expression-level LET. `pat_vars` encodes the pattern entries
 * as '\x01'-joined "name\x02type" (type canonical, may be empty). */

static void xp_let_set_error(XPathContext* ctx, const char* code,
                             const char* msg) {
    if (!ctx) return;
    snprintf(ctx->error_code, sizeof(ctx->error_code), "%s", code);
    snprintf(ctx->error_msg, sizeof(ctx->error_msg), "%s", msg);
}

int xpath_let_check_type(XPathContext* ctx, const char* type,
                         struct leptris_xpath_result* v) {
    if (!type || !*type) return 1;
    if (v && xp40_result_matches_type(v, type)) return 1;
    /* Function-conversion atomization: node items convert to their
     * string values when the declared type is an atomic / enum /
     * choice type (`let $x as enum("a","d") := parse-xml('<_>d</_>')`). */
    if (v && v->type == XPATH_RESULT_NODESET && v->value.nodeset_value) {
        XPathNodeSet* ns = v->value.nodeset_value;
        int any_real = 0;
        for (size_t i = 0; i < ns->count; i++) {
            void* nd = ns->nodes[i];
            int ty = nd ? (int)XPATH_NODE_TYPE(nd) : -1;
            if (ty >= 0 && ty != (int)LEPTRIS_NODE_TEXT) {
                any_real = 1;
                break;
            }
        }
        if (any_real) {
            XPathNodeSet* conv = xpath_nodeset_new();
            if (conv) {
                int made = 0;
                for (size_t i = 0; i < ns->count; i++) {
                    void* nd = ns->nodes[i];
                    if (!nd) continue;
                    char* s = get_node_text(nd);
                    XPathTextNode* tn = xpath_synth_text(
                        s ? s : "", s ? strlen(s) : 0);
                    free(s);
                    if (tn) {
                        xpath_nodeset_add(conv, tn);
                        made = 1;
                    }
                }
                conv->owns_synthetic_text = made;
                conv->is_sequence = 1;
                struct leptris_xpath_result* cr =
                    xpath_result_new(XPATH_RESULT_NODESET);
                int ok = 0;
                if (cr) {
                    cr->value.nodeset_value = conv;
                    ok = xp40_result_matches_type(cr, type);
                    xpath_result_free(cr);
                } else {
                    xpath_nodeset_free(conv);
                }
                if (ok) return 1;
            }
        }
    }
    if (ctx) {
        char msg[256];
        snprintf(msg, sizeof(msg),
                 "let binding does not match declared type %s", type);
        xp_let_set_error(ctx, "XPTY0004", msg);
    }
    return 0;
}

/* Clone one member of a source nodeset into a pattern binding result. */
static void xp_let_add_member(XPathNodeSet* dst, void* nd, int* made_synth) {
    if (!nd) return;
    int ty = (int)XPATH_NODE_TYPE(nd);
    if (ty == (int)LEPTRIS_NODE_TEXT) {
        const char* c = ((XPathTextNode*)nd)->content;
        XPathTextNode* tn =
            xpath_synth_text(c ? c : "", c ? strlen(c) : 0);
        if (tn) xpath_nodeset_add(dst, tn);
        *made_synth = 1;
    } else if (ty == (int)LEPTRIS_NODE_ATTRIBUTE) {
        LeptrisAttributeNode* a = (LeptrisAttributeNode*)nd;
        LeptrisAttributeNode* c = LEPTRIS_ALLOC(LeptrisAttributeNode);
        if (c) {
            memset(c, 0, sizeof(*c));
            c->node_type = LEPTRIS_NODE_ATTRIBUTE;
            c->name = a->name ? leptris_strdup(a->name) : NULL;
            c->value = a->value ? leptris_strdup(a->value) : NULL;
            c->namespace_uri = a->namespace_uri
                                   ? leptris_strdup(a->namespace_uri)
                                   : NULL;
            c->owner = a->owner;
            xpath_nodeset_add(dst, c);
            dst->owns_attributes = 1;
        }
    } else if (ty == (int)LEPTRIS_NODE_NAMESPACE) {
        LeptrisNamespaceNode* ns = (LeptrisNamespaceNode*)nd;
        LeptrisNamespaceNode* c = LEPTRIS_ALLOC(LeptrisNamespaceNode);
        if (c) {
            memset(c, 0, sizeof(*c));
            c->node_type = LEPTRIS_NODE_NAMESPACE;
            c->prefix = ns->prefix ? leptris_strdup(ns->prefix) : NULL;
            c->uri = ns->uri ? leptris_strdup(ns->uri) : NULL;
            c->owner = ns->owner;
            xpath_nodeset_add(dst, c);
            dst->owns_namespaces = 1;
        }
    } else {
        xpath_nodeset_add(dst, nd);
    }
}

static struct leptris_xpath_result* xp_let_ns_result(XPathNodeSet* ns) {
    struct leptris_xpath_result* r =
        xpath_result_new(XPATH_RESULT_NODESET);
    if (!r) {
        xpath_nodeset_free(ns);
        return NULL;
    }
    r->value.nodeset_value = ns;
    return r;
}

static char* xp_let_dup_span(const char* a, const char* b) {
    size_t n = (size_t)(b - a);
    char* s = (char*)malloc(n + 1);
    if (!s) return NULL;
    if (n) memcpy(s, a, n);
    s[n] = '\0';
    return s;
}

/* Bind a result value to a variable as a nodeset (scalars become one
 * marked synthetic text member, mirroring the FLWOR xq_bind). Records
 * the variable name in the caller's cleanup list. */
static int xp_let_bind_result(XPathContext* ctx, const char* name,
                              struct leptris_xpath_result* v,
                              char*** names_out, size_t* n_out,
                              size_t* cap_out) {
    if (!v || !name) return 0;
    XPathNodeSet* ns = NULL;
    if (v->type == XPATH_RESULT_NODESET && v->value.nodeset_value) {
        ns = xpath_nodeset_deep_copy(v->value.nodeset_value);
    } else {
        ns = xpath_nodeset_new();
        if (ns) {
            ns->owns_synthetic_text = 1;
            if (v->type == XPATH_RESULT_NUMBER) {
                char* s = xpath_to_string(v);
                size_t sl = s ? strlen(s) : 0;
                char* marked = (char*)malloc(sl + 3);
                if (marked) {
                    marked[0] = '\x03';
                    marked[1] =
                        (v->atomic_type &&
                         strcmp(v->atomic_type, "xs:float") == 0)
                            ? 'F'
                        : (v->atomic_type &&
                           strcmp(v->atomic_type, "xs:decimal") == 0)
                            ? 'D'
                        : (v->atomic_type &&
                           strcmp(v->atomic_type, "xs:double") == 0)
                            ? 'O' : 'N';
                    if (sl) memcpy(marked + 2, s, sl);
                    marked[2 + sl] = 0;
                    XPathTextNode* tn =
                        xpath_synth_text(marked, sl + 2);
                    free(marked);
                    if (tn) xpath_nodeset_add(ns, tn);
                }
                free(s);
            } else if (v->type == XPATH_RESULT_BOOLEAN) {
                const char* bm = v->value.boolean_value
                                     ? "\x03" "Bt"
                                     : "\x03" "Bf";
                XPathTextNode* tn = xpath_synth_text(bm, 3);
                if (tn) xpath_nodeset_add(ns, tn);
            } else {
                char* s = xpath_to_string(v);
                XPathTextNode* tn = xpath_synth_text(
                    s ? s : "", s ? strlen(s) : 0);
                free(s);
                if (tn) xpath_nodeset_add(ns, tn);
            }
        }
    }
    if (!ns) return 0;
    XPathVariable* var = xpath_variable_set_add(
        (XPathVariableSet*)ctx->variable_set, name,
        XPATH_VAR_TYPE_NODE_SET);
    if (!var) {
        xpath_nodeset_free(ns);
        return 0;
    }
    xpath_variable_set_nodeset(var, ns);
    int seen = 0;
    for (size_t i = 0; i < *n_out; i++)
        if (strcmp((*names_out)[i], name) == 0) {
            seen = 1;
            break;
        }
    if (!seen) {
        if (*n_out == *cap_out) {
            size_t nc = *cap_out ? *cap_out * 2 : 8;
            char** grown = (char**)realloc(*names_out,
                                           nc * sizeof(char*));
            if (!grown) return 1;
            *names_out = grown;
            *cap_out = nc;
        }
        char* copy = leptris_strdup(name);
        if (copy) (*names_out)[(*n_out)++] = copy;
    }
    return 1;
}

void xpath_let_pattern_free_names(char** names, size_t n) {
    if (!names) return;
    for (size_t i = 0; i < n; i++) free(names[i]);
    free(names);
}

/* Raw aggregate carrier held by a single-item result, when it is the
 * requested kind. NULL otherwise. */
static char* xp_let_result_carrier(struct leptris_xpath_result* v,
                                   int want_array) {
    if (!v) return NULL;
    const char* c = NULL;
    if (v->type == XPATH_RESULT_NODESET && v->value.nodeset_value &&
        v->value.nodeset_value->count == 1) {
        void* nd = v->value.nodeset_value->nodes[0];
        if (nd && (int)XPATH_NODE_TYPE(nd) == (int)LEPTRIS_NODE_TEXT)
            c = ((XPathTextNode*)nd)->content;
    } else if (v->type == XPATH_RESULT_STRING) {
        c = v->value.string_value;
    }
    if (!c || c[0] != '\x03') return NULL;
    if (want_array ? !xpath_carrier_is_array(c)
                   : !xpath_carrier_is_map(c))
        return NULL;
    return leptris_strdup(c);
}

/* Sequence destructuring of a nodeset RHS. */
static int xp_let_destructure_seq(XPathContext* ctx,
                                  char** names, char** types, size_t nv,
                                  struct leptris_xpath_result* v,
                                  char*** bound, size_t* nbound,
                                  size_t* bcap) {
    XPathNodeSet* src =
        (v->type == XPATH_RESULT_NODESET) ? v->value.nodeset_value : NULL;
    if (src) {
        size_t cnt = src->count;
        if (cnt == 1 && src->nodes[0] &&
            (int)XPATH_NODE_TYPE(src->nodes[0]) ==
                (int)LEPTRIS_NODE_TEXT) {
            const char* cc =
                ((XPathTextNode*)src->nodes[0])->content;
            if (cc && cc[0] == '\x03' && cc[1] == 'E' && cc[2] == 0)
                cnt = 0;
        }
        for (size_t i = 0; i < nv; i++) {
            size_t start = i;
            size_t end = (i + 1 == nv) ? cnt : i + 1;
            if (start > cnt) start = cnt;
            if (end > cnt) end = cnt;
            XPathNodeSet* ns = xpath_nodeset_new();
            if (!ns) return 0;
            int made = 0;
            for (size_t j = start; j < end; j++)
                xp_let_add_member(ns, src->nodes[j], &made);
            ns->owns_synthetic_text = made;
            ns->is_sequence = 1;
            struct leptris_xpath_result* sr = xp_let_ns_result(ns);
            int ok = sr != NULL;
            if (ok && types[i] && types[i][0] &&
                !xpath_let_check_type(ctx, types[i], sr))
                ok = 0;
            if (ok)
                ok = xp_let_bind_result(ctx, names[i], sr, bound,
                                        nbound, bcap);
            if (sr) xpath_result_free(sr);
            if (!ok) return 0;
        }
        return 1;
    }
    /* Scalar RHS: item 0 only. */
    for (size_t i = 0; i < nv; i++) {
        if (i == 0) {
            int ok = 1;
            if (types[0] && types[0][0] &&
                !xpath_let_check_type(ctx, types[0], v))
                ok = 0;
            if (ok)
                ok = xp_let_bind_result(ctx, names[0], v, bound,
                                        nbound, bcap);
            if (!ok) return 0;
        } else {
            XPathNodeSet* ns = xpath_nodeset_new();
            if (!ns) return 0;
            ns->is_sequence = 1;
            struct leptris_xpath_result* sr = xp_let_ns_result(ns);
            int ok = sr != NULL;
            if (ok && types[i] && types[i][0] &&
                !xpath_let_check_type(ctx, types[i], sr))
                ok = 0;
            if (ok)
                ok = xp_let_bind_result(ctx, names[i], sr, bound,
                                        nbound, bcap);
            if (sr) xpath_result_free(sr);
            if (!ok) return 0;
        }
    }
    return 1;
}

/* Flatten a single array item result into a sequence result of its
 * member items (XQuery 4.0 sequence-pattern declared-type coercion:
 * `let $($x, $y, $z) as xs:integer* := [3, 4, 5]`). NULL when the
 * value is not an array. */
static struct leptris_xpath_result* xp_let_flatten_array(
        struct leptris_xpath_result* v) {
    char* raw = xp_let_result_carrier(v, 1);
    if (!raw) return NULL;
    char** keys = NULL;
    char** vals = NULL;
    size_t ne = 0;
    XPathNodeSet* flat = NULL;
    if (xpath_agg_entries_raw(raw, &keys, &vals, &ne)) {
        flat = xpath_nodeset_new();
        if (flat) {
            int made = 0;
            for (size_t k = 0; k < ne; k++) {
                struct leptris_xpath_result* vr =
                    xpath_agg_value_result(vals[k]);
                if (!vr) continue;
                if (vr->type == XPATH_RESULT_NODESET &&
                    vr->value.nodeset_value) {
                    XPathNodeSet* mns = vr->value.nodeset_value;
                    for (size_t j = 0; j < mns->count; j++)
                        xp_let_add_member(flat, mns->nodes[j],
                                          &made);
                } else {
                    char* s = xpath_to_string(vr);
                    XPathTextNode* tn = xpath_synth_text(
                        s ? s : "", s ? strlen(s) : 0);
                    free(s);
                    if (tn) {
                        xpath_nodeset_add(flat, tn);
                        made = 1;
                    }
                }
                xpath_result_free(vr);
            }
            flat->owns_synthetic_text = made;
            flat->is_sequence = 1;
        }
    }
    for (size_t k = 0; k < ne; k++) {
        free(keys ? keys[k] : NULL);
        free(vals ? vals[k] : NULL);
    }
    free(keys);
    free(vals);
    free(raw);
    if (!flat) return NULL;
    return xp_let_ns_result(flat);
}

char** xpath_let_pattern_bind(XPathContext* ctx, int pat_kind,
                              const char* pat_vars,
                              const char* whole_type,
                              struct leptris_xpath_result* v,
                              size_t* n_out) {
    if (n_out) *n_out = 0;
    if (!ctx || !v || pat_kind < 1 || pat_kind > 3) return NULL;

    /* Parse the pattern entries. */
    size_t nv = 0;
    for (const char* p = pat_vars ? pat_vars : ""; *p;) {
        const char* e = strchr(p, '\x01');
        nv++;
        if (!e) break;
        p = e + 1;
    }
    if (nv == 0) {
        xp_let_set_error(ctx, "XPTY0004", "empty let pattern");
        return NULL;
    }
    char** names = (char**)calloc(nv, sizeof(char*));
    char** types = (char**)calloc(nv, sizeof(char*));
    if (!names || !types) {
        free(names);
        free(types);
        return NULL;
    }
    {
        size_t i = 0;
        const char* p = pat_vars;
        while (i < nv && p && *p) {
            const char* e = strchr(p, '\x01');
            const char* end = e ? e : p + strlen(p);
            const char* sep = (const char*)memchr(p, '\x02',
                                                  (size_t)(end - p));
            names[i] = xp_let_dup_span(p, sep ? sep : end);
            types[i] = sep ? xp_let_dup_span(sep + 1, end) : NULL;
            if (!names[i] || (sep && !types[i])) {
                for (size_t k = 0; k <= i; k++) {
                    free(names[k]);
                    free(types[k]);
                }
                free(names);
                free(types);
                return NULL;
            }
            i++;
            p = e ? e + 1 : NULL;
        }
    }

    char** bound = NULL;
    size_t nbound = 0, bcap = 0;
    int ok = 0;

    if (pat_kind == 1) {
        struct leptris_xpath_result* use_v = v;
        struct leptris_xpath_result* flat = NULL;
        if (whole_type && whole_type[0]) {
            if (!xpath_let_check_type(ctx, whole_type, v)) {
                flat = xp_let_flatten_array(v);
                if (flat &&
                    xpath_let_check_type(ctx, whole_type, flat)) {
                    use_v = flat;
                } else {
                    if (flat) xpath_result_free(flat);
                    goto done;
                }
            }
        }
        ok = xp_let_destructure_seq(ctx, names, types, nv, use_v,
                                    &bound, &nbound, &bcap);
        if (flat) xpath_result_free(flat);
    } else if (whole_type && whole_type[0] &&
               !xpath_let_check_type(ctx, whole_type, v)) {
        goto done;
    } else if (pat_kind == 2) {
        char* raw = xp_let_result_carrier(v, 1);
        if (!raw) {
            xp_let_set_error(ctx, "XPTY0004",
                             "array pattern requires an array item");
        } else {
            char** keys = NULL;
            char** vals = NULL;
            size_t ne = 0;
            if (!xpath_agg_entries_raw(raw, &keys, &vals, &ne)) {
                xp_let_set_error(ctx, "XPTY0004",
                                 "array pattern: malformed array");
            } else {
                ok = 1;
                for (size_t i = 0; i < nv && ok; i++) {
                    char want[32];
                    snprintf(want, sizeof(want), "%zu", i + 1);
                    size_t hit = (size_t)-1;
                    for (size_t k = 0; k < ne; k++)
                        if (keys[k] && strcmp(keys[k], want) == 0) {
                            hit = k;
                            break;
                        }
                    if (hit == (size_t)-1) {
                        char msg[128];
                        snprintf(msg, sizeof(msg),
                                 "array pattern: index %zu out of bounds",
                                 i + 1);
                        xp_let_set_error(ctx, "FOAY0001", msg);
                        ok = 0;
                        break;
                    }
                    struct leptris_xpath_result* vr =
                        xpath_agg_value_result(vals[hit]);
                    if (!vr) {
                        ok = 0;
                        break;
                    }
                    if (types[i] && types[i][0] &&
                        !xpath_let_check_type(ctx, types[i], vr))
                        ok = 0;
                    if (ok)
                        ok = xp_let_bind_result(ctx, names[i], vr,
                                                &bound, &nbound, &bcap);
                    xpath_result_free(vr);
                }
            }
            for (size_t k = 0; k < ne; k++) {
                free(keys ? keys[k] : NULL);
                free(vals ? vals[k] : NULL);
            }
            free(keys);
            free(vals);
            free(raw);
        }
    } else {
        char* raw = xp_let_result_carrier(v, 0);
        if (!raw) {
            xp_let_set_error(ctx, "XPTY0004",
                             "map pattern requires a map item");
        } else {
            char** keys = NULL;
            char** vals = NULL;
            size_t ne = 0;
            if (!xpath_agg_entries_raw(raw, &keys, &vals, &ne)) {
                xp_let_set_error(ctx, "XPTY0004",
                                 "map pattern: malformed map");
            } else {
                ok = 1;
                for (size_t i = 0; i < nv && ok; i++) {
                    size_t hit = (size_t)-1;
                    size_t nl = strlen(names[i]);
                    for (size_t k = 0; k < ne; k++)
                        if (keys[k] &&
                            xpath_map_key_equal(keys[k], strlen(keys[k]),
                                                names[i], nl)) {
                            hit = k;
                            break;
                        }
                    struct leptris_xpath_result* vr = NULL;
                    if (hit != (size_t)-1) {
                        vr = xpath_agg_value_result(vals[hit]);
                    } else {
                        XPathNodeSet* ns = xpath_nodeset_new();
                        if (ns) {
                            ns->is_sequence = 1;
                            vr = xp_let_ns_result(ns);
                        }
                    }
                    if (!vr) {
                        ok = 0;
                        break;
                    }
                    if (types[i] && types[i][0] &&
                        !xpath_let_check_type(ctx, types[i], vr))
                        ok = 0;
                    if (ok)
                        ok = xp_let_bind_result(ctx, names[i], vr,
                                                &bound, &nbound, &bcap);
                    xpath_result_free(vr);
                }
            }
            for (size_t k = 0; k < ne; k++) {
                free(keys ? keys[k] : NULL);
                free(vals ? vals[k] : NULL);
            }
            free(keys);
            free(vals);
            free(raw);
        }
    }

    done:;
    for (size_t i = 0; i < nv; i++) {
        free(names[i]);
        free(types[i]);
    }
    free(names);
    free(types);
    if (!ok) {
        for (size_t i = 0; i < nbound; i++)
            xpath_variable_set_remove(
                (XPathVariableSet*)ctx->variable_set, bound[i]);
        xpath_let_pattern_free_names(bound, nbound);
        return NULL;
    }
    if (n_out) *n_out = nbound;
    return bound;
}

/* #2685 S5: schema-element(QName) / schema-attribute(QName) as an
 * `instance of` sequence-type item test over one member node. The
 * canonical `base` string comes from parse_sequence_type
 * ("schema-element(ns:local)"); split the QName and reuse the
 * node-test matcher so instance-of, step tests and patterns agree on
 * the assessed-type annotation + substitution-group rules. An
 * unannotated node (no schema-aware transform) never matches. */
static int xp_schema_kind_instance(XPathContext* ctx, void* n,
                                   const char* base) {
    if (!ctx || !n || !base) return 0;
    int is_attr = strncmp(base, "schema-attribute(", 17) == 0;
    const char* open = strchr(base, '(');
    size_t bl = strlen(base);
    if (!open || bl < 4 || base[bl - 1] != ')') return 0;
    const char* qn = open + 1;
    size_t ql = (size_t)((base + bl - 1) - qn);
    if (ql == 0 || ql >= 255) return 0;
    char qname[256];
    memcpy(qname, qn, ql);
    qname[ql] = '\0';
    char* colon = strchr(qname, ':');
    const char* local = colon ? colon + 1 : qname;
    if (!local[0] || strchr(local, ',') || strchr(local, ' ') ||
        strchr(local, '*') || (colon && colon == qname))
        return 0;
    XPathASTNode test;
    memset(&test, 0, sizeof(test));
    test.type = XPATH_AST_NODE_TEST_TYPE;
    test.value = (char*)(is_attr ? "schema-attribute" : "schema-element");
    test.local_name = (char*)local;
    if (colon) {
        *colon = '\0';
        test.prefix = qname;
    }
    return matches_node_test(ctx, (LeptrisNode*)n, &test);
}

/* cast/castable target forbidden by the spec (XPST0080): map(*),
 * array(*), function types — checked recursively over a choice. */
static int xp40_cast_target_forbidden(const char* base) {
    if (!base) return 0;
    if (strcmp(base, "map(*)") == 0 || strcmp(base, "array(*)") == 0)
        return 1;
    if (strncmp(base, "map(", 4) == 0 || strncmp(base, "array(", 6) == 0 ||
        strncmp(base, "function(", 9) == 0)
        return 1;
    if (base[0] == '(') {
        char** alts = NULL;
        size_t na = 0;
        if (!xp40_split_choice(base, &alts, &na)) return 0;
        int f = 0;
        for (size_t i = 0; i < na && !f; i++) {
            char* a = alts[i];
            size_t al = strlen(a);
            while (al > 0 && (a[al - 1] == '?' || a[al - 1] == '*' ||
                              a[al - 1] == '+'))
                a[--al] = '\0';
            f = xp40_cast_target_forbidden(a);
        }
        for (size_t i = 0; i < na; i++) free(alts[i]);
        free(alts);
        return f;
    }
    return 0;
}

/* XPath 4.0 `for member / key / value` in the expression-level FOR
 * operator (#2612 slice 17). Header encoding is for_encode_binding's
 * (parser.c): "\x02{m|k|v|K}" names. Domain items must be arrays
 * (member) or maps (key / value / key…value); members / keys /
 * values bind in stored order and `at $p` counts continuously. */
static struct leptris_xpath_result* xp40_for_member_eval(
        XPathContext* ctx, XPathASTNode* ast) {
    const char* hdr = ast->value;
    if (!hdr || hdr[0] != '\x02' || !hdr[1]) return NULL;
    char kindc = hdr[1];
    int kind = kindc == 'm' ? 3 : kindc == 'k' ? 4 :
               kindc == 'v' ? 5 : 6;
    const char* p = hdr + 2;
    const char* e = p;
    while (*e && *e != '\x01' && *e != '\x04') e++;
    char* var = (char*)malloc((size_t)(e - p) + 1);
    if (!var) return NULL;
    memcpy(var, p, (size_t)(e - p));
    var[(size_t)(e - p)] = '\0';
    char* var2 = NULL;
    if (kind == 6 && *e == '\x04') {
        p = e + 1;
        e = p;
        while (*e && *e != '\x01') e++;
        var2 = (char*)malloc((size_t)(e - p) + 1);
        if (!var2) {
            free(var);
            return NULL;
        }
        memcpy(var2, p, (size_t)(e - p));
        var2[(size_t)(e - p)] = '\0';
    }
    const char* pos_var = (*e == '\x01' && e[1]) ? e + 1 : NULL;

    XPathVariableSet* scratch = NULL;
    if (!ctx->variable_set) {
        scratch = xpath_variable_set_new();
        if (!scratch) {
            free(var);
            free(var2);
            return NULL;
        }
        ctx->variable_set = scratch;
    }
    struct leptris_xpath_result* domain =
        evaluate_expr(ctx, ast->children[0]);
    if (!domain) {
        if (scratch) {
            ctx->variable_set = NULL;
            xpath_variable_set_free(scratch);
        }
        free(var);
        free(var2);
        return NULL;
    }
    XPathNodeSet* out = xpath_nodeset_new_ctx(ctx);
    if (!out) {
        xpath_result_free_ctx(ctx, domain);
        if (scratch) {
            ctx->variable_set = NULL;
            xpath_variable_set_free(scratch);
        }
        free(var);
        free(var2);
        return NULL;
    }
    out->owns_synthetic_text = 1;
    out->is_sequence = 1;
    int is_member = (kind == 3);
    int ok = 1;
    size_t pos = 0;
    XPathNodeSet* dns = (domain->type == XPATH_RESULT_NODESET)
        ? domain->value.nodeset_value : NULL;
    size_t items_n = dns ? dns->count : 1;
    for (size_t i = 0; i < items_n && ok; i++) {
        char* raw = dns ? get_node_text(dns->nodes[i])
                        : xpath_to_string(domain);
        int is_arr = raw && xpath_carrier_is_array(raw);
        int is_map = raw && xpath_carrier_is_map(raw);
        if ((is_member && !is_arr) || (!is_member && !is_map)) {
            snprintf(ctx->error_code, sizeof(ctx->error_code), "XPTY0004");
            snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                     is_member ? "for member: item is not an array"
                               : "for key/value: item is not a map");
            free(raw);
            ok = 0;
            break;
        }
        char** keys = NULL;
        char** vals = NULL;
        size_t n = 0;
        if (!xpath_agg_entries_raw(raw, &keys, &vals, &n)) {
            free(raw);
            ok = 0;
            break;
        }
        free(raw);
        for (size_t j = 0; j < n && ok; j++) {
            pos++;
            int bound = 1;
            struct leptris_xpath_result* r1 =
                (kind == 3 || kind == 5)
                    ? xpath_agg_value_result(vals[j])
                    : xpath_text_item_result(keys[j]);
            struct leptris_xpath_result* r2 =
                (kind == 6) ? xpath_agg_value_result(vals[j]) : NULL;
            if (!r1 || (kind == 6 && !r2)) {
                bound = 0;
            } else {
                XPathNodeSet* ns1 = r1->value.nodeset_value;
                r1->value.nodeset_value = NULL;
                xpath_result_free(r1);
                r1 = NULL;
                XPathVariable* v1 = xpath_variable_set_add(
                    (XPathVariableSet*)ctx->variable_set, var,
                    XPATH_VAR_TYPE_NODE_SET);
                if (!v1) {
                    xpath_nodeset_free(ns1);
                    bound = 0;
                } else {
                    xpath_variable_set_nodeset(v1, ns1);
                }
                if (bound && kind == 6) {
                    XPathNodeSet* ns2 = r2->value.nodeset_value;
                    r2->value.nodeset_value = NULL;
                    xpath_result_free(r2);
                    r2 = NULL;
                    XPathVariable* v2 = xpath_variable_set_add(
                        (XPathVariableSet*)ctx->variable_set, var2,
                        XPATH_VAR_TYPE_NODE_SET);
                    if (!v2) {
                        xpath_nodeset_free(ns2);
                        bound = 0;
                    } else {
                        xpath_variable_set_nodeset(v2, ns2);
                    }
                }
            }
            if (r1) xpath_result_free(r1);
            if (r2) xpath_result_free(r2);
            if (bound && pos_var) {
                char nb[32];
                int nl = snprintf(nb, sizeof(nb), "\x03N%zu", pos);
                XPathNodeSet* pone = xpath_nodeset_new_ctx(ctx);
                if (pone) {
                    pone->owns_synthetic_text = 1;
                    XPathTextNode* ptn = synth_text(nb, (size_t)nl);
                    if (ptn) xpath_nodeset_add(pone, ptn);
                    XPathVariable* pv = xpath_variable_set_add(
                        (XPathVariableSet*)ctx->variable_set, pos_var,
                        XPATH_VAR_TYPE_NODE_SET);
                    if (pv) xpath_variable_set_nodeset(pv, pone);
                    else xpath_nodeset_free_ctx(ctx, pone);
                }
            }
            if (bound) {
                struct leptris_xpath_result* item =
                    evaluate_expr(ctx, ast->children[1]);
                if (!item) {
                    ok = 0;
                } else {
                    if (item->type == XPATH_RESULT_NODESET &&
                        item->value.nodeset_value) {
                        XPathNodeSet* sq = item->value.nodeset_value;
                        for (size_t si = 0; si < sq->count; si++) {
                            if ((int)XPATH_NODE_TYPE(sq->nodes[si]) ==
                                (int)LEPTRIS_NODE_TYPE_ELEMENT) {
                                xpath_nodeset_add(out, sq->nodes[si]);
                                continue;
                            }
                            char* piece = get_node_text(sq->nodes[si]);
                            XPathTextNode* tn = synth_text(
                                piece ? piece : "",
                                piece ? strlen(piece) : 0);
                            free(piece);
                            if (tn) xpath_nodeset_add(out, tn);
                        }
                    } else {
                        char* piece = xpath_to_string(item);
                        XPathTextNode* tn = synth_text(
                            piece ? piece : "", piece ? strlen(piece) : 0);
                        free(piece);
                        if (tn) xpath_nodeset_add(out, tn);
                    }
                    xpath_result_free_ctx(ctx, item);
                }
            }
            if (pos_var)
                xpath_variable_set_remove(ctx->variable_set, pos_var);
            if (var2)
                xpath_variable_set_remove(ctx->variable_set, var2);
            xpath_variable_set_remove(ctx->variable_set, var);
        }
        for (size_t j = 0; j < n; j++) {
            free(keys ? keys[j] : NULL);
            free(vals ? vals[j] : NULL);
        }
        free(keys);
        free(vals);
    }
    xpath_result_free_ctx(ctx, domain);
    free(var);
    free(var2);
    if (scratch) {
        ctx->variable_set = NULL;
        xpath_variable_set_free(scratch);
    }
    if (!ok) {
        xpath_nodeset_free_ctx(ctx, out);
        return NULL;
    }
    struct leptris_xpath_result* res =
        xpath_result_new_ctx(ctx, XPATH_RESULT_NODESET);
    if (!res) {
        xpath_nodeset_free_ctx(ctx, out);
        return NULL;
    }
    res->value.nodeset_value = out;
    return res;
}

/* ---- XPath 4.0 `A but with B` record put (§4.15.4) ---- */

/* The single synthetic map carrier of a map/record result, or NULL. */
static const char* bw_map_carrier(struct leptris_xpath_result* r) {
    if (!r || r->type != XPATH_RESULT_NODESET || !r->value.nodeset_value ||
        r->value.nodeset_value->count != 1)
        return NULL;
    void* nd = r->value.nodeset_value->nodes[0];
    if (!nd || (int)XPATH_NODE_TYPE(nd) != (int)LEPTRIS_NODE_TEXT)
        return NULL;
    const char* c = ((XPathTextNode*)nd)->content;
    if (!c || !xpath_carrier_is_map(c)) return NULL;
    return c;
}

/* Field order of the map constructor's canonical key sort. */
static const char* const k_bw_order[] = {
    "day", "hours", "minutes", "month", "seconds", "timezone", "year"
};

static int bw_field_index(const char* name) {
    if (!name) return -1;
    for (int i = 0; i < 7; i++)
        if (strcmp(name, k_bw_order[i]) == 0) return i;
    return -1;
}

/* LHS must be a labeled fn:dateTime-record: a map whose seven entries
 * are exactly the record's declared fields. */
static int bw_is_dt_record(const char* carrier) {
    if (!carrier || !xpath_carrier_is_map(carrier)) return 0;
    char** keys = NULL;
    char** vals = NULL;
    size_t n = 0;
    if (!xpath_agg_entries_raw(carrier, &keys, &vals, &n)) return 0;
    int ok = (n == 7);
    int seen[7] = { 0 };
    for (size_t i = 0; i < n; i++) {
        int idx = bw_field_index(keys[i]);
        if (ok && (idx < 0 || seen[idx])) ok = 0;
        if (idx >= 0) seen[idx] = 1;
        free(keys[i]);
        free(vals[i]);
    }
    free(keys);
    free(vals);
    return ok;
}

static void bw_free_entries(char** k, char** v, size_t n) {
    for (size_t i = 0; i < n; i++) {
        free(k ? k[i] : NULL);
        free(v ? v[i] : NULL);
    }
    free(k);
    free(v);
}

static struct leptris_xpath_result* eval_but_with(XPathContext* ctx,
                                                  XPathASTNode* ast) {
    if (ast->child_count < 2) return NULL;
    struct leptris_xpath_result* lres =
        evaluate_expr(ctx, ast->children[0]);
    if (!lres) return NULL;
    const char* lc = bw_map_carrier(lres);
    if (!lc || !bw_is_dt_record(lc)) {
        xpath_result_free_ctx(ctx, lres);
        snprintf(ctx->error_code, sizeof(ctx->error_code), "XPTY0004");
        snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                 "but with: left operand is not a record");
        return NULL;
    }
    char* lcarrier = leptris_strdup(lc);
    xpath_result_free_ctx(ctx, lres);
    struct leptris_xpath_result* rres =
        evaluate_expr(ctx, ast->children[1]);
    if (!rres) {
        free(lcarrier);
        return NULL;
    }
    const char* rc = bw_map_carrier(rres);
    if (!rc) {
        xpath_result_free_ctx(ctx, rres);
        free(lcarrier);
        snprintf(ctx->error_code, sizeof(ctx->error_code), "XPTY0004");
        snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                 "but with: right operand is not a map");
        return NULL;
    }
    char* rcarrier = leptris_strdup(rc);
    xpath_result_free_ctx(ctx, rres);
    char** lk = NULL;
    char** lv = NULL;
    size_t ln = 0;
    char** rk = NULL;
    char** rv = NULL;
    size_t rn = 0;
    if (!xpath_agg_entries_raw(lcarrier, &lk, &lv, &ln) ||
        !xpath_agg_entries_raw(rcarrier, &rk, &rv, &rn)) {
        free(lcarrier);
        free(rcarrier);
        bw_free_entries(lk, lv, ln);
        bw_free_entries(rk, rv, rn);
        snprintf(ctx->error_code, sizeof(ctx->error_code), "XPTY0004");
        snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                 "but with: undecodable record");
        return NULL;
    }
    free(lcarrier);
    free(rcarrier);
    char* slot[7] = { NULL, NULL, NULL, NULL, NULL, NULL, NULL };
    int ok = 1;
    for (size_t i = 0; i < ln && ok; i++) {
        int idx = bw_field_index(lk[i]);
        if (idx < 0 || slot[idx]) { ok = 0; break; }
        slot[idx] = lv[i];
        lv[i] = NULL;   /* ownership moves into slot */
    }
    for (size_t i = 0; i < rn && ok; i++) {
        int idx = bw_field_index(rk[i]);
        if (idx < 0) { ok = 0; break; }
        char* enc = NULL;
        int r = xp40_dt_field_coerce(k_bw_order[idx], rv[i], &enc);
        if (r < 0) {
            free(enc);
            bw_free_entries(lk, lv, ln);
            bw_free_entries(rk, rv, rn);
            for (int f = 0; f < 7; f++) free(slot[f]);
            snprintf(ctx->error_code, sizeof(ctx->error_code),
                     "FODT0003");
            snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                     "but with: timezone out of range");
            return NULL;
        }
        if (r == 0) { ok = 0; break; }
        free(slot[idx]);
        slot[idx] = enc;
    }
    bw_free_entries(lk, lv, ln);
    bw_free_entries(rk, rv, rn);
    for (int f = 0; f < 7; f++)
        if (!slot[f]) ok = 0;
    if (!ok) {
        for (int f = 0; f < 7; f++) free(slot[f]);
        snprintf(ctx->error_code, sizeof(ctx->error_code), "XPTY0004");
        snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                 "but with: record fields do not match fn:dateTime-record");
        return NULL;
    }
    void* b = xpath_map_builder_new();
    if (!b) {
        for (int f = 0; f < 7; f++) free(slot[f]);
        return NULL;
    }
    for (int f = 0; f < 7; f++)
        xpath_map_builder_add(b, k_bw_order[f], slot[f]);
    for (int f = 0; f < 7; f++) free(slot[f]);
    return xpath_map_builder_finish(b);
}

/* ---- XQuery 3.0 nested `group by` support (XPATH_OP_GROUP) ---- */

typedef struct {
    int had;
    XPathVariableType type;
    double num;
    int b;
    char* str;
    XPathNodeSet* ns;
} XpOpShadow;

static void xp_op_shadow_capture(XPathContext* ctx, const char* name,
                                 XpOpShadow* sv) {
    memset(sv, 0, sizeof(*sv));
    XPathVariable* old =
        xpath_variable_set_get((XPathVariableSet*)ctx->variable_set, name);
    if (!old) return;
    sv->had = 1;
    sv->type = old->value.type;
    switch (old->value.type) {
        case XPATH_VAR_TYPE_NUMBER:
            sv->num = old->value.v.number_value;
            break;
        case XPATH_VAR_TYPE_BOOLEAN:
            sv->b = old->value.v.boolean_value;
            break;
        case XPATH_VAR_TYPE_STRING:
            sv->str = leptris_strdup(old->value.v.string_value
                                         ? old->value.v.string_value : "");
            break;
        case XPATH_VAR_TYPE_NODE_SET:
            sv->ns = old->value.v.nodeset_value
                         ? xpath_nodeset_deep_copy(old->value.v.nodeset_value)
                         : NULL;
            break;
        default:
            break;
    }
}

static void xp_op_shadow_restore(XPathContext* ctx, const char* name,
                                 XpOpShadow* sv) {
    if (!sv->had) return;
    XPathVariable* var = xpath_variable_set_add(
        (XPathVariableSet*)ctx->variable_set, name, sv->type);
    if (!var) return;
    switch (sv->type) {
        case XPATH_VAR_TYPE_NUMBER:
            xpath_variable_set_number(var, sv->num);
            break;
        case XPATH_VAR_TYPE_BOOLEAN:
            xpath_variable_set_boolean(var, sv->b);
            break;
        case XPATH_VAR_TYPE_STRING:
            xpath_variable_set_string(var, sv->str ? sv->str : "");
            break;
        case XPATH_VAR_TYPE_NODE_SET:
            xpath_variable_set_nodeset(var, sv->ns);
            sv->ns = NULL;
            break;
        default:
            break;
    }
}

static void xp_op_shadow_free(XPathContext* ctx, XpOpShadow* sv) {
    free(sv->str);
    sv->str = NULL;
    if (sv->ns) {
        xpath_nodeset_free_ctx(ctx, sv->ns);
        sv->ns = NULL;
    }
}

typedef struct {
    int rtype;      /* 0 string, 1 number, 2 boolean */
    char* sval;     /* owned for string keys */
    double num;
    int bval;
} XpGroupKey;

static int xp_group_key_eq(const XpGroupKey* a, const XpGroupKey* b) {
    if (a->rtype != b->rtype) return 0;
    if (a->rtype == 1) return a->num == b->num;
    if (a->rtype == 2) return a->bval == b->bval;
    return strcmp(a->sval ? a->sval : "", b->sval ? b->sval : "") == 0;
}

static void xp_group_key_clear(XpGroupKey* k) {
    free(k->sval);
    k->sval = NULL;
}

static int xp_group_key_from_result(struct leptris_xpath_result* kr,
                                    XpGroupKey* out) {
    memset(out, 0, sizeof(*out));
    if (!kr) return 0;
    if (kr->type == XPATH_RESULT_NUMBER) {
        out->rtype = 1;
        out->num = kr->value.number_value;
        return 1;
    }
    if (kr->type == XPATH_RESULT_BOOLEAN) {
        out->rtype = 2;
        out->bval = kr->value.boolean_value ? 1 : 0;
        return 1;
    }
    if (kr->type == XPATH_RESULT_NODESET && kr->value.nodeset_value) {
        XPathNodeSet* ns = kr->value.nodeset_value;
        if (ns->count == 1 && ns->nodes[0] &&
            (int)XPATH_NODE_TYPE(ns->nodes[0]) ==
                (int)LEPTRIS_NODE_TEXT) {
            const char* c = ((XPathTextNode*)ns->nodes[0])->content;
            if (c && c[0] == '\x03' && c[1]) {
                if (c[1] == 'B') {
                    out->rtype = 2;
                    out->bval = c[2] == 't';
                    return 1;
                }
                if (strchr("NDOF", c[1]) &&
                    !(c[1] == 'F' && (c[2] == 'N' || c[2] == 'R'))) {
                    char* end = NULL;
                    double d = strtod(c + 2, &end);
                    if (end && end != c + 2) {
                        out->rtype = 1;
                        out->num = d;
                        return 1;
                    }
                }
            }
        }
    }
    out->rtype = 0;
    out->sval = xpath_to_string(kr);
    if (!out->sval) out->sval = leptris_strdup("");
    return out->sval != NULL;
}

typedef struct {
    XpGroupKey* keys;
    size_t nkeys;
    void** items;
    size_t n, cap;
} XpGroupBucket;

static void xp_group_buckets_free(XpGroupBucket* b, size_t n) {
    if (!b) return;
    for (size_t i = 0; i < n; i++) {
        for (size_t k = 0; k < b[i].nkeys; k++)
            xp_group_key_clear(&b[i].keys[k]);
        free(b[i].keys);
        free(b[i].items);
    }
    free(b);
}

static char* xp_attr_dup_range(const char* a, const char* b) {
    size_t n = (size_t)(b - a);
    char* s = (char*)malloc(n + 1);
    if (s) {
        memcpy(s, a, n);
        s[n] = 0;
    }
    return s;
}

/* Rebuild a synthetic attribute node from the self-contained "\x03@"
 * carrier produced by xpath_item_arg_string / the sequence carrier.
 * The caller adds it to a nodeset with owns_attributes set. */
static void* xp_attr_node_from_carrier(const char* c) {
    if (!c || c[0] != '\x03' || c[1] != '@') return NULL;
    const char* p = c + 2;
    const char* f1 = strchr(p, '\x1F');
    if (!f1) return NULL;
    const char* f2 = strchr(f1 + 1, '\x1F');
    if (!f2) return NULL;
    const char* f3 = strchr(f2 + 1, '\x1F');
    if (!f3) return NULL;
    LeptrisAttributeNode* a =
        (LeptrisAttributeNode*)LEPTRIS_ALLOC(LeptrisAttributeNode);
    if (!a) return NULL;
    memset(a, 0, sizeof(*a));
    a->node_type = LEPTRIS_NODE_ATTRIBUTE;
    a->name = xp_attr_dup_range(p, f1);
    a->namespace_uri = (f1 + 1 == f2) ? NULL : xp_attr_dup_range(f1 + 1, f2);
    a->value = (f2 + 1 == f3) ? leptris_strdup("")
                              : xp_attr_dup_range(f2 + 1, f3);
    a->owner = (struct leptris_element*)(uintptr_t)strtoull(f3 + 1, NULL, 16);
    if (!a->name || (f1 + 1 != f2 && !a->namespace_uri) || !a->value) {
        free(a->name);
        free(a->namespace_uri);
        free(a->value);
        free(a);
        return NULL;
    }
    return a;
}

struct leptris_xpath_result* evaluate_operator(XPathContext* ctx,
                                              XPathASTNode* ast) {
    if (!ast) return NULL;
    XPathOperatorType op0 = (XPathOperatorType)ast->number_value;
    /* FN_REF is the one operator with no children; it must run
     * before the arity guard below. */
    if (op0 == XPATH_OP_FN_REF && ast->type == XPATH_AST_OPERATOR) {
        size_t rl = ast->value ? strlen(ast->value) : 0;
        char content[192];
        if (rl + 4 >= sizeof(content)) return NULL;
        /* Validate a named reference against the registry's arity
         * bounds (fn:function-arity#0 / #2 are XPST0017; variadic
         * functions such as fn:concat#99 stay legal). */
        {
            const char* refv = ast->value ? ast->value : "";
            const char* hsh = strchr(refv, '#');
            if (hsh && ctx->function_registry) {
                size_t nl = (size_t)(hsh - refv);
                if (nl > 0 && nl < 128) {
                    char fname[128];
                    memcpy(fname, refv, nl);
                    fname[nl] = 0;
                    const char* lookup = fname;
                    if (strncmp(lookup, "fn:", 3) == 0) lookup += 3;
                    XPathFunctionDef* fd = xpath_function_registry_get(
                        (XPathFunctionRegistry*)ctx->function_registry,
                        lookup);
                    if (fd) {
                        char* endp = NULL;
                        errno = 0;
                        unsigned long long av =
                            strtoull(hsh + 1, &endp, 10);
                        if (endp && *endp == '\0' && errno != ERANGE) {
                            int bad =
                                av < (unsigned long long)fd->min_args ||
                                (fd->max_args >= 0 &&
                                 av > (unsigned long long)fd->max_args);
                            if (bad) {
                                snprintf(ctx->error_code,
                                         sizeof(ctx->error_code),
                                         "XPST0017");
                                snprintf(ctx->error_msg,
                                         sizeof(ctx->error_msg),
                                         "Unknown function arity: %s",
                                         refv);
                                return NULL;
                            }
                        }
                    }
                }
            }
        }
        memcpy(content, "\x03" "FR", 3);
        if (rl) memcpy(content + 3, ast->value, rl);
        content[3 + rl] = 0;
        XPathNodeSet* out = xpath_nodeset_new_ctx(ctx);
        if (!out) return NULL;
        out->owns_synthetic_text = 1;
        out->is_sequence = 1;
        XPathTextNode* tn = synth_text(content, rl + 3);
        if (!tn) { xpath_nodeset_free_ctx(ctx,out); return NULL; }
        xpath_nodeset_add(out, tn);
        struct leptris_xpath_result* r =
            xpath_result_new_ctx(ctx, XPATH_RESULT_NODESET);
        if (!r) { xpath_nodeset_free_ctx(ctx,out); return NULL; }
        r->value.nodeset_value = out;
        return r;
    }
    /* XPath 4.0 QName literal `#QName` (zero-child operator; value is
     * the lexical QName). Forms: `#local`, `#prefix:local` and
     * `#Q{uri}local`. The result is an xs:QName whose string value
     * is the lexical form and whose expanded name ({uri}local) rides
     * decimal_lex, matching the xs:QName()/fn:QName() constructor. */
    if (op0 == XPATH_OP_QNAME_LITERAL && ast->type == XPATH_AST_OPERATOR) {
        const char* lex = ast->value ? ast->value : "";
        const char* uri = "";
        char* uri_owned = NULL;
        const char* local = lex;
        const char* strval = lex;
        if (lex[0] == 'Q' && lex[1] == '{') {
            const char* close = strchr(lex + 2, '}');
            if (!close) return NULL;
            size_t ul = (size_t)(close - (lex + 2));
            uri_owned = (char*)malloc(ul + 1);
            if (!uri_owned) return NULL;
            memcpy(uri_owned, lex + 2, ul);
            uri_owned[ul] = 0;
            uri = uri_owned;
            local = close + 1;
            strval = local;
        } else {
            const char* colon = strchr(lex, ':');
            if (colon) {
                size_t pl = (size_t)(colon - lex);
                const char* u = xpath_expr_prefix_uri(ctx, lex, pl);
                if (!u || !u[0]) u = xpath_qname_prefix_uri(ctx, lex, pl);
                if (!u || !u[0]) {
                    snprintf(ctx->error_code, sizeof(ctx->error_code),
                             "XPST0081");
                    snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                             "QName literal prefix not bound: %.*s",
                             (int)pl, lex);
                    free(uri_owned);
                    return NULL;
                }
                uri = u;
                local = colon + 1;
            }
        }
        struct leptris_xpath_result* r =
            xpath_result_new_ctx(ctx, XPATH_RESULT_STRING);
        if (!r) { free(uri_owned); return NULL; }
        r->value.string_value = leptris_strdup(strval);
        r->atomic_type = "xs:QName";
        {
            size_t n = strlen(uri) + strlen(local) + 4;
            r->decimal_lex = (char*)malloc(n);
            if (r->decimal_lex)
                snprintf(r->decimal_lex, n, "{%s}%s", uri, local);
        }
        free(uri_owned);
        return r;
    }
    /* Legal zero-child forms: SEQUENCE (the `()` literal and the
     * where-desugar's else-arm), EMPTY computed constructors
     * (`element n { }`, `attribute n { }`, `text { }`,
     * `document { }` — #684; `array { }` — XQuery 3.0 computed array
     * constructor with no content expressions is the empty array). */
    if (ast->child_count < 1 && op0 != XPATH_OP_SEQUENCE &&
        op0 != XPATH_OP_ELEMENT_CTOR &&
        op0 != XPATH_OP_ATTRIBUTE_CTOR &&
        op0 != XPATH_OP_TEXT_CTOR &&
        op0 != XPATH_OP_DOCUMENT_CTOR &&
        op0 != XPATH_OP_ARRAY_CONSTRUCTOR &&
        op0 != XPATH_OP_ARRAY_OF &&
        op0 != XPATH_OP_MAP_CONSTRUCTOR &&
        op0 != XPATH_OP_STRING_TEMPLATE)
        return NULL;

    XPathOperatorType op = (XPathOperatorType)ast->number_value;

    /* ---- XPath 4.0 (QT4CG drafts) ---- */

    /* `A ?? B !! C` — XPath 4.0 / XQuery 4.0 ternary conditional
     * (#2612): the condition is evaluated for its effective boolean
     * value and ONLY the selected branch is evaluated (lazy — the
     * untaken branch may cast a non-numeric node or call doc() on a
     * missing resource). */
    if (op == XPATH_OP_TERNARY) {
        if (ast->child_count < 3) return NULL;
        struct leptris_xpath_result* cond =
            evaluate_expr(ctx, ast->children[0]);
        if (!cond) return NULL;
        /* XPath 2.0+ effective boolean value of an atomic item: only
         * boolean, numeric, string, anyURI and untypedAtomic have one;
         * any other atomic type (xs:time, xs:date, xs:duration,
         * xs:QName, …) raises FORG0006. */
        if (cond->type == XPATH_RESULT_STRING && cond->atomic_type &&
            strcmp(cond->atomic_type, "xs:string") != 0 &&
            strcmp(cond->atomic_type, "xs:anyURI") != 0 &&
            strcmp(cond->atomic_type, "xs:untypedAtomic") != 0) {
            snprintf(ctx->error_code, sizeof(ctx->error_code), "FORG0006");
            snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                     "ternary condition has no effective boolean value: %s",
                     cond->atomic_type);
            xpath_result_free_ctx(ctx, cond);
            return NULL;
        }
        int truth = xpath_to_boolean(cond);
        xpath_result_free_ctx(ctx, cond);
        return evaluate_expr(ctx, truth ? ast->children[1]
                                        : ast->children[2]);
    }

    /* `A otherwise B`: the value of A unless A is the empty sequence,
     * in which case B. Short-circuit: B is not evaluated while A is
     * non-empty (qt4tests otherwise-003). */
    if (op == XPATH_OP_OTHERWISE) {
        if (ast->child_count < 2) return NULL;
        struct leptris_xpath_result* oleft =
            evaluate_expr(ctx, ast->children[0]);
        if (!oleft) return NULL;
        if (!xp40_result_is_empty(oleft)) return oleft;
        xpath_result_free_ctx(ctx, oleft);
        return evaluate_expr(ctx, ast->children[1]);
    }

    /* XPath 4.0 `A but with B`: record put (§4.15.4). */
    if (op == XPATH_OP_BUT_WITH) return eval_but_with(ctx, ast);

    /* XPath 4.0 pipeline `E1 -> E2` (4.20): E1's result sequence is
     * bound as the context value (fixed focus: position 1, size 1)
     * while E2 evaluates. The sequence rides ctx->context_value; a
     * singleton also lands in ctx->context_node so every existing
     * context-item reader keeps working. */
    if (op == XPATH_OP_PIPELINE) {
        if (ast->child_count < 2) return NULL;
        struct leptris_xpath_result* lres =
            evaluate_expr(ctx, ast->children[0]);
        if (!lres) return NULL;
        XPathNodeSet* cv = NULL;
        int cv_synth = 0;
        if (lres->type == XPATH_RESULT_NODESET &&
            lres->value.nodeset_value) {
            cv = lres->value.nodeset_value;
        } else {
            cv = xpath_nodeset_new_ctx(ctx);
            if (cv) {
                char* piece = xpath_to_string(lres);
                XPathTextNode* tn = synth_text(
                    piece ? piece : "", piece ? strlen(piece) : 0);
                free(piece);
                if (tn) {
                    xpath_nodeset_add(cv, tn);
                    cv->owns_synthetic_text = 1;
                }
                cv->is_sequence = 1;
            }
            cv_synth = 1;
        }
        if (!cv) { xpath_result_free_ctx(ctx, lres); return NULL; }
        void* saved_cv = ctx->context_value;
        LeptrisElement saved_node = ctx->context_node;
        size_t saved_pos = ctx->context_position;
        size_t saved_size = ctx->context_size;
        ctx->context_value = cv;
        ctx->context_node = (cv->count == 1)
                                ? (LeptrisElement)cv->nodes[0] : NULL;
        ctx->context_position = 1;
        ctx->context_size = 1;
        struct leptris_xpath_result* pout =
            evaluate_expr(ctx, ast->children[1]);
        ctx->context_value = saved_cv;
        ctx->context_node = saved_node;
        ctx->context_position = saved_pos;
        ctx->context_size = saved_size;
        if (cv_synth) xpath_nodeset_free_ctx(ctx, cv);
        xpath_result_free_ctx(ctx, lres);
        return pout;
    }

    /* String template (`lit {expr} lit`): fixed parts append verbatim;
     * a variable part expands as its atomized items cast to string and
     * joined with single spaces (XPath 4.0 4.3 String Templates). */
    if (op == XPATH_OP_STRING_TEMPLATE) {
        size_t tlen = 0, tcap = 32;
        char* tbuf = (char*)malloc(tcap);
        if (!tbuf) return NULL;
        tbuf[0] = '\0';
        for (size_t i = 0; i < ast->child_count; i++) {
            XPathASTNode* ch = ast->children[i];
            const char* piece = NULL;
            char* owned = NULL;
            if (ch->type == XPATH_AST_STRING) {
                piece = ch->value ? ch->value : "";
            } else {
                struct leptris_xpath_result* v = evaluate_expr(ctx, ch);
                if (!v) { free(tbuf); return NULL; }
                owned = xp40_template_expand(ctx, v);
                xpath_result_free_ctx(ctx, v);
                if (!owned) { free(tbuf); return NULL; }
                piece = owned;
            }
            size_t pl = piece ? strlen(piece) : 0;
            if (pl) {
                if (tlen + pl + 1 > tcap) {
                    size_t nc = tcap;
                    while (nc < tlen + pl + 1) nc *= 2;
                    char* grown = (char*)realloc(tbuf, nc);
                    if (!grown) {
                        free(owned);
                        free(tbuf);
                        return NULL;
                    }
                    tbuf = grown;
                    tcap = nc;
                }
                memcpy(tbuf + tlen, piece, pl);
                tlen += pl;
                tbuf[tlen] = '\0';
            }
            free(owned);
        }
        struct leptris_xpath_result* tresult =
            xpath_result_new_ctx(ctx, XPATH_RESULT_STRING);
        if (!tresult) { free(tbuf); return NULL; }
        tresult->value.string_value = tbuf;
        return tresult;
    }

    /* XSLT 3.0 conditional (XPath 2.0+): lazy — evaluate the
     * condition, then only the chosen branch. */
    if (op == XPATH_OP_IF) {
        if (ast->child_count < 3) return NULL;
        struct leptris_xpath_result* cond = evaluate_expr(ctx, ast->children[0]);
        if (!cond) return NULL;
        /* Effective boolean value of an atomic item: only boolean,
         * numeric, string, anyURI and untypedAtomic have one; any
         * other atomic type (xs:time, xs:date, xs:duration, xs:QName,
         * …) raises FORG0006 (K-CondExpr-7: if(current-time())). */
        if (cond->type == XPATH_RESULT_STRING && cond->atomic_type &&
            strcmp(cond->atomic_type, "xs:string") != 0 &&
            strcmp(cond->atomic_type, "xs:anyURI") != 0 &&
            strcmp(cond->atomic_type, "xs:untypedAtomic") != 0) {
            snprintf(ctx->error_code, sizeof(ctx->error_code), "FORG0006");
            snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                     "if condition has no effective boolean value: %s",
                     cond->atomic_type);
            xpath_result_free_ctx(ctx, cond);
            return NULL;
        }
        int truth = xpath_to_boolean(cond);
        xpath_result_free_ctx(ctx,cond);
        return evaluate_expr(ctx, truth ? ast->children[1]
                                        : ast->children[2]);
    }

    /* XSLT 3.0 `for $v in DOMAIN return EXPR` (XPath 2.0+): iterate
     * the domain, bind $v per iteration, evaluate EXPR; the results
     * join space-separated (the sequence's string form). */
    if (op == XPATH_OP_GROUP) {
        if (ast->child_count < 2 || !ast->value) return NULL;
        const char* for_hdr = ast->value;
        char var_buf[128];
        const char* hdr_end = for_hdr;
        while (*hdr_end && *hdr_end != '\x01' && *hdr_end != '\x06' &&
               *hdr_end != '\x07')
            hdr_end++;
        size_t vl = (size_t)(hdr_end - for_hdr);
        if (vl >= sizeof(var_buf)) vl = sizeof(var_buf) - 1;
        memcpy(var_buf, for_hdr, vl);
        var_buf[vl] = 0;
        const char* loop_var = var_buf;
        char pos_buf[128];
        const char* pos_var = NULL;
        char cnt_buf[4][128];
        const char* cnt_vars[4];
        size_t n_cnt = 0;
        const char* seg = hdr_end;
        while (*seg && *seg != '\x07') {
            char kind = *seg++;
            const char* ss = seg;
            while (*ss && *ss != '\x01' && *ss != '\x06' &&
                   *ss != '\x07')
                ss++;
            size_t sl = (size_t)(ss - seg);
            if (kind == '\x01') {
                if (sl >= sizeof(pos_buf)) sl = sizeof(pos_buf) - 1;
                memcpy(pos_buf, seg, sl);
                pos_buf[sl] = 0;
                pos_var = pos_buf;
            } else if (kind == '\x06' && n_cnt < 4) {
                if (sl >= sizeof(cnt_buf[0])) sl = sizeof(cnt_buf[0]) - 1;
                memcpy(cnt_buf[n_cnt], seg, sl);
                cnt_buf[n_cnt][sl] = 0;
                cnt_vars[n_cnt] = cnt_buf[n_cnt];
                n_cnt++;
            }
            seg = ss;
        }
        char** gnames = NULL;
        size_t n_g = 0, cap_g = 0;
        while (*seg == '\x07') {
            seg++;
            const char* ss = seg;
            while (*ss && *ss != '\x07') ss++;
            size_t sl = (size_t)(ss - seg);
            if (n_g == cap_g) {
                size_t nc = cap_g ? cap_g * 2 : 4;
                char** grown = (char**)realloc(gnames, nc * sizeof(char*));
                if (!grown) break;
                gnames = grown;
                cap_g = nc;
            }
            char* nm = (char*)malloc(sl + 1);
            if (!nm) break;
            memcpy(nm, seg, sl);
            nm[sl] = 0;
            gnames[n_g++] = nm;
            seg = ss;
        }
        if (n_g == 0) {
            for (size_t gi = 0; gi < n_g; gi++) free(gnames[gi]);
            free(gnames);
            return NULL;
        }
        XPathVariableSet* scratch = NULL;
        if (!ctx->variable_set) {
            scratch = xpath_variable_set_new();
            if (!scratch) {
                for (size_t gi = 0; gi < n_g; gi++) free(gnames[gi]);
                free(gnames);
                return NULL;
            }
            ctx->variable_set = scratch;
        }
        int ok = 1;
        struct leptris_xpath_result* domain = NULL;
        XPathNodeSet* owned_dom_ns = NULL;
        XPathNodeSet* dns = NULL;
        size_t n_items = 0;
        XpOpShadow loop_sv, pos_sv;
        memset(&loop_sv, 0, sizeof(loop_sv));
        memset(&pos_sv, 0, sizeof(pos_sv));
        XpOpShadow* gsv = NULL;
        XpGroupBucket* buckets = NULL;
        size_t nb = 0, capb = 0;
        XPathNodeSet* out = NULL;

        domain = evaluate_expr(ctx, ast->children[0]);
        if (!domain) { ok = 0; goto grp_cleanup; }
        if (domain->type == XPATH_RESULT_NODESET) {
            dns = domain->value.nodeset_value;
            n_items = dns ? dns->count : 0;
        } else {
            owned_dom_ns = xpath_nodeset_new_ctx(ctx);
            if (!owned_dom_ns) { ok = 0; goto grp_cleanup; }
            char* sv = xpath_marked_scalar_content(ctx, domain);
            XPathTextNode* tn =
                synth_text(sv ? sv : "", sv ? strlen(sv) : 0);
            free(sv);
            if (!tn) { ok = 0; goto grp_cleanup; }
            owned_dom_ns->owns_synthetic_text = 1;
            owned_dom_ns->is_sequence = 1;
            xpath_nodeset_add(owned_dom_ns, tn);
            dns = owned_dom_ns;
            n_items = 1;
        }

        xp_op_shadow_capture(ctx, loop_var, &loop_sv);
        if (pos_var) xp_op_shadow_capture(ctx, pos_var, &pos_sv);
        gsv = (XpOpShadow*)calloc(n_g, sizeof(*gsv));
        if (!gsv) { ok = 0; goto grp_cleanup; }
        for (size_t gi = 0; gi < n_g; gi++)
            xp_op_shadow_capture(ctx, gnames[gi], &gsv[gi]);

        int has_where = ast->child_count > 2 + n_g;
        for (size_t i = 0; i < n_items && ok; i++) {
            XPathVariable* var = xpath_variable_set_add(
                (XPathVariableSet*)ctx->variable_set, loop_var,
                XPATH_VAR_TYPE_NODE_SET);
            XPathNodeSet* one = xpath_nodeset_new_ctx(ctx);
            if (!var || !one) {
                if (one) xpath_nodeset_free_ctx(ctx, one);
                ok = 0;
                break;
            }
            xpath_nodeset_add(one, dns->nodes[i]);
            xpath_variable_set_nodeset(var, one);
            if (pos_var) {
                char nb[32];
                int nl = snprintf(nb, sizeof(nb), "\x03N%zu", i + 1);
                XPathNodeSet* pone = xpath_nodeset_new_ctx(ctx);
                if (pone) {
                    pone->owns_synthetic_text = 1;
                    XPathTextNode* ptn = synth_text(nb, (size_t)nl);
                    if (ptn) xpath_nodeset_add(pone, ptn);
                    XPathVariable* pv = xpath_variable_set_add(
                        (XPathVariableSet*)ctx->variable_set, pos_var,
                        XPATH_VAR_TYPE_NODE_SET);
                    if (pv) xpath_variable_set_nodeset(pv, pone);
                    else xpath_nodeset_free_ctx(ctx, pone);
                }
            }
            for (size_t ci = 0; ci < n_cnt; ci++)
                xp40_bind_count_var(ctx, cnt_vars[ci], i + 1);
            int keep = 1;
            if (has_where) {
                struct leptris_xpath_result* wr =
                    evaluate_expr(ctx, ast->children[2 + n_g]);
                if (!wr) {
                    ok = 0;
                    keep = 0;
                } else {
                    keep = xpath_to_boolean(wr);
                    xpath_result_free_ctx(ctx, wr);
                }
            }
            XpGroupKey* tk = NULL;
            if (ok && keep) {
                tk = (XpGroupKey*)calloc(n_g, sizeof(*tk));
                if (!tk) ok = 0;
                for (size_t gi = 0; gi < n_g && ok; gi++) {
                    struct leptris_xpath_result* kr =
                        evaluate_expr(ctx, ast->children[2 + gi]);
                    if (!kr) { ok = 0; break; }
                    if (!xp_group_key_from_result(kr, &tk[gi])) ok = 0;
                    xpath_result_free_ctx(ctx, kr);
                }
            }
            if (ok && keep && tk) {
                size_t bi = (size_t)-1;
                for (size_t b = 0; b < nb; b++) {
                    int match = 1;
                    for (size_t gi = 0; gi < n_g && match; gi++)
                        match = xp_group_key_eq(&buckets[b].keys[gi],
                                                &tk[gi]);
                    if (match) { bi = b; break; }
                }
                if (bi == (size_t)-1) {
                    if (nb == capb) {
                        size_t nc = capb ? capb * 2 : 8;
                        XpGroupBucket* grown = (XpGroupBucket*)realloc(
                            buckets, nc * sizeof(XpGroupBucket));
                        if (!grown) ok = 0;
                        else { buckets = grown; capb = nc; }
                    }
                    if (ok) {
                        bi = nb++;
                        memset(&buckets[bi], 0, sizeof(buckets[bi]));
                        buckets[bi].keys = tk;
                        buckets[bi].nkeys = n_g;
                        tk = NULL;
                    }
                }
                if (ok) {
                    XpGroupBucket* bk = &buckets[bi];
                    if (bk->n == bk->cap) {
                        size_t nc = bk->cap ? bk->cap * 2 : 4;
                        void** grown = (void**)realloc(
                            bk->items, nc * sizeof(void*));
                        if (!grown) ok = 0;
                        else { bk->items = grown; bk->cap = nc; }
                    }
                    if (ok) bk->items[bk->n++] = dns->nodes[i];
                }
            }
            if (tk) {
                for (size_t gi = 0; gi < n_g; gi++)
                    xp_group_key_clear(&tk[gi]);
                free(tk);
            }
            if (pos_var) xpath_variable_set_remove(ctx->variable_set, pos_var);
            xp40_unbind_count_vars(ctx, cnt_vars, n_cnt);
            xpath_variable_set_remove(ctx->variable_set, loop_var);
        }

        if (ok) {
            out = xpath_nodeset_new_ctx(ctx);
            if (!out) ok = 0;
            else {
                out->owns_synthetic_text = 1;
                out->is_sequence = 1;
            }
        }
        for (size_t bi = 0; ok && bi < nb; bi++) {
            XpGroupBucket* bk = &buckets[bi];
            XPathVariable* lv = xpath_variable_set_add(
                (XPathVariableSet*)ctx->variable_set, loop_var,
                XPATH_VAR_TYPE_NODE_SET);
            XPathNodeSet* gns = xpath_nodeset_new_ctx(ctx);
            if (!lv || !gns) {
                if (gns) xpath_nodeset_free_ctx(ctx, gns);
                ok = 0;
                break;
            }
            for (size_t j = 0; j < bk->n; j++)
                xpath_nodeset_add(gns, bk->items[j]);
            gns->is_sequence = dns ? dns->is_sequence : 0;
            xpath_variable_set_nodeset(lv, gns);
            int gok = 1;
            for (size_t gi = 0; gi < n_g; gi++) {
                XpGroupKey* k = &bk->keys[gi];
                XPathVariableType vt =
                    k->rtype == 1 ? XPATH_VAR_TYPE_NUMBER
                    : (k->rtype == 2 ? XPATH_VAR_TYPE_BOOLEAN
                                     : XPATH_VAR_TYPE_STRING);
                XPathVariable* gv = xpath_variable_set_add(
                    (XPathVariableSet*)ctx->variable_set, gnames[gi], vt);
                if (!gv) { gok = 0; break; }
                if (k->rtype == 1)
                    xpath_variable_set_number(gv, k->num);
                else if (k->rtype == 2)
                    xpath_variable_set_boolean(gv, k->bval);
                else
                    xpath_variable_set_string(gv, k->sval ? k->sval : "");
            }
            if (gok) {
                struct leptris_xpath_result* ret =
                    evaluate_expr(ctx, ast->children[1]);
                if (!ret) {
                    ok = 0;
                } else {
                    if (ret->type == XPATH_RESULT_NODESET &&
                        ret->value.nodeset_value) {
                        XPathNodeSet* rn = ret->value.nodeset_value;
                        for (size_t ri = 0; ri < rn->count; ri++) {
                            void* nd = rn->nodes[ri];
                            int mt = nd ? (int)XPATH_NODE_TYPE(nd) : -1;
                            if (mt == (int)LEPTRIS_NODE_TYPE_ELEMENT) {
                                xpath_nodeset_add(out, nd);
                                continue;
                            }
                            if (mt == (int)LEPTRIS_NODE_TEXT) {
                                const char* c =
                                    ((XPathTextNode*)nd)->content;
                                if (c && (xpath_carrier_is_agg(c) ||
                                          xpath_carrier_is_fn(c))) {
                                    XPathTextNode* ctn =
                                        synth_text(c, strlen(c));
                                    if (ctn) xpath_nodeset_add(out, ctn);
                                    continue;
                                }
                            }
                            char* piece = get_node_text(nd);
                            XPathTextNode* tn = synth_text(
                                piece ? piece : "",
                                piece ? strlen(piece) : 0);
                            free(piece);
                            if (tn) xpath_nodeset_add(out, tn);
                        }
                    } else {
                        char* piece;
                        if (ctx->xquery_spelling &&
                            ret->type == XPATH_RESULT_NUMBER && !ret->is_int)
                            piece = xpath_number_to_string_xq(
                                ret->value.number_value);
                        else
                            piece = xpath_to_string(ret);
                        XPathTextNode* tn = synth_text(
                            piece ? piece : "", piece ? strlen(piece) : 0);
                        free(piece);
                        if (tn) xpath_nodeset_add(out, tn);
                    }
                    xpath_result_free_ctx(ctx, ret);
                }
            } else {
                ok = 0;
            }
            for (size_t gi = 0; gi < n_g; gi++)
                xpath_variable_set_remove(ctx->variable_set, gnames[gi]);
            if (pos_var) xpath_variable_set_remove(ctx->variable_set, pos_var);
            xp40_unbind_count_vars(ctx, cnt_vars, n_cnt);
            xpath_variable_set_remove(ctx->variable_set, loop_var);
        }

grp_cleanup:
        if (ctx->variable_set) {
            xpath_variable_set_remove(ctx->variable_set, loop_var);
            if (pos_var)
                xpath_variable_set_remove(ctx->variable_set, pos_var);
            for (size_t gi = 0; gi < n_g; gi++)
                xpath_variable_set_remove(ctx->variable_set, gnames[gi]);
        }
        if (gsv) {
            for (size_t gi = 0; gi < n_g; gi++) {
                xp_op_shadow_restore(ctx, gnames[gi], &gsv[gi]);
                xp_op_shadow_free(ctx, &gsv[gi]);
            }
            free(gsv);
        }
        if (pos_var) {
            xp_op_shadow_restore(ctx, pos_var, &pos_sv);
            xp_op_shadow_free(ctx, &pos_sv);
        }
        xp_op_shadow_restore(ctx, loop_var, &loop_sv);
        xp_op_shadow_free(ctx, &loop_sv);
        xp_group_buckets_free(buckets, nb);
        if (owned_dom_ns) xpath_nodeset_free_ctx(ctx, owned_dom_ns);
        if (domain) xpath_result_free_ctx(ctx, domain);
        if (scratch) {
            ctx->variable_set = NULL;
            xpath_variable_set_free(scratch);
        }
        for (size_t gi = 0; gi < n_g; gi++) free(gnames[gi]);
        free(gnames);
        if (!ok) {
            if (out) xpath_nodeset_free_ctx(ctx, out);
            return NULL;
        }
        struct leptris_xpath_result* result =
            xpath_result_new_ctx(ctx, XPATH_RESULT_NODESET);
        if (!result) {
            if (out) xpath_nodeset_free_ctx(ctx, out);
            return NULL;
        }
        result->value.nodeset_value = out;
        return result;
    }

    if (op == XPATH_OP_FOR) {
        if (ast->child_count < 2 || !ast->value) return NULL;
        /* XPath 4.0 member/key/value bindings (#2612 slice 17). */
        if (ast->value[0] == '\x02')
            return xp40_for_member_eval(ctx, ast);
        const char* for_hdr = ast->value;
        int for_allow_empty = 0;
        if (for_hdr[0] == '\x05') {
            for_allow_empty = 1;
            for_hdr++;
        }
        /* order-by keys ride as key,NUMBER-flag pairs after the
         * return child (expression-level for) */
        typedef struct { char** keys; XPathTextNode* tn; } ObItem;
        size_t n_obk = (ast->child_count > 2)
                           ? (ast->child_count - 2) / 2 : 0;
        ObItem* obitems = NULL;
        size_t n_obit = 0;
        unsigned ob_strmask = 0;   /* bit k: key k is xs:string-typed
                                    * (codepoint order) */
        /* A bare eval context carries no variable set — own a
         * scratch one for the loop binding. */
        XPathVariableSet* scratch = NULL;
        if (!ctx->variable_set) {
            scratch = xpath_variable_set_new();
            if (!scratch) return NULL;
            ctx->variable_set = scratch;
        }
        struct leptris_xpath_result* domain =
            evaluate_expr(ctx, ast->children[0]);
        if (!domain) {
            if (scratch) ctx->variable_set = NULL;
            xpath_variable_set_free(scratch);
            return NULL;
        }

        XPathNodeSet* out = xpath_nodeset_new_ctx(ctx);
        if (!out) {
            xpath_result_free_ctx(ctx,domain);
            if (scratch) ctx->variable_set = NULL;
            xpath_variable_set_free(scratch);
            return NULL;
        }
        out->owns_synthetic_text = 1;
        /* Safe despite the raw element adds below: only TEXT/ATTR/NS
         * members are ever disposed and every non-element member here
         * is synth-wrapped — the raw members are exclusively ELEMENT
         * nodes. */
        out->is_sequence = 1;

        XPathNodeSet* ns =
            (domain->type == XPATH_RESULT_NODESET)
                ? domain->value.nodeset_value : NULL;
        size_t n = ns ? ns->count : 1;
        /* ->value may carry "var\x01pos" (XQuery `for $x at $p`) and
         * "\x06count..." segments (XQuery 3.0 `count $c` clauses,
         * #2612 slice 24): each count variable binds like the
         * positional variable (1-based domain index). */
        char var_buf[128];
        const char* hdr_end = for_hdr;
        while (*hdr_end && *hdr_end != '\x01' && *hdr_end != '\x06')
            hdr_end++;
        {
            size_t vl = (size_t)(hdr_end - for_hdr);
            if (vl >= sizeof(var_buf)) vl = sizeof(var_buf) - 1;
            memcpy(var_buf, for_hdr, vl);
            var_buf[vl] = 0;
        }
        const char* loop_var = var_buf;
        char pos_buf[128];
        const char* pos_var = NULL;
        char cnt_buf[4][128];
        const char* cnt_vars[4];
        size_t n_cnt = 0;
        for (const char* seg = hdr_end; *seg;) {
            char kind = *seg++;
            const char* ss = seg;
            while (*ss && *ss != '\x01' && *ss != '\x06') ss++;
            size_t sl = (size_t)(ss - seg);
            if (sl >= sizeof(pos_buf)) sl = sizeof(pos_buf) - 1;
            if (kind == '\x01') {
                memcpy(pos_buf, seg, sl);
                pos_buf[sl] = 0;
                pos_var = pos_buf;
            } else if (kind == '\x06' && n_cnt < 4) {
                memcpy(cnt_buf[n_cnt], seg, sl);
                cnt_buf[n_cnt][sl] = 0;
                cnt_vars[n_cnt] = cnt_buf[n_cnt];
                n_cnt++;
            }
            seg = ss;
        }
        /* Shadowed bindings (XQuery scoping): the loop var may
         * already be bound by an outer for/let or a function
         * parameter. Rebinding over the existing entry would
         * clobber its payload — leaking the nodeset (the ASAN
         * trail on QT3 fn-string-join). Snapshot, remove, restore
         * after the loop: the LET operator's discipline. */
        typedef struct {
            int had;
            XPathVariableType type;
            double num;
            int b;
            char* str;             /* owned strdup */
            XPathNodeSet* ns;      /* owned deep copy */
        } ForShadow;
        ForShadow sv = {0, XPATH_VAR_TYPE_NONE, 0, 0, NULL, NULL};
        ForShadow psv = {0, XPATH_VAR_TYPE_NONE, 0, 0, NULL, NULL};
        {
            XPathVariable* old =
                xpath_variable_set_get(ctx->variable_set, loop_var);
            if (old) {
                sv.had = 1;
                sv.type = old->value.type;
                switch (old->value.type) {
                    case XPATH_VAR_TYPE_NUMBER:
                        sv.num = old->value.v.number_value;
                        break;
                    case XPATH_VAR_TYPE_BOOLEAN:
                        sv.b = old->value.v.boolean_value;
                        break;
                    case XPATH_VAR_TYPE_STRING:
                        sv.str = leptris_strdup(
                            old->value.v.string_value
                                ? old->value.v.string_value : "");
                        break;
                    case XPATH_VAR_TYPE_NODE_SET:
                        sv.ns = xpath_nodeset_deep_copy(
                            old->value.v.nodeset_value);
                        break;
                    default:
                        break;
                }
                xpath_variable_set_remove(ctx->variable_set, loop_var);
            }
            if (pos_var) {
                XPathVariable* pold =
                    xpath_variable_set_get(ctx->variable_set, pos_var);
                if (pold) {
                    psv.had = 1;
                    psv.type = pold->value.type;
                    switch (pold->value.type) {
                        case XPATH_VAR_TYPE_NUMBER:
                            psv.num = pold->value.v.number_value;
                            break;
                        case XPATH_VAR_TYPE_BOOLEAN:
                            psv.b = pold->value.v.boolean_value;
                            break;
                        case XPATH_VAR_TYPE_STRING:
                            psv.str = leptris_strdup(
                                pold->value.v.string_value
                                    ? pold->value.v.string_value : "");
                            break;
                        case XPATH_VAR_TYPE_NODE_SET:
                            psv.ns = xpath_nodeset_deep_copy(
                                pold->value.v.nodeset_value);
                            break;
                        default:
                            break;
                    }
                    xpath_variable_set_remove(ctx->variable_set, pos_var);
                }
            }
        }
        if (for_allow_empty && n == 0) {
            /* `for $x allowing empty in ()` binds once to the empty
             * sequence (#2612 slice 17). */
            XPathVariable* avar = xpath_variable_set_add(
                ctx->variable_set, loop_var, XPATH_VAR_TYPE_NODE_SET);
            if (avar) {
                XPathNodeSet* en = xpath_nodeset_new_ctx(ctx);
                if (en) {
                    en->owns_synthetic_text = 1;
                    xpath_variable_set_nodeset(avar, en);
                    struct leptris_xpath_result* item =
                        evaluate_expr(ctx, ast->children[1]);
                    if (item) {
                        if (item->type == XPATH_RESULT_NODESET &&
                            item->value.nodeset_value) {
                            XPathNodeSet* sq = item->value.nodeset_value;
                            for (size_t si = 0; si < sq->count; si++) {
                                char* piece =
                                    get_node_text(sq->nodes[si]);
                                XPathTextNode* tn = synth_text(
                                    piece ? piece : "",
                                    piece ? strlen(piece) : 0);
                                free(piece);
                                if (tn) xpath_nodeset_add(out, tn);
                            }
                        } else {
                            char* piece = xpath_to_string(item);
                            XPathTextNode* tn = synth_text(
                                piece ? piece : "",
                                piece ? strlen(piece) : 0);
                            free(piece);
                            if (tn) xpath_nodeset_add(out, tn);
                        }
                        xpath_result_free_ctx(ctx, item);
                    }
                }
            }
        }
        for (size_t i = 0; i < n; i++) {
            XPathVariable* var = xpath_variable_set_add(
                ctx->variable_set, loop_var, XPATH_VAR_TYPE_NODE_SET);
            if (!var) break;
            XPathNodeSet* one = xpath_nodeset_new_ctx(ctx);
            if (!one) break;
            if (ns) {
                /* Document node: the var set owns nothing (the
                 * ownership flag asserts a fact about every member —
                 * a lie here made the unbind dispose a document
                 * node, hardening C1 nightly 44085294402). */
                xpath_nodeset_add(one, ns->nodes[i]);
            } else {
                /* Scalar domain: keep the item's atomic type through
                 * the binding (numeric F/D/O/N marks, boolean B,
                 * QName dual carrier). */
                char* sv = xpath_marked_scalar_content(ctx, domain);
                XPathTextNode* tn =
                    synth_text(sv ? sv : "", sv ? strlen(sv) : 0);
                free(sv);
                if (tn) {
                    xpath_nodeset_add(one, tn);
                    one->owns_synthetic_text = 1;
                }
            }
            xpath_variable_set_nodeset(var, one);
            if (pos_var) {
                char nb[24];
                int nl = snprintf(nb, sizeof(nb), "\x03N%zu", i + 1);
                XPathNodeSet* pone = xpath_nodeset_new_ctx(ctx);
                if (pone) {
                    pone->owns_synthetic_text = 1;
                    XPathTextNode* ptn = synth_text(nb, (size_t)nl);
                    if (ptn) xpath_nodeset_add(pone, ptn);
                    XPathVariable* pvar = xpath_variable_set_add(
                        ctx->variable_set, pos_var,
                        XPATH_VAR_TYPE_NODE_SET);
                    if (pvar) xpath_variable_set_nodeset(pvar, pone);
                    else xpath_nodeset_free_ctx(ctx,pone);
                }
            }
            for (size_t ci = 0; ci < n_cnt; ci++)
                xp40_bind_count_var(ctx, cnt_vars[ci], i + 1);

            struct leptris_xpath_result* item =
                evaluate_expr(ctx, ast->children[1]);
            if (item) {
                /* Sequence semantics (#814): an EMPTY result —
                 * notably the where-desugar's `()` else-arm —
                 * contributes NOTHING; it must not stringify into
                 * an empty-string member (Saxon drops it). */
                if (item->type == XPATH_RESULT_NODESET &&
                    (!item->value.nodeset_value ||
                     item->value.nodeset_value->count == 0)) {
                    xpath_result_free_ctx(ctx,item);
                    if (pos_var)
                        xpath_variable_set_remove(
                            ctx->variable_set, pos_var);
                    xp40_unbind_count_vars(ctx, cnt_vars, n_cnt);
                    xpath_variable_set_remove(
                        ctx->variable_set, loop_var);
                    continue;
                }
                /* a multi-member sequence result spreads: one member
                 * per output item (K2: `return ($i, 2)` is TWO
                 * members, not their first) */
                if (item->type == XPATH_RESULT_NODESET &&
                    item->value.nodeset_value &&
                    item->value.nodeset_value->count > 1) {
                    XPathNodeSet* sq = item->value.nodeset_value;
                    for (size_t si = 0; si < sq->count; si++) {
                        /* #181: element members pass through as
                         * NODES (identity preserved into the output
                         * sequence); a text wrap would leave only
                         * their string value. */
                        if ((int)XPATH_NODE_TYPE(sq->nodes[si]) ==
                            (int)LEPTRIS_NODE_TYPE_ELEMENT) {
                            xpath_nodeset_add(out, sq->nodes[si]);
                            continue;
                        }
                        if (!n_obk &&
                            (int)XPATH_NODE_TYPE(sq->nodes[si]) ==
                                (int)LEPTRIS_NODE_TEXT) {
                            const char* sc =
                                ((XPathTextNode*)sq->nodes[si])->content;
                            if (sc && (xpath_carrier_is_agg(sc) ||
                                       xpath_carrier_is_fn(sc))) {
                                XPathTextNode* ctn =
                                    synth_text(sc, strlen(sc));
                                if (ctn) xpath_nodeset_add(out, ctn);
                                continue;
                            }
                        }
                        char* piece = get_node_text(sq->nodes[si]);
                        XPathTextNode* tn =
                            synth_text(piece ? piece : "",
                                       piece ? strlen(piece) : 0);
                        free(piece);
                        if (!tn) continue;
                        if (n_obk) {
                            /* order-by collect (keys, member) */
                            char** ks =
                                (char**)calloc(n_obk, sizeof(char*));
                            if (!ks) {
                                xpath_nodeset_add(out, tn);
                                continue;
                            }
                            for (size_t ki = 0; ki < n_obk; ki++) {
                                struct leptris_xpath_result* kr =
                                    evaluate_expr(
                                        ctx,
                                        ast->children[2 + ki * 2]);
                                char* kv =
                                    kr ? xpath_to_string(kr) : NULL;
                                if (n_obit == 0 && kr &&
                                    kr->type == XPATH_RESULT_STRING)
                                    ob_strmask |= 1u << ki;
                                if (kr) xpath_result_free_ctx(ctx,kr);
                                ks[ki] = kv ? kv
                                            : leptris_strdup("");
                            }
                            ObItem* grown = (ObItem*)realloc(
                                obitems,
                                (n_obit + 1) * sizeof(ObItem));
                            if (grown) {
                                obitems = grown;
                                obitems[n_obit].keys = ks;
                                obitems[n_obit].tn = tn;
                                n_obit++;
                            } else {
                                for (size_t ki = 0; ki < n_obk; ki++)
                                    free(ks[ki]);
                                free(ks);
                                xpath_nodeset_add(out, tn);
                            }
                        } else {
                            xpath_nodeset_add(out, tn);
                        }
                    }
                    xpath_result_free_ctx(ctx,item);
                    if (pos_var)
                        xpath_variable_set_remove(
                            ctx->variable_set, pos_var);
                    xp40_unbind_count_vars(ctx, cnt_vars, n_cnt);
                    xpath_variable_set_remove(
                        ctx->variable_set, loop_var);
                    continue;
                }
                /* #181: a single ELEMENT member passes through as a
                 * NODE (identity into the output sequence) — the
                 * string wrap would leave its string value. Order-by
                 * keeps the wrap (the ObItem collector stores text
                 * nodes). */
                if (item->type == XPATH_RESULT_NODESET &&
                    item->value.nodeset_value &&
                    item->value.nodeset_value->count == 1 && !n_obk &&
                    (int)XPATH_NODE_TYPE(
                        item->value.nodeset_value->nodes[0]) ==
                        (int)LEPTRIS_NODE_TYPE_ELEMENT) {
                    void* en = item->value.nodeset_value->nodes[0];
                    xpath_result_free_ctx(ctx,item);
                    xpath_nodeset_add(out, en);
                    if (pos_var)
                        xpath_variable_set_remove(
                            ctx->variable_set, pos_var);
                    xp40_unbind_count_vars(ctx, cnt_vars, n_cnt);
                    xpath_variable_set_remove(
                        ctx->variable_set, loop_var);
                    continue;
                }
                if (item->type == XPATH_RESULT_NODESET &&
                    item->value.nodeset_value &&
                    item->value.nodeset_value->count == 1 && !n_obk) {
                    void* sn0 = item->value.nodeset_value->nodes[0];
                    if (sn0 &&
                        (int)XPATH_NODE_TYPE(sn0) ==
                            (int)LEPTRIS_NODE_TEXT) {
                        const char* sc =
                            ((XPathTextNode*)sn0)->content;
                        if (sc && (xpath_carrier_is_agg(sc) ||
                                   xpath_carrier_is_fn(sc))) {
                            XPathTextNode* ctn =
                                synth_text(sc, strlen(sc));
                            xpath_result_free_ctx(ctx, item);
                            if (ctn) xpath_nodeset_add(out, ctn);
                            if (pos_var)
                                xpath_variable_set_remove(
                                    ctx->variable_set, pos_var);
                            xp40_unbind_count_vars(ctx, cnt_vars, n_cnt);
                            xpath_variable_set_remove(
                                ctx->variable_set, loop_var);
                            continue;
                        }
                    }
                }
                char* piece =
                    (ctx->xquery_spelling &&
                     item->type == XPATH_RESULT_NUMBER && !item->is_int)
                        ? xpath_number_to_string_xq(
                              item->value.number_value)
                        : xpath_to_string(item);
                xpath_result_free_ctx(ctx,item);
                XPathTextNode* tn = synth_text(piece ? piece : "",
                                               piece ? strlen(piece) : 0);
                free(piece);
                if (n_obk && tn) {
                    /* order-by: collect (keys, member) — the sort
                     * runs after the loop; keys evaluated with the
                     * loop variable still bound */
                    char** ks = (char**)calloc(n_obk, sizeof(char*));
                    if (ks) {
                        int ok2 = 1;
                        for (size_t ki = 0; ki < n_obk && ok2; ki++) {
                            struct leptris_xpath_result* kr =
                                evaluate_expr(ctx, ast->children[2 + ki * 2]);
                            char* kv = kr ? xpath_to_string(kr) : NULL;
                            /* binary order-by keys keep their atomic
                             * family as a \x03X / \x03W mark so the
                             * comparator orders by octets, not
                             * lexical text. */
                            if (kr && kv) {
                                char bmark = 0;
                                if (kr->type == XPATH_RESULT_STRING &&
                                    kr->atomic_type) {
                                    if (strcmp(kr->atomic_type,
                                               "xs:hexBinary") == 0)
                                        bmark = 'X';
                                    else if (strcmp(kr->atomic_type,
                                                    "xs:base64Binary") == 0)
                                        bmark = 'W';
                                } else if (kr->type == XPATH_RESULT_NODESET &&
                                           kr->value.nodeset_value &&
                                           kr->value.nodeset_value->count == 1) {
                                    void* nd =
                                        kr->value.nodeset_value->nodes[0];
                                    const char* c =
                                        (nd && XPATH_NODE_TYPE(nd) ==
                                                   LEPTRIS_NODE_TEXT)
                                            ? ((XPathTextNode*)nd)->content
                                            : NULL;
                                    if (c && c[0] == '\x03' &&
                                        (c[1] == 'X' || c[1] == 'W')) {
                                        bmark = c[1];
                                        free(kv);
                                        kv = leptris_strdup(c + 2);
                                    }
                                }
                                if (bmark && kv) {
                                    size_t kvl = strlen(kv);
                                    char* mk = (char*)malloc(kvl + 3);
                                    if (mk) {
                                        mk[0] = '\x03';
                                        mk[1] = bmark;
                                        memcpy(mk + 2, kv, kvl + 1);
                                        free(kv);
                                        kv = mk;
                                    }
                                }
                            }
                            if (n_obit == 0 && kr &&
                                kr->type == XPATH_RESULT_STRING)
                                ob_strmask |= 1u << ki;
                            if (kr) xpath_result_free_ctx(ctx,kr);
                            ks[ki] = kv ? kv : leptris_strdup("");
                            if (!ks[ki]) ok2 = 0;
                        }
                        if (ok2) {
                            ObItem* grown = (ObItem*)realloc(
                                obitems,
                                (n_obit + 1) * sizeof(ObItem));
                            if (grown) {
                                obitems = grown;
                                obitems[n_obit].keys = ks;
                                obitems[n_obit].tn = tn;
                                n_obit++;
                                ks = NULL;
                                tn = NULL;
                            }
                        }
                        for (size_t ki = 0; ki < n_obk; ki++)
                            if (ks && ks[ki]) {
                                free(ks[ki]);
                                ks[ki] = NULL;
                            }
                        free(ks);
                    }
                    if (tn) xpath_nodeset_add(out, tn);
                } else if (tn) {
                    xpath_nodeset_add(out, tn);
                }
            }
            /* The variable OWNS the nodeset after set_nodeset —
             * remove frees it; do not double-free. */
            if (pos_var)
                xpath_variable_set_remove(ctx->variable_set, pos_var);
            xp40_unbind_count_vars(ctx, cnt_vars, n_cnt);
            xpath_variable_set_remove(ctx->variable_set, loop_var);
        }
        /* order-by: stable insertion sort over the collected
         * (keys, member) pairs, then append in order. Flags: bit0
         * descending, bit1 empty-least (default greatest). */
        if (n_obit > 1) {
            for (size_t i = 1; i < n_obit; i++) {
                ObItem tmp = obitems[i];
                size_t j = i;
                while (j > 0) {
                    int cmp = 0;
                    for (size_t k = 0; k < n_obk && !cmp; k++) {
                        int flag = (int)ast->children[3 + k * 2]
                                       ->number_value;
                        const char* ka = obitems[j - 1].keys[k];
                        const char* kb = tmp.keys[k];
                        int c;
                        int ea = !ka || !ka[0];
                        int eb = !kb || !kb[0];
                        if (ea || eb) {
                            if (ea && eb)
                                c = 0;
                            else if (flag & 2)
                                c = ea ? -1 : 1;
                            else
                                c = ea ? 1 : -1;
                        } else if ((ob_strmask >> k) & 1) {
                            c = ob_key_cmp(ka, kb);
                        } else {
                            char *ea2 = NULL, *eb2 = NULL;
                            double va = strtod(ka, &ea2);
                            double vb = strtod(kb, &eb2);
                            int na2 = ea2 && *ea2 == '\0' && ea2 != ka;
                            int nb2 = eb2 && *eb2 == '\0' && eb2 != kb;
                            if (na2 && nb2) {
                                int ana = (va != va);
                                int bnb = (vb != vb);
                                if (ana || bnb) {
                                    if (ana && bnb)
                                        c = 0;
                                    else
                                        c = ana ? -1 : 1;
                                } else {
                                    c = (va < vb) ? -1
                                                  : (va > vb) ? 1 : 0;
                                }
                            } else {
                                c = ob_key_cmp(ka, kb);
                            }
                        }
                        cmp = (flag & 1) ? -c : c;
                    }
                    if (cmp > 0) {
                        obitems[j] = obitems[j - 1];
                        j--;
                    } else {
                        break;
                    }
                }
                obitems[j] = tmp;
            }
        }
        for (size_t i = 0; i < n_obit; i++) {
            if (obitems[i].tn) xpath_nodeset_add(out, obitems[i].tn);
            for (size_t k = 0; k < n_obk; k++) free(obitems[i].keys[k]);
            free(obitems[i].keys);
        }
        free(obitems);

        /* Restore the shadowed bindings (snapshot above); entries
         * that fail to re-bind fall through to the frees below. */
        if (sv.had) {
            XPathVariable* var = xpath_variable_set_add(
                ctx->variable_set, loop_var, sv.type);
            if (var) {
                switch (sv.type) {
                    case XPATH_VAR_TYPE_NUMBER:
                        xpath_variable_set_number(var, sv.num);
                        break;
                    case XPATH_VAR_TYPE_BOOLEAN:
                        xpath_variable_set_boolean(var, sv.b);
                        break;
                    case XPATH_VAR_TYPE_STRING:
                        xpath_variable_set_string(var,
                            sv.str ? sv.str : "");
                        break;
                    case XPATH_VAR_TYPE_NODE_SET:
                        xpath_variable_set_nodeset(var, sv.ns);
                        sv.ns = NULL;   /* transferred */
                        break;
                    default:
                        break;
                }
            }
        }
        if (psv.had) {
            XPathVariable* var = xpath_variable_set_add(
                ctx->variable_set, pos_var, psv.type);
            if (var) {
                switch (psv.type) {
                    case XPATH_VAR_TYPE_NUMBER:
                        xpath_variable_set_number(var, psv.num);
                        break;
                    case XPATH_VAR_TYPE_BOOLEAN:
                        xpath_variable_set_boolean(var, psv.b);
                        break;
                    case XPATH_VAR_TYPE_STRING:
                        xpath_variable_set_string(var,
                            psv.str ? psv.str : "");
                        break;
                    case XPATH_VAR_TYPE_NODE_SET:
                        xpath_variable_set_nodeset(var, psv.ns);
                        psv.ns = NULL;   /* transferred */
                        break;
                    default:
                        break;
                }
            }
        }
        if (sv.str) free(sv.str);
        if (sv.ns) xpath_nodeset_free_ctx(ctx,sv.ns);
        if (psv.str) free(psv.str);
        if (psv.ns) xpath_nodeset_free_ctx(ctx,psv.ns);
        xpath_result_free_ctx(ctx,domain);
        if (scratch) ctx->variable_set = NULL;
        xpath_variable_set_free(scratch);

        struct leptris_xpath_result* result =
            xpath_result_new_ctx(ctx, XPATH_RESULT_NODESET);
        if (!result) { xpath_nodeset_free_ctx(ctx,out); return NULL; }
        result->value.nodeset_value = out;
        return result;
    }

    /* XPath 2.0 quantified expressions (#684): cartesian product
     * over the BINDING domains; SOME short-circuits on the first
     * satisfying tuple, EVERY on the first failing one (an empty
     * domain makes SOME false and EVERY vacuously true). Children:
     * XPATH_OP_BINDING nodes (value = var name, child = domain)
     * then the test expression last. */
    if (op == XPATH_OP_SOME || op == XPATH_OP_EVERY) {
        if (ast->child_count < 2) return NULL;
        enum { MAXB = 16 };
        size_t nb = ast->child_count - 1;
        if (nb > MAXB) nb = MAXB;
        XPathASTNode* test = ast->children[ast->child_count - 1];

        XPathVariableSet* scratch = NULL;
        if (!ctx->variable_set) {
            scratch = xpath_variable_set_new();
            if (!scratch) return NULL;
            ctx->variable_set = scratch;
        }

        /* Domains evaluate once. */
        struct leptris_xpath_result* dom[MAXB] = {0};
        int ok = 1;
        for (size_t b = 0; b < nb && ok; b++) {
            XPathASTNode* bind = ast->children[b];
            if ((XPathOperatorType)bind->number_value !=
                    XPATH_OP_BINDING ||
                !bind->value || bind->child_count < 1) {
                ok = 0;
                break;
            }
            dom[b] = evaluate_expr(ctx, bind->children[0]);
            if (!dom[b]) ok = 0;
        }

        int want = (op == XPATH_OP_SOME);
        int outcome = !want;
        if (ok) {
            size_t dn[MAXB] = {0};
            for (size_t b = 0; b < nb; b++)
                dn[b] = (dom[b]->type == XPATH_RESULT_NODESET &&
                         dom[b]->value.nodeset_value)
                            ? dom[b]->value.nodeset_value->count
                            : 1;
            /* An empty domain means zero tuples — no bindings,
             * no test evaluations. */
            int any_empty = 0;
            for (size_t b = 0; b < nb && !any_empty; b++)
                any_empty = dn[b] == 0;

            size_t idx[MAXB] = {0};
            for (; !any_empty;) {
                /* Bind every variable to its current item (same
                 * per-item nodeset discipline as FOR: numeric
                 * members carry the \x03N type marker). */
                int bound_all = 1;
                for (size_t b = 0; b < nb && bound_all; b++) {
                    XPathASTNode* bind = ast->children[b];
                    XPathVariable* var = xpath_variable_set_add(
                        ctx->variable_set, bind->value,
                        XPATH_VAR_TYPE_NODE_SET);
                    XPathNodeSet* one = xpath_nodeset_new_ctx(ctx);
                    if (!var || !one) {
                        if (one) xpath_nodeset_free_ctx(ctx,one);
                        bound_all = 0;
                        break;
                    }
                    if (dom[b]->type == XPATH_RESULT_NODESET &&
                        dom[b]->value.nodeset_value) {
                        xpath_nodeset_add(
                            one, dom[b]->value.nodeset_value
                                     ->nodes[idx[b]]);
                    } else {
                        char* sv = xpath_to_string(dom[b]);
                        if (dom[b]->type == XPATH_RESULT_NUMBER &&
                            sv) {
                            size_t sl = strlen(sv);
                            char* marked = (char*)malloc(sl + 3);
                            if (marked) {
                                marked[0] = '\x03';
                                marked[1] = 'N';
                                memcpy(marked + 2, sv, sl + 1);
                                XPathTextNode* tn =
                                    synth_text(marked, sl + 2);
                                free(marked);
                                if (tn) {
                                    xpath_nodeset_add(one, tn);
                                    one->owns_synthetic_text = 1;
                                }
                            }
                        } else {
                            XPathTextNode* tn = synth_text(
                                sv ? sv : "", sv ? strlen(sv) : 0);
                            if (tn) {
                                xpath_nodeset_add(one, tn);
                                one->owns_synthetic_text = 1;
                            }
                        }
                        free(sv);
                    }
                    /* set_nodeset frees any previous binding. */
                    xpath_variable_set_nodeset(var, one);
                }

                if (bound_all) {
                    struct leptris_xpath_result* t =
                        evaluate_expr(ctx, test);
                    int truth = t ? xpath_to_boolean(t) : 0;
                    if (t) xpath_result_free_ctx(ctx,t);
                    if (truth == want) {
                        outcome = want;
                        break;
                    }
                } else {
                    break;
                }

                /* Odometer: advance the LAST binding, carrying. */
                size_t b = nb;
                while (b > 0) {
                    b--;
                    if (++idx[b] < dn[b]) break;
                    idx[b] = 0;
                }
                if (b == 0 && idx[0] == 0) break;   /* wrapped */
            }

            /* Unbind every distinct name (reverse order; a repeated
             * name is only removed once — remove frees the entry). */
            for (size_t b = nb; b > 0; b--) {
                const char* nm = ast->children[b - 1]->value;
                int dup = 0;
                for (size_t c = 0; c < b - 1 && !dup; c++)
                    dup = strcmp(ast->children[c]->value, nm) == 0;
                if (!dup)
                    xpath_variable_set_remove(ctx->variable_set, nm);
            }
        }

        for (size_t b = 0; b < nb; b++)
            if (dom[b]) xpath_result_free_ctx(ctx,dom[b]);
        if (scratch) ctx->variable_set = NULL;
        xpath_variable_set_free(scratch);

        struct leptris_xpath_result* result =
            xpath_result_new_ctx(ctx, XPATH_RESULT_BOOLEAN);
        if (!result) return NULL;
        result->value.boolean_value = outcome;
        return result;
    }

    /* XPath 3.1 `let $x := E1, $y := E2 ... return B`: bind each
     * value (each binding sees the earlier ones AND the outer
     * scope), evaluate the body, then restore. Bindings remove and
     * re-add their set entry so a type change rebinds cleanly;
     * snapshots are deep (remove() frees the original). */
    if (op == XPATH_OP_LET) {
        if (ast->child_count < 2 || !ast->value) return NULL;
        size_t nbind = ast->child_count - 1;

        XPathVariableSet* scratch = NULL;
        if (!ctx->variable_set) {
            scratch = xpath_variable_set_new();
            if (!scratch) return NULL;
            ctx->variable_set = scratch;
        }
        XPathVariableSet* set = (XPathVariableSet*)ctx->variable_set;

        /* Binding entries are '\x1e'-joined:
         *   plain:   "name" [\x1f type]
         *   pattern: \x02 KIND whole-type \x1f pat-spec
         * where KIND is '1' sequence / '2' array / '3' map and
         * pat-spec is '\x01'-joined "name\x02type". */
        typedef struct {
            int pat_kind;            /* 0 plain; 1 seq; 2 arr; 3 map */
            const char* name;
            size_t name_len;
            const char* type;
            size_t type_len;
            char* pat_vars;          /* owned (pattern) */
            char* whole_type;        /* owned (pattern) */
        } LetEntry;
        char** names = (char**)calloc(nbind, sizeof(char*));
        size_t* name_lens = (size_t*)calloc(nbind, sizeof(size_t));
        LetEntry* entries = (LetEntry*)calloc(nbind, sizeof(LetEntry));
        if (!names || !name_lens || !entries) {
            free(names); free(name_lens); free(entries);
            if (scratch) { ctx->variable_set = NULL;
                           xpath_variable_set_free(scratch); }
            return NULL;
        }
        {
            const char* p = ast->value;
            for (size_t i = 0; i < nbind; i++) {
                const char* e = strchr(p, '\x1e');
                if (!e) e = p + strlen(p);
                if (e - p >= 2 && p[0] == '\x02' && p[1] >= '1' &&
                    p[1] <= '3') {
                    entries[i].pat_kind = p[1] - '0';
                    const char* us = p + 2;
                    const char* ue =
                        (const char*)memchr(us, '\x1f',
                                            (size_t)(e - us));
                    const char* uend = ue ? ue : e;
                    const char* ps = ue ? ue + 1 : e;
                    entries[i].whole_type = xp_let_dup_span(us, uend);
                    entries[i].pat_vars = xp_let_dup_span(ps, e);
                    names[i] = NULL;
                    name_lens[i] = 0;
                } else {
                    const char* ts =
                        (const char*)memchr(p, '\x1f',
                                            (size_t)(e - p));
                    entries[i].pat_kind = 0;
                    names[i] = (char*)p;
                    name_lens[i] = ts ? (size_t)(ts - p)
                                      : (size_t)(e - p);
                    entries[i].name = p;
                    entries[i].name_len = name_lens[i];
                    if (ts) {
                        entries[i].type = ts + 1;
                        entries[i].type_len = (size_t)(e - (ts + 1));
                    }
                }
                p = *e ? e + 1 : e;
            }
        }

        typedef struct {
            int had;
            XPathVariableType type;
            double num;
            int b;
            char* str;             /* owned strdup */
            XPathNodeSet* ns;      /* owned deep copy */
            char** pnames;         /* pattern binding names */
            size_t npnames;
        } LetSave;
        LetSave* saves = (LetSave*)calloc(nbind, sizeof(LetSave));
        if (!saves) {
            for (size_t i = 0; i < nbind; i++) {
                free(entries[i].pat_vars);
                free(entries[i].whole_type);
            }
            free(names); free(name_lens); free(entries);
            if (scratch) { ctx->variable_set = NULL;
                           xpath_variable_set_free(scratch); }
            return NULL;
        }

        size_t bound = 0;
        int failed = 0;
        struct leptris_xpath_result* body = NULL;

        for (; bound < nbind; bound++) {
            struct leptris_xpath_result* v =
                evaluate_expr(ctx, ast->children[bound]);
            if (!v) { failed = 1; break; }

            if (entries[bound].pat_kind) {
                size_t np = 0;
                char** pn = xpath_let_pattern_bind(
                    ctx, entries[bound].pat_kind,
                    entries[bound].pat_vars,
                    entries[bound].whole_type, v, &np);
                xpath_result_free_ctx(ctx, v);
                if (!pn) { failed = 1; break; }
                saves[bound].pnames = pn;
                saves[bound].npnames = np;
                continue;
            }

            /* Null-terminate the name over a stack copy. */
            char name[128];
            if (name_lens[bound] >= sizeof(name)) {
                xpath_result_free_ctx(ctx, v);
                failed = 1;
                break;
            }
            memcpy(name, names[bound], name_lens[bound]);
            name[name_lens[bound]] = '\0';

            if (entries[bound].type && entries[bound].type_len) {
                char ty[1024];
                if (entries[bound].type_len >= sizeof(ty)) {
                    xpath_result_free_ctx(ctx, v);
                    failed = 1;
                    break;
                }
                memcpy(ty, entries[bound].type,
                       entries[bound].type_len);
                ty[entries[bound].type_len] = '\0';
                if (!xpath_let_check_type(ctx, ty, v)) {
                    xpath_result_free_ctx(ctx, v);
                    failed = 1;
                    break;
                }
            }

            /* Snapshot the shadowed binding (deep: remove frees). */
            XPathVariable* old = xpath_variable_set_get(set, name);
            if (old) {
                saves[bound].had = 1;
                saves[bound].type = old->value.type;
                switch (old->value.type) {
                    case XPATH_VAR_TYPE_NUMBER:
                        saves[bound].num = old->value.v.number_value;
                        break;
                    case XPATH_VAR_TYPE_BOOLEAN:
                        saves[bound].b = old->value.v.boolean_value;
                        break;
                    case XPATH_VAR_TYPE_STRING:
                        saves[bound].str = leptris_strdup(
                            old->value.v.string_value
                                ? old->value.v.string_value : "");
                        if (!saves[bound].str) failed = 1;
                        break;
                    case XPATH_VAR_TYPE_NODE_SET:
                        saves[bound].ns = xpath_nodeset_deep_copy(
                            old->value.v.nodeset_value);
                        if (old->value.v.nodeset_value &&
                            !saves[bound].ns)
                            failed = 1;
                        break;
                    default: break;
                }
            }
            if (failed) { xpath_result_free_ctx(ctx,v); break; }

            xpath_variable_set_remove(set, name);

            XPathVariableType vt;
            switch (v->type) {
                case XPATH_RESULT_BOOLEAN: vt = XPATH_VAR_TYPE_BOOLEAN; break;
                case XPATH_RESULT_NUMBER:  vt = XPATH_VAR_TYPE_NUMBER;  break;
                case XPATH_RESULT_NODESET: vt = XPATH_VAR_TYPE_NODE_SET; break;
                default:                   vt = XPATH_VAR_TYPE_STRING;   break;
            }
            XPathVariable* var = xpath_variable_set_add(set, name, vt);
            if (!var) { bound++; failed = 1; break; }
            int ok = 0;
            switch (vt) {
                case XPATH_VAR_TYPE_BOOLEAN:
                    ok = xpath_variable_set_boolean(
                        var, v->value.boolean_value);
                    break;
                case XPATH_VAR_TYPE_NUMBER:
                    ok = xpath_variable_set_number(
                        var, v->value.number_value);
                    break;
                case XPATH_VAR_TYPE_NODE_SET:
                    ok = xpath_variable_set_nodeset(
                        var, v->value.nodeset_value);
                    if (ok) v->value.nodeset_value = NULL;  /* moved */
                    break;
                default:
                    ok = xpath_variable_set_string(
                        var, v->value.string_value
                                 ? v->value.string_value : "");
                    break;
            }
            xpath_result_free_ctx(ctx,v);
            if (!ok) { bound++; failed = 1; break; }
        }

        if (!failed) {
            body = evaluate_expr(ctx, ast->children[nbind]);
            if (!body) failed = 1;
        }

        /* Unwind in reverse: drop our entry, restore the snapshot. */
        for (size_t j = bound; j-- > 0;) {
            if (entries[j].pat_kind) {
                for (size_t k = 0; k < saves[j].npnames; k++)
                    xpath_variable_set_remove(set,
                                              saves[j].pnames[k]);
                xpath_let_pattern_free_names(saves[j].pnames,
                                             saves[j].npnames);
                saves[j].pnames = NULL;
                continue;
            }
            char name[128];
            if (name_lens[j] >= sizeof(name)) continue;
            memcpy(name, names[j], name_lens[j]);
            name[name_lens[j]] = '\0';
            xpath_variable_set_remove(set, name);
            if (!saves[j].had) continue;
            XPathVariable* var =
                xpath_variable_set_add(set, name, saves[j].type);
            if (!var) continue;
            switch (saves[j].type) {
                case XPATH_VAR_TYPE_NUMBER:
                    xpath_variable_set_number(var, saves[j].num);
                    break;
                case XPATH_VAR_TYPE_BOOLEAN:
                    xpath_variable_set_boolean(var, saves[j].b);
                    break;
                case XPATH_VAR_TYPE_STRING:
                    xpath_variable_set_string(var,
                        saves[j].str ? saves[j].str : "");
                    break;
                case XPATH_VAR_TYPE_NODE_SET:
                    xpath_variable_set_nodeset(var, saves[j].ns);
                    saves[j].ns = NULL;   /* transferred */
                    break;
                default: break;
            }
        }
        for (size_t j = 0; j < nbind; j++) {
            if (saves[j].str) free(saves[j].str);
            if (saves[j].ns) xpath_nodeset_free_ctx(ctx,saves[j].ns);
            if (saves[j].pnames)
                xpath_let_pattern_free_names(saves[j].pnames,
                                             saves[j].npnames);
            free(entries[j].pat_vars);
            free(entries[j].whole_type);
        }
        free(saves);
        free(names);
        free(name_lens);
        free(entries);

        if (scratch) {
            ctx->variable_set = NULL;
            xpath_variable_set_free(scratch);
        }
        if (failed && body) {
            xpath_result_free_ctx(ctx,body);
            body = NULL;
        }
        return body;
    }

    /* ---- 3.0 function items (TODO.xslt-full/07) ----
     * Value-level: a closure is ONE synthetic text node —
     * "\x03FN\x02" params-'\x01'-joined "\x02" + the raw body-AST
     * pointer bytes (borrowed from the enclosing compiled
     * expression — transform-lifetime in XSLT; v1 scope). A named
     * reference is "\x03FR" + "name#arity". Args/results are
     * string-typed in this slice. */
    if (op == XPATH_OP_INLINE_FN) {
        size_t plen = ast->value ? strlen(ast->value) : 0;
        size_t cap = plen + 24;
        char* content = (char*)malloc(cap);
        if (!content) return NULL;
        memcpy(content, "\x03" "FN\x02", 4);
        size_t len = 4;
        if (plen) { memcpy(content + len, ast->value, plen); len += plen; }
        content[len++] = '\x02';
        /* The body pointer rides as 16 hex chars: raw pointer bytes
         * carry NULs (high bytes), and the let machinery DEEP-COPIES
         * synthetic nodes strlen-wise — a truncated closure made the
         * call memcpy read past the buffer (ASAN heap-overflow). */
        XPathASTNode* body = ast->children[0];
        /* Finding 6, part 3: ADOPT the body before its address
         * escapes into the carrier — the registry flags the subtree
         * (ast_node_free skips it) so the carrier stays invocable no
         * matter when the enclosing compiled expression dies. The
         * node is not moved; the hex address below is unchanged. */
        xpath_ast_cache_adopt(body);
        len += (size_t)snprintf(content + len, 17, "%016llx",
                                (unsigned long long)(uintptr_t)body);
        cap = len + 2;   /* snprintf may have needed more than 17 */
        XPathNodeSet* out = xpath_nodeset_new_ctx(ctx);
        if (!out) { free(content); return NULL; }
        out->owns_synthetic_text = 1;
        out->is_sequence = 1;
        XPathTextNode* tn = synth_text(content, len);
        free(content);
        if (!tn) { xpath_nodeset_free_ctx(ctx,out); return NULL; }
        xpath_nodeset_add(out, tn);
        struct leptris_xpath_result* r =
            xpath_result_new_ctx(ctx, XPATH_RESULT_NODESET);
        if (!r) { xpath_nodeset_free_ctx(ctx,out); return NULL; }
        r->value.nodeset_value = out;
        return r;
    }
    /* XPath 4.0 method call `E =?> name(args)` (MethodCall, #2612
     * slice 23): for every map item $m of the receiver E the entry
     * `name` is looked up. Absent entry -> no contribution; a
     * present non-function entry, a non-map receiver item or an
     * arity mismatch raises XPTY0004. Each function item f of the
     * entry value (function items may be a sequence) is invoked as
     * f($m, args...) — the receiver map is the implicit first
     * argument — and the results concatenate in evaluation order.
     * The empty receiver yields the empty sequence. */
    if (op == XPATH_OP_METHOD_CALL) {
        if (ast->child_count < 1 || !ast->value) return NULL;
        size_t nargs = (size_t)(ast->child_count - 1);
        struct leptris_xpath_result* recv =
            evaluate_expr(ctx, ast->children[0]);
        if (!recv) return NULL;
        char** av = NULL;
        if (nargs) {
            av = (char**)calloc(nargs, sizeof(char*));
            if (!av) { xpath_result_free_ctx(ctx, recv); return NULL; }
        }
        int failed = 0;
        for (size_t i = 0; i < nargs && !failed; i++) {
            struct leptris_xpath_result* ar =
                evaluate_expr(ctx, ast->children[i + 1]);
            if (!ar) { failed = 1; break; }
            av[i] = xpath_item_arg_string(ar);
            xpath_result_free_ctx(ctx, ar);
            if (!av[i]) failed = 1;
        }
        if (failed) {
            for (size_t i = 0; i < nargs; i++) free(av[i]);
            free(av);
            xpath_result_free_ctx(ctx, recv);
            return NULL;
        }
        struct leptris_xpath_result** res = NULL;
        size_t nres = 0, cap = 0;
        XPathNodeSet* rns = NULL;
        if (recv->type == XPATH_RESULT_NODESET) {
            rns = recv->value.nodeset_value;
        } else {
            snprintf(ctx->error_code, sizeof(ctx->error_code),
                     "XPTY0004");
            snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                     "method call receiver item is not a map");
            failed = 1;
        }
        const char* mname = ast->value;
        size_t mlen = strlen(mname);
        for (size_t i = 0; i < (rns ? rns->count : 0) && !failed; i++) {
            void* nd = rns->nodes[i];
            const char* mc = NULL;
            if (nd && (int)XPATH_NODE_TYPE(nd) ==
                           (int)LEPTRIS_NODE_TEXT)
                mc = ((XPathTextNode*)nd)->content;
            if (!mc || !xpath_carrier_is_map(mc)) {
                snprintf(ctx->error_code, sizeof(ctx->error_code),
                         "XPTY0004");
                snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                         "method call receiver item is not a map");
                failed = 1;
                break;
            }
            /* Entry lookup in the map carrier. */
            char* val = NULL;
            const char* p = mc + 4;
            while (*p == '\x02') {
                const char* ke = strchr(p + 1, '\x01');
                if (!ke) break;
                const char* ve = ke + 1;
                const char* en = ve;
                while (*en && *en != '\x02') en++;
                size_t kl = (size_t)(ke - (p + 1));
                if (kl == mlen && memcmp(p + 1, mname, kl) == 0) {
                    size_t vl = (size_t)(en - ve);
                    val = (char*)malloc(vl + 1);
                    if (val) {
                        memcpy(val, ve, vl);
                        val[vl] = '\0';
                    }
                    break;
                }
                p = en;
            }
            if (!val) continue;   /* absent entry -> no contribution */
            /* Decode the entry value: a "\x05" sequence frame or one
             * escaped single-item carrier. */
            char** fcs = NULL;
            size_t nfc = 0;
            if (val[0] == '\x05') {
                if (!xpath_map_seq_items(val, &fcs, &nfc)) {
                    free(val);
                    failed = 1;
                    break;
                }
                free(val);
            } else {
                if (val[0] == '\x03' &&
                    (xpath_carrier_is_fn(val) ||
                     xpath_carrier_is_agg(val)))
                    xpath_agg_unescape_inplace(val);
                fcs = (char**)calloc(1, sizeof(char*));
                if (!fcs) { free(val); failed = 1; break; }
                fcs[0] = val;
                nfc = 1;
            }
            for (size_t fi = 0; fi < nfc && !failed; fi++) {
                char* fc = fcs[fi];
                if (!xpath_carrier_is_fn(fc)) {
                    snprintf(ctx->error_code, sizeof(ctx->error_code),
                             "XPTY0004");
                    snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                             "method entry is not a function item");
                    failed = 1;
                    break;
                }
                if (xpath_fn_carrier_arity(fc) != nargs + 1) {
                    snprintf(ctx->error_code, sizeof(ctx->error_code),
                             "XPTY0004");
                    snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                             "method function arity mismatch");
                    failed = 1;
                    break;
                }
                char** argv = (char**)calloc(nargs + 1, sizeof(char*));
                if (!argv) { failed = 1; break; }
                argv[0] = leptris_strdup(mc);
                for (size_t a = 0; a < nargs; a++)
                    argv[a + 1] = av[a] ? leptris_strdup(av[a]) : NULL;
                struct leptris_xpath_result* cr =
                    argv[0] ? xpath_call_function_item(ctx, fc, argv,
                                                       nargs + 1)
                            : NULL;
                for (size_t a = 0; a < nargs + 1; a++) free(argv[a]);
                free(argv);
                if (!cr) { failed = 1; break; }
                if (nres == cap) {
                    size_t nc = cap ? cap * 2 : 4;
                    struct leptris_xpath_result** grown =
                        (struct leptris_xpath_result**)realloc(
                            res, nc * sizeof(*res));
                    if (!grown) {
                        xpath_result_free_ctx(ctx, cr);
                        failed = 1;
                        break;
                    }
                    res = grown;
                    cap = nc;
                }
                res[nres++] = cr;
            }
            for (size_t fi = 0; fi < nfc; fi++) free(fcs[fi]);
            free(fcs);
        }
        for (size_t i = 0; i < nargs; i++) free(av[i]);
        free(av);
        xpath_result_free_ctx(ctx, recv);
        if (failed) {
            for (size_t i = 0; i < nres; i++)
                xpath_result_free_ctx(ctx, res[i]);
            free(res);
            return NULL;
        }
        if (nres == 0) {
            free(res);
            XPathNodeSet* out = xpath_nodeset_new_ctx(ctx);
            if (!out) return NULL;
            out->owns_synthetic_text = 1;
            out->is_sequence = 1;
            struct leptris_xpath_result* rr =
                xpath_result_new_ctx(ctx, XPATH_RESULT_NODESET);
            if (!rr) { xpath_nodeset_free_ctx(ctx, out); return NULL; }
            rr->value.nodeset_value = out;
            return rr;
        }
        if (nres == 1) {
            struct leptris_xpath_result* rr = res[0];
            free(res);
            return rr;
        }
        /* Several call results concatenate in evaluation order. */
        XPathNodeSet* out = xpath_nodeset_new_ctx(ctx);
        if (!out) {
            for (size_t i = 0; i < nres; i++)
                xpath_result_free_ctx(ctx, res[i]);
            free(res);
            return NULL;
        }
        out->owns_synthetic_text = 1;
        out->is_sequence = 1;
        for (size_t i = 0; i < nres; i++) {
            struct leptris_xpath_result* r = res[i];
            if (r->type == XPATH_RESULT_NODESET &&
                r->value.nodeset_value) {
                XPathNodeSet* sq = r->value.nodeset_value;
                for (size_t si = 0; si < sq->count; si++) {
                    void* sn = sq->nodes[si];
                    if (sn && (int)XPATH_NODE_TYPE(sn) ==
                                  (int)LEPTRIS_NODE_TYPE_ELEMENT) {
                        xpath_nodeset_add(out, sn);
                        continue;
                    }
                    char* piece = get_node_text(sn);
                    XPathTextNode* tn = synth_text(
                        piece ? piece : "",
                        piece ? strlen(piece) : 0);
                    free(piece);
                    if (tn) xpath_nodeset_add(out, tn);
                }
            } else {
                char* piece = xpath_to_string(r);
                XPathTextNode* tn = synth_text(
                    piece ? piece : "",
                    piece ? strlen(piece) : 0);
                free(piece);
                if (tn) xpath_nodeset_add(out, tn);
            }
            xpath_result_free_ctx(ctx, r);
        }
        free(res);
        struct leptris_xpath_result* rr =
            xpath_result_new_ctx(ctx, XPATH_RESULT_NODESET);
        if (!rr) { xpath_nodeset_free_ctx(ctx, out); return NULL; }
        rr->value.nodeset_value = out;
        return rr;
    }
    if (op == XPATH_OP_DYN_CALL) {
        struct leptris_xpath_result* callee =
            evaluate_expr(ctx, ast->children[0]);
        if (!callee) return NULL;
        const char* cc = NULL;
        /* Only a TEXT node carries the carrier protocol — the blind
         * cast read element/attribute bytes as a content pointer and
         * strncmp dereferenced wild memory (nightly 43980029629,
         * crash-b865a005, "node()()"). */
        if (callee->type == XPATH_RESULT_NODESET &&
            callee->value.nodeset_value &&
            callee->value.nodeset_value->count > 0 &&
            XPATH_NODE_TYPE(callee->value.nodeset_value->nodes[0]) ==
                LEPTRIS_NODE_TEXT)
            cc = ((XPathTextNode*)
                      callee->value.nodeset_value->nodes[0])->content;
        if (!cc) {
            xpath_result_free_ctx(ctx,callee);
            return NULL;
        }
        if (xpath_carrier_is_array(cc)) {
            /* A dense array as a function item: one integer argument
             * selects the member at that position (method-call
             * postfix `E =?> f()(2)`, #2612 slice 23). */
            size_t na = ast->child_count > 1
                            ? (size_t)(ast->child_count - 1) : 0;
            char** av = na ? (char**)calloc(na, sizeof(char*)) : NULL;
            int miss = 0;
            for (size_t i = 0; i < na; i++) {
                struct leptris_xpath_result* ar =
                    evaluate_expr(ctx, ast->children[i + 1]);
                if (!ar) { miss = 1; break; }
                av[i] = xpath_item_arg_string(ar);
                xpath_result_free_ctx(ctx, ar);
                if (!av[i]) { miss = 1; break; }
            }
            struct leptris_xpath_result* aout = NULL;
            if (!miss)
                aout = xpath_call_function_item(ctx, cc, av, na);
            if (av) {
                for (size_t i = 0; i < na; i++) free(av[i]);
                free(av);
            }
            xpath_result_free_ctx(ctx, callee);
            return aout;
        }
        if (xpath_carrier_is_map(cc)) {
            /* A map as a function item: one argument selects the
             * entry (F&O 3.1 §17.4 / slice 27 map-build `$m("a")`).
             * The lookup key keeps its typed mark (integer 3 vs the
             * string "3" — #2612 slice 30). */
            size_t na = ast->child_count > 1
                            ? (size_t)(ast->child_count - 1) : 0;
            char** av = na ? (char**)calloc(na, sizeof(char*)) : NULL;
            int miss = 0;
            for (size_t i = 0; i < na; i++) {
                struct leptris_xpath_result* ar =
                    evaluate_expr(ctx, ast->children[i + 1]);
                if (!ar) { miss = 1; break; }
                if (ar->type == XPATH_RESULT_NODESET &&
                    ar->value.nodeset_value &&
                    ar->value.nodeset_value->count == 1) {
                    void* nd = ar->value.nodeset_value->nodes[0];
                    const char* mc = NULL;
                    if (nd &&
                        (int)XPATH_NODE_TYPE(nd) ==
                            (int)LEPTRIS_NODE_TEXT)
                        mc = ((XPathTextNode*)nd)->content;
                    if (mc) av[i] = leptris_strdup(mc);
                    else av[i] = get_node_text(nd);
                } else if (ar->type == XPATH_RESULT_NODESET) {
                    av[i] = xpath_item_arg_string(ar);
                } else {
                    av[i] = xpath_map_key_from_result(ar);
                }
                xpath_result_free_ctx(ctx, ar);
                if (!av[i]) { miss = 1; break; }
            }
            struct leptris_xpath_result* mout = NULL;
            if (!miss)
                mout = xpath_call_function_item(ctx, cc, av, na);
            if (av) {
                for (size_t i = 0; i < na; i++) free(av[i]);
                free(av);
            }
            xpath_result_free_ctx(ctx, callee);
            return mout;
        }
        if (strncmp(cc, "\x03" "FB", 3) == 0) {
            /* Builtin closure (#2612 slice 26): evaluate the call's
             * argument expressions into argv strings and dispatch to
             * the builtin implementation (fn:parse-csv()'s get()). */
            size_t na = ast->child_count > 1
                            ? (size_t)(ast->child_count - 1) : 0;
            char** av = na ? (char**)calloc(na, sizeof(char*)) : NULL;
            int miss = 0;
            for (size_t i = 0; i < na; i++) {
                struct leptris_xpath_result* ar =
                    evaluate_expr(ctx, ast->children[i + 1]);
                if (!ar) { miss = 1; break; }
                av[i] = xpath_item_arg_string(ar);
                xpath_result_free_ctx(ctx, ar);
                if (!av[i]) { miss = 1; break; }
            }
            struct leptris_xpath_result* bout = NULL;
            if (!miss)
                bout = xpath_call_function_item(ctx, cc, av, na);
            if (av) {
                for (size_t i = 0; i < na; i++) free(av[i]);
                free(av);
            }
            xpath_result_free_ctx(ctx, callee);
            return bout;
        }
        if (strncmp(cc, "\x03" "FP", 3) == 0) {
            /* partial-application carrier: evaluate the call's argument
             * expressions into argv strings; xpath_call_function_item
             * splices in the bound positions. */
            size_t na = ast->child_count > 1
                            ? (size_t)(ast->child_count - 1) : 0;
            char** av = na ? (char**)calloc(na, sizeof(char*)) : NULL;
            for (size_t i = 0; i < na; i++) {
                struct leptris_xpath_result* ar =
                    evaluate_expr(ctx, ast->children[i + 1]);
                if (ar) {
                    av[i] = xpath_item_arg_string(ar);
                    xpath_result_free_ctx(ctx, ar);
                }
            }
            struct leptris_xpath_result* pout =
                xpath_call_function_item(ctx, cc, av, na);
            if (av) {
                for (size_t i = 0; i < na; i++) free(av[i]);
                free(av);
            }
            xpath_result_free_ctx(ctx, callee);
            return pout;
        }
        if (strncmp(cc, "\x03" "FR", 3) == 0) {
            /* Named reference: synthesize a function-call AST over
             * the borrowed arg ASTs and dispatch through the
             * ordinary call path. */
            char name[128];
            snprintf(name, sizeof(name), "%s", cc + 3);
            char* hash = strchr(name, '#');
            if (hash) *hash = 0;
            if (strncmp(name, "op:", 3) == 0) {
                /* F&O 4.0 fn:op() operator function item (#2612):
                 * evaluate the named binary operator over the
                 * call's argument ASTs. */
                struct leptris_xpath_result* opout =
                    xpath_eval_op_item(ctx, name + 3,
                                       ast->children + 1,
                                       (size_t)(ast->child_count - 1));
                xpath_result_free_ctx(ctx, callee);
                return opout;
            }
            XPathASTNode fc;
            memset(&fc, 0, sizeof(fc));
            fc.type = XPATH_AST_FUNCTION_CALL;
            fc.value = name;
            fc.children = ast->children + 1;
            fc.child_count = ast->child_count - 1;
            struct leptris_xpath_result* out =
                evaluate_function_call_inline(ctx, &fc);
            xpath_result_free_ctx(ctx,callee);
            return out;
        }
        if (strncmp(cc, "\x03" "FN", 3) != 0) {
            xpath_result_free_ctx(ctx,callee);
            return NULL;
        }
        const char* p = cc + 4;
        const char* pe = strchr(p, '\x02');
        if (!pe || pe[1] == 0) {
            xpath_result_free_ctx(ctx,callee);
            return NULL;
        }
        XPathASTNode* body = (XPathASTNode*)(uintptr_t)strtoull(
            pe + 1, NULL, 16);
        XPathVariableSet* scratch = NULL;
        if (!ctx->variable_set) {
            scratch = xpath_variable_set_new();
            if (!scratch) { xpath_result_free_ctx(ctx,callee); return NULL; }
            ctx->variable_set = scratch;
        }
        const char* param = p;
        size_t ai = 1;
        size_t bound = 0;
        /* XPath 4.0 focus function `fn { body }` / `function { body }`
         * (4.6.6.1): the signature is omitted — one implicit `item()*`
         * parameter bound to the context value while the body
         * evaluates (context value = the argument sequence, context
         * position/size = 1/1). The parser stamps the single-byte
         * param marker "\x04". */
        if (pe - param == 1 && param[0] == '\x04') {
            /* 4.6.6.1: a focus function takes exactly ONE argument. */
            if (ast->child_count != 2) {
                snprintf(ctx->error_code, sizeof(ctx->error_code),
                         "XPTY0004");
                snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                         "focus function takes exactly one argument");
                if (scratch) {
                    ctx->variable_set = NULL;
                    xpath_variable_set_free(scratch);
                }
                xpath_result_free_ctx(ctx, callee);
                return NULL;
            }
            XPathNodeSet* cv = xpath_nodeset_new_ctx(ctx);
            if (!cv) {
                if (scratch) {
                    ctx->variable_set = NULL;
                    xpath_variable_set_free(scratch);
                }
                xpath_result_free_ctx(ctx, callee);
                return NULL;
            }
            if (ai < (size_t)ast->child_count) {
                struct leptris_xpath_result* ar =
                    evaluate_expr(ctx, ast->children[ai]);
                char* sv = ar ? xpath_item_arg_string(ar) : NULL;
                if (ar) xpath_result_free_ctx(ctx, ar);
                char** seq_mem = NULL;
                size_t seq_n = 0;
                if (sv && strncmp(sv, "\x03SEQ", 4) == 0 &&
                    xpath_seq_members_of(sv, &seq_mem, &seq_n) && seq_n) {
                    {
                        for (size_t j = 0; j < seq_n; j++) {
                            void* cn = xpath_carrier_node_of(seq_mem[j]);
                            if (cn) {
                                xpath_nodeset_add(cv, (LeptrisNode*)cn);
                            } else if ((cn = xp_attr_node_from_carrier(
                                            seq_mem[j])) != NULL) {
                                xpath_nodeset_add(cv, (LeptrisNode*)cn);
                                cv->owns_attributes = 1;
                            } else {
                                XPathTextNode* tn = synth_text(
                                    seq_mem[j], strlen(seq_mem[j]));
                                if (tn) {
                                    xpath_nodeset_add(cv, tn);
                                    cv->owns_synthetic_text = 1;
                                }
                            }
                            free(seq_mem[j]);
                        }
                        free(seq_mem);
                    }
                } else if (sv && sv[0] == '\x03' && sv[1] == 'E') {
                    /* empty sequence argument: empty context value */
                } else {
                    void* cn = xpath_carrier_node_of(sv ? sv : "");
                    if (cn) {
                        xpath_nodeset_add(cv, (LeptrisNode*)cn);
                    } else if ((cn = xp_attr_node_from_carrier(sv)) != NULL) {
                        xpath_nodeset_add(cv, (LeptrisNode*)cn);
                        cv->owns_attributes = 1;
                    } else {
                        XPathTextNode* tn = synth_text(
                            sv ? sv : "", sv ? strlen(sv) : 0);
                        if (tn) {
                            xpath_nodeset_add(cv, tn);
                            cv->owns_synthetic_text = 1;
                        }
                    }
                }
                if (sv) free(sv);
            }
            cv->is_sequence = 1;
            void* saved_cv = ctx->context_value;
            LeptrisElement saved_node = ctx->context_node;
            size_t saved_pos = ctx->context_position;
            size_t saved_size = ctx->context_size;
            ctx->context_value = cv;
            ctx->context_node = (cv->count == 1)
                                    ? (LeptrisElement)cv->nodes[0] : NULL;
            ctx->context_position = 1;
            ctx->context_size = 1;
            struct leptris_xpath_result* fout =
                body ? evaluate_expr(ctx, body) : NULL;
            ctx->context_value = saved_cv;
            ctx->context_node = saved_node;
            ctx->context_position = saved_pos;
            ctx->context_size = saved_size;
            xpath_nodeset_free_ctx(ctx, cv);
            if (scratch) {
                ctx->variable_set = NULL;
                xpath_variable_set_free(scratch);
            }
            xpath_result_free_ctx(ctx, callee);
            return fout;
        }
        /* Nested same-name closures (recursive fold-right:
         * $f(head, local:fr(tail, ...)) evaluates the recursive
         * call WHILE $a is bound) must not destroy the outer
         * frame's binding — save prior nodesets and restore them
         * instead of removing the variable. */
        char saved_names[16][128];
        XPathNodeSet* saved_prev[16] = {0};
        while (param < pe) {
            const char* ne = strchr(param, '\x01');
            if (!ne || ne > pe) ne = pe;
            char pname[128];
            xp40_param_name(param, ne, pname, sizeof(pname));
            char ptype[512];
            xp40_param_type(param, ne, ptype, sizeof(ptype));
            XPathNodeSet* one = xpath_nodeset_new_ctx(ctx);
            if (one) {
                /* set_remove frees the nodeset: the flag rides ONLY
                 * the synth-append branches — carrier-node members
                 * are document references and must never dispose
                 * (a whole-set flag over mixed members freed a
                 * document text node in the nightly, hardening C1
                 * 44085294402). */
                if (ai < (size_t)ast->child_count) {
                    struct leptris_xpath_result* ar =
                        evaluate_expr(ctx, ast->children[ai]);
                    /* XPath 4.0 P3 param types are enforced (#2612):
                     * an argument failing the declared enum/record/
                     * choice type raises XPTY0004. */
                    if (ar && xp40_type_is_enforced(ptype) &&
                        !xp40_result_matches_type(ar, ptype)) {
                        xpath_result_free_ctx(ctx, ar);
                        xpath_nodeset_free_ctx(ctx, one);
                        xpath_result_free_ctx(ctx, callee);
                        snprintf(ctx->error_code, sizeof(ctx->error_code),
                                 "XPTY0004");
                        snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                                 "argument does not match declared type %s",
                                 ptype);
                        return NULL;
                    }
                    /* Carrier discipline (booleans keep falsiness,
                     * empty sequences bind empty, multi-item
                     * sequences ride the member carrier) — the
                     * recursive declared folds pass $zero through
                     * here (fold-left/right-103/104). */
                    char* sv = ar ? xpath_item_arg_string(ar) : NULL;
                    if (ar) xpath_result_free_ctx(ctx,ar);
                    char** mem = NULL;
                    size_t mn = 0;
                    if (sv && strncmp(sv, "\x03SEQ", 4) == 0 &&
                        xpath_seq_members_of(sv, &mem, &mn) && mn) {
                        for (size_t j = 0; j < mn; j++) {
                            /* carrier-by-pointer: element members
                             * decode to their NODE (identity —
                             * fold-left-009/016). */
                            void* cn = xpath_carrier_node_of(mem[j]);
                            if (cn) {
                                xpath_nodeset_add(one,
                                                  (LeptrisNode*)cn);
                            } else if ((cn = xp_attr_node_from_carrier(
                                            mem[j])) != NULL) {
                                xpath_nodeset_add(one, (LeptrisNode*)cn);
                                one->owns_attributes = 1;
                            } else {
                                XPathTextNode* tn = synth_text(
                                    mem[j], strlen(mem[j]));
                                if (tn) {
                                    xpath_nodeset_add(one, tn);
                                    one->owns_synthetic_text = 1;
                                }
                            }
                            free(mem[j]);
                        }
                        free(mem);
                        free(sv);
                    } else if (sv && sv[0] == '\x03' &&
                               sv[1] == 'E') {
                        free(sv);
                    } else {
                        void* cn =
                            xpath_carrier_node_of(sv ? sv : "");
                        if (cn) {
                            xpath_nodeset_add(one, (LeptrisNode*)cn);
                        } else if ((cn = xp_attr_node_from_carrier(sv)) != NULL) {
                            xpath_nodeset_add(one, (LeptrisNode*)cn);
                            one->owns_attributes = 1;
                            free(sv);
                            sv = NULL;
                        } else {
                            XPathTextNode* tn =
                                synth_text(sv ? sv : "",
                                           sv ? strlen(sv) : 0);
                            free(sv);
                            if (tn) {
                                xpath_nodeset_add(one, tn);
                                one->owns_synthetic_text = 1;
                            }
                            sv = NULL;
                        }
                        if (sv) free(sv);
                    }
                }
                XPathVariable* ex = xpath_variable_set_get(
                    ctx->variable_set, pname);
                XPathNodeSet* prev = NULL;
                if (ex && ex->value.type == XPATH_VAR_TYPE_NODE_SET) {
                    prev = ex->value.v.nodeset_value;
                    ex->value.v.nodeset_value = NULL;
                }
                XPathVariable* var = xpath_variable_set_add(
                    ctx->variable_set, pname, XPATH_VAR_TYPE_NODE_SET);
                if (var) {
                    xpath_variable_set_nodeset(var, one);
                    bound++;
                    if (bound <= 16) {
                        snprintf(saved_names[bound - 1],
                                 sizeof(saved_names[0]), "%s", pname);
                        saved_prev[bound - 1] = prev;
                    }
                } else {
                    if (ex) ex->value.v.nodeset_value = prev;
                    xpath_nodeset_free_ctx(ctx,one);
                }
            }
            if (*ne != '\x01') break;
            param = ne + 1;
            ai++;
        }
        /* XPath 3.1/4.0 inline function body: the focus (context item,
         * position, size) is ABSENT inside the body — only the
         * parameters are in scope (QT4 fn-siblings-008:
         * `fn(){siblings()}()` raises XPDY0002 "no context value"). */
        void* saved_body_cv = ctx->context_value;
        LeptrisElement saved_body_node = ctx->context_node;
        size_t saved_body_pos = ctx->context_position;
        size_t saved_body_size = ctx->context_size;
        ctx->context_value = NULL;
        ctx->context_node = NULL;
        ctx->context_position = 0;
        ctx->context_size = 0;
        struct leptris_xpath_result* out =
            body ? evaluate_expr(ctx, body) : NULL;
        ctx->context_value = saved_body_cv;
        ctx->context_node = saved_body_node;
        ctx->context_position = saved_body_pos;
        ctx->context_size = saved_body_size;
        {
            char rtype[512];
            xp40_return_type(p, pe, rtype, sizeof(rtype));
            if (out && xp40_type_is_enforced(rtype) &&
                !xp40_result_matches_type(out, rtype)) {
                xpath_result_free_ctx(ctx, out);
                out = NULL;
                snprintf(ctx->error_code, sizeof(ctx->error_code),
                         "XPTY0004");
                snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                         "result does not match declared type %s", rtype);
            }
        }
        param = p;
        size_t bi = 0;
        while (bi < bound) {
            const char* ne = strchr(param, '\x01');
            if (!ne || ne > pe) ne = pe;
            char pname[128];
            xp40_param_name(param, ne, pname, sizeof(pname));
            if (bi < 16 && saved_prev[bi]) {
                XPathVariable* v = xpath_variable_set_get(
                    ctx->variable_set, pname);
                if (v)
                    xpath_variable_set_nodeset(v, saved_prev[bi]);
                else
                    xpath_nodeset_free_ctx(ctx,saved_prev[bi]);
            } else {
                xpath_variable_set_remove(ctx->variable_set, pname);
            }
            if (*ne != '\x01') break;
            param = ne + 1;
            bi++;
        }
        if (scratch) {
            ctx->variable_set = NULL;
            xpath_variable_set_free(scratch);
        }
        xpath_result_free_ctx(ctx,callee);
        return out;
    }

    /* XQuery 3.0 typeswitch: children[0] = operand, then one
     * return per case; the value's trailing empty entry marks the
     * default arm (its return is the last child). */
    if (op == XPATH_OP_TYPESWITCH) {
        struct leptris_xpath_result* v =
            evaluate_expr(ctx, ast->children[0]);
        if (!v) return NULL;
        const char* types = ast->value ? ast->value : "";
        size_t case_i = 1;
        const char* p = types;
        for (; *p || *(p + 1); ) {
            const char* sep = strchr(p, '\x01');
            size_t tlen = sep ? (size_t)(sep - p) : strlen(p);
            if (*p == '\0' || tlen == 0) break;   /* default arm */
            /* "VAR\x02TYPE" — the full XQuery case form binds the
             * variable to the operand inside its arm (cbcl-avg-008). */
            const char* vsep =
                (const char*)memchr(p, '\x02', tlen);
            const char* tstart = p;
            size_t vlen = 0;
            if (vsep) {
                vlen = (size_t)(vsep - p);
                tstart = vsep + 1;
                tlen -= vlen + 1;
            }
            char base[80];
            if (tlen >= sizeof(base)) tlen = sizeof(base) - 1;
            memcpy(base, tstart, tlen);
            base[tlen] = 0;
            int type_match = xpath_result_matches_type(ctx, v, base);
            /* XQuery 3.0 §3.16: `case T` without an occurrence
             * indicator matches exactly one item — an empty or
             * multi-item sequence falls through to later arms (and
             * the default). The parser keeps no occurrence modifier,
             * so every case arm is exact-one here. */
            if (type_match && v->type == XPATH_RESULT_NODESET &&
                v->value.nodeset_value &&
                v->value.nodeset_value->count != 1)
                type_match = 0;
            if (type_match) {
                if (vlen && vlen < 96) {
                    char vn[96];
                    memcpy(vn, p, vlen);
                    vn[vlen] = 0;
                    XPathVariableSet* vs =
                        (XPathVariableSet*)ctx->variable_set;
                    int created_vs = 0;
                    if (!vs) {
                        vs = xpath_variable_set_new();
                        if (!vs) { xpath_result_free_ctx(ctx,v); return NULL; }
                        ctx->variable_set = vs;
                        created_vs = 1;
                    }
                    /* Bind one marked synthetic item so the arm
                     * body sees the operand's typed value. */
                    char* vs_ = xpath_to_string(v);
                    char* marked = NULL;
                    if (v->type == XPATH_RESULT_NUMBER) {
                        size_t vl = vs_ ? strlen(vs_) : 0;
                        marked = (char*)malloc(vl + 3);
                        if (marked) {
                            marked[0] = '\x03';
                            marked[1] =
                                (v->atomic_type &&
                                 strcmp(v->atomic_type, "xs:float") == 0)
                                    ? 'F'
                                : (v->atomic_type &&
                                   strcmp(v->atomic_type, "xs:decimal") == 0)
                                    ? 'D'
                                : (v->atomic_type &&
                                   strcmp(v->atomic_type, "xs:double") == 0)
                                    ? 'O' : 'N';
                            if (vl) memcpy(marked + 2, vs_, vl);
                            marked[2 + vl] = 0;
                        }
                    } else if (v->type == XPATH_RESULT_BOOLEAN) {
                        const char* bp =
                            v->value.boolean_value ? "t" : "f";
                        marked = (char*)malloc(strlen(bp) + 3);
                        if (marked) {
                            marked[0] = '\x03';
                            marked[1] = 'B';
                            strcpy(marked + 2, bp);
                        }
                    }
                    XPathNodeSet* one = xpath_nodeset_new_ctx(ctx);
                    if (one) {
                        if (v->type == XPATH_RESULT_NODESET &&
                            v->value.nodeset_value &&
                            v->value.nodeset_value->count > 0) {
                            /* Node operands bind AS NODES — the arm
                             * body steps axes on them
                             * (fold-left-016: $a/text()); a
                             * string-value synth has no children.
                             * Members v OWNS transfer here (v is
                             * freed below; the transfer keeps `one`
                             * the sole owner). Document members ride
                             * with no flag — a whole-set flag over
                             * mixed members made the case-arm dispose
                             * a document text node (hardening C1, nightly
                             * 44085294402). */
                            XPathNodeSet* bv = v->value.nodeset_value;
                            for (size_t xi = 0; xi < bv->count; xi++)
                                xpath_nodeset_add(one, bv->nodes[xi]);
                            /* #2475: detach a shared COW array before
                             * moving bv's ownership flags to `one`. */
                            if (bv->share) xpath_nodeset_unshare(bv);
                            one->owns_attributes |= bv->owns_attributes;
                            one->owns_namespaces |= bv->owns_namespaces;
                            one->owns_synthetic_text |=
                                bv->owns_synthetic_text;
                            bv->owns_attributes = 0;
                            bv->owns_namespaces = 0;
                            bv->owns_synthetic_text = 0;
                        } else {
                            const char* bindv =
                                marked ? marked : (vs_ ? vs_ : "");
                            XPathTextNode* tn = xpath_synth_text(
                                bindv, strlen(bindv));
                            if (tn) {
                                xpath_nodeset_add(one, tn);
                                one->owns_synthetic_text = 1;
                            }
                        }
                        XPathVariable* var = xpath_variable_set_add(
                            vs, vn, XPATH_VAR_TYPE_NODE_SET);
                        if (var)
                            xpath_variable_set_nodeset(var, one);
                        else
                            xpath_nodeset_free_ctx(ctx,one);
                    }
                    if (marked) free(marked);
                    if (vs_) free(vs_);
                    struct leptris_xpath_result* arm =
                        evaluate_expr(ctx, ast->children[case_i]);
                    xpath_variable_set_remove(
                        (XPathVariableSet*)ctx->variable_set, vn);
                    if (created_vs) {
                        ctx->variable_set = NULL;
                        xpath_variable_set_free(vs);
                    }
                    xpath_result_free_ctx(ctx,v);
                    return arm;
                }
                xpath_result_free_ctx(ctx,v);
                return evaluate_expr(ctx, ast->children[case_i]);
            }
            case_i++;
            if (!sep) break;
            p = sep + 1;
        }
        xpath_result_free_ctx(ctx,v);
        /* default: the last child */
        return evaluate_expr(ctx, ast->children[ast->child_count - 1]);
    }

    /* XQuery 3.0 try/catch (#692): children[0] = try body,
     * children[1..] = catch bodies; value = name-tests joined by
     * '\x01'. No error-code model yet: "*" catches everything,
     * named tests never match (the error propagates). */
    if (op == XPATH_OP_TRY) {
        struct leptris_xpath_result* v = evaluate_expr(ctx, ast->children[0]);
        if (v) return v;
        const char* tests = ast->value ? ast->value : "";
        char desc_save[256];
        snprintf(desc_save, sizeof(desc_save), "%s", ctx->error_msg);
        const char* sep = strchr(tests, '\x01');
        for (size_t i = 1; i < ast->child_count; i++) {
            size_t tlen = sep ? (size_t)(sep - tests) : strlen(tests);
            int matched = 0;
            if (tlen == 1 && tests[0] == '*') {
                matched = 1;
            } else {
                /* Named test: the error code's local part. */
                const char* colon = memchr(tests, ':', tlen);
                size_t local_len = colon
                    ? tlen - (size_t)(colon - tests) - 1 : tlen;
                const char* local = colon ? colon + 1 : tests;
                if (local_len == strlen(ctx->error_code) &&
                    strncmp(local, ctx->error_code, local_len) == 0)
                    matched = 1;
            }
            if (matched) {
                /* Bind $err:* for the handler. */
                XPathVariableSet* vs = (XPathVariableSet*)ctx->variable_set;
                int created = 0;
                if (!vs) {
                    vs = xpath_variable_set_new();
                    if (!vs) return NULL;
                    ctx->variable_set = vs;
                    created = 1;
                }
                char numbuf[24];
                snprintf(numbuf, sizeof(numbuf), "\x03N0");
                char code_save[32];
                snprintf(code_save, sizeof(code_save), "%s",
                         ctx->error_code);
                const char* bindings[][2] = {
                    {"err:code", code_save},
                    {"err:description", desc_save[0] ? desc_save : "error"},
                    {"err:value", ""},
                };
                for (size_t b = 0; b < 3; b++) {
                    XPathNodeSet* one = xpath_nodeset_new_ctx(ctx);
                    if (!one) continue;
                    one->owns_synthetic_text = 1;
                    XPathTextNode* tn = xpath_synth_text(
                        bindings[b][1], strlen(bindings[b][1]));
                    if (tn) xpath_nodeset_add(one, tn);
                    XPathVariable* var = xpath_variable_set_add(
                        vs, bindings[b][0], XPATH_VAR_TYPE_NODE_SET);
                    if (var) xpath_variable_set_nodeset(var, one);
                    else xpath_nodeset_free_ctx(ctx,one);
                }
                (void)numbuf;
                ctx->error_msg[0] = '\0';
                ctx->error_code[0] = '\0';
                struct leptris_xpath_result* out =
                    evaluate_expr(ctx, ast->children[i]);
                for (size_t b = 0; b < 3; b++)
                    xpath_variable_set_remove(vs, bindings[b][0]);
                if (created) {
                    ctx->variable_set = NULL;
                    xpath_variable_set_free(vs);
                }
                return out;
            }
            if (sep) {
                tests = sep + 1;
                sep = strchr(tests, '\x01');
            }
        }
        return NULL;   /* no matching catch: propagate */
    }

    /* document { content } (TODO 11): serialize children with no
     * wrapper tag — the ELEMENT_CTOR content pass minus the tag. */
    if (op == XPATH_OP_DOCUMENT_CTOR) {
        size_t cap = 64, len = 0;
        char* buf = (char*)malloc(cap);
        if (!buf) return NULL;
        buf[0] = 0;
        for (size_t i = 0; i < ast->child_count; i++) {
            struct leptris_xpath_result* v = evaluate_expr(ctx, ast->children[i]);
            if (!v) {
                /* an enclosed expression that raised a spec error must
                 * propagate it (partition-901: XPTY0004 inside a
                 * direct constructor's content) */
                if (ctx->error_code[0]) { free(buf); return NULL; }
                continue;
            }
            if (v->type == XPATH_RESULT_NODESET && v->value.nodeset_value) {
                for (size_t m = 0; m < v->value.nodeset_value->count; m++) {
                    void* mnode = v->value.nodeset_value->nodes[m];
                    char* t = NULL;
                    if (mnode &&
                        (int)XPATH_NODE_TYPE(mnode) ==
                            (int)LEPTRIS_NODE_TEXT &&
                        ((XPathTextNode*)mnode)->content &&
                        xpath_carrier_is_array(
                            ((XPathTextNode*)mnode)->content))
                        t = ctor_array_markup(
                            ((XPathTextNode*)mnode)->content);
                    if (!t) t = ctor_member_markup(mnode);
                    if (!t) continue;
                    while (len + strlen(t) + 1 > cap) { cap *= 2; buf = (char*)realloc(buf, cap); if (!buf) return NULL; }
                    memcpy(buf + len, t, strlen(t));
                    len += strlen(t);
                    buf[len] = 0;
                    free(t);
                }
            } else {
                char* t = xpath_to_string(v);
                if (t) {
                    while (len + strlen(t) + 1 > cap) { cap *= 2; buf = (char*)realloc(buf, cap); if (!buf) return NULL; }
                    memcpy(buf + len, t, strlen(t));
                    len += strlen(t);
                    buf[len] = 0;
                    free(t);
                }
            }
            xpath_result_free_ctx(ctx,v);
        }
        /* Node materialization: single-root markup parses into a
         * real document and the ctor yields its document NODE, so
         * path steps resolve over the ctor result
         * (fn-subsequence-mix-args-025). The document is anchored on
         * the SOURCE document (the #691 discipline used by the
         * element/PI constructors): the ctx owned_docs chain dies at
         * context cleanup, BEFORE the public eval returns its result,
         * so a result node borrowed from it was a heap-use-after-free
         * (ASAN in xpath_result_publish; Qt4 fn:index-where-50 returns
         * document{...}). Multi-root / non-markup content keeps the
         * string spelling — hoisting multiple roots needs document-
         * child surgery (deferred). */
        {
            size_t blen = strlen(buf);
            LeptrisStatus pst = LEPTRIS_OK;
            LeptrisDocument pdoc =
                blen ? leptris_parse_string(buf, blen, &pst) : NULL;
            if (pdoc && leptris_document_root(pdoc)) {
                LeptrisNode* dn = leptris_document_get_node(pdoc);
                if (dn) {
                    /* get_node's lazy creation registers the node
                     * into the doc child chain, shadowing the
                     * parsed root. Drop the self-link: the axis
                     * falls back to the root element. */
                    LeptrisDocumentNode* dnode =
                        (LeptrisDocumentNode*)dn;
                    if (dnode->doc->doc_children_head == (void*)dn)
                        dnode->doc->doc_children_head = NULL;
                    int anchored = xq_anchor_on_source(ctx, pdoc);
                    if (anchored == 0) {
                        XPathNodeSet* ns = xpath_nodeset_new_ctx(ctx);
                        struct leptris_xpath_result* docres =
                            ns ? xpath_result_new_ctx(
                                     ctx, XPATH_RESULT_NODESET)
                               : NULL;
                        if (docres) {
                            docres->value.nodeset_value = ns;
                            xpath_nodeset_add(ns, dn);
                            free(buf);
                            return docres;
                        }
                        if (ns) xpath_nodeset_free_ctx(ctx,ns);
                        return NULL;
                    }
                    /* anchor failed: the helper already freed pdoc;
                     * fall through to the string spelling. */
                } else {
                    leptris_document_free(pdoc);
                }
            } else if (pdoc) {
                leptris_document_free(pdoc);
            }
        }
        struct leptris_xpath_result* out =
            xpath_result_new_ctx(ctx, XPATH_RESULT_STRING);
        if (!out) { free(buf); return NULL; }
        out->value.string_value = buf;
        return out;
    }

    /* ---- XQuery 1.0 constructors (TODO.xslt-full/11): value-level
     * — the result is the serialized XML string. Attribute values
     * escape &<"', text content escapes &<; raw expression content
     * passes through (a nested constructor's result is already
     * markup; arbitrary-string escaping is a value-model limit). */
    /* Computed PI/comment constructors: yield a REAL processing-
     * instruction / comment node (XDM: these constructors make
     * nodes, not strings). The markup is wrapped in a throwaway root
     * and parsed; the node child is returned and its document is
     * anchored on the source tree like the element ctor's. Same
     * (AST, markup) repeats reuse the cached node (stable identity).
     * Markup the parser rejects keeps the serialized-string
     * spelling (legacy carriers). PI data is raw (no entity-escaping
     * in the data position); empty content drops the data and the
     * separating space. */
    if (op == XPATH_OP_PI_CTOR || op == XPATH_OP_COMMENT_CTOR) {
        char* s = NULL;
        if (ast->child_count >= 1) {
            struct leptris_xpath_result* v =
                evaluate_expr(ctx, ast->children[0]);
            if (v) s = xpath_to_string(v);
            xpath_result_free_ctx(ctx,v);
        }
        if (!s) s = leptris_strdup("");
        const char* target =
            op == XPATH_OP_PI_CTOR && ast->value ? ast->value : "";
        size_t tl = strlen(target);
        size_t dl = strlen(s);
        char* buf = (char*)malloc(tl + dl + 8);
        if (!buf) {
            free(s);
            return NULL;
        }
        if (op == XPATH_OP_PI_CTOR)
            snprintf(buf, tl + dl + 8, "<?%s%s%s?>", target,
                     dl ? " " : "", s);
        else
            snprintf(buf, dl + 8, "<!--%s-->", s);
        free(s);

        for (size_t mi = 0; mi < ctx->n_ctor_cache; mi++) {
            if (ctx->ctor_cache[mi].ast == (void*)ast &&
                strcmp(ctx->ctor_cache[mi].key, buf) == 0) {
                XPathNodeSet* mns = xpath_nodeset_new_ctx(ctx);
                struct leptris_xpath_result* mr =
                    mns ? xpath_result_new_ctx(ctx, XPATH_RESULT_NODESET)
                        : NULL;
                if (mr) {
                    mr->value.nodeset_value = mns;
                    xpath_nodeset_add(
                        mns, (LeptrisNode*)ctx->ctor_cache[mi].root);
                    free(buf);
                    return mr;
                }
                if (mns) xpath_nodeset_free_ctx(ctx, mns);
                break;
            }
        }
        {
            size_t blen = strlen(buf);
            char* wrap = (char*)malloc(blen + 10);
            if (wrap) {
                memcpy(wrap, "<_r>", 4);
                memcpy(wrap + 4, buf, blen);
                memcpy(wrap + 4 + blen, "</_r>", 6);
                LeptrisStatus pst = LEPTRIS_OK;
                LeptrisDocument pdoc =
                    leptris_parse_string(wrap, blen + 9, &pst);
                free(wrap);
                if (pdoc) {
                    LeptrisElement root = leptris_document_root(pdoc);
                    LeptrisNode* node = NULL;
                    if (root) {
                        for (LeptrisNode* c =
                                 leptris_node_first_child_internal(
                                     (LeptrisNode*)root);
                             c; c = leptris_node_get_next_sibling(c)) {
                            int ty = (int)XPATH_NODE_TYPE(c);
                            if ((op == XPATH_OP_PI_CTOR &&
                                 ty == LEPTRIS_NODE_TYPE_PI) ||
                                (op == XPATH_OP_COMMENT_CTOR &&
                                 ty == LEPTRIS_NODE_TYPE_COMMENT)) {
                                node = c;
                                break;
                            }
                        }
                    }
                    int anchored = node
                        ? xq_anchor_on_source(ctx, pdoc) : -1;
                    if (anchored == 0) {
                        if (ctx->n_ctor_cache == ctx->cap_ctor_cache) {
                            size_t nc = ctx->cap_ctor_cache
                                ? ctx->cap_ctor_cache * 2 : 8;
                            XPathCtorCacheEntry* ne =
                                (XPathCtorCacheEntry*)realloc(
                                    ctx->ctor_cache,
                                    nc * sizeof(XPathCtorCacheEntry));
                            if (ne) {
                                ctx->ctor_cache = ne;
                                ctx->cap_ctor_cache = nc;
                            }
                        }
                        if (ctx->n_ctor_cache < ctx->cap_ctor_cache) {
                            char* nkey = leptris_strdup(buf);
                            if (nkey) {
                                ctx->ctor_cache[ctx->n_ctor_cache].ast =
                                    (void*)ast;
                                ctx->ctor_cache[ctx->n_ctor_cache].key =
                                    nkey;
                                ctx->ctor_cache[ctx->n_ctor_cache].doc =
                                    pdoc;
                                ctx->ctor_cache[ctx->n_ctor_cache].root =
                                    (void*)node;
                                ctx->n_ctor_cache++;
                            }
                        }
                        XPathNodeSet* ns = xpath_nodeset_new_ctx(ctx);
                        struct leptris_xpath_result* nout =
                            ns ? xpath_result_new_ctx(
                                     ctx, XPATH_RESULT_NODESET)
                               : NULL;
                        if (nout) {
                            nout->value.nodeset_value = ns;
                            xpath_nodeset_add(ns, node);
                            free(buf);
                            return nout;
                        }
                        if (ns) xpath_nodeset_free_ctx(ctx, ns);
                        return NULL;
                    }
                    if (!node) leptris_document_free(pdoc);
                }
            }
        }
        struct leptris_xpath_result* out =
            xpath_result_new_ctx(ctx, XPATH_RESULT_STRING);
        if (!out) {
            free(buf);
            return NULL;
        }
        out->value.string_value = buf;
        return out;
    }

    if (op == XPATH_OP_TEXT_CTOR || op == XPATH_OP_ATTRIBUTE_CTOR ||
        op == XPATH_OP_ELEMENT_CTOR) {
        if (op == XPATH_OP_ATTRIBUTE_CTOR) {
            char* carrier = eval_attr_ctor_carrier(ctx, ast);
            if (!carrier) return NULL;
            XPathNodeSet* ns = xpath_nodeset_new_ctx(ctx);
            if (!ns) { free(carrier); return NULL; }
            ns->owns_synthetic_text = 1;
            ns->is_sequence = 1;
            XPathTextNode* tn = synth_text(carrier, strlen(carrier));
            free(carrier);
            if (!tn) { xpath_nodeset_free_ctx(ctx, ns); return NULL; }
            xpath_nodeset_add(ns, tn);
            struct leptris_xpath_result* out =
                xpath_result_new_ctx(ctx, XPATH_RESULT_NODESET);
            if (!out) { xpath_nodeset_free_ctx(ctx, ns); return NULL; }
            out->value.nodeset_value = ns;
            return out;
        }
        if (op == XPATH_OP_TEXT_CTOR) {
            char* s = NULL;
            if (ast->child_count >= 1) {
                struct leptris_xpath_result* v =
                    evaluate_expr(ctx, ast->children[0]);
                if (!v && ctx->error_code[0]) return NULL;
                if (v &&
                    leptris_xpath_result_type(v) ==
                        LEPTRIS_XPATH_NODESET &&
                    leptris_xpath_result_count(v) > 1) {
                    /* text{(a,b,c)}: the atomics join with single
                     * spaces (XQuery 3.0 §3.7.3.1). */
                    size_t n = leptris_xpath_result_count(v);
                    size_t len = 0;
                    for (size_t i = 0; i < n; i++) {
                        const char* iv =
                            leptris_xpath_result_node_value(v, i);
                        len += (iv ? strlen(iv) : 0) + 1;
                    }
                    s = (char*)malloc(len + 1);
                    if (s) {
                        s[0] = 0;
                        for (size_t i = 0; i < n; i++) {
                            const char* iv =
                                leptris_xpath_result_node_value(v, i);
                            if (i) strcat(s, " ");
                            if (iv) strcat(s, iv);
                        }
                    }
                } else {
                    s = v ? xpath_to_string(v) : NULL;
                }
                if (v) xpath_result_free_ctx(ctx,v);
            }
            if (!s) s = leptris_strdup("");
            struct leptris_xpath_result* out =
                xpath_result_new_ctx(ctx, XPATH_RESULT_STRING);
            if (!out) { free(s); return NULL; }
            out->value.string_value = s;
            return out;
        }

        /* ELEMENT_CTOR: attribute children first, then content. */
        size_t cap = 64, len = 0;
        char* buf = (char*)malloc(cap);
        if (!buf) return NULL;
        buf[0] = 0;
        const char* name = ast->value ? ast->value : "e";
        char dyn_name[256];
        size_t child_start = 0;
        /* Computed element constructor with a dynamic name
         * (element { NAME-EXPR } { content }): children[0] is the
         * name expression and ast->value carries the "\x01DYN"
         * sentinel. */
        if (ast->value && strcmp(ast->value, "\x01" "DYN") == 0) {
            dyn_name[0] = 0;
            if (ast->child_count >= 1) {
                struct leptris_xpath_result* nv =
                    evaluate_expr(ctx, ast->children[0]);
                char* ns = nv ? xpath_to_string(nv) : NULL;
                if (nv) xpath_result_free_ctx(ctx, nv);
                if (ns) {
                    snprintf(dyn_name, sizeof dyn_name, "%s", ns);
                    free(ns);
                }
            }
            child_start = 1;
            name = dyn_name[0] ? dyn_name : "e";
        }
        len += (size_t)snprintf(buf, cap, "<%s", name);
        /* XQuery default element namespace: unprefixed constructed
         * elements carry it (serialized as the xmlns declaration). */
        if (ctx->xquery_default_ns && ctx->xquery_default_ns[0] &&
            !strchr(name, ':')) {
            size_t need = len + strlen(ctx->xquery_default_ns) + 11;
            while (need + 1 > cap) {
                cap *= 2;
                char* nb = (char*)realloc(buf, cap);
                if (!nb) { free(buf); return NULL; }
                buf = nb;
            }
            len += (size_t)snprintf(buf + len, cap - len,
                                    " xmlns=\"%s\"",
                                    ctx->xquery_default_ns);
        }
        /* Flatten the ctor body one comma-SEQUENCE level so attribute
         * and content children are handled as one ordered list. */
        size_t nit = 0;
        for (size_t i = child_start; i < ast->child_count; i++) {
            XPathASTNode* c = ast->children[i];
            if (c->type == XPATH_AST_OPERATOR &&
                (XPathOperatorType)c->number_value == XPATH_OP_SEQUENCE)
                nit += c->child_count;
            else
                nit++;
        }
        XPathASTNode** items = nit
            ? (XPathASTNode**)calloc(nit, sizeof(XPathASTNode*)) : NULL;
        struct leptris_xpath_result** cached = nit
            ? (struct leptris_xpath_result**)calloc(
                  nit, sizeof(struct leptris_xpath_result*)) : NULL;
        size_t wpi = 0;
        for (size_t i = child_start; i < ast->child_count; i++) {
            XPathASTNode* c = ast->children[i];
            if (c->type == XPATH_AST_OPERATOR &&
                (XPathOperatorType)c->number_value == XPATH_OP_SEQUENCE) {
                for (size_t j = 0; j < c->child_count; j++)
                    if (items) items[wpi++] = c->children[j];
            } else if (items) {
                items[wpi++] = c;
            }
        }
        /* Attribute pre-pass: static attribute constructors, dynamic
         * ones, and expressions that may produce attribute carriers
         * at run time (e.g. `expr ! attribute{...}{...}`). */
        for (size_t i = 0; i < nit; i++) {
            XPathASTNode* ca = items ? items[i] : NULL;
            if (!ca) continue;
            if (ca->type == XPATH_AST_OPERATOR &&
                (XPathOperatorType)ca->number_value ==
                    XPATH_OP_ATTRIBUTE_CTOR) {
                char* car = eval_attr_ctor_carrier(ctx, ca);
                if (!car) {
                    for (size_t k = i; k < nit; k++)
                        if (cached && cached[k]) {
                            xpath_result_free_ctx(ctx, cached[k]);
                            cached[k] = NULL;
                        }
                    free(cached);
                    free(items);
                    free(buf);
                    return NULL;
                }
                char* an = NULL;
                char* av = NULL;
                if (attr_carrier_split(car, &an, &av)) {
                    element_attr_append(&buf, &len, &cap, an, av);
                    free(an);
                    free(av);
                }
                free(car);
                continue;
            }
            /* Evaluate every content item once here so attribute
             * nodes produced by path expressions (e.g.
             * $folder/@name) join the start tag instead of leaking
             * into the content; the result is cached for the content
             * pass. */
            if (1) {
                struct leptris_xpath_result* r = evaluate_expr(ctx, ca);
                if (!r) {
                    if (ctx->error_code[0]) {
                        for (size_t k = i; k < nit; k++)
                            if (cached && cached[k]) {
                                xpath_result_free_ctx(ctx, cached[k]);
                                cached[k] = NULL;
                            }
                        free(cached);
                        free(items);
                        free(buf);
                        return NULL;
                    }
                    continue;
                }
                if (r->type == XPATH_RESULT_NODESET &&
                    r->value.nodeset_value) {
                    XPathNodeSet* rns = r->value.nodeset_value;
                    for (size_t k = 0; k < rns->count; k++) {
                        void* rnd = rns->nodes[k];
                        if (!rnd) continue;
                        if ((int)XPATH_NODE_TYPE(rnd) ==
                            (int)LEPTRIS_NODE_ATTRIBUTE) {
                            /* real attribute node from an attribute
                             * axis/path step: hoist into start tag */
                            LeptrisAttributeNode* an_ =
                                (LeptrisAttributeNode*)rnd;
                            if (an_->name)
                                element_attr_append(&buf, &len, &cap,
                                                    an_->name,
                                                    an_->value
                                                        ? an_->value : "");
                            continue;
                        }
                        if ((int)XPATH_NODE_TYPE(rnd) ==
                            (int)LEPTRIS_NODE_TEXT) {
                            const char* rmc =
                                ((XPathTextNode*)rnd)->content;
                            char* an = NULL;
                            char* av = NULL;
                            if (attr_carrier_split(rmc, &an, &av)) {
                                element_attr_append(&buf, &len, &cap,
                                                    an, av);
                                free(an);
                                free(av);
                            }
                        }
                    }
                }
                if (cached) cached[i] = r;
                else xpath_result_free_ctx(ctx, r);
            }
        }
        buf[len] = 0;
        size_t content_start_len = len;
        buf[len++] = '>';
        buf[len] = 0;
        /* Content pass: renders non-attribute items; cached results
         * from the attribute pre-pass are reused, and attribute
         * carriers are skipped (already in the start tag). */
        int prev_atomic = 0;
        for (size_t i = 0; i < nit; i++) {
            XPathASTNode* ci = items ? items[i] : NULL;
            if (!ci) continue;
            if (ci->type == XPATH_AST_OPERATOR &&
                (XPathOperatorType)ci->number_value ==
                    XPATH_OP_ATTRIBUTE_CTOR)
                continue;
            int escape = ci->type == XPATH_AST_OPERATOR &&
                         (XPathOperatorType)ci->number_value ==
                             XPATH_OP_TEXT_CTOR;
            struct leptris_xpath_result* v =
                cached ? cached[i] : NULL;
            if (cached) cached[i] = NULL;
            if (!v) v = evaluate_expr(ctx, ci);
            if (!v) {
                if (ctx->error_code[0]) {
                    for (size_t k = i + 1; k < nit; k++)
                        if (cached && cached[k]) {
                            xpath_result_free_ctx(ctx, cached[k]);
                            cached[k] = NULL;
                        }
                    free(cached);
                    free(items);
                    free(buf);
                    return NULL;
                }
                continue;
            }
            if (v->type == XPATH_RESULT_NODESET &&
                v->value.nodeset_value) {
                /* Sequence: members concatenate with no separator
                 * (adjacent constructed items). */
                for (size_t m = 0; m < v->value.nodeset_value->count;
                     m++) {
                    void* mnode = v->value.nodeset_value->nodes[m];
                    if (mnode &&
                        (int)XPATH_NODE_TYPE(mnode) ==
                            (int)LEPTRIS_NODE_ATTRIBUTE)
                        continue;   /* hoisted into the start tag */
                    if (mnode &&
                        (int)XPATH_NODE_TYPE(mnode) ==
                            (int)LEPTRIS_NODE_TEXT) {
                        const char* mcc =
                            ((XPathTextNode*)mnode)->content;
                        /* attribute carrier already hoisted into the
                         * start tag by the attribute pass */
                        if (mcc && mcc[0] == '\x03' && mcc[1] == 'A')
                            continue;
                    }
                    char* t = NULL;
                    int was_array_flatten = 0;
                    if (mnode &&
                        (int)XPATH_NODE_TYPE(mnode) ==
                            (int)LEPTRIS_NODE_TEXT &&
                        ((XPathTextNode*)mnode)->content &&
                        xpath_carrier_is_array(
                            ((XPathTextNode*)mnode)->content)) {
                        /* XQuery 4.0 enclosed expression: arrays are
                         * flattened with array:flatten() before the
                         * content construction (partition-021). */
                        t = ctor_array_markup(
                            ((XPathTextNode*)mnode)->content);
                        was_array_flatten = 1;
                    }
                    if (!t) t = ctor_member_markup(mnode);
                    if (!t) continue;
                    int is_atomic_item =
                        ctx->xpath40 && !was_array_flatten &&
                        mnode &&
                        (int)XPATH_NODE_TYPE(mnode) ==
                            (int)LEPTRIS_NODE_TEXT;
                    if (is_atomic_item && prev_atomic) {
                        while (len + 2 > cap) { cap *= 2; buf = (char*)realloc(buf, cap); if (!buf) { free(t); free(cached); free(items); return NULL; } }
                        buf[len++] = ' ';
                    }
                    for (const char* q = t; *q; q++) {
                        while (len + 8 > cap) { cap *= 2; buf = (char*)realloc(buf, cap); if (!buf) { free(t); free(cached); free(items); return NULL; } }
                        if (escape && *q == '&') { memcpy(buf + len, "&amp;", 5); len += 5; }
                        else if (escape && *q == '<') { memcpy(buf + len, "&lt;", 4); len += 4; }
                        else buf[len++] = *q;
                    }
                    buf[len] = 0;
                    prev_atomic = is_atomic_item;
                    free(t);
                }
            } else {
                char* t = xpath_to_string(v);
                if (t) {
                    int is_text_item = ci->type == XPATH_AST_OPERATOR &&
                        (XPathOperatorType)ci->number_value ==
                            XPATH_OP_TEXT_CTOR;
                    if (ctx->xpath40 && prev_atomic && !is_text_item) {
                        while (len + 2 > cap) { cap *= 2; buf = (char*)realloc(buf, cap); if (!buf) { free(t); free(cached); free(items); return NULL; } }
                        buf[len++] = ' ';
                    }
                    for (const char* q = t; *q; q++) {
                        while (len + 8 > cap) { cap *= 2; buf = (char*)realloc(buf, cap); if (!buf) { free(t); free(cached); free(items); return NULL; } }
                        if (escape && *q == '&') { memcpy(buf + len, "&amp;", 5); len += 5; }
                        else if (escape && *q == '<') { memcpy(buf + len, "&lt;", 4); len += 4; }
                        else buf[len++] = *q;
                    }
                    buf[len] = 0;
                    if (ctx->xpath40) prev_atomic = is_text_item ? 0 : 1;
                    free(t);
                }
            }
            xpath_result_free_ctx(ctx,v);
        }
        free(cached);
        free(items);
        /* Empty content self-closes (Saxon serialization). */
        if (len == content_start_len + 1) {
            len--;             /* the '>' */
            buf[len++] = '/';
            buf[len++] = '>';
            buf[len] = 0;
        } else {
            while (len + strlen(name) + 4 > cap) { cap *= 2; buf = (char*)realloc(buf, cap); if (!buf) return NULL; }
            len += (size_t)snprintf(buf + len, cap - len, "</%s>", name);
        }
        /* #181: node materialization — the ctor's serialized form
         * parses into a REAL document (the document{} / fn:doc
         * pattern above): the ctor yields its root ELEMENT node,
         * so identity (is / intersect), axis steps, and HOF
         * callbacks all see one stable node per evaluation. The
         * document is anchored in the context's owned chain —
         * results borrow the handle, exactly like document{}.
         * Non-markup or parser-rejected content keeps the string
         * spelling. */
        {
            /* #181 memo: reuse what THIS (AST occurrence, content)
             * already materialized. Without it, re-evaluation of a
             * bound ctor re-runs it per reference and each run
             * anchors a fresh document — through fold recursion that
             * reached 200GB. Same occurrence + same serialized form
             * = the same binding's node (stable identity); a new
             * serialized form (next loop iteration) is a new node. */
            for (size_t mi = 0; mi < ctx->n_ctor_cache; mi++)
                if (ctx->ctor_cache[mi].ast == (void*)ast &&
                    strcmp(ctx->ctor_cache[mi].key, buf) == 0) {
                    XPathNodeSet* mns = xpath_nodeset_new_ctx(ctx);
                    struct leptris_xpath_result* mr =
                        mns ? xpath_result_new_ctx(ctx, XPATH_RESULT_NODESET)
                            : NULL;
                    if (mr) {
                        mr->value.nodeset_value = mns;
                        xpath_nodeset_add(
                            mns, (LeptrisNode*)ctx->ctor_cache[mi].root);
                        free(buf);
                        return mr;
                    }
                    if (mns) xpath_nodeset_free_ctx(ctx,mns);
                    break;
                }
            size_t blen = strlen(buf);
            LeptrisStatus pst = LEPTRIS_OK;
            LeptrisDocument pdoc =
                blen ? leptris_parse_string(buf, blen, &pst) : NULL;
            if (pdoc) {
                LeptrisElement root = leptris_document_root(pdoc);
                /* #181: anchor on the SOURCE document (the #691
                 * discipline — fn:snapshot / analyze-string). The
                 * ctx owned_docs chain dies at cleanup, BEFORE the
                 * public eval returns, and FLWOR member capture
                 * borrows ctor roots into the result sequence — the
                 * materialized doc must outlive the result, so it
                 * rides the source tree's anchored_docs chain
                 * (released with the caller's document). */
                int anchored =
                    root ? xq_anchor_on_source(ctx, pdoc) : -1;
                if (anchored == 0) {
                    if (ctx->n_ctor_cache == ctx->cap_ctor_cache) {
                        size_t nc = ctx->cap_ctor_cache
                                        ? ctx->cap_ctor_cache * 2 : 8;
                        XPathCtorCacheEntry* ne =
                            (XPathCtorCacheEntry*)realloc(
                                ctx->ctor_cache,
                                nc * sizeof(XPathCtorCacheEntry));
                        if (!ne) {
                            /* No cache slot: the node is still
                             * valid, just unmemoized. */
                            XPathNodeSet* fns = xpath_nodeset_new_ctx(ctx);
                            struct leptris_xpath_result* fout =
                                fns ? xpath_result_new_ctx(ctx,
                                          XPATH_RESULT_NODESET)
                                    : NULL;
                            if (fout) {
                                fout->value.nodeset_value = fns;
                                xpath_nodeset_add(fns, (LeptrisNode*)root);
                                free(buf);
                                return fout;
                            }
                            if (fns) xpath_nodeset_free_ctx(ctx,fns);
                        } else {
                            ctx->ctor_cache = ne;
                            ctx->cap_ctor_cache = nc;
                        }
                    }
                    if (ctx->n_ctor_cache < ctx->cap_ctor_cache) {
                        char* nkey = leptris_strdup(buf);
                        if (nkey) {
                            ctx->ctor_cache[ctx->n_ctor_cache].ast =
                                (void*)ast;
                            ctx->ctor_cache[ctx->n_ctor_cache].key = nkey;
                            ctx->ctor_cache[ctx->n_ctor_cache].doc = pdoc;
                            ctx->ctor_cache[ctx->n_ctor_cache].root =
                                (void*)root;
                            ctx->n_ctor_cache++;
                        }
                    }
                    XPathNodeSet* ns = xpath_nodeset_new_ctx(ctx);
                    struct leptris_xpath_result* nout =
                        ns ? xpath_result_new_ctx(ctx, XPATH_RESULT_NODESET)
                           : NULL;
                    if (nout) {
                        nout->value.nodeset_value = ns;
                        xpath_nodeset_add(ns, (LeptrisNode*)root);
                        free(buf);
                        return nout;
                    }
                    if (ns) xpath_nodeset_free_ctx(ctx,ns);
                    return NULL;
                }
                if (!root) leptris_document_free(pdoc);
                /* anchor failure: the helper already freed pdoc */
            }
        }
        struct leptris_xpath_result* out =
            xpath_result_new_ctx(ctx, XPATH_RESULT_STRING);
        if (!out) { free(buf); return NULL; }
        out->value.string_value = buf;
        return out;
    }

    /* 3.1 postfix lookup `V?k` / `V?2` (08 tail): the map entry for
     * the key — array indices ARE the positional keys. */
    if (op == XPATH_OP_LOOKUP) {
        struct leptris_xpath_result* v = evaluate_expr(ctx, ast->children[0]);
        if (!v) return NULL;
        /* XPath 4.0 dynamic lookup `E?(KeyExpr)` (ast->value == NULL):
         * evaluate children[1] to a single atomic key. A static lookup
         * key (ast->value) already carries its typed mark from the
         * parser (`?3` -> "\x03N3", `?name` / `?"name"` plain). */
        char* dyn_key = NULL;
        const char* key = ast->value;
        if (ast->child_count >= 2 && !ast->value) {
            struct leptris_xpath_result* kr =
                evaluate_expr(ctx, ast->children[1]);
            if (!kr) { xpath_result_free_ctx(ctx, v); return NULL; }
            int ok = 1;
            if (kr->type == XPATH_RESULT_NODESET) {
                XPathNodeSet* kns = kr->value.nodeset_value;
                if (!kns || kns->count != 1) {
                    ok = 0;
                } else {
                    void* nd = kns->nodes[0];
                    const char* mc = NULL;
                    if (nd && (int)XPATH_NODE_TYPE(nd) ==
                                  (int)LEPTRIS_NODE_TEXT)
                        mc = ((XPathTextNode*)nd)->content;
                    if (mc && (xpath_carrier_is_agg(mc) ||
                               xpath_carrier_is_fn(mc)))
                        ok = 0;
                    else if (mc)
                        dyn_key = leptris_strdup(mc);
                    else
                        dyn_key = get_node_text(nd);
                }
            } else {
                dyn_key = xpath_map_key_from_result(kr);
                if (!dyn_key) ok = 0;
            }
            xpath_result_free_ctx(ctx, kr);
            if (!ok || !dyn_key) {
                free(dyn_key);
                xpath_result_free_ctx(ctx, v);
                snprintf(ctx->error_code, sizeof(ctx->error_code),
                         "XPTY0004");
                snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                         "lookup key must be a single atomic item");
                return NULL;
            }
            key = dyn_key;
        }
        /* XPath 4.0 §4.14.3: when the left operand is not a singleton,
         * the lookup maps over every item (for $v in $V return $v?KS)
         * and concatenates the results — so `generate(...)?number` and
         * chains over sequences of maps/arrays work. */
        if (v->type == XPATH_RESULT_NODESET && v->value.nodeset_value &&
            v->value.nodeset_value->count > 1) {
            XPathNodeSet* mns = v->value.nodeset_value;
            int is_wild = key && strcmp(key, "*") == 0;
            XPathNodeSet* out = xpath_nodeset_new_ctx(ctx);
            if (!out) {
                free(dyn_key);
                xpath_result_free_ctx(ctx, v);
                return NULL;
            }
            out->owns_synthetic_text = 1;
            out->is_sequence = 1;
            for (size_t i = 0; i < mns->count; i++) {
                void* nd = mns->nodes[i];
                if (!nd || XPATH_NODE_TYPE(nd) != LEPTRIS_NODE_TEXT)
                    continue;
                const char* cont = ((XPathTextNode*)nd)->content;
                if (!cont || !xpath_carrier_is_agg(cont)) continue;
                int is_arr = xpath_carrier_is_array(cont);
                const char* lkey = key;
                if (is_arr && lkey && lkey[0] == '\x03' && lkey[1] &&
                    lkey[1] != 'A' && lkey[1] != 'M' && lkey[1] != 'L')
                    lkey += 2;   /* array positional keys are plain */
                size_t lklen = lkey ? strlen(lkey) : 0;
                const char* p = cont + 4;
                while (*p == '\x02') {
                    const char* ke = strchr(p + 1, '\x01');
                    if (!ke) break;
                    const char* ve = ke + 1;
                    const char* en = ve;
                    while (*en && *en != '\x02') en++;
                    size_t kl = (size_t)(ke - (p + 1));
                    size_t vl = (size_t)(en - ve);
                    int want = is_wild ||
                        (lkey &&
                         xpath_map_key_equal(p + 1, kl, lkey, lklen));
                    if (want) {
                        char* buf = LEPTRIS_ALLOC_N(char, vl + 1);
                        if (buf) {
                            memcpy(buf, ve, vl);
                            buf[vl] = '\0';
                            xpath_agg_unescape_inplace(buf);
                            op_emit_lookup_buf(ctx, out, buf);
                            free(buf);
                        }
                    }
                    p = en;
                }
            }
            free(dyn_key);
            xpath_result_free_ctx(ctx, v);
            struct leptris_xpath_result* mr =
                xpath_result_new_ctx(ctx, XPATH_RESULT_NODESET);
            if (!mr) { xpath_nodeset_free_ctx(ctx, out); return NULL; }
            mr->value.nodeset_value = out;
            return mr;
        }
        if (key && strcmp(key, "*") == 0) {
            /* XPath 4.0 wildcard lookup ?*: every value of a map /
             * every member of an array (the dense-array carrier's
             * entry values). A non-map/array operand yields the
             * empty sequence. */
            XPathNodeSet* wns = NULL;
            if (v->type == XPATH_RESULT_NODESET && v->value.nodeset_value &&
                v->value.nodeset_value->count > 0) {
                XPathTextNode* tn = (XPathTextNode*)
                    v->value.nodeset_value->nodes[0];
                if (tn && tn->content && xpath_carrier_is_agg(tn->content)) {
                    wns = xpath_nodeset_new_ctx(ctx);
                    if (wns) {
                        wns->owns_synthetic_text = 1;
                        wns->is_sequence = 1;
                        const char* p = tn->content + 4;
                        while (*p == '\x02') {
                            const char* ke = strchr(p + 1, '\x01');
                            if (!ke) break;
                            const char* ve = ke + 1;
                            const char* en = ve;
                            while (*en && *en != '\x02') en++;
                            size_t vn = (size_t)(en - ve);
                            char* buf = LEPTRIS_ALLOC_N(char, vn + 1);
                            if (buf) {
                                memcpy(buf, ve, vn);
                                buf[vn] = 0;
                                xpath_agg_unescape_inplace(buf);
                                op_emit_lookup_buf(ctx, wns, buf);
                                free(buf);
                            }
                            p = en;
                        }
                    }
                }
            }
            free(dyn_key);
            xpath_result_free_ctx(ctx, v);
            if (!wns) wns = xpath_nodeset_new_ctx(ctx);
            struct leptris_xpath_result* wr =
                xpath_result_new_ctx(ctx, XPATH_RESULT_NODESET);
            if (!wr) {
                xpath_nodeset_free_ctx(ctx, wns);
                return NULL;
            }
            wr->value.nodeset_value = wns;
            return wr;
        }
        /* Array positional keys are plain decimal strings: an integer
         * lookup key (`?2`, `?(2)`) is unmarked for arrays. */
        const char* lkey = key;
        int lookup_is_arr = 0;
        size_t lookup_arr_n = 0;
        const char* lookup_arr_cont = NULL;
        if (v->type == XPATH_RESULT_NODESET && v->value.nodeset_value &&
            v->value.nodeset_value->count == 1 && lkey &&
            lkey[0] == '\x03' && lkey[1] && lkey[1] != 'A' &&
            lkey[1] != 'M' && lkey[1] != 'L') {
            const char* cont = NULL;
            void* nd0 = v->value.nodeset_value->nodes[0];
            if (nd0 && (int)XPATH_NODE_TYPE(nd0) == (int)LEPTRIS_NODE_TEXT)
                cont = ((XPathTextNode*)nd0)->content;
            if (cont && xpath_carrier_is_array(cont)) {
                lookup_is_arr = 1;
                lookup_arr_cont = cont;
                lkey += 2;
            }
        } else if (v->type == XPATH_RESULT_NODESET &&
                   v->value.nodeset_value &&
                   v->value.nodeset_value->count == 1 && lkey &&
                   lkey[0] != '\x03') {
            const char* cont = NULL;
            void* nd0 = v->value.nodeset_value->nodes[0];
            if (nd0 && (int)XPATH_NODE_TYPE(nd0) == (int)LEPTRIS_NODE_TEXT)
                cont = ((XPathTextNode*)nd0)->content;
            if (cont && xpath_carrier_is_array(cont)) {
                lookup_is_arr = 1;
                lookup_arr_cont = cont;
            }
        }
        if (lookup_is_arr) {
            const char* ap = lookup_arr_cont + 4;
            while (*ap == '\x02') {
                lookup_arr_n++;
                ap++;
                const char* ke = strchr(ap, '\x01');
                if (!ke) break;
                ap = ke + 1;
                while (*ap && *ap != '\x02') ap++;
            }
            const char* kk = lkey ? lkey : "";
            char* endp = NULL;
            errno = 0;
            long long pos = strtoll(kk, &endp, 10);
            int valid = kk[0] && endp && *endp == '\0' && errno == 0;
            if (!valid) {
                free(dyn_key);
                xpath_result_free_ctx(ctx, v);
                snprintf(ctx->error_code, sizeof(ctx->error_code),
                         "XPTY0004");
                snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                         "array lookup key must be an integer");
                return NULL;
            }
            if (pos < 1 ||
                (unsigned long long)pos > (unsigned long long)lookup_arr_n) {
                free(dyn_key);
                xpath_result_free_ctx(ctx, v);
                snprintf(ctx->error_code, sizeof(ctx->error_code),
                         "FOAY0001");
                snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                         "array lookup position out of bounds");
                return NULL;
            }
        }
        const char* atype = NULL;
        char* val = xpath_map_lookup_typed(v, lkey, &atype);
        xpath_result_free_ctx(ctx,v);
        free(dyn_key);
        if (!val) {
            /* Absent key: the empty sequence (F&O 3.1/4.0 lookup). */
            XPathNodeSet* ens = xpath_nodeset_new_ctx(ctx);
            struct leptris_xpath_result* er =
                xpath_result_new_ctx(ctx, XPATH_RESULT_NODESET);
            if (!er) { xpath_nodeset_free_ctx(ctx, ens); return NULL; }
            if (ens) ens->is_sequence = 1;
            er->value.nodeset_value = ens;
            return er;
        }
        /* Sequence-valued entry ("\x05"-marked): return the items as
         * a sequence (#2612 slice 13). */
        if (val[0] == '\x05') {
            XPathNodeSet* sns = xpath_nodeset_new_ctx(ctx);
            if (sns) {
                sns->owns_synthetic_text = 1;
                sns->is_sequence = 1;
                op_emit_lookup_buf(ctx, sns, val);
                free(val);
                struct leptris_xpath_result* sr =
                    xpath_result_new_ctx(ctx, XPATH_RESULT_NODESET);
                if (sr) {
                    sr->value.nodeset_value = sns;
                    return sr;
                }
                xpath_nodeset_free_ctx(ctx, sns);
                return NULL;
            }
            struct leptris_xpath_result* seqr =
                xpath_map_decode_seq_value(val);
            free(val);
            if (seqr) return seqr;
            val = leptris_strdup("");
        }
        /* A node-valued entry rides a "\x03P" pointer carrier: the
         * lookup yields the NODE item itself (#2612 slice 27). */
        if (val && val[0] == '\x03' && val[1] == 'P') {
            void* cn = xpath_carrier_node_of(val);
            if (cn) {
                free(val);
                XPathNodeSet* pns = xpath_nodeset_new_ctx(ctx);
                if (pns) {
                    pns->is_sequence = 1;
                    xpath_nodeset_add(pns, (LeptrisNode*)cn);
                    struct leptris_xpath_result* pr =
                        xpath_result_new_ctx(ctx, XPATH_RESULT_NODESET);
                    if (pr) {
                        pr->value.nodeset_value = pns;
                        return pr;
                    }
                    xpath_nodeset_free_ctx(ctx, pns);
                }
                return NULL;
            }
        }
        /* A stored nested aggregate ("\x03MAP...") returns as a
         * CARRIER nodeset member so the next lookup in a chain
         * decodes it (#692). */
        if (xpath_carrier_is_agg(val) || xpath_carrier_is_fn(val)) {
            xpath_agg_unescape_inplace(val);
            XPathNodeSet* out = xpath_nodeset_new_ctx(ctx);
            if (out) {
                out->owns_synthetic_text = 1;
                out->is_sequence = 1;
                XPathTextNode* tn =
                    synth_text(val, strlen(val));
                free(val);
                if (tn) {
                    xpath_nodeset_add(out, tn);
                    struct leptris_xpath_result* r =
                        xpath_result_new_ctx(ctx, XPATH_RESULT_NODESET);
                    if (r) {
                        r->value.nodeset_value = out;
                        return r;
                    }
                    xpath_nodeset_free_ctx(ctx,out);
                }
            }
        }
        struct leptris_xpath_result* out =
            xpath_result_new_ctx(ctx, XPATH_RESULT_STRING);
        if (!out) { free(val); return NULL; }
        out->value.string_value = val;
        out->atomic_type = atype;
        return out;
    }

    /* 3.1 square array constructor `[ a, b, ... ]` (08C): members
     * in order on the shared map representation with positional
     * keys — every array:* accessor is the map operation with a
     * formatted index. */
    /* XQuery 3.0 `array { E1, E2, ... }`: members are the ITEMS of
     * every content expression, in order (#692 §3.10.3). */
    if (op == XPATH_OP_ARRAY_OF) {
        void* b = xpath_array_builder_new();
        if (!b) return NULL;
        size_t idx = 1;
        for (size_t c = 0; c < ast->child_count; c++) {
            struct leptris_xpath_result* content =
                evaluate_expr(ctx, ast->children[c]);
            if (!content) { /* skip failed members */ continue; }
            if (content->type == XPATH_RESULT_NODESET &&
                content->value.nodeset_value) {
                XPathNodeSet* ns = content->value.nodeset_value;
                for (size_t i = 0; i < ns->count; i++) {
                    void* nd = ns->nodes[i];
                    int nty = nd ? (int)XPATH_NODE_TYPE(nd) : -1;
                    if (nty == (int)LEPTRIS_NODE_TYPE_ELEMENT ||
                        nty == (int)LEPTRIS_NODE_TYPE_COMMENT ||
                        nty == (int)LEPTRIS_NODE_TYPE_PI ||
                        nty == (int)LEPTRIS_NODE_TYPE_DOCUMENT) {
                        char pc[24];
                        snprintf(pc, sizeof(pc), "\x03P%016llx",
                                 (unsigned long long)(uintptr_t)nd);
                        char key[24];
                        snprintf(key, sizeof(key), "%zu", idx++);
                        xpath_array_builder_add(b, key, pc);
                        continue;
                    }
                    const char* mc = NULL;
                    if (nd && (int)XPATH_NODE_TYPE(nd) ==
                                  (int)LEPTRIS_NODE_TEXT)
                        mc = ((XPathTextNode*)nd)->content;
                    char* raw = mc ? leptris_strdup(mc)
                                   : ctor_tree_markup(nd);
                    char* v = xo_escape_agg_value(raw);
                    free(raw);
                    char key[24];
                    snprintf(key, sizeof(key), "%zu", idx++);
                    xpath_array_builder_add(b, key, v ? v : "");
                    free(v);
                }
            } else {
                char* v = xpath_map_encode_value(content);
                char key[24];
                snprintf(key, sizeof(key), "%zu", idx++);
                xpath_array_builder_add(b, key, v ? v : "");
                free(v);
            }
            xpath_result_free_ctx(ctx,content);
        }
        return xpath_array_builder_finish(b);
    }

    if (op == XPATH_OP_ARRAY_CONSTRUCTOR) {
        void* b = xpath_array_builder_new();
        if (!b) return NULL;
        for (size_t i = 0; i < ast->child_count; i++) {
            struct leptris_xpath_result* vr =
                evaluate_expr(ctx, ast->children[i]);
            /* Sequence-valued members ride the shared value encoding
             * (#2612 slice 17): single atoms keep their raw lexical
             * (numeric marks included), multi-item / empty members the
             * "\x05"-framed sequence, nested aggregates the escaped
             * carrier — `for member` decodes all three. */
            char* v = vr ? xpath_array_encode_value(vr) : NULL;
            if (vr) xpath_result_free_ctx(ctx,vr);
            char key[24];
            snprintf(key, sizeof(key), "%zu", i + 1);
            xpath_array_builder_add(b, key, v ? v : "");
            free(v);
        }
        return xpath_array_builder_finish(b);
    }

    /* 3.1 map constructor `map { k: v, ... }` (TODO.xslt-full/08):
     * value-level representation — ONE synthetic text node whose
     * content encodes the entries ("\x03MAP" + "\x02"key"\x01"value
     * per entry, insertion order), flowing through the existing
     * NODESET channel. map:* accessors decode it. */
    if (op == XPATH_OP_MAP_CONSTRUCTOR) {
        size_t cap = 32, len = 0;
        char* buf = (char*)malloc(cap);
        if (!buf) return NULL;
        memcpy(buf, "\x03MAP", 4);
        len = 4;
        /* Keep the carrier NUL-terminated at every step: the
         * duplicate-key scan below walks entries with a C-string
         * scan, and reading past `len` hit uninitialized heap
         * (ASAN heap-buffer-overflow; GCC PGO false XQDY0137). */
        buf[len] = '\0';
        for (size_t i = 0; i + 1 < ast->child_count; i += 2) {
            struct leptris_xpath_result* kr =
                evaluate_expr(ctx, ast->children[i]);
            /* Typed key carrier (#2612 slice 30): numeric/boolean/
             * duration/QName/binary keys carry their atomic mark so
             * same-key comparison distinguishes the string class from
             * typed keys and normalizes across numeric families. */
            char* k = kr ? xpath_map_key_from_result(kr) : NULL;
            if (kr) xpath_result_free_ctx(ctx,kr);
            /* XQDY0137: a map constructor with two identical keys is an
             * error (F&O 4.0 §17.4 map construction; qt4tests
             * map-keys-007 / map-entries-007 / map-items-007). */
            if (k) {
                size_t kl0 = strlen(k);
                const char* qp = buf + 4;
                while (*qp == '\x02') {
                    const char* qe = strchr(qp + 1, '\x01');
                    if (!qe) break;
                    if (xpath_map_key_equal(qp + 1,
                                            (size_t)(qe - (qp + 1)),
                                            k, kl0)) {
                        snprintf(ctx->error_code, sizeof(ctx->error_code),
                                 "XQDY0137");
                        snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                                 "map constructor: duplicate key");
                        free(buf);
                        free(k);
                        return NULL;
                    }
                    const char* qn = qe + 1;
                    while (*qn && *qn != '\x02') qn++;
                    qp = qn;
                }
            }
            struct leptris_xpath_result* vr =
                evaluate_expr(ctx, ast->children[i + 1]);
            /* Nested map/array values keep their RAW carrier
             * encoding ("MAP...") so chained lookups (?k?2)
             * decode the inner aggregate (#692); get_node_text
             * strips the marker for string consumers. */
            /* Shared value encoding (#2612 slice 13): nested maps/arrays
             * keep their escaped carrier, single elements ride their
             * markup, and multi-item / empty sequences ride the
             * "\x05"-marked sequence encoding — one authority used by
             * map:put / map:entry too. */
            char* v = xpath_map_encode_value(vr);
            if (vr) xpath_result_free_ctx(ctx,vr);
            size_t kn = k ? strlen(k) : 0, vn = v ? strlen(v) : 0;
            while (len + kn + vn + 3 > cap) {
                cap *= 2;
                char* nb = (char*)realloc(buf, cap);
                if (!nb) { free(buf); free(k); free(v); return NULL; }
                buf = nb;
            }
            buf[len++] = '\x02';
            if (kn) { memcpy(buf + len, k, kn); len += kn; }
            buf[len++] = '\x01';
            if (vn) { memcpy(buf + len, v, vn); len += vn; }
            buf[len] = '\0';
            free(k);
            free(v);
        }
        buf[len] = '\0';
        /* Entries stay in construction order (XPath 4.0 PR1703: map
         * iteration order is insertion order; deep-equal compares map
         * entries key-wise regardless of order). */
        XPathNodeSet* out = xpath_nodeset_new_ctx(ctx);
        if (!out) { free(buf); return NULL; }
        out->owns_synthetic_text = 1;
        out->is_sequence = 1;
        XPathTextNode* tn = synth_text(buf, len);
        free(buf);
        if (!tn) { xpath_nodeset_free_ctx(ctx,out); return NULL; }
        xpath_nodeset_add(out, tn);
        struct leptris_xpath_result* result =
            xpath_result_new_ctx(ctx, XPATH_RESULT_NODESET);
        if (!result) { xpath_nodeset_free_ctx(ctx,out); return NULL; }
        result->value.nodeset_value = out;
        return result;
    }

    /* XPath 3.0 simple map `L ! R`: R runs once per item of L with
     * the context item/position/size set to that item's slot;
     * results concatenate in order (members stringify, like the
     * for-expression form). */
    if (op == XPATH_OP_MAP) {
        if (ast->child_count < 2) return NULL;
        struct leptris_xpath_result* left =
            evaluate_expr(ctx, ast->children[0]);
        if (!left) return NULL;

        XPathNodeSet* ns = (left->type == XPATH_RESULT_NODESET)
                               ? left->value.nodeset_value : NULL;
        if (!ns) {
            /* Scalar left: a single atomic item — wrap it as one
             * synthetic text node so the RHS evaluates once with that
             * item as the context item (4.0 mapping arrow over a
             * singleton: `'abc' =!> upper-case()`). */
            char* sv = xpath_to_string(left);
            xpath_result_free_ctx(ctx, left);
            XPathNodeSet* one = xpath_nodeset_new_ctx(ctx);
            XPathTextNode* tn = one
                ? synth_text(sv ? sv : "", sv ? strlen(sv) : 0) : NULL;
            free(sv);
            if (!one || !tn) {
                if (one) xpath_nodeset_free_ctx(ctx, one);
                return NULL;
            }
            xpath_nodeset_add(one, tn);
            one->owns_synthetic_text = 1;
            XPathNodeSet* out = xpath_map_items_over(ctx, one,
                                                     ast->children[1]);
            if (!out) {
                xpath_nodeset_free_ctx(ctx, one);
                return NULL;
            }
            /* `.` inside the RHS may have put the context item itself
             * into the result: transfer its ownership to `out`. */
            int transferred = 0;
            for (size_t i = 0; i < out->count; i++)
                if ((void*)out->nodes[i] == (void*)tn) {
                    transferred = 1;
                    break;
                }
            if (transferred) {
                one->owns_synthetic_text = 0;
                out->owns_synthetic_text = 1;
            }
            xpath_nodeset_free_ctx(ctx, one);
            struct leptris_xpath_result* result =
                xpath_result_new_ctx(ctx, XPATH_RESULT_NODESET);
            if (!result) {
                xpath_nodeset_free_ctx(ctx, out);
                return NULL;
            }
            result->value.nodeset_value = out;
            return result;
        }
        /* delegate to the shared per-member mapper */
        {
            XPathNodeSet* owned = xpath_nodeset_new_ctx(ctx);
            if (owned) {
                for (size_t i = 0; i < ns->count; i++)
                    xpath_nodeset_add(owned, ns->nodes[i]);
            }
            if (!owned) {
                xpath_result_free_ctx(ctx,left);
                return NULL;
            }
            /* map FIRST — `left` owns the synthetic members */
            XPathNodeSet* out = xpath_map_items_over(ctx, owned,
                                                     ast->children[1]);
            xpath_nodeset_free_ctx(ctx,owned);
            xpath_result_free_ctx(ctx,left);
            if (!out) return NULL;
            struct leptris_xpath_result* result =
                xpath_result_new_ctx(ctx, XPATH_RESULT_NODESET);
            if (!result) {
                xpath_nodeset_free_ctx(ctx,out);
                return NULL;
            }
            result->value.nodeset_value = out;
            return result;
        }
    }

    /* XPath 3.1 switch (3.0 §3.9-style): first eq-matching case
     * result, else the default (last child when the
     * __switch_default sentinel is set), else empty. */
    if (op == XPATH_OP_SWITCH) {
        if (ast->child_count < 1) return NULL;
        struct leptris_xpath_result* operand =
            evaluate_expr(ctx, ast->children[0]);
        if (!operand) return NULL;
        char* ov = leptris_xpath_result_string(operand);
        double on = leptris_xpath_result_number(operand);
        leptris_xpath_result_free(operand);
        int has_default = ast->value &&
            strcmp(ast->value, "__switch_default") == 0;
        size_t pair_end = ast->child_count - (has_default ? 1 : 0);
        struct leptris_xpath_result* out = NULL;
        for (size_t i = 1; i + 1 < pair_end && !out; i += 2) {
            struct leptris_xpath_result* test =
                evaluate_expr(ctx, ast->children[i]);
            if (!test) { free(ov); return NULL; }
            int hit = 0;
            size_t tcount = 0;
            if (leptris_xpath_result_type(test) ==
                LEPTRIS_XPATH_NODESET)
                tcount = leptris_xpath_result_count(test);
            if (tcount > 1) {
                /* multi-case test (sequence): any member hits */
                for (size_t k = 0; k < tcount && !hit; k++) {
                    const char* iv =
                        leptris_xpath_result_node_value(test, k);
                    hit = (ov && iv && strcmp(ov, iv) == 0);
                }
            } else {
                char* tv = leptris_xpath_result_string(test);
                double tn = leptris_xpath_result_number(test);
                hit = (ov && tv && strcmp(ov, tv) == 0) ||
                      (!ov && !tv) || (on == tn && ov && tv &&
                                       strcmp(ov, "NaN") != 0);
                free(tv);
            }
            leptris_xpath_result_free(test);
            if (hit)
                out = evaluate_expr(ctx, ast->children[i + 1]);
        }
        if (!out && has_default)
            out = evaluate_expr(
                ctx, ast->children[ast->child_count - 1]);
        free(ov);
        if (!out) {
            struct leptris_xpath_result* empty =
                xpath_result_new_ctx(ctx, XPATH_RESULT_NODESET);
            if (empty) {
                empty->value.nodeset_value = xpath_nodeset_new_ctx(ctx);
                empty->value.nodeset_value->is_sequence = 1;
            }
            return empty;
        }
        return out;
    }

    /* XPath 3.0 string concat `A || B`: string() both, join. */
    if (op == XPATH_OP_CONCAT) {
        if (ast->child_count < 2) return NULL;
        struct leptris_xpath_result* l =
            evaluate_expr(ctx, ast->children[0]);
        if (!l) return NULL;
        char* ls = xpath_to_string(l);
        xpath_result_free_ctx(ctx,l);
        struct leptris_xpath_result* r =
            evaluate_expr(ctx, ast->children[1]);
        if (!r) { free(ls); return NULL; }
        char* rs = xpath_to_string(r);
        xpath_result_free_ctx(ctx,r);

        size_t ll = ls ? strlen(ls) : 0;
        size_t rl = rs ? strlen(rs) : 0;
        char* joined = (char*)malloc(ll + rl + 1);
        if (!joined) { free(ls); free(rs); return NULL; }
        if (ll) memcpy(joined, ls, ll);
        if (rl) memcpy(joined + ll, rs, rl);
        joined[ll + rl] = '\0';
        free(ls);
        free(rs);

        struct leptris_xpath_result* result =
            xpath_result_new_ctx(ctx, XPATH_RESULT_STRING);
        if (!result) { free(joined); return NULL; }
        result->value.string_value = joined;
        return result;
    }


    /* XSLT 3.0 range `A to B` (XPath 2.0+): integer sequence as a
     * nodeset of synthetic text nodes — predicates and numeric
     * comparisons then see each member. */
    if (op == XPATH_OP_RANGE) {
        if (ast->child_count < 2) return NULL;
        struct leptris_xpath_result* lo_r =
            evaluate_expr(ctx, ast->children[0]);
        if (!lo_r) return NULL;
        struct leptris_xpath_result* hi_r =
            evaluate_expr(ctx, ast->children[1]);
        if (!hi_r) { xpath_result_free_ctx(ctx,lo_r); return NULL; }
        double lod = xpath_to_number(lo_r);
        double hid = xpath_to_number(hi_r);
        xpath_result_free_ctx(ctx,lo_r);
        xpath_result_free_ctx(ctx,hi_r);

        XPathNodeSet* out = xpath_nodeset_new_ctx(ctx);
        if (!out) return NULL;
        out->owns_synthetic_text = 1;
        out->is_sequence = 1;
        /* XPath 2.0+: an empty (NaN) operand yields the empty
         * sequence — never cast NaN to long (UB: arm64 gives 0,
         * x86 gives INT32/64_MIN, so the "range" silently became
         * a 75/100000-item sequence; cbcl-codepoints-to-string-020).
         * Huge finite values clamp instead of UB-casting. */
        if (!isnan(lod) && !isnan(hid)) {
            long lo = lod > 9.0e18 ? LONG_MAX
                    : lod < -9.0e18 ? LONG_MIN
                    : (long)lod;
            long hi = hid > 9.0e18 ? LONG_MAX
                    : hid < -9.0e18 ? LONG_MIN
                    : (long)hid;
            /* Item cap: bounds runaway ranges (hostile `1 to
             * 1e18`); 1,000,000 admits the corpus's full
             * million-item folds (fold-left-020, fold-right-013). */
            for (long v = lo; v <= hi && v - lo < 1000000; v++) {
                char buf[28];
                int l = snprintf(buf, sizeof buf, "\x03N%ld", v);
                XPathTextNode* tn = synth_text(buf, (size_t)l);
                if (!tn) break;
                xpath_nodeset_add(out, tn);
            }
        }
        struct leptris_xpath_result* result =
            xpath_result_new_ctx(ctx, XPATH_RESULT_NODESET);
        if (!result) { xpath_nodeset_free_ctx(ctx,out); return NULL; }
        result->value.nodeset_value = out;
        return result;
    }

    /* ---- 2.0 type operators (TODO.xslt-full/06): child[0] plus the
     * SequenceType carried in ast->value ("xs:integer", "node()+").
     * Value-level v1: kind tests over the 1.0 result model; treat
     * as asserts nothing and passes the operand through. ---- */
    if (op == XPATH_OP_INSTANCE_OF || op == XPATH_OP_CASTABLE ||
        op == XPATH_OP_CAST || op == XPATH_OP_TREAT) {
        struct leptris_xpath_result* v = evaluate_expr(ctx, ast->children[0]);
        if (!v) return NULL;
        if (op == XPATH_OP_TREAT) return v;
        const char* ty = ast->value ? ast->value : "";
        size_t tlen = strlen(ty);
        char occ = tlen ? ty[tlen - 1] : 0;
        if (occ == '?' || occ == '*' || occ == '+') tlen--;
        else occ = 0;   /* exact-one cardinality */
        char base[1024];
        if (tlen >= sizeof(base)) tlen = sizeof(base) - 1;
        memcpy(base, ty, tlen);
        base[tlen] = '\0';

        /* #2183 (XSD 1.1 §3.16.2/§3.13.2): an UNPREFIXED type name
         * in an assertion test resolves through xpathDefaultNamespace
         * — the assert prolog delivers it as the XQuery default
         * element namespace (`declare default element namespace`). A
         * schema-scope name the engine cannot assess stays on the
         * permissive path; only the XML Schema namespace qualifies
         * into the builtin registry spelling (`double` -> xs:double,
         * assert-simple003/004). #2206 (moxml#585): the ecosystem's
         * common spelling writes the builtin WITHOUT the namespace
         * mark and without any xpathDefaultNamespace
         * (`$value castable as double`) — the unprefixed name then
         * belongs to no namespace at all, and every check below
         * fell through to the permissive path, so the assertion
         * accepted anything. When NO default namespace is in force,
         * a builtin local name resolves to the XML Schema namespace
         * (the same qualification the xdn branch delivers); a
         * non-builtin name keeps the permissive path. */
        char xdnq[96];
        if (!strchr(base, ':') && base[0] != '(' &&
            strncmp(base, "enum(", 5) != 0 &&
            strncmp(base, "record(", 7) != 0 &&
            ((ctx->xquery_default_ns &&
              strcmp(ctx->xquery_default_ns,
                     "http://www.w3.org/2001/XMLSchema") == 0) ||
             ((!ctx->xquery_default_ns || !ctx->xquery_default_ns[0]) &&
              builtin_local_name(base))) &&
            strlen(base) < sizeof(xdnq) - 4) {
            snprintf(xdnq, sizeof(xdnq), "xs:%s", base);
            tlen = strlen(xdnq);
            memcpy(base, xdnq, tlen + 1);
        }

        /* F&O 4.0 fn:dateTime-record (§9.3): a named labeled record
         * type. Resolve to its structural record(...) spelling so the
         * shared P3 record matcher assesses the 7 fields. */
        if (strcmp(base, "fn:dateTime-record") == 0) {
            static const char k_dt_record[] =
                "record(year as xs:integer?,month as xs:integer?,"
                "day as xs:integer?,hours as xs:integer?,"
                "minutes as xs:integer?,seconds as xs:decimal?,"
                "timezone as xs:dayTimeDuration?)";
            snprintf(base, sizeof base, "%s", k_dt_record);
            tlen = strlen(base);
        }

        /* XPath 4.0 P3 item types (#2612): enum / record / choice are
         * assessed by the dedicated matcher (the builtin chain below
         * has no notion of them). */
        if (op == XPATH_OP_INSTANCE_OF &&
            (base[0] == '(' || strncmp(base, "enum(", 5) == 0 ||
             strncmp(base, "record(", 7) == 0 ||
             (strncmp(base, "map(", 4) == 0 &&
              strcmp(base, "map(*)") != 0))) {
            struct leptris_xpath_result* out =
                xpath_result_new_ctx(ctx, XPATH_RESULT_BOOLEAN);
            if (!out) { xpath_result_free_ctx(ctx, v); return NULL; }
            out->value.boolean_value = xp40_complex_instance_of(v, occ, base);
            xpath_result_free_ctx(ctx, v);
            return out;
        }
        if ((op == XPATH_OP_CASTABLE || op == XPATH_OP_CAST) &&
            (base[0] == '(' || strncmp(base, "enum(", 5) == 0 ||
             strncmp(base, "record(", 7) == 0)) {
            if (xp40_cast_target_forbidden(base)) {
                xpath_result_free_ctx(ctx, v);
                snprintf(ctx->error_code, sizeof(ctx->error_code),
                         "XPST0080");
                snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                         "cast target %s is not permitted", base);
                return NULL;
            }
            if (op == XPATH_OP_CASTABLE) {
                struct leptris_xpath_result* out =
                    xpath_result_new_ctx(ctx, XPATH_RESULT_BOOLEAN);
                if (!out) { xpath_result_free_ctx(ctx, v); return NULL; }
                int ok = 0;
                if (base[0] == '(') {
                    char* chosen = xp40_choice_pick(v, base);
                    ok = chosen != NULL;
                    free(chosen);
                } else if (strncmp(base, "enum(", 5) == 0) {
                    char* s = xpath_to_string(v);
                    ok = s && xp40_enum_matches(base, s);
                    free(s);
                }
                out->value.boolean_value = ok;
                xpath_result_free_ctx(ctx, v);
                return out;
            }
            {
                if (base[0] == '(') {
                    char* chosen = xp40_choice_pick(v, base);
                    if (!chosen) {
                        xpath_result_free_ctx(ctx, v);
                        return xp40_cast_error(ctx, base);
                    }
                    struct leptris_xpath_result* out =
                        xp40_alt_cast(ctx, v, chosen);
                    free(chosen);
                    return out;
                }
                if (strncmp(base, "enum(", 5) == 0)
                    return xp40_alt_cast(ctx, v, base);
                xpath_result_free_ctx(ctx, v);
                return xp40_cast_error(ctx, base);
            }
        }
        if (op == XPATH_OP_INSTANCE_OF) {
            struct leptris_xpath_result* out =
                xpath_result_new_ctx(ctx, XPATH_RESULT_BOOLEAN);
            if (!out) { xpath_result_free_ctx(ctx,v); return NULL; }
            int m = 0;
            /* Per-member check with cardinality gating (#744): the
             * tag space classifies real nodes (0 element, 1 text,
             * 2 comment, 3 cdata, 4 pi) against synthetics (6
             * attribute, 8 atomic-string carrier); "\x03N"-marked
             * tag-8 members are numerics. */
            int is_string_ty = strcmp(base, "xs:string") == 0 ||
                               strcmp(base, "xs:anyURI") == 0 ||
                               strncmp(base, "xs:date", 7) == 0 ||
                               strcmp(base, "xs:time") == 0 ||
                               strcmp(base, "xs:duration") == 0;
            /* xs:untypedAtomic: fn:data's atomized node values (the
             * assertion-root elements carry the \x03U mark; plain
             * atomized text carriers are untypedAtomic-class too —
             * QT3 CondExpr017's `data($file/FileName) instance of
             * xs:untypedAtomic`). A marked untypedAtomic value is NOT
             * an xs:string / xs:date / … (xsd11 saxonData Assert014:
             * `not(data(.) instance of xs:date)` on the assertion
             * root). */
            int is_untyped_ty = strcmp(base, "xs:untypedAtomic") == 0;
            int is_bool_ty = strcmp(base, "xs:boolean") == 0;
            /* The integer family admits only integral values
             * (1.1 instance of xs:integer is false; the byte <:
             * integer hierarchy still matches). */
            int is_int_ty = strcmp(base, "xs:integer") == 0 ||
                            strcmp(base, "xs:int") == 0 ||
                            strcmp(base, "xs:long") == 0 ||
                            strcmp(base, "xs:short") == 0 ||
                            strcmp(base, "xs:byte") == 0 ||
                            strcmp(base, "xs:nonNegativeInteger") == 0 ||
                            strcmp(base, "xs:nonPositiveInteger") == 0 ||
                            strcmp(base, "xs:positiveInteger") == 0 ||
                            strcmp(base, "xs:negativeInteger") == 0 ||
                            strcmp(base, "xs:unsignedLong") == 0 ||
                            strcmp(base, "xs:unsignedInt") == 0 ||
                            strcmp(base, "xs:unsignedShort") == 0 ||
                            strcmp(base, "xs:unsignedByte") == 0;
            int is_num_ty = !is_string_ty && !is_bool_ty &&
                            !is_untyped_ty &&
                            strcmp(base, "node()") != 0 &&
                            strcmp(base, "item()") != 0 &&
                            strcmp(base, "element()") != 0 &&
                            strcmp(base, "attribute()") != 0 &&
                            strcmp(base, "text()") != 0 &&
                            strcmp(base, "comment()") != 0 &&
                            strcmp(base, "processing-instruction()") != 0;
            if (v->type == XPATH_RESULT_NODESET && v->value.nodeset_value) {
                XPathNodeSet* ns = v->value.nodeset_value;
                size_t cnt = ns->count;
                m = (occ == 0) ? (cnt == 1)
                  : (occ == '?') ? (cnt <= 1)
                  : (occ == '+') ? (cnt >= 1)
                                 : 1;   /* '*' */
                for (size_t i = 0; m && i < cnt; i++) {
                    void* n = ns->nodes[i];
                    int tag = n ? (int)XPATH_NODE_TYPE(n) : -1;
                    const char* mc =
                        (tag == (int)LEPTRIS_NODE_TEXT && n)
                            ? ((XPathTextNode*)n)->content : NULL;
                    int is_num_member = mc && mc[0] == '\x03' &&
                                        (mc[1] == 'N' ||
                                         mc[1] == 'O' ||
                                         mc[1] == 'D' ||
                                         (mc[1] == 'F' &&
                                          !((mc[2] == 'N' &&
                                             mc[3] == '\x02') ||
                                            mc[2] == 'R' || mc[2] == 'P')));
                    if (strcmp(base, "item()") == 0) {
                        /* every member is an item */
                    } else if (strcmp(base, "node()") == 0) {
                        m = (tag >= 0 && tag <= 7) ||
                            tag == (int)LEPTRIS_NODE_TYPE_DOCUMENT;
                    } else if (strcmp(base, "element()") == 0) {
                        m = tag == (int)LEPTRIS_NODE_ELEMENT;
                    } else if (strncmp(base, "element(", 8) == 0) {
                        size_t bl = strlen(base);
                        m = tag == (int)LEPTRIS_NODE_ELEMENT &&
                            bl >= 10 && base[bl - 1] == ')' &&
                            (base[8] == '*' || strchr(base + 8, ',') ||
                             base[bl - 1] == ')');
                        if (m) {
                            const char* inner = base + 8;
                            size_t il = bl - 9;
                            size_t nl = xp40_kind_name_len(inner, il);
                            if (nl >= 2 && inner[0] == 'Q' &&
                                inner[1] == '{')
                                m = xp40_element_name_matches(
                                    (LeptrisElement)n, inner, nl);
                        }
                    } else if (strcmp(base, "document-node()") == 0) {
                        m = tag == (int)LEPTRIS_NODE_TYPE_DOCUMENT;
                    } else if (strncmp(base, "document-node(", 14) == 0) {
                        size_t bl = strlen(base);
                        m = tag == (int)LEPTRIS_NODE_TYPE_DOCUMENT &&
                            bl >= 16 && base[bl - 1] == ')';
                        if (m) {
                            const char* inner = base + 14;
                            size_t il = bl - 15;
                            if (il >= 8 &&
                                strncmp(inner, "element(", 8) == 0 &&
                                inner[il - 1] == ')') {
                                const char* nt = inner + 8;
                                size_t ntl = il - 9;
                                size_t nl = xp40_kind_name_len(nt, ntl);
                                LeptrisDocument dn =
                                    ((LeptrisDocumentNode*)n)->doc;
                                LeptrisElement root =
                                    dn ? leptris_document_root(dn) : NULL;
                                m = xp40_element_name_matches(root, nt,
                                                              nl);
                            } else {
                                m = 0;
                            }
                        }
                    } else if (strcmp(base, "attribute()") == 0) {
                        m = tag == (int)LEPTRIS_NODE_ATTRIBUTE;
                    } else if (strncmp(base, "attribute(", 10) == 0) {
                        size_t bl = strlen(base);
                        m = tag == (int)LEPTRIS_NODE_ATTRIBUTE &&
                            bl >= 12 && base[bl - 1] == ')';
                    } else if (strncmp(base, "schema-element(", 15) == 0 ||
                               strncmp(base, "schema-attribute(", 17) == 0) {
                        /* #2685 S5: schema-aware kind tests in
                         * `instance of` — the member carries an
                         * assessed type annotation and names the
                         * declaration (or a substitution member). */
                        m = xp_schema_kind_instance(ctx, n, base);
                    } else if (strcmp(base, "text()") == 0) {
                        /* real text/cdata; NOT synthetic carriers */
                        m = tag == 1 || tag == 3;
                    } else if (strcmp(base, "comment()") == 0) {
                        m = tag == 2;
                    } else if (strcmp(base, "processing-instruction()") == 0) {
                        m = tag == 4;
                    } else if (strcmp(base, "function(*)") == 0) {
                        /* Function items: function-carrier magics and
                         * the 3.1 map/array-as-function carriers. */
                        m = mc && (xpath_carrier_is_fn(mc) ||
                                   xpath_carrier_is_agg(mc));
                    } else if (strncmp(base, "function(", 9) == 0) {
                        /* Typed function test function(T...) as R:
                         * the carrier is a function item whose arity
                         * matches the declared parameter count. */
                        m = mc && xpath_carrier_is_fn(mc);
                        if (m) {
                            int pdepth = 0;
                            const char* close = NULL;
                            for (const char* q = base + 9; *q; q++) {
                                if (*q == '(') pdepth++;
                                else if (*q == ')') {
                                    if (pdepth == 0) { close = q; break; }
                                    pdepth--;
                                }
                            }
                            size_t arity = 0;
                            int any = 0;
                            int d = 0;
                            if (close) {
                                for (const char* q = base + 9;
                                     q < close; q++) {
                                    if (*q == '(') d++;
                                    else if (*q == ')') d--;
                                    else if (*q == ',' && d == 0) {
                                        arity++;
                                        any = 1;
                                    } else if (d == 0 &&
                                               !isspace((unsigned char)*q)) {
                                        any = 1;
                                    }
                                }
                            }
                            if (any) arity++;
                            if (!close ||
                                xpath_fn_carrier_arity(mc) != arity)
                                m = 0;
                        }
                    } else if (strcmp(base, "array(*)") == 0 ||
                               strcmp(base, "map(*)") == 0) {
                        /* XPath 4.0 map(*) / array(*): carrier magic
                         * decides (#2612 slice 17). */
                        m = base[0] == 'a' ? xpath_carrier_is_array(mc)
                                           : xpath_carrier_is_map(mc);
                    } else if (strncmp(base, "array(", 6) == 0) {
                        /* typed array(T) member: reuse the member-type
                         * matcher (empty arrays satisfy any T
                         * vacuously — CurlyArray-002 / SquareArray-001
                         * assert array(*), array(empty-sequence()) and
                         * array(xs:string) on the empty array). */
                        Xp40Item ait;
                        memset(&ait, 0, sizeof(ait));
                        if (mc) xp40_classify_atomic_raw(&ait, mc, 1);
                        m = mc && xpath_carrier_is_array(mc) &&
                            xp40_item_matches_type(&ait, base);
                    } else if (is_untyped_ty) {
                        /* untypedAtomic members: the \x03U-marked
                         * atomized assertion root (fn:data in the
                         * XSD assertion data model) and the plain
                         * tag-8 text carriers (fn:data's untyped
                         * node atoms elsewhere, string-literal
                         * carriers). Numeric and typed-family marks
                         * are not untypedAtomic. */
                        m = tag == (int)LEPTRIS_NODE_TEXT &&
                            !is_num_member &&
                            (!mc || mc[0] != '\x03' || mc[1] == 'U');
                    } else if (is_string_ty) {
                        /* untypedAtomic is its own primitive type —
                         * never an xs:string / xs:date / xs:time */
                        if (mc && mc[0] == '\x03' && mc[1] == 'U')
                            m = 0;
                        else
                            m = tag == (int)LEPTRIS_NODE_TEXT &&
                                !is_num_member;
                    } else if (is_bool_ty) {
                        /* #2685: a \x03B-marked member is an
                         * xs:boolean atom (typed data()); plain
                         * text members are not. */
                        m = mc && mc[0] == '\x03' && mc[1] == 'B';
                    } else if (strcmp(base, "xs:yearMonthDuration") == 0 ||
                               strcmp(base, "xs:dayTimeDuration") == 0) {
                        /* duration members ride the 'd' marker; a
                         * months-only lexical is yearMonth (dayTime
                         * never spells months) — kept ahead of the
                         * is_num_ty catch-all, which would swallow
                         * them */
                        m = mc && mc[0] == '\x03' && mc[1] == 'd';
                        if (m) {
                            double mv, sv;
                            int months_only =
                                leptris_dur_try_months(mc + 2, &mv);
                            m = base[3] == 'y'
                                    ? months_only
                                    : (!months_only &&
                                       leptris_dur_try_seconds(mc + 2,
                                                               &sv));
                        }
                    } else if (strcmp(base, "xs:hexBinary") == 0 ||
                               strcmp(base, "xs:base64Binary") == 0 ||
                               strcmp(base, "xs:QName") == 0) {
                        /* binary/QName sequence carriers keep their
                         * atomic type as the \x03<mark> carrier */
                        char want = strcmp(base, "xs:hexBinary") == 0
                                        ? 'X'
                                    : strcmp(base, "xs:base64Binary") == 0
                                        ? 'W' : 'Z';
                        m = mc && mc[0] == '\x03' && mc[1] == want;
                    } else if (is_num_ty) {
                        m = is_num_member;
                        if (m && is_int_ty && mc) {
                            double iv = strtod(mc + 2, NULL);
                            m = iv == floor(iv) && !isnan(iv);
                        }
                    } else {
                        m = 0;
                    }
                }
            } else {
                /* Scalar result: exactly one item — every
                 * occurrence indicator admits it. */
                if (is_untyped_ty)
                    m = v->type == XPATH_RESULT_STRING && v->atomic_type &&
                        strcmp(v->atomic_type, "xs:untypedAtomic") == 0;
                else if (is_string_ty) m = v->type == XPATH_RESULT_STRING;
                else if (is_bool_ty)
                    m = v->type == XPATH_RESULT_BOOLEAN ||
                        (v->type == XPATH_RESULT_STRING && v->atomic_type &&
                         strcmp(v->atomic_type, "xs:boolean") == 0);
                else if (strcmp(base, "xs:yearMonthDuration") == 0 ||
                         strcmp(base, "xs:dayTimeDuration") == 0) {
                    /* duration-typed results carry their atomic
                     * type from the constructor/aggregator; a plain
                     * string is not a duration (fn-avg-3/5,
                     * fn-max/min-4/6) — kept ahead of the is_num_ty
                     * catch-all, which would swallow them */
                    m = v->type == XPATH_RESULT_STRING &&
                        v->atomic_type &&
                        strcmp(v->atomic_type, base) == 0;
                }
                else if (strcmp(base, "xs:hexBinary") == 0 ||
                         strcmp(base, "xs:base64Binary") == 0 ||
                         strcmp(base, "xs:QName") == 0)
                    m = v->type == XPATH_RESULT_STRING && v->atomic_type &&
                        strcmp(v->atomic_type, base) == 0;
                else if (is_num_ty) {
                    /* Map lookups decode stored numeric marks into a
                     * STRING result carrying atomic_type (#2612 slice
                     * 30: `?a?('@b') instance of xs:integer`); treat
                     * that like a labeled numeric result. */
                    int typed_str = 0;
                    const char* at = v->atomic_type;
                    if (v->type == XPATH_RESULT_STRING && at &&
                        strncmp(at, "xs:", 3) == 0) {
                        const char* an = at + 3;
                        int at_num = strcmp(an, "integer") == 0 ||
                                     strcmp(an, "decimal") == 0 ||
                                     strcmp(an, "float") == 0 ||
                                     strcmp(an, "double") == 0;
                        if (at_num) {
                            int b_num =
                                strcmp(base, "xs:integer") == 0 ||
                                strcmp(base, "xs:decimal") == 0 ||
                                strcmp(base, "xs:float") == 0 ||
                                strcmp(base, "xs:double") == 0;
                            m = b_num
                                    ? (strcmp(an, base + 3) == 0 ||
                                       (strcmp(base, "xs:decimal") == 0 &&
                                        strcmp(an, "integer") == 0))
                                    : 1;
                            if (m && is_int_ty)
                                m = strcmp(an, "integer") == 0;
                            typed_str = 1;
                        }
                    }
                    if (!typed_str) {
                        m = v->type == XPATH_RESULT_NUMBER;
                        /* A labeled numeric result discriminates its
                         * subtype (K2-ABSFunc/fn-abs-1: abs preserves
                         * the argument type); unlabeled numbers keep
                         * the any-numeric match. */
                        if (m && v->atomic_type &&
                            strncmp(v->atomic_type, "xs:", 3) == 0) {
                            const char* at2 = v->atomic_type + 3;
                            int at_num =
                                strcmp(at2, "integer") == 0 ||
                                strcmp(at2, "decimal") == 0 ||
                                strcmp(at2, "float") == 0 ||
                                strcmp(at2, "double") == 0;
                            int b_num =
                                strcmp(base, "xs:integer") == 0 ||
                                strcmp(base, "xs:decimal") == 0 ||
                                strcmp(base, "xs:float") == 0 ||
                                strcmp(base, "xs:double") == 0;
                            if (at_num && b_num)
                                m = strcmp(at2, base + 3) == 0 ||
                                    (strcmp(base, "xs:decimal") == 0 &&
                                     strcmp(at2, "integer") == 0);
                        }
                        if (m && is_int_ty)
                            m = v->is_int ||
                                (v->value.number_value ==
                                     floor(v->value.number_value) &&
                                 !isnan(v->value.number_value));
                    }
                }
                else if (strcmp(base, "item()") == 0) m = 1;
                else m = 0;   /* node kinds: a scalar is not a node */
            }
            out->value.boolean_value = m;
            xpath_result_free_ctx(ctx,v);
            return out;
        }
        if (op == XPATH_OP_CASTABLE) {
            struct leptris_xpath_result* out =
                xpath_result_new_ctx(ctx, XPATH_RESULT_BOOLEAN);
            if (!out) { xpath_result_free_ctx(ctx,v); return NULL; }
            int ok = 1;
            int numeric = strcmp(base, "xs:integer") == 0 ||
                          strcmp(base, "xs:double") == 0 ||
                          strcmp(base, "xs:decimal") == 0 ||
                          strcmp(base, "xs:float") == 0 ||
                          strcmp(base, "xs:numeric") == 0 ||
                          strcmp(base, "xs:long") == 0 ||
                          strcmp(base, "xs:int") == 0 ||
                          strcmp(base, "xs:short") == 0 ||
                          strcmp(base, "xs:byte") == 0 ||
                          strncmp(base, "xs:unsigned", 11) == 0 ||
                          strstr(base, "Integer") != NULL;
            /* integer-family castable is source-type dependent:
             * a STRING source needs an integer lexical ('3.141'
             * fails), a NUMBER source always truncates in-range
             * (Saxon: xs:byte(3.333) = 3). xs:numeric is the
             * decimal/float/double union — fractional lexicals are
             * valid. */
            int integral_ty =
                strcmp(base, "xs:double") != 0 &&
                strcmp(base, "xs:float") != 0 &&
                strcmp(base, "xs:decimal") != 0 &&
                strcmp(base, "xs:numeric") != 0;
            if (numeric) {
                char* s = xpath_to_string(v);
                ok = 0;
                if (s) {
                    char* end = NULL;
                    strtod(s, &end);
                    while (end && *end == ' ') end++;
                    ok = end && *end == '\0' && s[0] != '\0';
                    if (ok && integral_ty && v->type == XPATH_RESULT_STRING) {
                        const char* q = s + (s[0] == '-');
                        if (!*q) ok = 0;
                        for (; *q && ok; q++)
                            if (*q < '0' || *q > '9') ok = 0;
                    }
                    free(s);
                }
            } else if (strcmp(base, "xs:boolean") == 0) {
                char* s = xpath_to_string(v);
                ok = s && (strcmp(s, "true") == 0 ||
                           strcmp(s, "false") == 0 ||
                           strcmp(s, "1") == 0 || strcmp(s, "0") == 0);
                free(s);
            } else if (strcmp(base, "xs:QName") == 0) {
                /* XQ10 casts only prefixed lexical QNames
                 * (prefix:local); Saxon keeps the lexical
                 * (cbcl-distinct-values-002's ht:person twin). */
                char* s = xpath_to_string(v);
                if (s) {
                    const char* c1 = strchr(s, ':');
                    ok = c1 && c1 != s &&
                         (strchr(c1 + 1, ':') == NULL);
                    if (ok) {
                        /* prefix AND local must be NCNames — a URI
                         * like http://... has a '/' local part. */
                        for (const char* q = s; ok && q < c1; q++)
                            if (!isalnum((unsigned char)*q) &&
                                *q != '_' && *q != '-' && *q != '.')
                                ok = 0;
                        for (const char* q = c1 + 1; ok && *q; q++)
                            if (!isalnum((unsigned char)*q) &&
                                *q != '_' && *q != '-' && *q != '.')
                                ok = 0;
                    }
                    free(s);
                }
            } else if (strcmp(base, "xs:gYear") == 0) {
                char* s = xpath_to_string(v);
                ok = s && xq_valid_gyear(s);
                free(s);
            } else if (strcmp(base, "xs:gYearMonth") == 0) {
                char* s = xpath_to_string(v);
                ok = s && xq_valid_gyearmonth(s);
                free(s);
            } else if (strcmp(base, "xs:gMonthDay") == 0) {
                char* s = xpath_to_string(v);
                ok = s && xq_valid_gmonthday(s);
                free(s);
            } else if (strcmp(base, "xs:gDay") == 0) {
                char* s = xpath_to_string(v);
                ok = s && xq_valid_gday(s);
                free(s);
            } else if (strcmp(base, "xs:gMonth") == 0) {
                char* s = xpath_to_string(v);
                ok = s && xq_valid_gmonth(s);
                free(s);
            } else if (strcmp(base, "xs:hexBinary") == 0) {
                char* s = xpath_to_string(v);
                ok = s && xq_valid_hex(s);
                free(s);
            } else if (strcmp(base, "xs:base64Binary") == 0) {
                char* s = xpath_to_string(v);
                ok = s && xq_valid_base64(s);
                free(s);
            } else if (strcmp(base, "xs:dateTime") == 0) {
                char* s = xpath_to_string(v);
                ok = s && xq_valid_datetime(s);
                free(s);
            } else if (strcmp(base, "xs:date") == 0) {
                char* s = xpath_to_string(v);
                ok = s && xq_valid_date(s);
                free(s);
            } else if (strcmp(base, "xs:time") == 0) {
                char* s = xpath_to_string(v);
                double c;
                ok = s && leptris_time_norm_seconds(s, &c, NULL);
                free(s);
            } else if (strcmp(base, "xs:yearMonthDuration") == 0) {
                char* s = xpath_to_string(v);
                double m;
                ok = s && leptris_dur_try_months(s, &m);
                free(s);
            } else if (strcmp(base, "xs:dayTimeDuration") == 0) {
                char* s = xpath_to_string(v);
                double x;
                ok = s && leptris_dur_try_seconds(s, &x);
                free(s);
            } else if (strcmp(base, "xs:duration") == 0) {
                char* s = xpath_to_string(v);
                double m, x;
                ok = s && (leptris_dur_try_months(s, &m) ||
                           leptris_dur_try_seconds(s, &x));
                free(s);
            }
            out->value.boolean_value = ok;
            xpath_result_free_ctx(ctx,v);
            return out;
        }
        /* XPATH_OP_CAST: constructor semantics (xs:integer truncates
         * toward zero — same rule as the registered constructors). */
        {
            struct leptris_xpath_result* out = NULL;
            if (strcmp(base, "xs:string") == 0 ||
                strcmp(base, "xs:anyURI") == 0) {
                out = xpath_result_new_ctx(ctx, XPATH_RESULT_STRING);
                if (out) out->value.string_value = xpath_to_string(v);
            } else if (strcmp(base, "xs:untypedAtomic") == 0) {
                /* numeric carriers may ride a %.17g binding
                 * lexical — a numeric string re-spells from its
                 * value (string(3.141e0 cast as
                 * xs:untypedAtomic) is '3.141') */
                char* us = xpath_to_string(v);
                if (us && xq_numeric_lexical(us)) {
                    double uv = xpath_to_number(v);
                    char* us2 = xpath_number_to_string_xq_typed(
                        uv,
                        v->atomic_type &&
                            strcmp(v->atomic_type, "xs:float") == 0);
                    free(us);
                    us = us2;
                }
                out = xpath_result_new_ctx(ctx, XPATH_RESULT_STRING);
                if (out) {
                    out->value.string_value = us;
                    /* The U family mark rides sequence members so
                     * eq/distinct-values can cast this operand
                     * (cbcl-distinct-values-002). */
                    out->atomic_type = "xs:untypedAtomic";
                }
            } else if (xq_atomic_family_mark(base) ||
                       strcmp(base, "xs:normalizedString") == 0 ||
                       strcmp(base, "xs:token") == 0 ||
                       strcmp(base, "xs:language") == 0 ||
                       strcmp(base, "xs:NMTOKEN") == 0 ||
                       strcmp(base, "xs:Name") == 0 ||
                       strcmp(base, "xs:NCName") == 0 ||
                       strcmp(base, "xs:ID") == 0 ||
                       strcmp(base, "xs:IDREF") == 0 ||
                       strcmp(base, "xs:ENTITY") == 0 ||
                       strcmp(base, "xs:yearMonthDuration") == 0 ||
                       strcmp(base, "xs:dayTimeDuration") == 0) {
                /* Typed passthrough target: the atomic type rides
                 * the result so the sequence fold can tag carriers
                 * with their family (equality/grouping identity). */
                out = xpath_result_new_ctx(ctx, XPATH_RESULT_STRING);
                if (out) {
                    out->value.string_value = xpath_to_string(v);
                    out->atomic_type = xq_atomic_type_stable(base);
                }
            } else if (strcmp(base, "xs:boolean") == 0) {
                /* the operand may ride a nodeset carrier — EBV of a
                 * non-empty nodeset is always true; cast the STRING
                 * value instead */
                char* bs = xpath_to_string(v);
                out = xpath_result_new_ctx(ctx, XPATH_RESULT_BOOLEAN);
                if (out)
                    out->value.boolean_value =
                        bs && (strcmp(bs, "true") == 0 ||
                               strcmp(bs, "1") == 0);
                free(bs);
            } else {
                /* Numeric targets validate string lexicals (#790):
                 * 'nope' cast as xs:integer is a dynamic error
                 * (Saxon), so try/catch can participate — a quiet
                 * NaN is the silent-wrong class. */
                double d;
                if (v->type == XPATH_RESULT_STRING &&
                    v->value.string_value &&
                    !xq_numeric_lexical(v->value.string_value)) {
                    snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                             "Cannot cast '%s' to %s",
                             v->value.string_value, base);
                    snprintf(ctx->error_code, sizeof(ctx->error_code),
                             "FORG0001");
                    xpath_result_free_ctx(ctx,v);
                    return NULL;
                }
                d = xpath_to_number(v);
                if (strcmp(base, "xs:integer") == 0 || strstr(base, "Integer") ||
                    strcmp(base, "xs:long") == 0 || strcmp(base, "xs:int") == 0 ||
                    strcmp(base, "xs:short") == 0 ||
                    strcmp(base, "xs:byte") == 0 ||
                    strncmp(base, "xs:unsigned", 11) == 0)
                    d = (d < 0) ? ceil(d) : floor(d);
                if (strcmp(base, "xs:float") == 0)
                    d = (double)(float)d;   /* store the float value */
                out = xpath_result_new_ctx(ctx, XPATH_RESULT_NUMBER);
                if (out) {
                    out->value.number_value = d;
                    /* the fold tags float/decimal carriers for the
                     * F&O promotion comparator; decimals keep their
                     * exact spelling */
                    if (strcmp(base, "xs:float") == 0)
                        out->atomic_type = "xs:float";
                    else if (strcmp(base, "xs:decimal") == 0) {
                        out->atomic_type = "xs:decimal";
                        /* derive from the VALUE, not the operand
                         * lexical — double carriers may ride a
                         * %.17g binding spelling (Saxon:
                         * xs:decimal(3.141e0) = 3.141) */
                        out->decimal_lex =
                            xpath_number_to_string_xq_typed(d, 0);
                    }
                }
            }
            xpath_result_free_ctx(ctx,v);
            return out;
        }
    }

    /* XSLT 3.0 parenthesized item sequence: each child evaluates to
     * one member (nodeset children contribute their nodes in
     * order). */
    if (op == XPATH_OP_SEQUENCE) {
        /* #2475: built lazily — the first NODESET contributor is
         * adopted as a copy-on-write view of its item array, so an
         * xsl:iterate's `($labels, $label)` appends onto the carried
         * shared array instead of rebuilding it each pass. */
        XPathNodeSet* out = NULL;
        for (size_t i = 0; i < ast->child_count; i++) {
            struct leptris_xpath_result* item =
                evaluate_expr(ctx, ast->children[i]);
            if (!item) {
                if (out) xpath_nodeset_free_ctx(ctx, out);
                return NULL;
            }
            if (item->type == XPATH_RESULT_NODESET &&
                item->value.nodeset_value) {
                XPathNodeSet* is = item->value.nodeset_value;
                if (!out && !is->owns_attributes && !is->owns_namespaces) {
                    /* #2475: copy-on-write adoption of the first
                     * nodeset contributor — shares the heap array (or
                     * copies an inline one); flags and member claims
                     * ride along, `is` keeps its own claim and frees
                     * normally below. The sequence flag asserts a
                     * fact about every member: raw document members
                     * ride in with NO ownership flag (an eager flag
                     * let apply_predicates dispose document-owned
                     * text nodes — hardening C1, nightly 44085294402). */
                    out = xpath_nodeset_deep_copy(is);
                    if (!out) { xpath_result_free(item); return NULL; }
                    out->is_sequence = 1;
                } else {
                    if (!out) {
                        out = xpath_nodeset_new();
                        if (!out) { xpath_result_free(item); return NULL; }
                        out->is_sequence = 1;
                    }
                    /* #2475: the bulk append writes out's item array
                     * — materialize a private array if out shares a
                     * copy-on-write block (the ownership transfer
                     * below extends out's claim to the new members). */
                    if (out->share && !xpath_nodeset_unshare(out)) {
                        xpath_result_free(item);
                        xpath_nodeset_free(out);
                        return NULL;
                    }
                    /* Ownership mix (see seq_out_claim_synthetics):
                     * an owned synthetic contributor joining borrowed
                     * members claims them; a borrowed contributor
                     * joining an owning set has its kinds-8 members
                     * cloned so the set's ownership claim stays whole. */
                    if (is->owns_synthetic_text &&
                        !out->owns_synthetic_text && out->count > 0) {
                        if (!seq_out_claim_synthetics(out)) {
                            xpath_result_free(item);
                            xpath_nodeset_free(out);
                            return NULL;
                        }
                    }
                    int clone_is_synth = out->owns_synthetic_text &&
                                         !is->owns_synthetic_text;
                    if (clone_is_synth) {
                        for (size_t mi = 0; mi < is->count; mi++) {
                            void* mn = is->nodes[mi];
                            if (mn && (int)XPATH_NODE_TYPE(mn) ==
                                          (int)LEPTRIS_NODE_TEXT) {
                                XPathTextNode* st = (XPathTextNode*)mn;
                                const char* sc = st->content;
                                XPathTextNode* cn = synth_text(
                                    sc ? sc : "", sc ? strlen(sc) : 0);
                                if (cn) xpath_nodeset_add(out, cn);
                            } else {
                                xpath_nodeset_add(out, mn);
                            }
                        }
                    } else if (is->count) {
                        size_t base = out->count;
                        if (!xpath_nodeset_reserve(out,
                                                   base + is->count)) {
                            xpath_result_free(item);
                            xpath_nodeset_free(out);
                            return NULL;
                        }
                        memcpy(out->nodes + base, is->nodes,
                               is->count * sizeof(void*));
                        out->count = base + is->count;
                    }
                    /* #720: an item nodeset may OWN synthetic nodes
                     * (attribute/namespace materialized by an axis
                     * eval) — the borrowed pointers dangle once the
                     * item is freed. Transfer ownership to the
                     * sequence (same discipline as XPATH_OP_UNION,
                     * issue #514). #2475: an item copied from a
                     * variable binding can share a copy-on-write item
                     * array — detach before its flags move. */
                    if (is->share) xpath_nodeset_unshare(is);
                    out->owns_attributes |= is->owns_attributes;
                    out->owns_namespaces |= is->owns_namespaces;
                    out->owns_synthetic_text |= is->owns_synthetic_text;
                    is->owns_attributes = 0;
                    is->owns_namespaces = 0;
                    is->owns_synthetic_text = 0;
                }
            } else {
                if (!out) {
                    out = xpath_nodeset_new();
                    if (!out) { xpath_result_free(item); return NULL; }
                    out->is_sequence = 1;
                }
                char* piece =
                    item->type == XPATH_RESULT_NUMBER
                        ? xq_scalar_number_lexical(ctx, item)
                        : xpath_to_string(item);
                if (item->type == XPATH_RESULT_NUMBER) {
                    /* "\x03N" marks numeric members for per-member
                     * type checks (instance of); get_node_text
                     * strips it for string consumers. "F" carries
                     * xs:float members (float32-exact values) so
                     * eq-based functions apply float promotion;
                     * "O" carries xs:double so the fn:avg ladder
                     * promotes float+double to xs:double
                     * (cbcl-avg-008) — it reads as a number
                     * everywhere 'N' does. */
                    size_t pl = piece ? strlen(piece) : 0;
                    char* marked = (char*)malloc(pl + 3);
                    if (marked) {
                        marked[0] = '\x03';
                        marked[1] = (item->atomic_type &&
                                     strcmp(item->atomic_type,
                                            "xs:float") == 0)
                                        ? 'F'
                                    : (item->atomic_type &&
                                       strcmp(item->atomic_type,
                                              "xs:decimal") == 0)
                                        ? 'D'
                                    : (item->atomic_type &&
                                       strcmp(item->atomic_type,
                                              "xs:double") == 0)
                                        ? 'O' : 'N';
                        if (pl) memcpy(marked + 2, piece, pl);
                        marked[2 + pl] = 0;
                        XPathTextNode* tn = synth_text(marked, pl + 2);
                        free(marked);
                        if (tn) seq_out_add_text(out, tn);
                    }
                } else if (item->type == XPATH_RESULT_BOOLEAN) {
                    /* "\x03B" marks boolean members so EBV
                     * round-trips (a false boolean must stay falsy
                     * after subsequence/remove round-trips). */
                    const char* bp =
                        item->value.boolean_value ? "t" : "f";
                    char* marked = (char*)malloc(strlen(bp) + 3);
                    if (marked) {
                        marked[0] = '\x03';
                        marked[1] = 'B';
                        strcpy(marked + 2, bp);
                        XPathTextNode* tn =
                            synth_text(marked, strlen(bp) + 2);
                        free(marked);
                        if (tn) seq_out_add_text(out, tn);
                    }
                } else if (item->type == XPATH_RESULT_STRING) {
                    /* Typed string atoms keep their family mark; a
                     * QName keeps lexical + canonical in a dual
                     * carrier (#2612 slice 30). */
                    char* marked =
                        xpath_marked_scalar_content(ctx, item);
                    if (marked) {
                        XPathTextNode* tn =
                            synth_text(marked, strlen(marked));
                        if (tn) seq_out_add_text(out, tn);
                        free(marked);
                    }
                } else {
                    char fam = (item->type == XPATH_RESULT_STRING &&
                                item->atomic_type)
                        ? xq_atomic_family_mark(item->atomic_type) : 0;
                    if (fam && piece) {
                        /* "\x03<mark>" family tag keeps typed atoms
                         * distinct from the same spelling in other
                         * families (cbcl-distinct-values-002). */
                        size_t pl = strlen(piece);
                        char* marked = (char*)malloc(pl + 3);
                        if (marked) {
                            marked[0] = '\x03';
                            marked[1] = fam;
                            memcpy(marked + 2, piece, pl + 1);
                            XPathTextNode* tn =
                                synth_text(marked, pl + 2);
                            free(marked);
                            if (tn) seq_out_add_text(out, tn);
                        }
                    } else {
                        XPathTextNode* tn =
                            synth_text(piece ? piece : "",
                                       piece ? strlen(piece) : 0);
                        if (tn) seq_out_add_text(out, tn);
                    }
                }
                free(piece);
            }
            xpath_result_free_ctx(ctx,item);
        }
        if (!out) {
            out = xpath_nodeset_new();
            if (!out) return NULL;
            out->is_sequence = 1;
        }
        struct leptris_xpath_result* result =
            xpath_result_new_ctx(ctx, XPATH_RESULT_NODESET);
        if (!result) { xpath_nodeset_free_ctx(ctx,out); return NULL; }
        result->value.nodeset_value = out;
        return result;
    }

    /* Unary negation */
    if (op == XPATH_OP_NEGATION) {
        struct leptris_xpath_result* operand = evaluate_expr(ctx, ast->children[0]);
        if (!operand) return NULL;
        double value = xpath_to_number(operand);
        xpath_result_free_ctx(ctx,operand);

        struct leptris_xpath_result* result = xpath_result_new_ctx(ctx, XPATH_RESULT_NUMBER);
        if (result) result->value.number_value = -value;
        return result;
    }

    /* Binary operators require 2 operands */
    if (ast->child_count < 2) return NULL;

    struct leptris_xpath_result* left = evaluate_expr(ctx, ast->children[0]);
    if (!left) return NULL;

    /* Short-circuit for logical operators */
    if (op == XPATH_OP_AND) {
        if (!xpath_to_boolean(left)) {
            xpath_result_free_ctx(ctx,left);
            struct leptris_xpath_result* result = xpath_result_new_ctx(ctx, XPATH_RESULT_BOOLEAN);
            if (result) result->value.boolean_value = 0;
            return result;
        }
    } else if (op == XPATH_OP_OR) {
        if (xpath_to_boolean(left)) {
            xpath_result_free_ctx(ctx,left);
            struct leptris_xpath_result* result = xpath_result_new_ctx(ctx, XPATH_RESULT_BOOLEAN);
            if (result) result->value.boolean_value = 1;
            return result;
        }
    }

    struct leptris_xpath_result* right = evaluate_expr(ctx, ast->children[1]);
    if (!right) {
        xpath_result_free_ctx(ctx,left);
        return NULL;
    }

    struct leptris_xpath_result* result = NULL;

    /* Arithmetic operators */
    if (op == XPATH_OP_PLUS || op == XPATH_OP_MINUS || op == XPATH_OP_MULTIPLY ||
        op == XPATH_OP_DIV || op == XPATH_OP_MOD || op == XPATH_OP_IDIV) {
        /* dayTimeDuration semantics first (F&O): dur±dur -> dur,
         * dur*num / num*dur -> dur, dur÷dur -> number, dur÷num ->
         * dur; anything else falls to the numeric path as before. */
        {
            const char* ls = (left->type == XPATH_RESULT_STRING)
                                 ? left->value.string_value : NULL;
            const char* rs = (right->type == XPATH_RESULT_STRING)
                                 ? right->value.string_value : NULL;
            double lsec = 0, rsec = 0;
            int ld = ls && leptris_dur_try_seconds(ls, &lsec);
            int rd = rs && leptris_dur_try_seconds(rs, &rsec);
            /* yearMonth family rides the months measure (PnYnM) */
            double lmo = 0, rmo = 0;
            int lmo_ok = !ld && ls &&
                         leptris_dur_try_months(ls, &lmo);
            int rmo_ok = !rd && rs &&
                         leptris_dur_try_months(rs, &rmo);
            if ((lmo_ok || rmo_ok) &&
                (op == XPATH_OP_PLUS || op == XPATH_OP_MINUS ||
                 op == XPATH_OP_MULTIPLY || op == XPATH_OP_DIV)) {
                char mbuf[40];
                struct leptris_xpath_result* mres = NULL;
                if ((op == XPATH_OP_PLUS || op == XPATH_OP_MINUS) &&
                    lmo_ok && rmo_ok) {
                    double v = (op == XPATH_OP_PLUS) ? lmo + rmo
                                                     : lmo - rmo;
                    leptris_dur_format_months(v, mbuf, sizeof mbuf);
                    mres = xpath_result_new_ctx(ctx, XPATH_RESULT_STRING);
                    if (mres)
                        mres->value.string_value =
                            leptris_strdup(mbuf);
                } else if (op == XPATH_OP_MULTIPLY &&
                           (lmo_ok || rmo_ok)) {
                    double m = lmo_ok ? lmo : rmo;
                    double num = lmo_ok ? xpath_to_number(right)
                                        : xpath_to_number(left);
                    /* F&O: fractional months round half-up */
                    leptris_dur_format_months(
                        (double)llrint(m * num), mbuf, sizeof mbuf);
                    mres = xpath_result_new_ctx(ctx, XPATH_RESULT_STRING);
                    if (mres)
                        mres->value.string_value =
                            leptris_strdup(mbuf);
                } else if (op == XPATH_OP_DIV && lmo_ok && rmo_ok) {
                    if (rmo == 0) {
                        xpath_result_free_ctx(ctx,left);
                        xpath_result_free_ctx(ctx,right);
                        snprintf(ctx->error_code, sizeof(ctx->error_code),
                                 "FOAR0001");
                        snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                                 "division by zero");
                        return NULL;
                    }
                    mres = xpath_result_new_ctx(ctx, XPATH_RESULT_NUMBER);
                    if (mres)
                        mres->value.number_value = lmo / rmo;
                } else if (op == XPATH_OP_DIV && lmo_ok) {
                    leptris_dur_format_months(
                        (double)llrint(lmo / xpath_to_number(right)),
                        mbuf, sizeof mbuf);
                    mres = xpath_result_new_ctx(ctx, XPATH_RESULT_STRING);
                    if (mres)
                        mres->value.string_value =
                            leptris_strdup(mbuf);
                }
                if (mres) {
                    xpath_result_free_ctx(ctx,left);
                    xpath_result_free_ctx(ctx,right);
                    return mres;
                }
            }
            /* month shift for date/dateTime lexicals */
            if ((op == XPATH_OP_PLUS || op == XPATH_OP_MINUS) &&
                (lmo_ok != rmo_ok)) {
                if (op == XPATH_OP_MINUS && lmo_ok) {
                    /* duration - date/dateTime is XPTY0004 (K-DateAddYMD-3/4) */
                    xpath_result_free_ctx(ctx,left);
                    xpath_result_free_ctx(ctx,right);
                    snprintf(ctx->error_code, sizeof(ctx->error_code),
                             "XPTY0004");
                    snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                             "duration subtraction from date is not defined");
                    return NULL;
                }
                const char* ds = lmo_ok ? rs : ls;
                double mo = lmo_ok ? lmo : rmo;
                if (ds && ds[0] >= '0' && ds[0] <= '9') {
                    double delta = (op == XPATH_OP_PLUS)
                                       ? mo : -mo;
                    char dbuf[64];
                    if (leptris_dt_shift_months(ds, delta, dbuf,
                                                sizeof dbuf)) {
                        result = xpath_result_new_ctx(ctx,
                            XPATH_RESULT_STRING);
                        if (result)
                            result->value.string_value =
                                leptris_strdup(dbuf);
                        xpath_result_free_ctx(ctx,left);
                        xpath_result_free_ctx(ctx,right);
                        return result;
                    }
                }
            }
            /* op-date family: dateTime/date/time - dateTime/date/time
             * -> a dayTimeDuration (seconds difference of the UTC
             * instants). */
            if (op == XPATH_OP_MINUS && ls && rs) {
                double le = 0, ree = 0;
                int have = 0;
                if (leptris_dt_epoch_seconds(ls, &le) &&
                    leptris_dt_epoch_seconds(rs, &ree)) {
                    have = 1;
                } else if (leptris_time_epoch_seconds(ls, &le) &&
                           leptris_time_epoch_seconds(rs, &ree)) {
                    have = 1;
                }
                if (have) {
                    char dbuf[64];
                    leptris_dur_format_precise(le - ree, dbuf,
                                               sizeof dbuf);
                    result = xpath_result_new_ctx(ctx,
                        XPATH_RESULT_STRING);
                    if (result) {
                        result->value.string_value =
                            leptris_strdup(dbuf);
                        result->atomic_type = "xs:dayTimeDuration";
                    }
                    xpath_result_free_ctx(ctx,left);
                    xpath_result_free_ctx(ctx,right);
                    return result;
                }
            }
            if (ld || rd) {
                double num = ld ? xpath_to_number(right)
                                : xpath_to_number(left);
                double dursec = ld ? lsec : rsec;
                char buf[64];
                /* op-date family: date/time/dateTime +- duration */
                if ((op == XPATH_OP_PLUS || op == XPATH_OP_MINUS) &&
                    (ld != rd)) {
                    if (op == XPATH_OP_MINUS && ld) {
                        xpath_result_free_ctx(ctx,left);
                        xpath_result_free_ctx(ctx,right);
                        snprintf(ctx->error_code, sizeof(ctx->error_code),
                                 "XPTY0004");
                        snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                                 "duration subtraction from date is not defined");
                        return NULL;
                    }
                    const char* ds = ld ? rs : ls;
                    double dsec = ld ? lsec : rsec;
                    if (ds && ds[0] >= '0' && ds[0] <= '9') {
                        double delta = (op == XPATH_OP_PLUS)
                                           ? dsec : -dsec;
                        char dbuf[64];
                        if (leptris_dt_shift(ds, delta, dbuf,
                                             sizeof dbuf)) {
                            result = xpath_result_new_ctx(ctx,
                                XPATH_RESULT_STRING);
                            if (result)
                                result->value.string_value =
                                    leptris_strdup(dbuf);
                            xpath_result_free_ctx(ctx,left);
                            xpath_result_free_ctx(ctx,right);
                            return result;
                        }
                    }
                }
                if ((op == XPATH_OP_PLUS || op == XPATH_OP_MINUS) &&
                    ld && rd) {
                    double v = (op == XPATH_OP_PLUS) ? lsec + rsec
                                                     : lsec - rsec;
                    /* F&O range: beyond the seconds range is a
                     * dynamic error (FODT0002), not a wild format. */
                    if (!isfinite(v) || fabs(v) > 8.0e22)
                        return NULL;   /* FODT0002 range error */
                    if (v == 0) v = 0;   /* 0 * huge: PT0S, no sign */
                    leptris_dur_format(v, buf, sizeof buf);
                    result = xpath_result_new_ctx(ctx, XPATH_RESULT_STRING);
                    if (result)
                        result->value.string_value = leptris_strdup(buf);
                    xpath_result_free_ctx(ctx,left);
                    xpath_result_free_ctx(ctx,right);
                    return result;
                }
                if (op == XPATH_OP_MULTIPLY) {
                    if (!isfinite(dursec * num) ||
                        fabs(dursec * num) > 8.0e22)
                        return NULL;   /* FODT0002 */
                    if (dursec * num == 0) num = 0, dursec = 0;
                    leptris_dur_format(dursec * num, buf, sizeof buf);
                    result = xpath_result_new_ctx(ctx, XPATH_RESULT_STRING);
                    if (result)
                        result->value.string_value = leptris_strdup(buf);
                    xpath_result_free_ctx(ctx,left);
                    xpath_result_free_ctx(ctx,right);
                    return result;
                }
                if (op == XPATH_OP_DIV && ld && rd) {
                    result = xpath_result_new_ctx(ctx, XPATH_RESULT_NUMBER);
                    if (result) result->value.number_value = lsec / rsec;
                    xpath_result_free_ctx(ctx,left);
                    xpath_result_free_ctx(ctx,right);
                    return result;
                }
                if (op == XPATH_OP_DIV && ld) {
                    if (!isfinite(dursec / num) ||
                        fabs(dursec / num) > 8.0e22)
                        return NULL;   /* FODT0002 */
                    if (dursec / num == 0) dursec = 0, num = 1;
                    leptris_dur_format(dursec / num, buf, sizeof buf);
                    result = xpath_result_new_ctx(ctx, XPATH_RESULT_STRING);
                    if (result)
                        result->value.string_value = leptris_strdup(buf);
                    xpath_result_free_ctx(ctx,left);
                    xpath_result_free_ctx(ctx,right);
                    return result;
                }
            }
        }
        /* Arrays/maps are function items: arithmetic on them raises
         * XPTY0004 (for-member-010) instead of a silent NaN. */
        if (op_operand_is_agg(left) || op_operand_is_agg(right)) {
            snprintf(ctx->error_code, sizeof(ctx->error_code),
                     "XPTY0004");
            snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                     "arithmetic operand must be numeric");
            xpath_result_free_ctx(ctx, left);
            xpath_result_free_ctx(ctx, right);
            return NULL;
        }
        double lval = xpath_to_number(left);
        double rval = xpath_to_number(right);
        /* #2183 (XQuery arithmetic, assert012): an INTEGER- or
         * DECIMAL-typed zero divisor raises FOAR0001 — xs:double
         * keeps INF/NaN and the XPath 1.0 lanes keep 1 div 0 = INF.
         * Only the XQuery spelling runs this rule; the typed
         * channels are the ctor results (is_int) and the
         * atomic_type label. idiv is FOAR0001 for every numeric
         * type (F&O 6.2.4). */
        if (rval == 0.0 &&
            (op == XPATH_OP_IDIV ||
             (ctx->xquery_spelling &&
              (op == XPATH_OP_DIV || op == XPATH_OP_MOD ||
               op == XPATH_OP_IDIV) &&
              right->type == XPATH_RESULT_NUMBER &&
              (right->is_int ||
               (right->atomic_type &&
                (strcmp(right->atomic_type, "xs:integer") == 0 ||
                 strcmp(right->atomic_type, "xs:decimal") == 0)))))) {
            snprintf(ctx->error_code, sizeof(ctx->error_code),
                     "FOAR0001");
            snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                     "division by zero");
            xpath_result_free_ctx(ctx,left);
            xpath_result_free_ctx(ctx,right);
            return NULL;
        }
        result = xpath_result_new_ctx(ctx, XPATH_RESULT_NUMBER);
        if (result) {
            switch (op) {
                case XPATH_OP_PLUS: result->value.number_value = lval + rval; break;
                case XPATH_OP_MINUS: result->value.number_value = lval - rval; break;
                case XPATH_OP_MULTIPLY: result->value.number_value = lval * rval; break;
                case XPATH_OP_DIV: result->value.number_value = lval / rval; break;
                case XPATH_OP_MOD: result->value.number_value = fmod(lval, rval); break;
                case XPATH_OP_IDIV: result->value.number_value =
                  (rval == 0) ? 0 : (double)((long long)lval / (long long)rval); break;
                default: break;
            }
        }
    }
    /* Comparison operators */
    else if (op >= XPATH_OP_EQUAL && op <= XPATH_OP_GREATER_EQUAL) {
        result = xpath_result_new_ctx(ctx, XPATH_RESULT_BOOLEAN);
        if (result) {
            /* XPath 1.0 spec Section 3.4:
             * - If both are strings: string comparison for = and !=
             * - If one is nodeset: compare nodeset string-values
             * - Otherwise: numeric comparison
             */
            int is_equality_op = (op == XPATH_OP_EQUAL || op == XPATH_OP_NOT_EQUAL);

            /* Duration + ISO-calendar comparisons (F&O value
             * semantics), via xq_temporal_lex_cmp: dayTime by
             * seconds, yearMonth/plain by months, zero-duration
             * cross-forms equal (PT0S eq P0M), mixed nonzero
             * families never equal; ISO calendar lexicals compare
             * chronologically. The same rules serve the
             * nodeset-vs-typed-temporal branch below (#2154 — the
             * assertion-facet $value channel). */
            if (left->type == XPATH_RESULT_STRING &&
                right->type == XPATH_RESULT_STRING) {
                int tv = xq_temporal_lex_cmp(
                    op, left->value.string_value,
                    right->value.string_value);
                if (tv >= 0) {
                    result->value.boolean_value = (tv == 1);
                    xpath_result_free_ctx(ctx,left);
                    xpath_result_free_ctx(ctx,right);
                    return result;
                }
            }

            /* Handle nodeset comparisons (§3.4): a nodeset NEVER
             * collapses to its first node — nodeset op nodeset is
             * ANY-PAIR, nodeset op scalar is ANY-NODE. The old
             * to_string shortcut compared first nodes only and broke
             * the distinct-values idiom
             * @name = preceding::G/@name (bug-5-, VM path is the
             * twin in vm.c's comparison op). */
            if (left->type == XPATH_RESULT_NODESET ||
                right->type == XPATH_RESULT_NODESET) {
                int negate = (op == XPATH_OP_NOT_EQUAL);
                int ns_is_left = (left->type == XPATH_RESULT_NODESET);
                struct leptris_xpath_result* other =
                    ns_is_left ? right : left;
                XPathNodeSet* ns = ns_is_left
                                       ? left->value.nodeset_value
                                       : right->value.nodeset_value;
                int matches = 0;

                if (other->type == XPATH_RESULT_BOOLEAN &&
                    (is_equality_op || !ctx->xquery_spelling)) {
                    /* boolean vs nodeset: boolean() both sides
                     * (XPath 1.0 §3.4 applies this to every
                     * comparison operator, relational included). */
                    int lb = xpath_to_boolean(left);
                    int rb = xpath_to_boolean(right);
                    int cmp = (lb < rb) ? -1 : (lb > rb) ? 1 : 0;
                    result->value.boolean_value = op_cmp_bool(op, cmp);
                } else if (other->type == XPATH_RESULT_NODESET) {
                    /* nodeset vs nodeset: any-pair. Operand ORDER is
                     * part of the semantics for relational ops
                     * (#965): a runs the LEFT nodeset, b the RIGHT,
                     * whatever side `ns` came from. */
                    XPathNodeSet* on = other->value.nodeset_value;
                    XPathNodeSet* lns = ns_is_left ? ns : on;
                    XPathNodeSet* rns = ns_is_left ? on : ns;
                    for (size_t i = 0; !matches && lns && i < lns->count; i++) {
                        /* #2463: the relational arms only READ the
                         * value, so a node that already holds a
                         * NUL-terminated string-value is used in
                         * place — no strdup + free per member per
                         * comparison (the equality arms keep their
                         * marker-aware raw-text form). */
                        char* a_owned = NULL;
                        const char* a;
                        if (is_equality_op) {
                            a = a_owned = op_node_raw_text(lns->nodes[i]);
                        } else if (lns->nodes[i] &&
                                   XPATH_NODE_TYPE(lns->nodes[i]) ==
                                       LEPTRIS_NODE_TEXT) {
                            /* Relational arm: keep the raw \x03
                             * type marker so a typed numeric
                             * sequence item (`1 to 10`) is told
                             * apart from an untyped node value
                             * before choosing numeric vs string
                             * comparison. */
                            a = a_owned = op_node_raw_text(lns->nodes[i]);
                        } else {
                            a = xpath_node_text_borrowed(lns->nodes[i]);
                            if (!a) a = a_owned = get_node_text(lns->nodes[i]);
                        }
                        if (!a) continue;
                        for (size_t j = 0; !matches && rns && j < rns->count; j++) {
                            char* b_owned = NULL;
                            const char* b;
                            if (is_equality_op) {
                                b = b_owned = op_node_raw_text(rns->nodes[j]);
                            } else if (rns->nodes[j] &&
                                       XPATH_NODE_TYPE(rns->nodes[j]) ==
                                           LEPTRIS_NODE_TEXT) {
                                b = b_owned = op_node_raw_text(rns->nodes[j]);
                            } else {
                                b = xpath_node_text_borrowed(rns->nodes[j]);
                                if (!b) b = b_owned = get_node_text(rns->nodes[j]);
                            }
                            if (!b) continue;
                            if (is_equality_op) {
                                /* marker-aware: typed numeric
                                 * items (distinct-values output,
                                 * ctor spreads) compare under F&O
                                 * promotion, not lexically */
                                int eq = leptris_atom_seq_eq_n(a, b, 0);
                                int num40_decided = 0;
                                if (ctx->xpath40) {
                                    int c40 = op_num40_cmp2(a, b);
                                    if (c40 != -3) {
                                        eq = (c40 == 0);
                                        num40_decided = 1;
                                    }
                                }
                                if (!num40_decided && !eq && a[0] != '\x03' &&
                                    b[0] == '\x03' &&
                                    strchr("NFDO", b[1])) {
                                    /* a node's atomized value is
                                     * untypedAtomic — vs a typed
                                     * numeric item the general
                                     * comparison runs NUMERICALLY
                                     * (assert006: `. = (1 to 10,
                                     * 20, 30)`); the plain side is
                                     * a node, the marked side a
                                     * typed carrier */
                                    char* ea = NULL;
                                    char* eb = NULL;
                                    double da = strtod(a, &ea);
                                    double db = strtod(b + 2, &eb);
                                    if (ea && *ea == 0 && ea != a &&
                                        eb && *eb == 0 && eb != b + 2)
                                        eq = (da == db);
                                }
                                if (!num40_decided && !eq && a[0] == '\x03' &&
                                    strchr("NFDO", a[1]) &&
                                    b[0] != '\x03') {
                                    /* Symmetric case: a typed numeric
                                     * carrier on the LEFT vs a plain
                                     * node atom (untypedAtomic) —
                                     * e.g. the single-atom filter
                                     * focus `1[. = <_>1</_>]`. */
                                    char* ea = NULL;
                                    char* eb = NULL;
                                    double da = strtod(a + 2, &ea);
                                    double db = strtod(b, &eb);
                                    if (ea && *ea == 0 && ea != a + 2 &&
                                        eb && *eb == 0 && eb != b)
                                        eq = (da == db);
                                }
                                matches = negate ? !eq : eq;
                            } else {
                                int a_marked = (a[0] == '\x03');
                                int b_marked = (b[0] == '\x03');
                                if (ctx->xquery_spelling &&
                                    !ctx->assert_data_model &&
                                    !a_marked && !b_marked) {
                                    /* XQuery general comparison: two
                                     * untypedAtomic node values are
                                     * cast to xs:string and compared
                                     * as strings (codepoint). XSD 1.1
                                     * assertion evaluation keeps the
                                     * numeric relational coercion: the
                                     * suite's typed values are numbers
                                     * (ns2's xs:positiveInteger chain
                                     * 2 < 4 < 6 < 8 < 10 — the string
                                     * cast would read "8" < "10" as
                                     * false) and the assertion data
                                     * model has no untypedAtomic cast
                                     * rule of its own. */
                                    int cmp = strcmp(a, b);
                                    matches = op == XPATH_OP_LESS
                                                  ? cmp < 0
                                        : op == XPATH_OP_LESS_EQUAL
                                                  ? cmp <= 0
                                        : op == XPATH_OP_GREATER
                                                  ? cmp > 0
                                                  : cmp >= 0;
                                } else {
                                    int num40_done = 0;
                                    if (ctx->xpath40) {
                                        int c40 = op_num40_cmp2(a, b);
                                        if (c40 != -3) {
                                            matches = (c40 != -2) &&
                                                      op_cmp_bool(op, c40);
                                            num40_done = 1;
                                        }
                                    }
                                    if (!num40_done)
                                        matches = op_relational_cmp(
                                            op,
                                            atof(a_marked ? a + 2 : a),
                                            atof(b_marked ? b + 2 : b));
                                }
                            }
                            LEPTRIS_FREE(b_owned);
                        }
                        LEPTRIS_FREE(a_owned);
                    }
                    result->value.boolean_value = matches;
                } else if (ctx->xpath40 &&
                           other->type == XPATH_RESULT_NUMBER) {
                    /* XPath 4.0 general comparison of untyped node
                     * values / numeric carriers against a numeric
                     * scalar: untyped casts to the scalar's primitive
                     * type (§4.11.2) and mixed decimal/floating pairs
                     * compare exactly (§4.11.1). */
                    double sd = other->value.number_value;
                    char sk = 'D';
                    if (other->atomic_type &&
                        strcmp(other->atomic_type, "xs:double") == 0)
                        sk = 'O';
                    else if (other->atomic_type &&
                             strcmp(other->atomic_type, "xs:float") == 0)
                        sk = 'F';
                    const char* slex = other->decimal_lex;
                    char* scalar_str = NULL;
                    for (size_t i = 0; !matches && ns && i < ns->count; i++) {
                        char* a_owned = op_node_raw_text(ns->nodes[i]);
                        if (!a_owned) continue;
                        int c = op_num40_vs_scalar(a_owned, sd, slex, sk);
                        if (c == -3) {
                            /* non-numeric typed carrier: keep the old
                             * string (equality) / numeric fallback */
                            if (is_equality_op) {
                                if (!scalar_str)
                                    scalar_str = xpath_to_string(other);
                                if (scalar_str) {
                                    int eq =
                                        (strcmp(a_owned, scalar_str) == 0);
                                    matches = negate ? !eq : eq;
                                }
                            } else {
                                double nv = atof(a_owned[0] == '\x03'
                                                     ? a_owned + 2 : a_owned);
                                matches = ns_is_left
                                    ? op_relational_cmp(op, nv, sd)
                                    : op_relational_cmp(op, sd, nv);
                            }
                        } else if (c == -2) {
                            matches = (op == XPATH_OP_NOT_EQUAL);
                        } else {
                            int cc = ns_is_left ? c : -c;
                            matches = op_cmp_bool(op, cc);
                        }
                        LEPTRIS_FREE(a_owned);
                    }
                    if (scalar_str) LEPTRIS_FREE(scalar_str);
                    result->value.boolean_value = matches;
                } else if (is_equality_op) {
                    /* nodeset vs scalar: any-node string compare.
                     * QName scalars compare by their canonical
                     * expanded name (decimal_lex). */
                    char* scalar =
                        (other->type == XPATH_RESULT_STRING &&
                         other->decimal_lex)
                            ? leptris_strdup(other->decimal_lex)
                            : xpath_to_string(other);
                    for (size_t i = 0; !matches && ns && scalar &&
                             i < ns->count; i++) {
                        /* #2463: strcmp only reads — borrow when the
                         * node already holds its string-value. */
                        void* nd = ns->nodes[i];
                        const char* a = xpath_node_text_borrowed(nd);
                        char* a_owned = NULL;
                        if (nd &&
                            (int)XPATH_NODE_TYPE(nd) ==
                                (int)LEPTRIS_NODE_TEXT) {
                            /* dual QName carrier: compare the canonical
                             * expanded name against a QName scalar */
                            const char* mc =
                                ((XPathTextNode*)nd)->content;
                            if (mc && mc[0] == '\x03' && mc[1] == 'Z') {
                                const char* sep = strchr(mc + 2, '\x1A');
                                a = sep ? sep + 1 : mc + 2;
                            }
                        }
                        if (!a) a = a_owned = get_node_text(nd);
                        if (!a) continue;
                        matches = negate ? (strcmp(a, scalar) != 0)
                                         : (strcmp(a, scalar) == 0);
                        LEPTRIS_FREE(a_owned);
                    }
                    if (scalar) LEPTRIS_FREE(scalar);
                    result->value.boolean_value = matches;
                } else if (!is_equality_op && other->atomic_type &&
                           (xq_atomic_family_mark(other->atomic_type) ==
                                'E' ||
                            xq_atomic_family_mark(other->atomic_type) ==
                                'T' ||
                            xq_atomic_family_mark(other->atomic_type) ==
                                't' ||
                            xq_atomic_family_mark(other->atomic_type) ==
                                'd')) {
                    /* nodeset vs typed temporal scalar: each node's
                     * lexical compares in the temporal VALUE space
                     * (#2154 — the assertion-facet $value binding;
                     * the numeric coercion NaN'd every date
                     * assertion). Operand order matters (#965). */
                    char* scalar = xpath_to_string(other);
                    for (size_t i = 0; !matches && ns && scalar &&
                             i < ns->count; i++) {
                        char* a = get_node_text(ns->nodes[i]);
                        if (!a) continue;
                        /* operand order (#965): a nodeset on the
                         * RIGHT compares scalar op node-value */
                        int tv = ns_is_left
                            ? xq_temporal_lex_cmp(op, a, scalar)
                            : xq_temporal_lex_cmp(op, scalar, a);
                        if (tv >= 0) {
                            matches = (tv == 1);
                        } else {
                            double nv = atof(a);
                            matches = ns_is_left
                                ? op_relational_cmp(op, nv,
                                                    atof(scalar))
                                : op_relational_cmp(op, atof(scalar),
                                                    nv);
                        }
                        LEPTRIS_FREE(a);
                    }
                    if (scalar) LEPTRIS_FREE(scalar);
                    result->value.boolean_value = matches;
                } else if (!is_equality_op && ctx->xquery_spelling &&
                           !ctx->assert_data_model &&
                           other->type == XPATH_RESULT_STRING &&
                           (!other->atomic_type ||
                            strcmp(other->atomic_type, "xs:string") == 0 ||
                            strcmp(other->atomic_type,
                                   "xs:untypedAtomic") == 0)) {
                    /* XQuery general comparison: a node atomizes to
                     * xs:untypedAtomic, and against an xs:string
                     * operand the untyped value is cast to xs:string
                     * — both sides compare as strings under the
                     * codepoint collation. The numeric coercion
                     * below is the XPath 1.0 rule (and is kept for
                     * the XPath 1.0 spelling). */
                    char* scalar = xpath_to_string(other);
                    for (size_t i = 0; !matches && ns && scalar &&
                             i < ns->count; i++) {
                        const char* a = xpath_node_text_borrowed(ns->nodes[i]);
                        char* a_owned = NULL;
                        if (!a) a = a_owned = get_node_text(ns->nodes[i]);
                        if (!a) continue;
                        int cmp = strcmp(a, scalar);
                        if (ns_is_left) {
                            matches = op == XPATH_OP_LESS ? cmp < 0
                                : op == XPATH_OP_LESS_EQUAL ? cmp <= 0
                                : op == XPATH_OP_GREATER ? cmp > 0
                                : cmp >= 0;
                        } else {
                            matches = op == XPATH_OP_LESS ? cmp > 0
                                : op == XPATH_OP_LESS_EQUAL ? cmp >= 0
                                : op == XPATH_OP_GREATER ? cmp < 0
                                : cmp <= 0;
                        }
                        LEPTRIS_FREE(a_owned);
                    }
                    if (scalar) LEPTRIS_FREE(scalar);
                    result->value.boolean_value = matches;
                } else {
                    /* nodeset vs scalar: any-node numeric compare.
                     * Operand order matters (#965): a nodeset on the
                     * RIGHT means scalar op node-value, not the
                     * reverse. */
                    double scalar = xpath_to_number(other);
                    for (size_t i = 0; !matches && ns && i < ns->count; i++) {
                        /* #2463: atof only reads — the attribute node's
                         * own NUL-terminated value is parsed in place
                         * instead of through a strdup + free (the
                         * hottest allocation on the predicate-fan row). */
                        const char* a = xpath_node_text_borrowed(ns->nodes[i]);
                        char* a_owned = NULL;
                        if (!a) a = a_owned = get_node_text(ns->nodes[i]);
                        if (!a) continue;
                        double nv = atof(a);
                        matches = ns_is_left
                            ? op_relational_cmp(op, nv, scalar)
                            : op_relational_cmp(op, scalar, nv);
                        LEPTRIS_FREE(a_owned);
                    }
                    result->value.boolean_value = matches;
                }
            }
            /* XPath 4.0: xs:QName only compares with xs:QName; an
             * xs:QName against a numeric/anyURI/other-type operand
             * raises XPTY0004 (K-QNameEQ-5/6).  Two QNames fall
             * through to the canonical-expanded string comparison
             * below (QName ordering is defined in 4.0). */
            else if (ctx->xpath40 &&
                     (op40_is_qname_result(left) ||
                      op40_is_qname_result(right)) &&
                     !(op40_is_qname_result(left) &&
                       op40_is_qname_result(right))) {
                snprintf(ctx->error_code, sizeof(ctx->error_code),
                         "XPTY0004");
                snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                         "xs:QName is only comparable with xs:QName");
                xpath_result_free_ctx(ctx, left);
                xpath_result_free_ctx(ctx, right);
                if (result) xpath_result_free_ctx(ctx, result);
                return NULL;
            }
            /* XPath 1.0 §3.4: if at least one scalar operand is a
             * boolean, both operands convert with boolean() and the
             * booleans are compared (false < true). The numeric
             * fallback read `true() = 'true'` as 1 = NaN (arrolio
             * t1p: `$isNoteOrFnExist = 'true'`). */
            else if ((left->type == XPATH_RESULT_BOOLEAN ||
                      right->type == XPATH_RESULT_BOOLEAN) &&
                     (!ctx->xquery_spelling ||
                      (is_equality_op &&
                       ((left->type == XPATH_RESULT_BOOLEAN &&
                         right->type == XPATH_RESULT_STRING &&
                         right->atomic_type &&
                         strcmp(right->atomic_type, "xs:boolean") == 0) ||
                        (right->type == XPATH_RESULT_BOOLEAN &&
                         left->type == XPATH_RESULT_STRING &&
                         left->atomic_type &&
                         strcmp(left->atomic_type, "xs:boolean") == 0))))) {
                int lb, rb;
                if (ctx->xquery_spelling) {
                    /* XQuery value comparison of a boolean with a
                     * typed xs:boolean string (map:get of a stored
                     * boolean value, #2612 slice 30). */
                    int is_lbool = left->type == XPATH_RESULT_BOOLEAN;
                    const struct leptris_xpath_result* bside =
                        is_lbool ? left : right;
                    const struct leptris_xpath_result* sside =
                        is_lbool ? right : left;
                    int sv = sside->value.string_value &&
                             (strcmp(sside->value.string_value, "true") == 0 ||
                              strcmp(sside->value.string_value, "1") == 0);
                    int bv = xpath_to_boolean(
                        (struct leptris_xpath_result*)bside);
                    lb = is_lbool ? bv : sv;
                    rb = is_lbool ? sv : bv;
                } else {
                    lb = xpath_to_boolean(left);
                    rb = xpath_to_boolean(right);
                }
                int cmp = (lb < rb) ? -1 : (lb > rb) ? 1 : 0;
                result->value.boolean_value = op_cmp_bool(op, cmp);
            }
            /* String comparison when both are strings: always for
             * the equality operators; in XQuery 3.0 also for the
             * relational ones (codepoint-collation value
             * comparisons — XPath 1.0 numeric-coerces them). */
            else if ((is_equality_op || ctx->xquery_spelling) &&
                     left->type == XPATH_RESULT_STRING &&
                     right->type == XPATH_RESULT_STRING) {
                /* xs:hexBinary / xs:base64Binary value comparison
                 * (PR2168): compare by decoded octets, cross-family
                 * allowed; a binary value compared with a non-binary
                 * string is a type error (hexBinary-lt-26). */
                int lbk = xp40_binary_kind(left);
                int rbk = xp40_binary_kind(right);
                if (lbk || rbk) {
                    /* General comparison: an xs:untypedAtomic operand
                     * casts to the binary type of the other operand
                     * (hexBinary-lt-24/gt-24); any other non-binary
                     * string comparison is a type error
                     * (hexBinary-lt-26). */
                    int lu = left->type == XPATH_RESULT_STRING &&
                             left->atomic_type &&
                             strcmp(left->atomic_type,
                                    "xs:untypedAtomic") == 0;
                    int ru = right->type == XPATH_RESULT_STRING &&
                             right->atomic_type &&
                             strcmp(right->atomic_type,
                                    "xs:untypedAtomic") == 0;
                    int lfam = lbk ? lbk : ((rbk && lu) ? rbk : 0);
                    int rfam = rbk ? rbk : ((lbk && ru) ? lbk : 0);
                    if (!lfam || !rfam) {
                        snprintf(ctx->error_code,
                                 sizeof(ctx->error_code), "XPTY0004");
                        snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                                 "binary value compared with xs:string");
                        xpath_result_free_ctx(ctx, left);
                        xpath_result_free_ctx(ctx, right);
                        if (result) xpath_result_free_ctx(ctx, result);
                        return NULL;
                    }
                    int bcmp = xpath_binary_compare(
                        lfam == 2,
                        left->value.string_value
                            ? left->value.string_value : "",
                        rfam == 2,
                        right->value.string_value
                            ? right->value.string_value : "");
                    if (bcmp != -2) {
                        switch (op) {
                            case XPATH_OP_EQUAL:
                                result->value.boolean_value = (bcmp == 0);
                                break;
                            case XPATH_OP_NOT_EQUAL:
                                result->value.boolean_value = (bcmp != 0);
                                break;
                            case XPATH_OP_LESS:
                                result->value.boolean_value = (bcmp < 0);
                                break;
                            case XPATH_OP_LESS_EQUAL:
                                result->value.boolean_value = (bcmp <= 0);
                                break;
                            case XPATH_OP_GREATER:
                                result->value.boolean_value = (bcmp > 0);
                                break;
                            default:
                                result->value.boolean_value = (bcmp >= 0);
                                break;
                        }
                        xpath_result_free_ctx(ctx, left);
                        xpath_result_free_ctx(ctx, right);
                        return result;
                    }
                }
                /* Canonical comparison lexical: QName atoms keep the
                 * lexical in string_value (the F&O string value) and
                 * the resolved "{uri}local" expanded name in
                 * decimal_lex — eq compares the expanded form so
                 * prefixes bound to one URI match (XSD 1.1 CTA
                 * `resolve-QName(@kind,.) = xs:QName('xs:int')`). */
                char* lstr = left->decimal_lex
                                 ? leptris_strdup(left->decimal_lex)
                                 : xpath_to_string(left);
                char* rstr = right->decimal_lex
                                 ? leptris_strdup(right->decimal_lex)
                                 : xpath_to_string(right);
                const char* ls = lstr ? lstr : "";
                const char* rs = rstr ? rstr : "";
                int cmp = strcmp(ls, rs);

                switch (op) {
                    case XPATH_OP_EQUAL: result->value.boolean_value = (cmp == 0); break;
                    case XPATH_OP_NOT_EQUAL: result->value.boolean_value = (cmp != 0); break;
                    default:
                        /* XQuery 3.0: lt/le/gt/ge on two xs:string
                         * operands is a value comparison under the
                         * codepoint collation — the XPath 1.0 numeric
                         * coercion makes numeric-looking strings
                         * compare as number equality (collation-key
                         * hex ordering rides this path). */
                        if (ctx->xquery_spelling) {
                            result->value.boolean_value =
                                op == XPATH_OP_LESS ? cmp < 0
                                : op == XPATH_OP_LESS_EQUAL ? cmp <= 0
                                : op == XPATH_OP_GREATER ? cmp > 0
                                : cmp >= 0;
                        }
                        break;
                }

                if (lstr) LEPTRIS_FREE(lstr);
                if (rstr) LEPTRIS_FREE(rstr);
            }
            /* Numeric comparison (all relational ops and mixed types) */
            else {
                double lval = xpath_to_number(left);
                double rval = xpath_to_number(right);
                /* XPath 4.0 (XQuery spelling) value comparisons are
                 * transitive: a double/float operand is converted to
                 * a decimal without loss of precision instead of the
                 * decimal being converted to xs:double — 3.1 = 3.1e0
                 * is false because 3.1e0's exact value is
                 * 3.1000000000000000888... (§3.4, §4.11.1). Only the
                 * mixed decimal/integer vs double/float pairs change;
                 * same-kind pairs keep the branches below. */
                if (ctx->xpath40 &&
                    left->type == XPATH_RESULT_NUMBER &&
                    right->type == XPATH_RESULT_NUMBER) {
                    char lk = 'D', rk = 'D';
                    if (left->atomic_type &&
                        strcmp(left->atomic_type, "xs:double") == 0) lk = 'O';
                    else if (left->atomic_type &&
                             strcmp(left->atomic_type, "xs:float") == 0) lk = 'F';
                    if (right->atomic_type &&
                        strcmp(right->atomic_type, "xs:double") == 0) rk = 'O';
                    else if (right->atomic_type &&
                             strcmp(right->atomic_type, "xs:float") == 0) rk = 'F';
                    if ((lk == 'D') != (rk == 'D')) {
                        int c = xpath_num40_cmp(lval, left->decimal_lex, lk,
                                                rval, right->decimal_lex, rk);
                        int bv;
                        if (c == -2) {
                            /* NaN: eq/lt/gt/le/ge false, ne true. */
                            bv = (op == XPATH_OP_NOT_EQUAL);
                        } else {
                            switch (op) {
                                case XPATH_OP_EQUAL: bv = (c == 0); break;
                                case XPATH_OP_NOT_EQUAL: bv = (c != 0); break;
                                case XPATH_OP_LESS: bv = (c < 0); break;
                                case XPATH_OP_LESS_EQUAL: bv = (c <= 0); break;
                                case XPATH_OP_GREATER: bv = (c > 0); break;
                                case XPATH_OP_GREATER_EQUAL: bv = (c >= 0); break;
                                default: bv = 0; break;
                            }
                        }
                        result->value.boolean_value = bv;
                        xpath_result_free_ctx(ctx, left);
                        xpath_result_free_ctx(ctx, right);
                        return result;
                    }
                }
                /* F&O 3.0 numeric type promotion on value
                 * comparisons: decimal-vs-decimal compares exactly;
                 * decimal-vs-float converts both to float; every
                 * pair involving double compares as double (the
                 * float is promoted UP — Bugzilla 5183). */
                if (left->type == XPATH_RESULT_NUMBER &&
                    right->type == XPATH_RESULT_NUMBER &&
                    lval == lval && rval == rval &&
                    (left->decimal_lex || right->decimal_lex)) {
                    int c;
                    if (left->decimal_lex && right->decimal_lex) {
                        c = xq_dec_str_cmp(left->decimal_lex,
                                           right->decimal_lex);
                    } else {
                        double a = lval, b = rval;
                        int lfl = left->atomic_type && strcmp(left->atomic_type, "xs:float") == 0;
                        int rfl = right->atomic_type && strcmp(right->atomic_type, "xs:float") == 0;
                        if ((lfl && right->decimal_lex) ||
                            (rfl && left->decimal_lex)) {
                            a = (double)(float)a;
                            b = (double)(float)b;
                        }
                        c = a < b ? -1 : a > b ? 1 : 0;
                    }
                    switch (op) {
                        case XPATH_OP_EQUAL:
                            result->value.boolean_value = (c == 0); break;
                        case XPATH_OP_NOT_EQUAL:
                            result->value.boolean_value = (c != 0); break;
                        case XPATH_OP_LESS:
                            result->value.boolean_value = (c < 0); break;
                        case XPATH_OP_LESS_EQUAL:
                            result->value.boolean_value = (c <= 0); break;
                        case XPATH_OP_GREATER:
                            result->value.boolean_value = (c > 0); break;
                        case XPATH_OP_GREATER_EQUAL:
                            result->value.boolean_value = (c >= 0); break;
                        default: break;
                    }
                    xpath_result_free_ctx(ctx,left);
                    xpath_result_free_ctx(ctx,right);
                    return result;
                }
                switch (op) {
                    case XPATH_OP_EQUAL: result->value.boolean_value = (lval == rval); break;
                    case XPATH_OP_NOT_EQUAL: result->value.boolean_value = (lval != rval); break;
                    case XPATH_OP_LESS: result->value.boolean_value = (lval < rval); break;
                    case XPATH_OP_LESS_EQUAL: result->value.boolean_value = (lval <= rval); break;
                    case XPATH_OP_GREATER: result->value.boolean_value = (lval > rval); break;
                    case XPATH_OP_GREATER_EQUAL: result->value.boolean_value = (lval >= rval); break;
                    default: break;
                }
            }
        }
    }
    /* Logical operators */
    else if (op == XPATH_OP_AND || op == XPATH_OP_OR) {
        int lbool = xpath_to_boolean(left);
        int rbool = xpath_to_boolean(right);
        result = xpath_result_new_ctx(ctx, XPATH_RESULT_BOOLEAN);
        if (result) {
            result->value.boolean_value = (op == XPATH_OP_AND) ? (lbool && rbool) : (lbool || rbool);
        }
    }
    /* Node comparisons: `is` / `is-not`, `<<` / `>>` and the XPath 4.0
     * precedes / follows synonyms apply to the FIRST node of each
     * operand. The operands must be nodes or the empty sequence: an
     * empty operand yields the EMPTY SEQUENCE; a non-node operand is a
     * type error (XPTY0004). Document order rides the shared rank
     * machinery through a two-node sort. */
    else if (op == XPATH_OP_IS || op == XPATH_OP_NODE_BEFORE ||
             op == XPATH_OP_NODE_AFTER || op == XPATH_OP_IS_NOT ||
             op == XPATH_OP_PRECEDES_OR_IS || op == XPATH_OP_FOLLOWS_OR_IS) {
        int le = (left->type == XPATH_RESULT_NODESET)
                     ? xp40_result_is_empty(left)
                     : 0;
        int re = (right->type == XPATH_RESULT_NODESET)
                     ? xp40_result_is_empty(right)
                     : 0;
        if (le || re) {
            xpath_result_free_ctx(ctx, left);
            xpath_result_free_ctx(ctx, right);
            return xp40_empty_sequence(ctx);
        }
        if (left->type != XPATH_RESULT_NODESET ||
            right->type != XPATH_RESULT_NODESET) {
            snprintf(ctx->error_code, sizeof(ctx->error_code), "XPTY0004");
            snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                     "Node comparison operand is not a node");
            xpath_result_free_ctx(ctx, left);
            xpath_result_free_ctx(ctx, right);
            return NULL;
        }
        result = xpath_result_new_ctx(ctx, XPATH_RESULT_BOOLEAN);
        if (result) {
            void* lnode = NULL;
            void* rnode = NULL;
            if (left->type == XPATH_RESULT_NODESET &&
                left->value.nodeset_value &&
                left->value.nodeset_value->count)
                lnode = left->value.nodeset_value->nodes[0];
            if (right->type == XPATH_RESULT_NODESET &&
                right->value.nodeset_value &&
                right->value.nodeset_value->count)
                rnode = right->value.nodeset_value->nodes[0];
            if (!lnode || !rnode) {
                result->value.boolean_value = 0;
            } else if (op == XPATH_OP_IS || op == XPATH_OP_IS_NOT) {
                /* synthetic members are deep-copied at each variable
                 * read (let-unwind safety) — pointer identity would
                 * be false for `$x is $x`. Content+kind equality is
                 * the identity proxy for them; DOM nodes keep
                 * pointer identity. */
                int same;
                int lty = XPATH_NODE_TYPE(lnode);
                int rty = XPATH_NODE_TYPE(rnode);
                if (lty == LEPTRIS_NODE_TEXT ||
                    rty == LEPTRIS_NODE_TEXT) {
                    char* ls = get_node_text(lnode);
                    char* rs = get_node_text(rnode);
                    same = lty == rty && ls && rs &&
                           strcmp(ls, rs) == 0;
                    free(ls);
                    free(rs);
                } else {
                    same = (lnode == rnode);
                }
                result->value.boolean_value =
                    (op == XPATH_OP_IS) ? same : !same;
            } else if (lnode == rnode) {
                /* precedes / follows-or-is: a node is one of its own
                 * union members; << / >> stay false on identity. */
                result->value.boolean_value =
                    (op == XPATH_OP_PRECEDES_OR_IS ||
                     op == XPATH_OP_FOLLOWS_OR_IS) ? 1 : 0;
            } else {
                XPathNodeSet* pair = xpath_nodeset_new_ctx(ctx);
                int lb = 0;
                if (pair) {
                    xpath_nodeset_add(pair, lnode);
                    xpath_nodeset_add(pair, rnode);
                    xpath_nodeset_sort_doc_order(ctx, pair, 0);
                    lb = pair->nodes[0] == lnode;
                    xpath_nodeset_free_ctx(ctx,pair);   /* members borrowed */
                }
                result->value.boolean_value =
                    (op == XPATH_OP_NODE_BEFORE ||
                     op == XPATH_OP_PRECEDES_OR_IS) ? lb : !lb;
            }
        }
    }
    /* XPath 2.0 set algebra (#684): identity membership against the
     * right operand; the left operand's (document) order carries.
     * Membership is a linear scan — operands are small in practice. */
    else if (op == XPATH_OP_INTERSECT || op == XPATH_OP_EXCEPT) {
        if (left->type != XPATH_RESULT_NODESET ||
            right->type != XPATH_RESULT_NODESET) {
            xpath_result_free_ctx(ctx,left);
            xpath_result_free_ctx(ctx,right);
            return NULL;
        }
        result = xpath_result_new_ctx(ctx, XPATH_RESULT_NODESET);
        if (result) {
            XPathNodeSet* ns = xpath_nodeset_new_ctx(ctx);
            XPathNodeSet* L = left->value.nodeset_value;
            XPathNodeSet* R = right->value.nodeset_value;
            if (ns) {
                int keep = (op == XPATH_OP_INTERSECT);
                for (size_t i = 0; i < L->count; i++) {
                    int found = 0;
                    for (size_t j = 0; j < R->count && !found; j++)
                        found = (L->nodes[i] == R->nodes[j]);
                    if (found == keep)
                        xpath_nodeset_add(ns, L->nodes[i]);
                }
                /* Kept members borrow the left operand's synthetic
                 * nodes — transfer ownership before its free (the
                 * UNION discipline, issue #514). #2475: detach a
                 * shared COW array before its flags move. */
                if (L->share) xpath_nodeset_unshare(L);
                ns->owns_attributes = L->owns_attributes;
                ns->owns_namespaces = L->owns_namespaces;
                ns->owns_synthetic_text = L->owns_synthetic_text;
                L->owns_attributes = 0;
                L->owns_namespaces = 0;
                L->owns_synthetic_text = 0;
                result->value.nodeset_value = ns;
            }
        }
    }
    /* XSLT 3.0 conditional (XPath 2.0+): the children were already
     * evaluated above (they are lazy in the real semantics — see the
     * dedicated branch at the top of this function). */
    /* Union operator */
    else if (op == XPATH_OP_UNION) {
        if (left->type != XPATH_RESULT_NODESET || right->type != XPATH_RESULT_NODESET) {
            xpath_result_free_ctx(ctx,left);
            xpath_result_free_ctx(ctx,right);
            return NULL;
        }
        /* The constructor's contract makes NULL the "empty" state
         * until a payload is assigned (xpath_result_new). Tolerate
         * it here: an empty side contributes nothing and owns
         * nothing. The fuzz-nightly SEGV was the transfer below
         * dereferencing a NULL payload from the predicate-empty
         * path's unassigned result. */
        XPathNodeSet* lns = left->value.nodeset_value;
        XPathNodeSet* rns = right->value.nodeset_value;
        result = xpath_result_new_ctx(ctx, XPATH_RESULT_NODESET);
        if (result) {
            XPathNodeSet* ns = xpath_nodeset_new_ctx(ctx);
            /* Concatenate both sides; the sort dedups adjacent
             * duplicates (the old per-candidate linear duplicate
             * scan was O(n^2)). */
            for (size_t i = 0; lns && i < xpath_nodeset_count(lns); i++) {
                xpath_nodeset_add(ns, xpath_nodeset_get(lns, i));
            }
            for (size_t i = 0; rns && i < xpath_nodeset_count(rns); i++) {
                xpath_nodeset_add(ns, xpath_nodeset_get(rns, i));
            }

            /* CRITICAL: Sort in document order per XPath 1.0 spec
             * (issue #485: pointer order is not document order). */
            xpath_nodeset_sort_doc_order(ctx, ns, 0);

            /* Issue #514: the concatenated entries BORROW the
             * operands' synthetic nodes (attributes, namespaces,
             * EXSLT text). The operand frees below would release
             * them and leave this nodeset with dangling pointers —
             * transfer the ownership flags before they run.
             * #2475: detach shared COW arrays before the flags move. */
            if (lns && lns->share) xpath_nodeset_unshare(lns);
            if (rns && rns->share) xpath_nodeset_unshare(rns);
            ns->owns_attributes =
                (lns && lns->owns_attributes) ||
                (rns && rns->owns_attributes);
            ns->owns_namespaces =
                (lns && lns->owns_namespaces) ||
                (rns && rns->owns_namespaces);
            ns->owns_synthetic_text =
                (lns && lns->owns_synthetic_text) ||
                (rns && rns->owns_synthetic_text);
            if (lns) {
                lns->owns_attributes = 0;
                lns->owns_namespaces = 0;
                lns->owns_synthetic_text = 0;
            }
            if (rns) {
                rns->owns_attributes = 0;
                rns->owns_namespaces = 0;
                rns->owns_synthetic_text = 0;
            }

            result->value.nodeset_value = ns;
        }
    }

    xpath_result_free_ctx(ctx,left);
    xpath_result_free_ctx(ctx,right);
    return result;
}
/* Lane 07B: call a function item by its closure content with N
 * arguments given as strings — the HOF combiners (for-each,
 * filter, fold-left, fold-right) and fn:function-lookup dispatch
 * go through here. cc = the synthetic "\x03FRname#arity" or
 * "\x03FN\x02params\x02hex" content; argv strings are borrowed for
 * the duration of the call. */
extern int xpath_array_members_of(const char* content, char*** out,
                                  size_t* out_n);
extern int xpath_seq_members_of(const char* content, char*** out,
                                size_t* out_n);

/* F&O 4.0 fn:op() operator function items (#2612, §17.3.4): the
 * function item's carrier name is "op:<operator>" with arity 2 — a
 * dynamic call evaluates the named binary operator over the two
 * arguments through the ordinary AST operator node. Returns 1 on
 * success; *out receives the XPathOperatorType. */
int xpath_op_item_enum(const char* name, XPathOperatorType* out) {
    static const struct { const char* n; XPathOperatorType op; } tab[] = {
        {",", XPATH_OP_SEQUENCE},
        {"and", XPATH_OP_AND},
        {"or", XPATH_OP_OR},
        {"+", XPATH_OP_PLUS},
        {"-", XPATH_OP_MINUS},
        {"*", XPATH_OP_MULTIPLY},
        {"div", XPATH_OP_DIV},
        {"idiv", XPATH_OP_IDIV},
        {"mod", XPATH_OP_MOD},
        {"=", XPATH_OP_EQUAL},
        {"eq", XPATH_OP_EQUAL},
        {"!=", XPATH_OP_NOT_EQUAL},
        {"ne", XPATH_OP_NOT_EQUAL},
        {"<", XPATH_OP_LESS},
        {"lt", XPATH_OP_LESS},
        {"<=", XPATH_OP_LESS_EQUAL},
        {"le", XPATH_OP_LESS_EQUAL},
        {">", XPATH_OP_GREATER},
        {"gt", XPATH_OP_GREATER},
        {">=", XPATH_OP_GREATER_EQUAL},
        {"ge", XPATH_OP_GREATER_EQUAL},
        {"<<", XPATH_OP_NODE_BEFORE},
        {"precedes", XPATH_OP_NODE_BEFORE},
        {">>", XPATH_OP_NODE_AFTER},
        {"follows", XPATH_OP_NODE_AFTER},
        {"precedes-or-is", XPATH_OP_PRECEDES_OR_IS},
        {"follows-or-is", XPATH_OP_FOLLOWS_OR_IS},
        {"is", XPATH_OP_IS},
        {"is-not", XPATH_OP_IS_NOT},
        {"||", XPATH_OP_CONCAT},
        {"|", XPATH_OP_UNION},
        {"union", XPATH_OP_UNION},
        {"except", XPATH_OP_EXCEPT},
        {"intersect", XPATH_OP_INTERSECT},
        {"to", XPATH_OP_RANGE},
        {"otherwise", XPATH_OP_OTHERWISE},
    };
    if (!name || !out) return 0;
    for (size_t i = 0; i < sizeof(tab) / sizeof(tab[0]); i++)
        if (strcmp(name, tab[i].n) == 0) {
            *out = tab[i].op;
            return 1;
        }
    return 0;
}

/* Evaluate the fn:op() operator item over two already-built argument
 * AST nodes. Unknown operator / wrong arity: XPTY0004. */
struct leptris_xpath_result* xpath_eval_op_item(XPathContext* ctx,
        const char* opname, XPathASTNode** kids, size_t nk) {
    XPathOperatorType op;
    if (!xpath_op_item_enum(opname, &op)) {
        snprintf(ctx->error_code, sizeof(ctx->error_code), "XPTY0004");
        snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                 "unknown operator: %s", opname ? opname : "");
        return NULL;
    }
    if (nk != 2) {
        snprintf(ctx->error_code, sizeof(ctx->error_code), "XPTY0004");
        snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                 "operator function requires exactly two arguments");
        return NULL;
    }
    XPathASTNode opast;
    memset(&opast, 0, sizeof(opast));
    opast.type = XPATH_AST_OPERATOR;
    opast.number_value = (double)op;
    opast.children = kids;
    opast.child_count = 2;
    return evaluate_operator(ctx, &opast);
}

struct leptris_xpath_result* xpath_call_function_item(
    XPathContext* ctx, const char* cc, char** argv, size_t argc) {
    if (!cc) return NULL;

    if (strncmp(cc, "\x03" "FB", 3) == 0)
        return xpath_call_builtin_fn(ctx, cc, argv, argc);

    if (strncmp(cc, "\x03" "FP", 3) == 0) {
        char* base = NULL;
        long* pos = NULL;
        char** val = NULL;
        size_t nb = 0;
        if (!xpath_partial_unpack(cc, &base, &pos, &val, &nb))
            return NULL;
        size_t arity = xpath_fn_carrier_arity(base);
        char** full = arity ? (char**)calloc(arity, sizeof(char*)) : NULL;
        size_t ai = 0;
        for (size_t j = 0; j < nb; j++)
            if (pos[j] >= 1 && (size_t)pos[j] <= arity)
                full[pos[j] - 1] = val[j];
        int missing = 0;
        for (size_t i = 0; i < arity; i++) {
            if (full[i]) continue;
            if (ai < argc && argv) full[i] = argv[ai++];
            else { missing = 1; break; }
        }
        struct leptris_xpath_result* out = NULL;
        if (missing) {
            snprintf(ctx->error_code, sizeof(ctx->error_code), "XPTY0004");
            snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                     "partial-apply: not enough arguments");
        } else {
            out = xpath_call_function_item(ctx, base, full, arity);
        }
        free(full);
        free(base);
        free(pos);
        for (size_t j = 0; j < nb; j++) free(val[j]);
        free(val);
        return out;
    }
    if (xpath_carrier_is_array(cc)) {
        /* A dense array as a function item: one integer argument
         * selects the member at that position (#2612 slice 13). */
        if (argc != 1 || !argv || !argv[0]) {
            snprintf(ctx->error_code, sizeof(ctx->error_code), "XPTY0004");
            snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                     "array function item takes one argument");
            return NULL;
        }
        const char* a = argv[0];
        if (a[0] == '\x03' && a[1] && a[1] != 'A' && a[1] != 'M' &&
            a[1] != 'L') a += 2;
        char* end = NULL;
        errno = 0;
        long long idx = strtoll(a, &end, 10);
        if (end == a || *end != '\0' || errno != 0) {
            snprintf(ctx->error_code, sizeof(ctx->error_code), "XPTY0004");
            snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                     "array index must be a positive integer");
            return NULL;
        }
        if (idx < 1) {
            snprintf(ctx->error_code, sizeof(ctx->error_code), "FOAY0001");
            snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                     "array index out of bounds");
            return NULL;
        }
        size_t arr_n = 0;
        for (const char* q = cc + 4; *q == '\x02'; ) {
            arr_n++;
            q++;
            const char* ke = strchr(q, '\x01');
            if (!ke) break;
            q = ke + 1;
            while (*q && *q != '\x02') q++;
        }
        if ((unsigned long long)idx > (unsigned long long)arr_n) {
            snprintf(ctx->error_code, sizeof(ctx->error_code), "FOAY0001");
            snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                     "array index out of bounds");
            return NULL;
        }
        char key[24];
        snprintf(key, sizeof(key), "%lld", idx);
        char* found = NULL;
        const char* p = cc + 4;
        while (*p == '\x02') {
            const char* ke = strchr(p + 1, '\x01');
            if (!ke) break;
            const char* ve = ke + 1;
            const char* en = ve;
            while (*en && *en != '\x02') en++;
            if ((size_t)(ke - (p + 1)) == strlen(key) &&
                memcmp(p + 1, key, strlen(key)) == 0) {
                size_t vl = (size_t)(en - ve);
                found = (char*)malloc(vl + 1);
                if (found) {
                    memcpy(found, ve, vl);
                    found[vl] = '\0';
                }
                break;
            }
            p = en;
        }
        const char* atype = NULL;
        if (found) {
            char* clean = xpath_map_value_decode_atom(found, &atype);
            if (clean) { free(found); found = clean; }
        }
        struct leptris_xpath_result* out =
            xpath_result_new(XPATH_RESULT_STRING);
        if (out) {
            out->value.string_value = found ? found : leptris_strdup("");
            out->atomic_type = atype;
        } else free(found);
        return out;
    }

    if (xpath_carrier_is_map(cc)) {
        /* A map as a function item: one argument selects the entry;
         * an absent key is the empty sequence (#2612 slice 27:
         * map-build `$m("a")`, fn:for-each over a map callback). */
        if (argc < 1 || !argv || !argv[0]) {
            snprintf(ctx->error_code, sizeof(ctx->error_code), "XPTY0004");
            snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                     "map function item takes one argument");
            return NULL;
        }
        char* kkey = NULL;
        const char* kraw = argv[0] ? argv[0] : "";
        void* kn = xpath_carrier_node_of(kraw);
        if (kn) {
            kkey = get_node_text(kn);
        } else if (kraw[0] == '\x03' && kraw[1]) {
            if (xpath_carrier_is_agg(kraw) || xpath_carrier_is_fn(kraw)) {
                snprintf(ctx->error_code, sizeof(ctx->error_code),
                         "XPTY0004");
                snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                         "map key cannot be a map, array, or function item");
                return NULL;
            }
            /* Preserve the typed key mark: stored map keys carry
             * their atomic mark, so same-key comparison distinguishes
             * the integer 3 from the string "3" and normalizes the
             * numeric family. */
            kkey = leptris_strdup(kraw);
        } else {
            kkey = leptris_strdup(kraw);
        }
        char* val = NULL;
        const char* p = cc + 4;
        while (*p == '\x02') {
            const char* ke = strchr(p + 1, '\x01');
            if (!ke) break;
            const char* ve = ke + 1;
            const char* en = ve;
            while (*en && *en != '\x02') en++;
            if (kkey && xpath_map_key_equal(p + 1,
                                            (size_t)(ke - (p + 1)),
                                            kkey, strlen(kkey))) {
                val = LEPTRIS_ALLOC_N(char, (size_t)(en - ve) + 1);
                if (val) {
                    memcpy(val, ve, (size_t)(en - ve));
                    val[en - ve] = '\0';
                }
                break;
            }
            p = en;
        }
        free(kkey);
        if (!val) {
            XPathNodeSet* ens = xpath_nodeset_new_ctx(ctx);
            struct leptris_xpath_result* er =
                xpath_result_new_ctx(ctx, XPATH_RESULT_NODESET);
            if (!er) { xpath_nodeset_free_ctx(ctx, ens); return NULL; }
            if (ens) ens->is_sequence = 1;
            er->value.nodeset_value = ens;
            return er;
        }
        if (val[0] == '\x05') {
            struct leptris_xpath_result* seqr =
                xpath_map_decode_seq_value(val);
            free(val);
            if (seqr) return seqr;
            val = leptris_strdup("");
        }
        if (val[0] == '\x03' && val[1] == 'P') {
            void* pn = xpath_carrier_node_of(val);
            if (pn) {
                free(val);
                XPathNodeSet* pns = xpath_nodeset_new_ctx(ctx);
                if (pns) {
                    pns->is_sequence = 1;
                    xpath_nodeset_add(pns, (LeptrisNode*)pn);
                    struct leptris_xpath_result* pr =
                        xpath_result_new_ctx(ctx, XPATH_RESULT_NODESET);
                    if (pr) {
                        pr->value.nodeset_value = pns;
                        return pr;
                    }
                    xpath_nodeset_free_ctx(ctx, pns);
                }
                return NULL;
            }
        }
        if (xpath_carrier_is_agg(val) || xpath_carrier_is_fn(val)) {
            xpath_agg_unescape_inplace(val);
            XPathNodeSet* mout = xpath_nodeset_new_ctx(ctx);
            if (mout) {
                mout->owns_synthetic_text = 1;
                mout->is_sequence = 1;
                XPathTextNode* tn = synth_text(val, strlen(val));
                free(val);
                if (tn) {
                    xpath_nodeset_add(mout, tn);
                    struct leptris_xpath_result* rr =
                        xpath_result_new_ctx(ctx, XPATH_RESULT_NODESET);
                    if (rr) {
                        rr->value.nodeset_value = mout;
                        return rr;
                    }
                }
                xpath_nodeset_free_ctx(ctx, mout);
            }
            return NULL;
        }
        const char* atype = NULL;
        char* clean = xpath_map_value_decode_atom(val, &atype);
        if (clean) { free(val); val = clean; }
        struct leptris_xpath_result* out =
            xpath_result_new_ctx(ctx, XPATH_RESULT_STRING);
        if (!out) { free(val); return NULL; }
        out->value.string_value = val ? val : leptris_strdup("");
        out->atomic_type = atype;
        return out;
    }

    if (strncmp(cc, "\x03" "FR", 3) == 0) {
        char name[128];
        snprintf(name, sizeof(name), "%s", cc + 3);
        char* hash = strchr(name, '#');
        if (hash) *hash = 0;

        /* identity#1 returns its argument unchanged: a node argument
         * must reach the callee as the NODE (transitive-closure's
         * `identity#1` step), not its atomized text. Bind a temporary
         * variable holding the pointer-carried node and pass a
         * variable reference. The fn:op("is"/"is-not") comparators
         * need the same node-identity reach through the callback
         * path (subsequence comparators over document nodes). */
        int identity_fn = strcmp(name, "identity") == 0;
        const char* lname = name;
        if (strncmp(lname, "fn:", 3) == 0) lname += 3;
        int node_arg_fn = identity_fn || strcmp(name, "op:is") == 0 ||
                          strcmp(name, "op:is-not") == 0 ||
                          strcmp(lname, "local-name") == 0 ||
                          strcmp(lname, "name") == 0 ||
                          strcmp(lname, "node-name") == 0 ||
                          strcmp(lname, "namespace-uri") == 0 ||
                          strcmp(lname, "root") == 0;
        XPathVariableSet* id_scratch = NULL;
        char id_vars[16][32] = {{0}};
        int id_var_n = 0;

        /* String-literal argument nodes live on the stack and borrow
         * argv; evaluate() strdups ->value, so nothing outlives the
         * call. A dense sub-carrier member is a SEQUENCE argument
         * (fn-apply-03/07): expand to an XPATH_OP_SEQUENCE of
         * string literals — the tracked allocations free after the
         * call returns. */
        XPathASTNode argn[16];
        XPathASTNode* child_arr[16];
        char** seq_mem[16] = {0};
        XPathASTNode* seq_kids[16] = {0};
        XPathASTNode** seq_karr[16] = {0};
        size_t na = argc < 16 ? argc : 16;
        for (size_t i = 0; i < na; i++) {
            memset(&argn[i], 0, sizeof(argn[i]));
            char** mem = NULL;
            size_t mn = 0;
            if (argv[i] && strncmp(argv[i], "\x03SEQ", 4) == 0 &&
                xpath_seq_members_of(argv[i], &mem, &mn) && mn) {
                XPathASTNode* kids = (XPathASTNode*)calloc(
                    mn, sizeof(XPathASTNode));
                XPathASTNode** karr = (XPathASTNode**)calloc(
                    mn, sizeof(XPathASTNode*));
                if (kids && karr) {
                    for (size_t j = 0; j < mn; j++) {
                        memset(&kids[j], 0, sizeof(kids[j]));
                        kids[j].type = XPATH_AST_STRING;
                        /* Named-call string literals: strip the
                         * typed/untyped carrier marks the M members
                         * now carry. */
                        const char* mv = mem[j];
                        void* cn = xpath_carrier_node_of(mv);
                        if (cn) {
                            /* Node members atomize to their string
                             * value (XDM function conversion). */
                            const char* sv =
                                leptris_element_text((LeptrisElement)cn);
                            kids[j].value =
                                (char*)(sv ? sv : "");
                            karr[j] = &kids[j];
                            continue;
                        }
                        if (mv && mv[0] == '\x03' && mv[1] &&
                            mv[1] != 'A' && mv[1] != 'M' && mv[1] != 'L')
                            mv += 2;
                        kids[j].value = (char*)mv;
                        karr[j] = &kids[j];
                    }
                    argn[i].type = XPATH_AST_OPERATOR;
                    argn[i].number_value = (double)XPATH_OP_SEQUENCE;
                    argn[i].children = karr;
                    argn[i].child_count = mn;
                    seq_mem[i] = mem;
                    seq_kids[i] = kids;
                    seq_karr[i] = karr;
                    mem = NULL;
                }
            }
            if (mem) {
                for (size_t j = 0; j < mn; j++) free(mem[j]);
                free(mem);
            }
            if (!seq_mem[i]) {
                argn[i].type = XPATH_AST_STRING;
                /* Marked booleans spell as literals for named calls;
                 * the empty-sequence carrier is no literal. */
                if (argv[i] && argv[i][0] == '\x03' &&
                    argv[i][1] == 'B')
                    argn[i].value =
                        argv[i][2] == 't' ? "true" : "false";
                else if (argv[i] && argv[i][0] == '\x03' &&
                         argv[i][1] == 'E')
                    argn[i].value = "";
                else if (argv[i] && argv[i][0] == '\x03' &&
                         (argv[i][1] == 'N' || argv[i][1] == 'D' ||
                          argv[i][1] == 'O' ||
                          (argv[i][1] == 'F' &&
                           !(argv[i][2] == 'R' ||
                             (argv[i][2] == 'N' && argv[i][3] == '\x02'))))) {
                    /* Marked numeric items (F&O 4.0 higher-order
                     * callbacks: boolean#1 over 0, not#1 over 0):
                     * hand the callee a numeric literal, not the
                     * \x03N carrier text. */
                    const char* lex = argv[i] + 2;
                    if (lex[0] == '\x02') lex++;
                    argn[i].type = XPATH_AST_NUMBER;
                    argn[i].number_value = strtod(lex, NULL);
                } else {
                    void* cn = xpath_carrier_node_of(argv[i]);
                    if (cn && node_arg_fn && id_var_n < 16) {
                        if (!ctx->variable_set) {
                            id_scratch = xpath_variable_set_new();
                            if (id_scratch) ctx->variable_set = id_scratch;
                        }
                        if (ctx->variable_set) {
                            snprintf(id_vars[id_var_n], sizeof(id_vars[0]),
                                     "\x01TCID%zu", i);
                            XPathNodeSet* one = xpath_nodeset_new_ctx(ctx);
                            if (one) {
                                xpath_nodeset_add(one, (LeptrisNode*)cn);
                                XPathVariable* var = xpath_variable_set_add(
                                    ctx->variable_set, id_vars[id_var_n],
                                    XPATH_VAR_TYPE_NODE_SET);
                                if (var) {
                                    xpath_variable_set_nodeset(var, one);
                                    argn[i].type =
                                        XPATH_AST_VARIABLE_REFERENCE;
                                    argn[i].value = id_vars[id_var_n];
                                    id_var_n++;
                                } else {
                                    xpath_nodeset_free_ctx(ctx, one);
                                }
                            }
                        }
                    } else if (cn) {
                        const char* sv = leptris_element_text(
                            (LeptrisElement)cn);
                        argn[i].value = (char*)(sv ? sv : "");
                    } else {
                        int carrier_bound = 0;
                        if (argv[i] && argv[i][0] == '\x03' &&
                            (argv[i][1] == 'M' || argv[i][1] == 'L' ||
                             (argv[i][1] == 'F' && argv[i][2] &&
                              (argv[i][2] == 'N' || argv[i][2] == 'R' ||
                               argv[i][2] == 'P'))) &&
                            id_var_n < 16) {
                            /* Aggregate / function-item carrier: bind a
                             * synthetic carrier nodeset behind a temp
                             * variable so the callee receives the
                             * map/array/function item (fn:apply, method
                             * calls through named references). */
                            if (!ctx->variable_set) {
                                id_scratch = xpath_variable_set_new();
                                if (id_scratch)
                                    ctx->variable_set = id_scratch;
                            }
                            if (ctx->variable_set) {
                                snprintf(id_vars[id_var_n],
                                         sizeof(id_vars[0]),
                                         "\x01TCID%zu", i);
                                XPathNodeSet* one =
                                    xpath_nodeset_new_ctx(ctx);
                                XPathTextNode* tn = synth_text(
                                    argv[i], strlen(argv[i]));
                                if (one && tn) {
                                    xpath_nodeset_add(one, tn);
                                    one->owns_synthetic_text = 1;
                                    XPathVariable* var =
                                        xpath_variable_set_add(
                                            ctx->variable_set,
                                            id_vars[id_var_n],
                                            XPATH_VAR_TYPE_NODE_SET);
                                    if (var) {
                                        xpath_variable_set_nodeset(var, one);
                                        argn[i].type =
                                            XPATH_AST_VARIABLE_REFERENCE;
                                        argn[i].value = id_vars[id_var_n];
                                        id_var_n++;
                                        carrier_bound = 1;
                                    } else {
                                        xpath_nodeset_free_ctx(ctx, one);
                                    }
                                } else if (one) {
                                    xpath_nodeset_free_ctx(ctx, one);
                                }
                            }
                        }
                        if (!carrier_bound) argn[i].value = argv[i];
                    }
                }
            }
            child_arr[i] = &argn[i];
        }
        struct leptris_xpath_result* r;
        if (strncmp(name, "op:", 3) == 0) {
            /* F&O 4.0 fn:op() operator item (#2612): evaluate the
             * named binary operator over the callback arguments. */
            r = xpath_eval_op_item(ctx, name + 3, child_arr, na);
        } else {
            XPathASTNode fc;
            memset(&fc, 0, sizeof(fc));
            fc.type = XPATH_AST_FUNCTION_CALL;
            fc.value = name;
            fc.children = child_arr;
            fc.child_count = na;
            r = evaluate_function_call_inline(ctx, &fc);
        }
        if (id_var_n > 0 && ctx->variable_set)
            for (int v = 0; v < id_var_n; v++)
                xpath_variable_set_remove(ctx->variable_set, id_vars[v]);
        if (id_scratch) {
            ctx->variable_set = NULL;
            xpath_variable_set_free(id_scratch);
        }
        for (size_t i = 0; i < na; i++) {
            if (seq_mem[i]) {
                for (size_t j = 0; j < argn[i].child_count; j++)
                    free(seq_mem[i][j]);
                free(seq_mem[i]);
                free(seq_kids[i]);
                free(seq_karr[i]);
            }
        }
        return r;
    }

    if (strncmp(cc, "\x03" "FN", 3) != 0) return NULL;

    const char* p = cc + 4;
    const char* pe = strchr(p, '\x02');
    if (!pe || pe[1] == 0) {
        return NULL;
    }
    XPathASTNode* body =
        (XPathASTNode*)(uintptr_t)strtoull(pe + 1, NULL, 16);

    /* XPath 4.0 focus function `fn { body }` / `function { body }`
     * reached through the callback channel (xpath_call_function_item:
     * higher-order functions, transitive-closure's $step, …) — the
     * same contract as the DYN_CALL path: the single argument becomes
     * the context value with focus 1/1 while the body evaluates. The
     * parser stamps the single-byte param marker "\x04". */
    if (pe - p == 1 && p[0] == '\x04') {
        XPathNodeSet* cv = xpath_nodeset_new_ctx(ctx);
        if (!cv) return NULL;
        if (argc >= 1 && argv && argv[0]) {
            char* a0 = argv[0];
            char** mem = NULL;
            size_t mn = 0;
            if (strncmp(a0, "\x03SEQ", 4) == 0 &&
                xpath_seq_members_of(a0, &mem, &mn) && mn) {
                for (size_t j = 0; j < mn; j++) {
                    void* cn = xpath_carrier_node_of(mem[j]);
                    if (cn) {
                        xpath_nodeset_add(cv, (LeptrisNode*)cn);
                    } else {
                        XPathTextNode* tn =
                            synth_text(mem[j], strlen(mem[j]));
                        if (tn) {
                            xpath_nodeset_add(cv, tn);
                            cv->owns_synthetic_text = 1;
                        }
                    }
                    free(mem[j]);
                }
                free(mem);
            } else if (!(a0[0] == '\x03' && a0[1] == 'E')) {
                void* cn = xpath_carrier_node_of(a0);
                if (cn) {
                    xpath_nodeset_add(cv, (LeptrisNode*)cn);
                } else {
                    XPathTextNode* tn = synth_text(a0, strlen(a0));
                    if (tn) {
                        xpath_nodeset_add(cv, tn);
                        cv->owns_synthetic_text = 1;
                    }
                }
            }
        }
        cv->is_sequence = 1;
        void* saved_cv = ctx->context_value;
        LeptrisElement saved_node = ctx->context_node;
        size_t saved_pos = ctx->context_position;
        size_t saved_size = ctx->context_size;
        ctx->context_value = cv;
        ctx->context_node =
            (cv->count == 1) ? (LeptrisElement)cv->nodes[0] : NULL;
        ctx->context_position = 1;
        ctx->context_size = 1;
        struct leptris_xpath_result* fout =
            body ? evaluate_expr(ctx, body) : NULL;
        ctx->context_value = saved_cv;
        ctx->context_node = saved_node;
        ctx->context_position = saved_pos;
        ctx->context_size = saved_size;
        xpath_nodeset_free_ctx(ctx, cv);
        return fout;
    }

    XPathVariableSet* scratch = NULL;
    if (!ctx->variable_set) {
        scratch = xpath_variable_set_new();
        if (!scratch) return NULL;
        ctx->variable_set = scratch;
    }
    const char* param = p;
    size_t ai = 0;
    size_t bound = 0;
    /* Same save/restore as the DYN_CALL path: a nested closure
     * with the same param names (recursive declared folds called
     * with $f) must restore, not remove, the outer binding. */
    char saved_names[16][128];
    XPathNodeSet* saved_prev[16] = {0};
    while (param < pe) {
        const char* ne = strchr(param, '\x01');
        if (!ne || ne > pe) ne = pe;
        char pname[128];
        xp40_param_name(param, ne, pname, sizeof(pname));
        char ptype[512];
        xp40_param_type(param, ne, ptype, sizeof(ptype));
        if (ai < argc && argv && argv[ai] && ptype[0] &&
            strcmp(ptype, "xs:string") == 0 &&
            !xp40_raw_argv_matches_type(argv[ai], ptype)) {
            for (size_t z = 0; z < bound; z++) {
                XPathVariable* pv = xpath_variable_set_get(
                    ctx->variable_set, saved_names[z]);
                if (saved_prev[z]) {
                    if (pv) xpath_variable_set_nodeset(pv, saved_prev[z]);
                    else xpath_nodeset_free_ctx(ctx, saved_prev[z]);
                } else {
                    xpath_variable_set_remove(ctx->variable_set,
                                              saved_names[z]);
                }
            }
            if (scratch) {
                ctx->variable_set = NULL;
                xpath_variable_set_free(scratch);
            }
            snprintf(ctx->error_code, sizeof(ctx->error_code), "XPTY0004");
            snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                     "argument does not match declared type %s", ptype);
            return NULL;
        }

        XPathNodeSet* one = xpath_nodeset_new_ctx(ctx);
        if (!one) break;
        /* set_remove frees owned synthetic members (Linux LSan); the
         * flag is set per created synthetic node below — a parameter
         * bound to a REAL node (carrier-by-pointer) must not carry
         * owns_synthetic_text, or fn:root/$x/... consumers treat the
         * binding as a carrier-only set (trans-closure-003/004). */
        if (ai < argc) {
            char** mem = NULL;
            size_t mn = 0;
            if (strncmp(argv[ai], "\x03SEQ", 4) == 0 &&
                xpath_seq_members_of(argv[ai], &mem, &mn) && mn) {
                for (size_t j = 0; j < mn; j++) {
                    /* carrier-by-pointer: element members decode to
                     * their NODE (identity — fold-left-009/016);
                     * borrowed, not synth. */
                    void* cn = xpath_carrier_node_of(mem[j]);
                    if (cn) {
                        xpath_nodeset_add(one, (LeptrisNode*)cn);
                    } else if ((cn = xp_attr_node_from_carrier(mem[j])) !=
                               NULL) {
                        xpath_nodeset_add(one, (LeptrisNode*)cn);
                        one->owns_attributes = 1;
                    } else {
                        XPathTextNode* tn =
                            synth_text(mem[j], strlen(mem[j]));
                        if (tn) {
                            xpath_nodeset_add(one, tn);
                            one->owns_synthetic_text = 1;
                        }
                    }
                    free(mem[j]);
                }
                free(mem);
            } else if (!(argv[ai][0] == '\x03' &&
                         argv[ai][1] == 'E')) {
                void* cn = xpath_carrier_node_of(argv[ai]);
                if (cn) {
                    xpath_nodeset_add(one, (LeptrisNode*)cn);
                } else if ((cn = xp_attr_node_from_carrier(argv[ai])) !=
                           NULL) {
                    xpath_nodeset_add(one, (LeptrisNode*)cn);
                    one->owns_attributes = 1;
                } else {
                    XPathTextNode* tn =
                        synth_text(argv[ai], strlen(argv[ai]));
                    if (tn) {
                        xpath_nodeset_add(one, tn);
                        one->owns_synthetic_text = 1;
                    }
                }
            }
            /* "\x03E": the empty sequence binds NO nodes, so
             * empty($p) is true (fold zero accumulators). */
        }
        XPathVariable* ex = xpath_variable_set_get(
            ctx->variable_set, pname);
        XPathNodeSet* prev = NULL;
        if (ex && ex->value.type == XPATH_VAR_TYPE_NODE_SET) {
            prev = ex->value.v.nodeset_value;
            ex->value.v.nodeset_value = NULL;
        }
        XPathVariable* var = xpath_variable_set_add(
            ctx->variable_set, pname, XPATH_VAR_TYPE_NODE_SET);
        if (var) {
            xpath_variable_set_nodeset(var, one);
            bound++;
            if (bound <= 16) {
                snprintf(saved_names[bound - 1],
                         sizeof(saved_names[0]), "%s", pname);
                saved_prev[bound - 1] = prev;
            }
        } else {
            if (ex) ex->value.v.nodeset_value = prev;
            xpath_nodeset_free_ctx(ctx,one);
        }
        if (*ne != '\x01') break;
        param = ne + 1;
        ai++;
    }

    /* An ordinary inline function body has ABSENT focus (XPath 3.1
     * §3.1.5/4.0): clear the context item/position/size for the body,
     * restoring the caller's focus afterwards. */
    void* saved_fn_cv = ctx->context_value;
    LeptrisElement saved_fn_node = ctx->context_node;
    size_t saved_fn_pos = ctx->context_position;
    size_t saved_fn_size = ctx->context_size;
    ctx->context_value = NULL;
    ctx->context_node = NULL;
    ctx->context_position = 0;
    ctx->context_size = 0;
    struct leptris_xpath_result* out = body ? evaluate_expr(ctx, body)
                                            : NULL;
    ctx->context_value = saved_fn_cv;
    ctx->context_node = saved_fn_node;
    ctx->context_position = saved_fn_pos;
    ctx->context_size = saved_fn_size;

    param = p;
    size_t bi = 0;
    while (bi < bound) {
        const char* ne = strchr(param, '\x01');
        if (!ne || ne > pe) ne = pe;
        char pname[128];
        size_t pn = (size_t)(ne - param);
        if (pn >= sizeof(pname)) pn = sizeof(pname) - 1;
        memcpy(pname, param, pn);
        pname[pn] = 0;
        if (bi < 16 && saved_prev[bi]) {
            XPathVariable* v = xpath_variable_set_get(
                ctx->variable_set, pname);
            if (v)
                xpath_variable_set_nodeset(v, saved_prev[bi]);
            else
                xpath_nodeset_free_ctx(ctx,saved_prev[bi]);
        } else {
            xpath_variable_set_remove(ctx->variable_set, pname);
        }
        if (*ne != '\x01') break;
        param = ne + 1;
        bi++;
    }
    if (scratch) {
        ctx->variable_set = NULL;
        xpath_variable_set_free(scratch);
    }
    return out;
}
