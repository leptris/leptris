/* functions_ext31.c — XPath 2.0/3.1 function-library extension
 * families (TODO.xslt-full 01/02/03).
 *
 * MECE with functions.c: the 1.0 core library lives there; the
 * sequence, regex and math families land here and register through
 * xpath_register_fn31 from the standard init (OCP — new families
 * extend the registry without touching 1.0 handlers). Sequence
 * results reuse the synthetic-text nodeset channel the 3.0
 * expression forms established (is_sequence = 1).
 *
 * Ground truth: Saxon-HE 12.7 probes (test Xslt30.FnSequences /
 * FnMath / FnRegex).
 */
#include "functions.h"
#include "xpath_carrier.h"
#include "collation.h"
#include "evaluator.h"

#if LEPTRIS_HAS_DUCET
/* Defined near fn_collation_key; used by the earlier sequence
 * functions. */
static int collation_arg_maybe(XPathContext* ctx, XPathASTNode** args,
                               size_t idx, leptris_collation* out,
                               int* routed);
static void collation_needed_error(XPathContext* ctx);
static int plain_str(const char* it);
static int str_eq_coll(const char* a, const char* b,
                       const leptris_collation* c);
#endif
#include "evaluator_internal.h"
#include "../include/leptris.h"
#include "../dom/element.h"
#include "../dom/document_node.h" /* leptris_document_get_node: fn:root */
#include "../common/format_number.h"
#include "../common/uri_base.h"
#include "../encoding/utf16.h"
#include "../unicode/unicode.h"
#include <time.h>
#include <limits.h>
#include <string.h>
#include <stdlib.h>
#include <errno.h>
#include <stdio.h>
#include <math.h>
#include <ctype.h>

#ifndef _WIN32
#include <regex.h>
#define LEPTRIS_HAVE_POSIX_RE 1
#endif

extern struct leptris_xpath_result* xpath_evaluate(XPathContext* context,
                                                   XPathASTNode* ast);
extern char* get_node_text(void* node);
/* evaluator_operators.c — element members keep their markup (#181). */
/* carrier-by-pointer decode (fold-left-009/016); defined below. */

/* ---- sequence plumbing ---- */

static struct leptris_xpath_result* seq_new(void) {
    struct leptris_xpath_result* r = xpath_result_new(XPATH_RESULT_NODESET);
    if (!r) return NULL;
    r->value.nodeset_value = xpath_nodeset_new();
    if (!r->value.nodeset_value) {
        xpath_result_free(r);
        return NULL;
    }
    r->value.nodeset_value->is_sequence = 1;
    r->value.nodeset_value->owns_synthetic_text = 1;
    return r;
}

static void seq_push_str(struct leptris_xpath_result* seq, const char* s) {
    /* carrier-by-pointer: element carriers pushed into a result
     * sequence decode to their MARKUP — the members re-enter
     * rendering/deep-equal as markup strings (identity-critical
     * round-trips — fold accumulators — never route through here). */
    void* cn = xpath_carrier_node_of(s ? s : "");
    if (cn) {
        char* m = ctor_member_markup(cn);
        s = m ? m : "";
        XPathTextNode* tn =
            xpath_synth_text(s, strlen(s));
        if (tn) xpath_nodeset_add(seq->value.nodeset_value, tn);
        free(m);
        return;
    }
    XPathTextNode* tn =
        xpath_synth_text(s ? s : "", s ? strlen(s) : 0);
    if (tn) xpath_nodeset_add(seq->value.nodeset_value, tn);
}

/* Push a raw item KEEPING node identity: a "\x03P" pointer carrier
 * adds the node itself to the sequence (fn:reverse over a node
 * sequence — boolean(reverse(local:generate(5))) sees NODES, so its
 * effective boolean value is the node-existence rule, not the atomic
 * sequence FORG0006; cbcl-boolean-001). Every other item keeps the
 * seq_push_str markup/string path. */
static void seq_push_item(struct leptris_xpath_result* seq, const char* s) {
    void* cn = xpath_carrier_node_of(s ? s : "");
    if (cn) {
        xpath_nodeset_add(seq->value.nodeset_value, (LeptrisNode*)cn);
        return;
    }
    seq_push_str(seq, s);
}

static void seq_push_num(struct leptris_xpath_result* seq, double d) {
    char* s = xpath_number_to_string(d);
    if (!s) return;
    /* "\x03N" marks numeric members — same discipline as the
     * sequence constructor: per-member type checks (deep-equal,
     * instance of) must see a NUMBER, not a string that happens
     * to look like one. String consumers strip the marker. */
    size_t sl = strlen(s);
    char* marked = (char*)malloc(sl + 3);
    if (marked) {
        marked[0] = '\x03';
        marked[1] = 'N';
        memcpy(marked + 2, s, sl + 1);
        seq_push_str(seq, marked);
        free(marked);
    }
    free(s);
}

/* Scalar-to-string without the public free contract (owned). */
static char* scalar_str(const struct leptris_xpath_result* r) {
    if (!r) return leptris_strdup("");
    switch (r->type) {
        case XPATH_RESULT_STRING:
            return leptris_strdup(r->value.string_value
                                      ? r->value.string_value : "");
        case XPATH_RESULT_NUMBER: {
            /* int64 fidelity: an xs:integer-sourced number must
             * string exactly — the double roundtrip prints
             * 830993497117024304 as 8.30993e+17. */
            if (r->is_int)
                return xpath_int_to_string(r->int_value);
            /* Shortest round-trip spelling: this string is a VALUE
             * CARRIER (strtod reads it back), and the libxml2-parity
             * printer renders DBL_MAX with 18 significant digits,
             * which overflows to INF on read-back. */
            char* s = xpath_number_to_string_xq(r->value.number_value);
            return s ? s : leptris_strdup("");
        }
        case XPATH_RESULT_BOOLEAN:
            return leptris_strdup(r->value.boolean_value ? "true" : "false");
        default:
            return NULL;
    }
}

static void free_items(char** items, size_t n);

/* Evaluate args[i] into a malloc'd array of malloc'd item strings.
 * Nodesets contribute one item per node; scalars one item.
 * atomize: xs:anyAtomicType*-typed callers (fn:avg/min/max) see
 * dense-array members in place of the carrier (fn:avg([1,2,3,4,5])
 * = 3); item()*-typed callers keep the array as one item. */
static int num_int_lexical(const char* s) {
    if (!s) return 0;
    if (*s == '+' || *s == '-') s++;
    if (*s < '0' || *s > '9') return 0;
    while (*s >= '0' && *s <= '9') s++;
    return *s == '\0';
}

/* Per-item numeric kind for the fn:avg promotion ladder (only
 * collected when out_kinds is non-NULL):
 *   0 = xs:integer (N mark + integer lexical)
 *   1 = xs:double / untyped numeric (N mark non-integer, or
 *       unmarked numeric node text — untyped atomics promote to
 *       double per F&O)
 *   2 = xs:float (F mark)
 *   3 = xs:decimal (D mark)
 *   4 = non-numeric for the ladder (fall back to the generic path)
 */
#define AVG_KIND_INT 0
#define AVG_KIND_DBL 1
#define AVG_KIND_FLT 2
#define AVG_KIND_DEC 3
#define AVG_KIND_NON 4
#define AVG_KIND_HEX 5
#define AVG_KIND_B64 6

static unsigned char avg_kind_of(const char* content, int is_text) {
    if (!is_text || !content) return AVG_KIND_NON;
    if (content[0] == '\x03') {
        if (content[1] == 'F' &&
            !(content[2] == 'R' ||
              (content[2] == 'N' && content[3] == '\x02')))
            return AVG_KIND_FLT;
        if (content[1] == 'O') return AVG_KIND_DBL;
        if (content[1] == 'D') return AVG_KIND_DEC;
        /* xs:untypedAtomic promotes to xs:double in the numeric
         * aggregate ladder (K-SeqMAXFunc-13/15/18). */
        if (content[1] == 'U') return AVG_KIND_DBL;
        if (content[1] == 'X') return AVG_KIND_HEX;
        if (content[1] == 'W') return AVG_KIND_B64;
        if (content[1] == 'N') {
            const char* body = content + 2;
            if (body[0] == '\x02') body++;
            return num_int_lexical(body) ? AVG_KIND_INT : AVG_KIND_DBL;
        }
        return AVG_KIND_NON;
    }
    /* Unmarked numeric text: untyped atomic -> double. */
    char* end = NULL;
    (void)strtod(content, &end);
    if (end != content && *end == '\0' && content[0] != '\0')
        return AVG_KIND_DBL;
    return AVG_KIND_NON;
}

/* #2685: annotate an atomized node value with its schema type mark
 * (schema-aware XSLT): a typed element's data() item rides the same
 * \x03<mark> carrier the constructors use, so `instance of` / casts /
 * comparisons see the assessed type. Unannotated nodes and non-
 * schema-aware transforms are unchanged (doc_types NULL). */
static char* typed_node_atom(XPathContext* ctx, void* nd, char* plain) {
    if (!ctx || !ctx->doc_types || !nd || !plain) return plain;
    const char* ty = NULL;
    if (XPATH_NODE_TYPE(nd) == LEPTRIS_NODE_ATTRIBUTE) {
        /* #2685 S4: attribute nodes are synthetic per-access wrappers
         * — the assessed type is keyed by (owner element, local
         * name), not by the wrapper pointer. */
        LeptrisAttributeNode* an = (LeptrisAttributeNode*)nd;
        if (an->owner && an->name) {
            const char* colon = strchr(an->name, ':');
            const char* local = colon ? colon + 1 : an->name;
            ty = xslt_type_map_lookup_attr(ctx->doc_types, an->owner,
                                           local);
        }
    } else {
        ty = xslt_type_map_lookup(ctx->doc_types, nd);
    }
    if (!ty) return plain;
    char mark = xpath_atomic_mark_for_type(ty);
    if (!mark) return plain;
    if (mark == 'B') {
        /* xs:boolean lexical 1/0/true/false → the short "t"/"f" the
         * \x03B carrier spells everywhere. */
        int truth = strcmp(plain, "1") == 0 ||
                    strcmp(plain, "true") == 0;
        free(plain);
        plain = leptris_strdup(truth ? "t" : "f");
    }
    size_t n = strlen(plain);
    char* out = (char*)malloc(n + 3);
    if (!out) return plain;
    out[0] = '\x03';
    out[1] = mark;
    memcpy(out + 2, plain, n + 1);
    free(plain);
    return out;
}

static char** collect_items(XPathContext* ctx, XPathASTNode** args,
                            size_t n, size_t i, size_t* out_n,
                            int* out_all_float, int atomize,
                            unsigned char** out_kinds) {
    *out_n = 0;
    if (out_all_float) *out_all_float = 0;
    struct leptris_xpath_result* r = xpath_evaluate(ctx, args[i]);
    if (!r) return NULL;
    char** items = NULL;
    size_t cnt = 0;
    int all_float = 1;
    if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value) {
        XPathNodeSet* ns = r->value.nodeset_value;
        size_t cap = ns->count ? ns->count : 1;
        items = (char**)malloc(cap * sizeof(char*));
        if (!items) { xpath_result_free(r); return NULL; }
        unsigned char* kinds = NULL;
        if (out_kinds) {
            *out_kinds = (unsigned char*)malloc(cap);
            kinds = *out_kinds;
            if (!kinds) {
                free(items);
                xpath_result_free(r);
                return NULL;
            }
        }
        for (size_t k = 0; k < ns->count; k++) {
            void* nd = ns->nodes[k];
            const char* mc = NULL;
            if ((int)XPATH_NODE_TYPE(nd) == LEPTRIS_NODE_TEXT)
                mc = ((XPathTextNode*)nd)->content;
            char** am = NULL;
            size_t an = 0;
            if (atomize && mc && xpath_carrier_is_array(mc) &&
                xpath_array_members_of(mc, &am, &an)) {
                for (size_t j = 0; j < an; j++) {
                    if (cnt == cap) {
                        cap *= 2;
                        char** grown = (char**)realloc(items,
                                                       cap * sizeof(char*));
                        if (!grown) {
                            for (size_t q = j; q < an; q++) free(am[q]);
                            free(am);
                            free_items(items, cnt);
                            xpath_result_free(r);
                            return NULL;
                        }
                        items = grown;
                        if (kinds) {
                            unsigned char* kg =
                                (unsigned char*)realloc(kinds, cap);
                            if (!kg) {
                                for (size_t q = j; q < an; q++)
                                    free(am[q]);
                                free(am);
                                free_items(items, cnt);
                                xpath_result_free(r);
                                return NULL;
                            }
                            kinds = kg;
                            *out_kinds = kg;
                        }
                    }
                    if (kinds) kinds[cnt] =
                        avg_kind_of(am[j] ? am[j] : "", 1);
                    /* Numeric sum/avg/min/max read the lexical:
                     * strip an array member's 2-byte type mark
                     * (\x03N11 -> 11) so the aggregates parse it. */
                    if (am[j] && am[j][0] == '\x03' && am[j][1] &&
                        (am[j][1] == 'N' || am[j][1] == 'O' ||
                         am[j][1] == 'D' || am[j][1] == 'B' ||
                         (am[j][1] == 'F' &&
                          !(am[j][2] == 'R' ||
                            (am[j][2] == 'N' && am[j][3] == '\x02'))) ||
                         strchr("TtYJKQHXWZdU", am[j][1]))) {
                        /* strip the mark in place (ownership of the
                         * string transfers to items) */
                        memmove(am[j], am[j] + 2, strlen(am[j] + 2) + 1);
                        items[cnt++] = am[j];
                    } else {
                        items[cnt++] = am[j] ? am[j]
                                             : leptris_strdup("");
                    }
                }
                free(am);
                continue;
            }
            /* Typed numeric members ride \x03F/\x03N/\x03D marks
             * (\x03FN\x02/\x03FR are closures, NOT floats); a
             * float-derived aggregate spells at float precision. */
            if ((int)XPATH_NODE_TYPE(nd) == LEPTRIS_NODE_TEXT) {
                int is_float = mc && mc[0] == '\x03' && mc[1] == 'F' &&
                               !(mc[2] == 'R' ||
                                 (mc[2] == 'N' && mc[3] == '\x02'));
                if (!is_float) all_float = 0;
            } else {
                all_float = 0;
            }
            if (kinds) kinds[cnt] = (mc || 1)
                ? avg_kind_of(mc, 1)
                : AVG_KIND_NON;
            char* t = get_node_text(nd);
            if (atomize)
                t = typed_node_atom(ctx, nd, t ? t : leptris_strdup(""));
            items[cnt++] = t ? t : leptris_strdup("");
        }
    } else {
        items = (char**)malloc(sizeof(char*));
        if (!items) { xpath_result_free(r); return NULL; }
        if (out_kinds) {
            *out_kinds = (unsigned char*)malloc(1);
            if (!*out_kinds) {
                free(items);
                xpath_result_free(r);
                return NULL;
            }
            if (r->atomic_type &&
                strcmp(r->atomic_type, "xs:float") == 0)
                **out_kinds = AVG_KIND_FLT;
            else if (r->atomic_type &&
                     strcmp(r->atomic_type, "xs:decimal") == 0)
                **out_kinds = AVG_KIND_DEC;
            else if (r->atomic_type &&
                     strcmp(r->atomic_type, "xs:hexBinary") == 0)
                **out_kinds = AVG_KIND_HEX;
            else if (r->atomic_type &&
                     strcmp(r->atomic_type, "xs:base64Binary") == 0)
                **out_kinds = AVG_KIND_B64;
            else {
                char* sc = scalar_str(r);
                /* Integer kind needs a NUMBER carrier: a STRING
                 * scalar with an integer lexical is untyped
                 * (xs:untypedAtomic("3") promotes to double —
                 * K-SeqAVGFunc-26), and a double 3.0 spells "3" —
                 * is_int is the discriminator. */
                int plain_int =
                    r->type == XPATH_RESULT_NUMBER &&
                    (r->is_int ||
                     (r->atomic_type &&
                      strcmp(r->atomic_type, "xs:integer") == 0)) &&
                    num_int_lexical(sc);
                **out_kinds = plain_int ? AVG_KIND_INT : AVG_KIND_DBL;
                if (sc) free(sc);
            }
        }
        if (!(r->atomic_type &&
              strcmp(r->atomic_type, "xs:float") == 0))
            all_float = 0;
        items[cnt++] = scalar_str(r);
    }
    xpath_result_free(r);
    *out_n = cnt;
    if (out_all_float && cnt) *out_all_float = all_float;
    (void)n;
    return items;
}

static void free_items(char** items, size_t n) {
    if (!items) return;
    for (size_t i = 0; i < n; i++) free(items[i]);
    free(items);
}

/* Marker-preserving collect: synthetic members keep their raw
 * content so the "N" numeric marker survives the round-trip
 * (get_node_text strips it). deep-equal's kind split then agrees
 * on both sides of reverse()/etc., and eq-based functions can
 * apply numeric semantics (NaN never matches, 2.0 == 2). */
static char** collect_items_raw(XPathContext* ctx, XPathASTNode** args,
                                size_t n, size_t i, size_t* out_n) {
    *out_n = 0;
    struct leptris_xpath_result* r = xpath_evaluate(ctx, args[i]);
    if (!r) return NULL;
    char** items = NULL;
    size_t cnt = 0;
    if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value) {
        XPathNodeSet* ns = r->value.nodeset_value;
        items = (char**)malloc((ns->count ? ns->count : 1) * sizeof(char*));
        if (!items) { xpath_result_free(r); return NULL; }
        for (size_t k = 0; k < ns->count; k++) {
            void* nd = ns->nodes[k];
            if (XPATH_NODE_TYPE(nd) == LEPTRIS_NODE_TEXT) {
                const char* c = ((XPathTextNode*)nd)->content;
                /* carrier-by-pointer: element carriers recover
                 * their markup for the item string. */
                void* cn = xpath_carrier_node_of(c ? c : "");
                if (cn) {
                    char* m = ctor_member_markup(cn);
                    items[cnt++] = m ? m : leptris_strdup("");
                } else {
                    items[cnt++] = leptris_strdup(c ? c : "");
                }
            } else {
                /* carrier-by-pointer: real ELEMENT and DOCUMENT members
                 * ride their NODE POINTER so callback identity
                 * (intersect dedup, fold-left-009/016, op("is")
                 * comparators over parse-xml documents — #2612)
                 * survives the channel. ONLY real DOM nodes: synthetic
                 * attribute/namespace nodes are heap-owned by this
                 * nodeset — a pointer carrier would dangle once it is
                 * freed (ASAN UAF in fn-subsequence); they keep the
                 * markup snapshot. */
                if ((int)XPATH_NODE_TYPE(nd) ==
                        (int)LEPTRIS_NODE_TYPE_ELEMENT ||
                    (int)XPATH_NODE_TYPE(nd) ==
                        (int)LEPTRIS_NODE_TYPE_DOCUMENT) {
                    char pc[24];
                    snprintf(pc, sizeof(pc), "\x03P%016llx",
                             (unsigned long long)(uintptr_t)nd);
                    items[cnt++] = leptris_strdup(pc);
                } else {
                    char* t = ctor_member_markup(nd);
                    items[cnt++] = t ? t : leptris_strdup("");
                }
            }
        }
    } else if (r->type == XPATH_RESULT_NUMBER) {
        /* XQuery-spelled doubles (shortest round-trip E form) when
         * the eval is XQuery-flavored — same rule as the sequence
         * operator's scalar spread. Decimals carry their canonical
         * lexical instead: the double lost the exact value
         * (distinct-values dedups on it). */
        char* s = r->decimal_lex
                      ? leptris_strdup(r->decimal_lex)
                      : (ctx->xquery_spelling && !r->is_int)
                            ? xpath_number_to_string_xq_typed(
                                  r->value.number_value,
                                  r->atomic_type &&
                                      strcmp(r->atomic_type,
                                             "xs:float") == 0)
                            : scalar_str(r);
        size_t sl = s ? strlen(s) : 0;
        items = (char**)malloc(sizeof(char*));
        if (!items) { free(s); xpath_result_free(r); return NULL; }
        char* m = (char*)malloc(sl + 3);
        if (m) {
            m[0] = '\x03';
            m[1] = (r->atomic_type &&
                    strcmp(r->atomic_type, "xs:float") == 0)
                       ? 'F'
                   : (r->atomic_type &&
                      strcmp(r->atomic_type, "xs:decimal") == 0)
                       ? 'D'
                   : (r->atomic_type &&
                      strcmp(r->atomic_type, "xs:double") == 0)
                       ? 'O' : 'N';
            if (sl) memcpy(m + 2, s, sl);
            m[2 + sl] = 0;
        }
        items[cnt++] = m ? m : leptris_strdup("");
        free(s);
    } else if (r->type == XPATH_RESULT_BOOLEAN) {
        /* "\x03B" keeps the type through the round-trip so the
         * sequence EBV sees the item, not node existence (paren
         * folding hands us the bare scalar here, not a nodeset).
         * Boolean payloads are the shared short "t"/"f". */
        const char* bp = r->value.boolean_value ? "t" : "f";
        char* m = (char*)malloc(strlen(bp) + 3);
        if (m) {
            m[0] = '\x03';
            m[1] = 'B';
            strcpy(m + 2, bp);
        }
        items = (char**)malloc(sizeof(char*));
        if (!items) { free(m); xpath_result_free(r); return NULL; }
        items[cnt++] = m ? m : leptris_strdup("");
    } else {
        items = (char**)malloc(sizeof(char*));
        if (!items) { xpath_result_free(r); return NULL; }
        /* Typed string-class atoms (QName, duration, hexBinary/
         * base64Binary, calendar) carry their \x03<mark> family so
         * distinct-values / map keys keep the atomic type; plain
         * xs:string / xs:anyURI / xs:untypedAtomic and the derived
         * string types stay unmarked. QName uses the canonical
         * expanded "{uri}local" lexical (#2612 slice 30:
         * distinct-values over path-step node-name() dedups by
         * expanded name). */
        char mark = 0;
        if (r->type == XPATH_RESULT_STRING && r->atomic_type &&
            strcmp(r->atomic_type, "xs:string") != 0 &&
            strcmp(r->atomic_type, "xs:anyURI") != 0 &&
            strcmp(r->atomic_type, "xs:untypedAtomic") != 0)
            mark = xpath_atomic_mark_for_type(r->atomic_type);
        if (mark == 'Z' && r->decimal_lex) {
            /* Dual QName carrier: lexical for display, canonical
             * {uri}local expanded name for value comparison/dedup. */
            const char* lex =
                r->value.string_value ? r->value.string_value : "";
            const char* canon = r->decimal_lex;
            size_t ll = strlen(lex), cl = strlen(canon);
            char* m = (char*)malloc(ll + cl + 4);
            if (m) {
                m[0] = '\x03';
                m[1] = 'Z';
                memcpy(m + 2, lex, ll);
                m[2 + ll] = '\x1A';
                memcpy(m + 3 + ll, canon, cl + 1);
            }
            items[cnt++] = m ? m : leptris_strdup("");
        } else if (mark) {
            char* body = scalar_str(r);
            size_t bl = body ? strlen(body) : 0;
            char* m = (char*)malloc(bl + 3);
            if (m) {
                m[0] = '\x03';
                m[1] = mark;
                if (bl) memcpy(m + 2, body, bl);
                m[2 + bl] = 0;
            }
            free(body);
            items[cnt++] = m ? m : leptris_strdup("");
        } else {
            items[cnt++] = scalar_str(r);
        }
    }
    xpath_result_free(r);
    *out_n = cnt;
    (void)n;
    return items;
}

/* Positional helpers (1-based; start may be <= 0, len NaN = to end). */
static void seq_from_items(struct leptris_xpath_result* seq, char** items,
                           size_t n, long start, long len) {
    if (start < 1) start = 1;
    for (long k = start - 1; k < (long)n; k++) {
        if (len >= 0 && k >= start - 1 + len) break;
        seq_push_str(seq, items[k]);
    }
}

/* ---- sequence functions ---- */

static struct leptris_xpath_result* fn_exists(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    struct leptris_xpath_result* r = xpath_evaluate(ctx, args[0]);
    if (!r) return NULL;   /* propagate the argument's error */
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_BOOLEAN);
    if (!out) { xpath_result_free(r); return NULL; }
    out->value.boolean_value =
        r->type == XPATH_RESULT_NODESET && r->value.nodeset_value &&
        r->value.nodeset_value->count > 0;
    if (r->type != XPATH_RESULT_NODESET && n)
        out->value.boolean_value = 1;   /* a scalar is one item */
    xpath_result_free(r);
    return out;
}

static struct leptris_xpath_result* fn_empty(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    struct leptris_xpath_result* r = fn_exists(ctx, args, n);
    if (!r) return NULL;
    r->value.boolean_value = !r->value.boolean_value;
    return r;
}

static struct leptris_xpath_result* fn_head(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    size_t cnt;
    /* Raw items preserve node identity (head-003/004/006): an element
     * in the input stays the same node in the singleton result. */
    char** items = collect_items_raw(ctx, args, n, 0, &cnt);
    if (!items) return NULL;
    struct leptris_xpath_result* out = seq_new();
    if (out && cnt) {
        const char* s = items[0];
        if (s && s[0] == '\x03' && s[1] == 'P' &&
            xpath_carrier_node_of(s)) {
            xpath_nodeset_add(out->value.nodeset_value,
                              xpath_carrier_node_of(s));
        } else {
            seq_push_str(out, s);
        }
    }
    free_items(items, cnt);
    return out;
}

static struct leptris_xpath_result* fn_tail(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    size_t cnt;
    char** items = collect_items(ctx, args, n, 0, &cnt, NULL, 0, NULL);
    if (!items) return NULL;
    struct leptris_xpath_result* out = seq_new();
    if (out) seq_from_items(out, items, cnt, 2, -1);
    free_items(items, cnt);
    return out;
}

static struct leptris_xpath_result* fn_reverse(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    size_t cnt;
    char** items = collect_items_raw(ctx, args, n, 0, &cnt);
    if (!items) return NULL;
    struct leptris_xpath_result* out = seq_new();
    if (out)
        for (size_t k = cnt; k > 0; k--) seq_push_item(out, items[k - 1]);
    free_items(items, cnt);
    return out;
}

/* fn:collection() — no default collection is defined in this
 * build: a dynamic error (Saxon FODC0002 parity), catchable. */
static struct leptris_xpath_result* fn_collection(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    (void)args;
    /* XSD 1.1 §3.12.4 CTA {test} dynamic context: the default
     * collection is the empty sequence (cta0022's empty(collection())). */
    if (n == 0 && ctx && ctx->xquery_context_is_root)
        return seq_new();
    (void)n;
    snprintf(ctx->error_msg, sizeof(ctx->error_msg),
             "No default collection has been defined");
    snprintf(ctx->error_code, sizeof(ctx->error_code), "FODC0002");
    return NULL;
}

static struct leptris_xpath_result* fn_unordered(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    size_t cnt;
    /* Raw items keep node identity through the copy (K2-SeqReverseFunc-3:
     * unordered(reverse((<a/>, <b/>))) stays a two-node sequence that
     * deep-equals the source sequence). */
    char** items = collect_items_raw(ctx, args, n, 0, &cnt);
    if (!items) return NULL;
    struct leptris_xpath_result* out = seq_new();
    if (out)
        for (size_t k = 0; k < cnt; k++) seq_push_item(out, items[k]);
    free_items(items, cnt);
    return out;
}

/* fn:data (F&O 2.4, #2183): atomization. ATOMIC sequences (the
 * engine's scalar/synthetic carriers) pass through — the XSD 1.1
 * assertion rows walk the itemized $value binding through it
 * (every $x in data($value) ...). REAL nodes are NOT atomized:
 * their typed values need the PSVI overlay the engine does not
 * build (#1712-wave residue) — the code-free error keeps the
 * assertion lane's not-enforced posture instead of assessing an
 * untyped guess as a typed class (assert013/014/016/017/022 hinge
 * on exactly that). The zero-argument form with NO context item is
 * XPDY0002 (assessed — §3.16.4's absent focus). */
static struct leptris_xpath_result* fn_data(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    if (n == 0) {
        /* XPath 4.0 context value (pipeline `->`, focus functions):
         * data() atomizes every item of the context value. */
        if (ctx->context_value) {
            XPathNodeSet* cv = (XPathNodeSet*)ctx->context_value;
            struct leptris_xpath_result* out = seq_new();
            if (!out) return NULL;
            char** items = (char**)calloc(cv->count ? cv->count : 1,
                                          sizeof(char*));
            if (!items) { xpath_result_free(out); return NULL; }
            size_t cnt = 0;
            for (size_t k = 0; k < cv->count; k++) {
                char* t = get_node_text(cv->nodes[k]);
                items[cnt++] = t ? t : leptris_strdup("");
            }
            seq_from_items(out, items, cnt, 1, -1);
            free_items(items, cnt);
            return out;
        }
        if (ctx->context_node) {
            char* t = get_node_text(ctx->context_node);
            char** items = (char**)calloc(1, sizeof(char*));
            if (!items) { free(t); return NULL; }
            items[0] = t ? t : leptris_strdup("");
            struct leptris_xpath_result* out = seq_new();
            if (!out) { free_items(items, 1); return NULL; }
            seq_from_items(out, items, 1, 1, -1);
            free_items(items, 1);
            return out;
        }
        if (ctx->context_size == 0) {
            snprintf(ctx->error_code, sizeof(ctx->error_code),
                     "XPDY0002");
            snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                     "data(): no context item");
            return NULL;
        }
        snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                 "data(): node atomization requires PSVI typing "
                 "(unsupported)");
        return NULL;
    }
    /* XSD 1.1 assertion data model: an element's assertions assess the
     * element BEFORE its own type annotation applies, so the assertion
     * ROOT is presented untyped — fn:data on it yields xs:untypedAtomic
     * and never a typed value (saxonData Assert014 `not(data(.) instance
     * of xs:date)` valid; Assert017/022 `data(.) instance of
     * xs:untypedAtomic` valid). Descendant nodes were already validated
     * and keep their typed reading (Assert018 `data(child::d[1]) instanceof
     * xs:date` valid — the lexical date heuristic). Mark the root-sourced
     * atom "\x03U" so `instance of` tells the two apart. */
    unsigned char* root_mask = NULL;
    size_t root_mask_n = 0;
    int mark_untyped = 0;
    {
        struct leptris_xpath_result* r = xpath_evaluate(ctx, args[0]);
        if (!r) return NULL;
        /* Atomizing real nodes yields xs:untypedAtomic items; mark
         * them "\x03U" so type-of/data see the untyped type. */
        if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value &&
            r->value.nodeset_value->count > 0) {
            XPathNodeSet* ns0 = r->value.nodeset_value;
            int all_real = 1;
            for (size_t i = 0; i < ns0->count; i++) {
                void* nd0 = ns0->nodes[i];
                if (!nd0 ||
                    (int)XPATH_NODE_TYPE(nd0) == LEPTRIS_NODE_TEXT) {
                    all_real = 0;
                    break;
                }
            }
            if (all_real && ctx->xpath40) mark_untyped = 1;
        }
        if (ctx->assert_data_model && ctx->context_node) {
            /* Mirror collect_items(atomize=1)'s per-node item layout:
             * an array carrier expands to its members, every other node
             * is one item. */
            if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value) {
                XPathNodeSet* ns = r->value.nodeset_value;
                size_t cap = ns->count ? ns->count : 1;
                root_mask = (unsigned char*)calloc(cap, 1);
                if (root_mask) {
                    size_t k = 0;
                    for (size_t i = 0; i < ns->count; i++) {
                        void* nd = ns->nodes[i];
                        const char* mc = NULL;
                        if (nd && (int)XPATH_NODE_TYPE(nd) == LEPTRIS_NODE_TEXT)
                            mc = ((XPathTextNode*)nd)->content;
                        char** am = NULL;
                        size_t an = 0;
                        if (mc && xpath_carrier_is_array(mc) &&
                            xpath_array_members_of(mc, &am, &an)) {
                            for (size_t j = 0; j < an; j++) {
                                if (k == cap) {
                                    size_t nc = cap * 2;
                                    unsigned char* grown =
                                        (unsigned char*)realloc(root_mask, nc);
                                    if (!grown) { k = cap + 1; break; }
                                    memset(grown + cap, 0, nc - cap);
                                    root_mask = grown;
                                    cap = nc;
                                }
                                root_mask[k++] = 0;
                            }
                            if (am) {
                                for (size_t j = 0; j < an; j++) free(am[j]);
                                free(am);
                            }
                            if (k > cap) break;   /* alloc miss: skip masking */
                            continue;
                        }
                        if (k == cap) {
                            size_t nc = cap * 2;
                            unsigned char* grown =
                                (unsigned char*)realloc(root_mask, nc);
                            if (!grown) { k = cap + 1; break; }
                            memset(grown + cap, 0, nc - cap);
                            root_mask = grown;
                            cap = nc;
                        }
                        root_mask[k++] = (nd && nd == ctx->context_node) ? 1 : 0;
                    }
                    root_mask_n = (k > cap) ? 0 : k;
                }
            }
        }
        xpath_result_free(r);
    }
    size_t cnt;
    /* atomize=1: array carriers decompose (fn:avg's member
     * discipline) */
    char** items = collect_items(ctx, args, n, 0, &cnt, NULL, 1, NULL);
    if (!items) { free(root_mask); return NULL; }
    if (root_mask && root_mask_n == cnt) {
        for (size_t i = 0; i < cnt; i++) {
            if (!root_mask[i] || !items[i]) continue;
            size_t l = strlen(items[i]);
            char* marked = (char*)malloc(l + 3);
            if (!marked) continue;
            marked[0] = '\x03';
            marked[1] = 'U';
            memcpy(marked + 2, items[i], l + 1);
            free(items[i]);
            items[i] = marked;
        }
    }
    if (mark_untyped && items) {
        for (size_t i = 0; i < cnt; i++) {
            if (!items[i] || items[i][0] == '\x03') continue;
            size_t l = strlen(items[i]);
            char* marked = (char*)malloc(l + 3);
            if (!marked) continue;
            marked[0] = '\x03';
            marked[1] = 'U';
            memcpy(marked + 2, items[i], l + 1);
            free(items[i]);
            items[i] = marked;
        }
    }
    free(root_mask);
    struct leptris_xpath_result* out = seq_new();
    if (out) seq_from_items(out, items, cnt, 1, -1);
    free_items(items, cnt);
    return out;
}

static struct leptris_xpath_result* fn_subsequence(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    size_t cnt;
    char** items = collect_items_raw(ctx, args, n, 0, &cnt);
    if (!items) return NULL;
    struct leptris_xpath_result* sv = xpath_evaluate(ctx, args[1]);
    double sd = sv ? leptris_xpath_result_number(sv) : 0;
    double ld = 0;
    if (n >= 3) {
        struct leptris_xpath_result* lv = xpath_evaluate(ctx, args[2]);
        ld = lv ? leptris_xpath_result_number(lv) : 0;
        if (lv) leptris_xpath_result_free(lv);
    }
    if (sv) leptris_xpath_result_free(sv);
    struct leptris_xpath_result* out = seq_new();
    if (out) {
        /* F&O window in position space: item p (1-based) is in the
         * result iff round(start) <= p and, 3-arg form, also
         * p < round(start) + round(len). NaN start is empty per
         * F&O (cbcl-subsequence-003) — NOT a synonym for 1.
         * Positions are NOT clamped to 1 — a negative start with a
         * short length covers no positive position
         * (cbcl-subsequence-009). start/len round half toward
         * +infinity like fn:round (K2-SeqSubsequenceFunc-5: 1.8 ->
         * 2). */
        if (sd != sd) {
            free_items(items, cnt);
            return out;
        }
        double start = floor(sd + 0.5);
        double len = 0;
        int has_len = 0;
        if (n >= 3) {
            /* NaN length or negative length: empty */
            if (ld != ld || ld < 0) {
                free_items(items, cnt);
                return out;
            }
            len = floor(ld + 0.5);
            has_len = 1;
        }
        for (size_t k = 0; k < cnt; k++) {
            double p = (double)(k + 1);
            /* The spec's own window: p >= round(start) and, 3-arg
             * form, p < round(start) + round(len). The sum can be
             * NaN (-INF + INF) making every comparison false ->
             * empty (cbcl-subsequence-001), so the membership test
             * must stay NaN-safe — no early break. The 2-arg form
             * has no upper bound (cbcl-subsequence-004: start=-INF
             * selects everything; a sentinel length would collide
             * with -inf + finite = -inf). */
            if (!(p >= start)) continue;
            if (has_len && !(p < start + len)) continue;
            seq_push_str(out, items[k]);
        }
    }
    free_items(items, cnt);
    return out;
}

static struct leptris_xpath_result* fn_remove(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    size_t cnt;
    char** items = collect_items_raw(ctx, args, n, 0, &cnt);
    if (!items) return NULL;
    struct leptris_xpath_result* iv = xpath_evaluate(ctx, args[1]);
    long drop = iv ? (long)leptris_xpath_result_number(iv) : 0;
    if (iv) leptris_xpath_result_free(iv);
    struct leptris_xpath_result* out = seq_new();
    if (out)
        for (size_t k = 0; k < cnt; k++)
            if ((long)(k + 1) != drop) seq_push_str(out, items[k]);
    free_items(items, cnt);
    return out;
}

static struct leptris_xpath_result* fn_insert_before(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    size_t cnt;
    /* Raw items keep the typed carriers (\x03F float shortest
     * lexical, \x03T/\x03t/\x03E calendar marks) through the splice
     * (fn-insert-before-mix-args-008/018/019/020). */
    char** items = collect_items_raw(ctx, args, n, 0, &cnt);
    if (!items) return NULL;
    struct leptris_xpath_result* iv = xpath_evaluate(ctx, args[1]);
    double pos = iv ? leptris_xpath_result_number(iv) : 1.0;
    if (iv) leptris_xpath_result_free(iv);
    size_t icnt;
    char** ins = collect_items_raw(ctx, args, n, 2, &icnt);
    struct leptris_xpath_result* out = seq_new();
    /* F&O: position < 1 inserts at 1; a position beyond the tail
     * inserts at the end (K-SeqInsertBeforeFunc-5/10/14/15). The
     * clamp runs in double space so out-of-long-range positions
     * (fn-insert-before-001..008: 2^64, LONG_MAX, …) cannot
     * overflow the integer conversion. */
    size_t at;
    if (pos != pos || pos < 1.0)
        at = 1;
    else if (pos >= (double)cnt + 1.0)
        at = cnt + 1;
    else
        at = (size_t)pos;
    if (out && ins) {
        for (size_t k = 1; k <= cnt + icnt; k++) {
            if (k == at)
                for (size_t j = 0; j < icnt; j++) seq_push_str(out, ins[j]);
            if (k <= cnt) seq_push_str(out, items[k - 1]);
        }
    }
    free_items(items, cnt);
    free_items(ins, icnt);
    return out;
}

static struct leptris_xpath_result* fn_index_of(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    size_t cnt;
    char** items = collect_items_raw(ctx, args, n, 0, &cnt);
    if (!items) return NULL;
#if LEPTRIS_HAS_DUCET
    leptris_collation coll;
    int coll_routed = 0;
    if (n > 2 &&
        collation_arg_maybe(ctx, args, 2, &coll, &coll_routed) != 0) {
        free_items(items, cnt);
        return NULL;
    }
#else
    if (n > 2) {
        struct leptris_xpath_result* c = xpath_evaluate(ctx, args[2]);
        if (!c) { free_items(items, cnt); return NULL; }
        leptris_xpath_result_free(c);
    }
#endif
    struct leptris_xpath_result* v = xpath_evaluate(ctx, args[1]);
    char* needle = NULL;
    if (v && v->type == XPATH_RESULT_BOOLEAN) {
        /* B-marked members must match B-marked needles (shared short
         * "t"/"f" payload). */
        const char* bp = v->value.boolean_value ? "t" : "f";
        needle = (char*)malloc(strlen(bp) + 3);
        if (needle) {
            needle[0] = '\x03';
            needle[1] = 'B';
            strcpy(needle + 2, bp);
        } else {
            needle = leptris_strdup("");
        }
    } else if (v && v->type == XPATH_RESULT_NUMBER) {
        char* s = v->decimal_lex
                      ? leptris_strdup(v->decimal_lex)
                      : (ctx->xquery_spelling && !v->is_int)
                            ? xpath_number_to_string_xq_typed(
                                  v->value.number_value,
                                  v->atomic_type &&
                                      strcmp(v->atomic_type,
                                             "xs:float") == 0)
                            : scalar_str(v);
        size_t sl = s ? strlen(s) : 0;
        needle = (char*)malloc(sl + 3);
        if (needle) {
            needle[0] = '\x03';
            needle[1] = (v->atomic_type &&
                         strcmp(v->atomic_type, "xs:float") == 0)
                            ? 'F'
                        : (v->atomic_type &&
                           strcmp(v->atomic_type, "xs:decimal") == 0)
                            ? 'D' : 'N';
            if (sl) memcpy(needle + 2, s, sl);
            needle[2 + sl] = 0;
        } else {
            needle = leptris_strdup("");
        }
        free(s);
    } else {
        needle = v ? scalar_str(v) : NULL;
        /* A variable-bound search value rides a nodeset of synthetic
         * items (scalar_str has no nodeset case): atomize its single
         * item, preserving any typed mark (#2612 slice 27:
         * index-of($days, $n) in a closure). */
        if (!needle && v && v->type == XPATH_RESULT_NODESET &&
            v->value.nodeset_value &&
            v->value.nodeset_value->count >= 1) {
            size_t sn = 0;
            char** sv = collect_items_raw(ctx, args, n, 1, &sn);
            if (sv && sn >= 1) {
                needle = sv[0];
                sv[0] = NULL;
            }
            if (sv) free_items(sv, sn);
        }
    }
    struct leptris_xpath_result* out = seq_new();
    if (out && needle)
        for (size_t k = 0; k < cnt; k++) {
            int eq;
#if LEPTRIS_HAS_DUCET
            if (plain_str(items[k]) && plain_str(needle)) {
                if (coll_routed < 0) {
                    collation_needed_error(ctx);
                    xpath_result_free(out);
                    out = NULL;
                    break;
                }
                if (coll_routed)
                    eq = str_eq_coll(items[k], needle, &coll);
                else
                    eq = leptris_atom_seq_eq_n(items[k], needle, 0);
            } else
#endif
                eq = leptris_atom_seq_eq_n(items[k], needle, 0);
            if (out && eq) seq_push_num(out, (double)(k + 1));
        }
    free(needle);
    if (v) leptris_xpath_result_free(v);
    free_items(items, cnt);
    return out;
}

/* ISO-8601 duration value space: (months, seconds). Returns 1 when
 * s is a duration lexical form. */
static int dur_ms_parse(const char* s, double* out_m, double* out_s) {
    const char* p = s;
    int neg = (*p == '-');
    if (neg) p++;
    if (*p != 'P') return 0;
    p++;
    double m = 0, sec = 0;
    int in_time = 0, any = 0;
    while (*p) {
        if (*p == 'T') {
            in_time = 1;
            p++;
            any = 0;
            continue;
        }
        if (!isdigit((unsigned char)*p) && *p != '.') return 0;
        double v = strtod(p, (char**)&p);
        char d = *p;
        if (!d) return 0;
        p++;
        double sign = neg ? -1.0 : 1.0;
        if (!in_time) {
            if (d == 'Y') { m += sign * v * 12; any = 1; }
            else if (d == 'M') { m += sign * v; any = 1; }
            else if (d == 'D') { sec += sign * v * 86400; any = 1; }
            else return 0;
        } else {
            if (d == 'H') { sec += sign * v * 3600; any = 1; }
            else if (d == 'M') { sec += sign * v * 60; any = 1; }
            else if (d == 'S') { sec += sign * v; any = 1; }
            else return 0;
        }
    }
    if (!any) return 0;
    *out_m = m;
    *out_s = sec;
    return 1;
}

/* XSD canonical duration spelling: whole-value sign, no zero
 * components, all-zero -> "PT0S". */
static char* dur_canonical(const char* s) {
    double m, sec;
    if (!dur_ms_parse(s, &m, &sec)) return NULL;
    int neg = (m < 0 || sec < 0);
    double am = fabs(m), as = fabs(sec);
    long long years = (long long)(am / 12);
    long long months = (long long)am - years * 12;
    long long days = (long long)(as / 86400);
    double rem = as - days * 86400;
    long long hours = (long long)(rem / 3600);
    rem -= hours * 3600;
    long long mins = (long long)(rem / 60);
    double secs = rem - mins * 60;
    if (secs > 0 && secs == (double)(long long)secs)
        secs = (double)(long long)secs;
    char buf[96];
    int w = snprintf(buf, sizeof(buf), "%sP", neg ? "-" : "");
    if (years) w += snprintf(buf + w, sizeof(buf) - w, "%lldY", years);
    if (months) w += snprintf(buf + w, sizeof(buf) - w, "%lldM", months);
    if (days) w += snprintf(buf + w, sizeof(buf) - w, "%lldD", days);
    if (hours || mins || secs || (!years && !months && !days)) {
        w += snprintf(buf + w, sizeof(buf) - w, "T");
        if (hours) w += snprintf(buf + w, sizeof(buf) - w, "%lldH", hours);
        if (mins) w += snprintf(buf + w, sizeof(buf) - w, "%lldM", mins);
        if (secs || (!hours && !mins))
            w += snprintf(buf + w, sizeof(buf) - w, "%.12gS", secs);
    }
    return leptris_strdup(buf);
}

static struct leptris_xpath_result* fn_distinct_values(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    size_t cnt;
    char** items = collect_items_raw(ctx, args, n, 0, &cnt);
    if (!items) return NULL;
#if LEPTRIS_HAS_DUCET
    leptris_collation dvc;
    int dv_routed = 0;
    if (n > 1 &&
        collation_arg_maybe(ctx, args, 1, &dvc, &dv_routed) != 0) {
        free_items(items, cnt);
        return NULL;
    }
#else
    if (n > 1) {
        struct leptris_xpath_result* c = xpath_evaluate(ctx, args[1]);
        if (!c) { free_items(items, cnt); return NULL; }
        leptris_xpath_result_free(c);
    }
#endif
    struct leptris_xpath_result* out = seq_new();
    /* Dedup compares against KEPT items only: promotion eq is
     * non-transitive (float~decimal~double while float!~double), so
     * comparing against all earlier items over-collapses and breaks
     * fn-distinct-values-1's pairwise assertion (Bugzilla 5183). */
    size_t* kept = cnt ? (size_t*)malloc(cnt * sizeof(size_t)) : NULL;
    size_t n_kept = 0;
    if (out && cnt && !kept) { xpath_result_free(out); out = NULL; }
    if (out)
        for (size_t k = 0; k < cnt; k++) {
            int dup = 0;
            double mk = 0, sk = 0;
            int marked_dur = items[k][0] == '\x03' && items[k][1] == 'd';
            const char* durs = marked_dur ? items[k] + 2 : items[k];
            /* only typed duration carriers value-dedup as durations;
             * an untypedAtomic string that happens to look like one
             * stays in the string family (cbcl-002 pairs) */
            int dk = marked_dur ? dur_ms_parse(durs, &mk, &sk) : 0;
            for (size_t j2 = 0; j2 < n_kept && !dup; j2++) {
                size_t j = kept[j2];
                if (dk) {
                    /* xs:duration eq compares the value space
                     * (months, seconds) across the duration
                     * subtypes (cbcl-distinct-values-013) */
                    const char* durj =
                        (items[j][0] == '\x03' && items[j][1] == 'd')
                            ? items[j] + 2 : items[j];
                    double mj = 0, sj = 0;
                    if (dur_ms_parse(durj, &mj, &sj) &&
                        mj == mk && sj == sk)
                        dup = 1;
                } else {
                    /* untypedAtomic vs PLAIN string: the untyped
                     * operand casts to xs:string — lexical eq
                     * (Saxon keeps {untyped+string} + {typed} per
                     * value in cbcl-distinct-values-002). */
                    int ku = items[k][0] == '\x03' && items[k][1] == 'U';
                    int ju = items[j][0] == '\x03' && items[j][1] == 'U';
                    if (ku != ju) {
                        const char* ulex =
                            (ku ? items[k] : items[j]) + 2;
                        const char* other = ku ? items[j] : items[k];
                        if (!(other[0] == '\x03' && other[1]))
                            dup = strcmp(ulex, other) == 0;
                    }
                    if (!dup) {
#if LEPTRIS_HAS_DUCET
                        if (plain_str(items[k]) && plain_str(items[j]) &&
                            dv_routed != 0) {
                            if (dv_routed < 0) {
                                collation_needed_error(ctx);
                                xpath_result_free(out);
                                out = NULL;
                                dup = 1;
                            } else {
                                dup = str_eq_coll(items[k], items[j],
                                                  &dvc);
                            }
                        } else
#endif
                            dup = leptris_atom_seq_eq_n(items[k],
                                                        items[j], 1);
                    }
                }
            }
            if (!dup) {
                /* duration survivors spell canonically
                 * (dayTimeDuration P0D -> "PT0S") */
                char* push =
                    dk ? dur_canonical(durs)
                       : (marked_dur ? leptris_strdup(items[k]) : NULL);
                kept[n_kept++] = k;
                seq_push_str(out, push ? push : items[k]);
                free(push);
            }
        }
    free(kept);
    free_items(items, cnt);
    return out;
}

/* Numeric aggregation over items; strings that are not numbers
 * coerce to NaN per XPath number(). */
static struct leptris_xpath_result* fn_avg_min_max(XPathContext* ctx,
        XPathASTNode** args, size_t n, int which) {
    size_t cnt;
    int all_float = 0;
    unsigned char* kinds = NULL;
    char** items = collect_items(ctx, args, n, 0, &cnt, &all_float, 1,
                                 &kinds);
    if (!items) return NULL;
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_NUMBER);
    if (!out) {
        free_items(items, cnt);
        free(kinds);
        return NULL;
    }
    if (!cnt) {
        free_items(items, cnt);
        free(kinds);
        xpath_result_free(out);
        if (ctx->xquery_spelling)
            return xpath_result_new(XPATH_RESULT_NODESET);
        out = xpath_result_new(XPATH_RESULT_NUMBER);
        if (out) out->value.number_value = 0;
        return out;
    }
    /* yearMonthDuration averaging: months / count, formatted by
     * the shared months formatter (cbcl-avg-006: P1Y). The parser
     * rejects forms with nonzero time components, so dayTime
     * durations fall through to the seconds branch below. */
    if (which == 1) {
        double tot = 0;
        int all_ymd = 1;
        for (size_t k = 0; k < cnt && all_ymd; k++) {
            double mm;
            if (leptris_dur_try_months(items[k], &mm)) tot += mm;
            else all_ymd = 0;
        }
        if (all_ymd) {
            char mbuf[64];
            xpath_result_free(out);
            out = xpath_result_new(XPATH_RESULT_STRING);
            if (out) {
                leptris_dur_format_months(tot / (double)cnt, mbuf,
                                          sizeof mbuf);
                out->value.string_value = leptris_strdup(mbuf);
                out->atomic_type = "xs:yearMonthDuration";
            }
            free_items(items, cnt);
            free(kinds);
            return out;
        }
    }
    /* min/max over xs:hexBinary / xs:base64Binary: compare by octets
     * and return the winning original item with its binary type
     * (hexBinary-lt-14/gt-14, PR2168 cross-type ordering). */
    if (which >= 2 && kinds) {
        int all_bin = 1;
        for (size_t k = 0; k < cnt && all_bin; k++)
            if (kinds[k] != AVG_KIND_HEX && kinds[k] != AVG_KIND_B64)
                all_bin = 0;
        if (all_bin && cnt > 0) {
            size_t bi = 0;
            for (size_t k = 1; k < cnt; k++) {
                int c = xpath_binary_compare(
                    kinds[k] == AVG_KIND_B64, items[k],
                    kinds[bi] == AVG_KIND_B64, items[bi]);
                if ((which == 2 && c < 0) || (which == 3 && c > 0))
                    bi = k;
            }
            xpath_result_free(out);
            out = xpath_result_new(XPATH_RESULT_STRING);
            if (out) {
                out->value.string_value = leptris_strdup(items[bi]);
                out->atomic_type = kinds[bi] == AVG_KIND_B64
                                       ? "xs:base64Binary"
                                       : "xs:hexBinary";
            }
            free_items(items, cnt);
            free(kinds);
            return out;
        }
    }
    /* min/max over yearMonthDuration items compare months and spell
     * canonically through the months formatter; the result is
     * duration-typed (fn-max-6/7, fn-min-6/7, cbcl-max-015). */
    if (which >= 2) {
        double m0;
        int all_ymd = 1;
        for (size_t k = 0; k < cnt && all_ymd; k++)
            if (!leptris_dur_try_months(items[k], &m0)) all_ymd = 0;
        if (all_ymd && cnt > 0) {
            double bm = 0;
            for (size_t k = 0; k < cnt; k++) {
                double mk;
                leptris_dur_try_months(items[k], &mk);
                if (k == 0 || (which == 2 && mk < bm) ||
                    (which == 3 && mk > bm)) bm = mk;
            }
            char mbuf[64];
            xpath_result_free(out);
            out = xpath_result_new(XPATH_RESULT_STRING);
            if (out) {
                leptris_dur_format_months(bm, mbuf, sizeof mbuf);
                out->value.string_value = leptris_strdup(mbuf);
                out->atomic_type = "xs:yearMonthDuration";
            }
            free_items(items, cnt);
            free(kinds);
            return out;
        }
    }
    /* min/max over dayTimeDuration items pick by seconds and return
     * the ORIGINAL lexical item (F&O: fn:min#3); avg over durations
     * divides the total seconds and formats (fn-avg-4). */
    if (which >= 1) {
        double s0;
        int all_dur = 1;
        for (size_t k = 0; k < cnt && all_dur; k++)
            if (!leptris_dur_try_seconds(items[k], &s0)) all_dur = 0;
        if (all_dur && cnt > 0) {
            size_t bi = 0;
            double bs = 0, tot = 0;
            for (size_t k = 0; k < cnt; k++) {
                double sk;
                leptris_dur_try_seconds(items[k], &sk);
                tot += sk;
                if (k == 0 ||
                    (which == 2 && sk < bs) ||
                    (which == 3 && sk > bs)) { bs = sk; bi = k; }
            }
            xpath_result_free(out);
            /* fn:avg over durations: total seconds / count, spelled
             * by the shared duration formatter (fn-avg-4: PT5H30M). */
            if (which == 1) {
                char dbuf[64];
                out = xpath_result_new(XPATH_RESULT_STRING);
                if (out) {
                    leptris_dur_format(tot / (double)cnt, dbuf,
                                       sizeof dbuf);
                    out->value.string_value = leptris_strdup(dbuf);
                    out->atomic_type = "xs:dayTimeDuration";
                }
                free_items(items, cnt);
                free(kinds);
                return out;
            }
            out = xpath_result_new(XPATH_RESULT_STRING);
            if (out) {
                out->value.string_value = leptris_strdup(items[bi]);
                out->atomic_type = "xs:dayTimeDuration";
            }
            free_items(items, cnt);
            free(kinds);
            return out;
        }
    }
    /* min/max over xs:boolean: false < true, and the result is a
     * boolean — a string "false" would EBV truthy at every
     * assert-false site (cbcl-max-001, cbcl-min-002). */
    if (which >= 2) {
        int all_bool = 1, any_true = 0, all_true = 1;
        for (size_t k = 0; k < cnt && all_bool; k++) {
            if (strcmp(items[k], "true") == 0) {
                any_true = 1;
            } else if (strcmp(items[k], "false") != 0) {
                all_bool = 0;
            } else {
                all_true = 0;
            }
        }
        if (all_bool && cnt > 0) {
            xpath_result_free(out);
            out = xpath_result_new(XPATH_RESULT_BOOLEAN);
            if (out) out->value.boolean_value =
                (which == 3) ? any_true : all_true;
            free_items(items, cnt);
            free(kinds);
            return out;
        }
    }
    /* fn:avg numeric promotion ladder (F&O 15.2): compute in the
     * widest type present. double/untyped -> plain double (existing
     * behavior, no type label); float present (no double) ->
     * xs:float result with float32-rounded float items; decimal
     * present (no float) -> xs:decimal label; all-integer ->
     * int64-exact sum with exact decimal division spelling (a
     * double carrier loses digits past 2^53: fn-avgintg2args). */
    if (which == 1 && kinds) {
        int any_dbl = 0, any_flt = 0, any_dec = 0, all_int = 1;
        int fallthrough = 0;
        for (size_t k = 0; k < cnt; k++) {
            switch (kinds[k]) {
                case AVG_KIND_INT: break;
                case AVG_KIND_DBL: any_dbl = 1; all_int = 0; break;
                case AVG_KIND_FLT: any_flt = 1; all_int = 0; break;
                case AVG_KIND_DEC: any_dec = 1; all_int = 0; break;
                default: fallthrough = 1;
            }
        }
        if (!fallthrough && all_int) {
            long long isum = 0;
            int ovf = 0;
            for (size_t k = 0; k < cnt && !ovf; k++) {
                errno = 0;
                char* e = NULL;
                long long v = strtoll(items[k], &e, 10);
                if (errno || e == items[k] || *e)
                    ovf = 1;
                else if ((v > 0 && isum > INT64_MAX - v) ||
                         (v < 0 && isum < INT64_MIN - v))
                    ovf = 1;
                else
                    isum += v;
            }
            if (!ovf) {
                long long c = (long long)cnt;
                long long q = isum / c, r = isum % c;
                char buf[64];
                int ok = 1;
                if (r == 0) {
                    snprintf(buf, sizeof buf, "%lld", q);
                } else {
                    /* Exact decimal division by long division on
                     * the remainder; give up (fall back to double)
                     * when the fraction does not terminate within
                     * 18 digits. C truncation keeps q <= 0 for a
                     * negative dividend, so the sign rides q —
                     * except |sum| < count, where q == 0. */
                    unsigned long long rem =
                        (unsigned long long)(r < 0 ? -r : r);
                    char frac[20];
                    int nd = 0;
                    while (rem && nd < 18) {
                        rem *= 10;
                        frac[nd++] =
                            (char)('0' + rem / (unsigned long long)c);
                        rem %= (unsigned long long)c;
                    }
                    if (rem) ok = 0;
                    else {
                        frac[nd] = 0;
                        if (q == 0)
                            snprintf(buf, sizeof buf, "%s0.%s",
                                     isum < 0 ? "-" : "", frac);
                        else
                            snprintf(buf, sizeof buf, "%lld.%s",
                                     q, frac);
                    }
                }
                if (ok) {
                    free_items(items, cnt);
                    free(kinds);
                    xpath_result_free(out);
                    out = xpath_result_new(XPATH_RESULT_STRING);
                    if (out) {
                        out->value.string_value = leptris_strdup(buf);
                        out->atomic_type = "xs:decimal";
                    }
                    return out;
                }
            }
        } else if (!fallthrough && any_flt && !any_dbl) {
            /* F&O: when xs:float is the common type, EVERY item
             * converts to xs:float before summing (Saxon computes
             * the float32-converted addends in double, then the
             * result is xs:float): the lexical of
             * xs:float("-3.4028235E38") is NOT the float32's value
             * (fn-avg-mix-args-012), and the decimal addend in
             * fn-avg-mix-args-013/015 must round through float32
             * too — summing the raw double -1e18 leaves the result
             * outside the float32 lattice. */
            double facc = 0;
            for (size_t k = 0; k < cnt; k++) {
                double d = strtod(items[k], NULL);
                facc += (double)(float)d;
            }
            free_items(items, cnt);
            free(kinds);
            xpath_result_free(out);
            out = xpath_result_new(XPATH_RESULT_NUMBER);
            if (out) {
                out->value.number_value = facc / (double)cnt;
                out->atomic_type = "xs:float";
            }
            return out;
        } else if (!fallthrough && any_dec && !any_dbl) {
            /* value computed by the generic loop below */
            out->atomic_type = "xs:decimal";
        } else if (!fallthrough && any_dbl) {
            /* xs:double in the mix: label the result so typeswitch
             * sees it (cbcl-avg-008); value stays the generic
             * double accumulation. NOTE the guard order above: the
             * float branch is gated on !any_dbl, so the ladder
             * checks widest-first — float+double routes HERE, not
             * to the float path. */
            out->atomic_type = "xs:double";
        }
        free(kinds);
        kinds = NULL;
    }

    double acc = 0, best = 0;
    size_t numeric = 0;
    int first = 1;
    /* F&O: max/min over non-numeric items (xs:string, xs:anyURI)
     * compare in codepoint order and return the extreme ITEM. */
    int all_str = (cnt > 0);
    /* Any numeric NaN in the input forces the NaN result — the
     * comparison operators never select it (d > best is false for
     * NaN), so it is tracked explicitly (K-SeqMAXFunc-27). */
    int has_nan = 0;
    for (size_t k = 0; k < cnt; k++) {
        char* end = NULL;
        double d = strtod(items[k], &end);
        int is_num = items[k][0] != '\0' && end != items[k] &&
                     *end == '\0';
        if (is_num) {
            all_str = 0;
            if (isnan(d)) has_nan = 1;
        }
        if (items[k][0] == '\0') d = 0;   /* empty string -> NaN in spec; treat 0 */
        acc += d;
        if (first) { best = d; first = 0; }
        else if (which == 2 && d < best) best = d;   /* min */
        else if (which == 3 && d > best) best = d;   /* max */
        numeric++;
    }
    if (which >= 2 && has_nan) best = NAN;
    if (which >= 2 && all_str) {
        size_t bi = 0;
        for (size_t k = 1; k < cnt; k++) {
            int c = strcmp(items[k], items[bi]);
            if ((which == 2 && c < 0) || (which == 3 && c > 0)) bi = k;
        }
        xpath_result_free(out);
        out = xpath_result_new(XPATH_RESULT_STRING);
        if (out)
            out->value.string_value = leptris_strdup(items[bi]);
        free_items(items, cnt);
        free(kinds);
        return out;
    }
    out->value.number_value = (which == 1) ? acc / (double)numeric : best;
    /* Float-derived aggregates spell at float precision (the
     * fn-*-flt1args battery). */
    if (all_float && out->type == XPATH_RESULT_NUMBER)
        out->atomic_type = "xs:float";
    /* fn:min/max label the result with the promoted input type so
     * typeswitch / instance of discriminate the numeric subtype
     * (fn-min/max-10: integer -> decimal -> float -> double as the
     * prefix grows). Widest-first, same ladder as fn:avg. */
    if (which >= 2 && kinds && out->type == XPATH_RESULT_NUMBER &&
        !out->atomic_type) {
        int a_dbl = 0, a_flt = 0, a_dec = 0, a_int = 1;
        for (size_t k = 0; k < cnt; k++) {
            switch (kinds[k]) {
                case AVG_KIND_INT: break;
                case AVG_KIND_DBL: a_dbl = 1; a_int = 0; break;
                case AVG_KIND_FLT: a_flt = 1; a_int = 0; break;
                case AVG_KIND_DEC: a_dec = 1; a_int = 0; break;
                default: a_int = 0; break;
            }
        }
        if (a_int) out->atomic_type = "xs:integer";
        else if (a_dbl) out->atomic_type = "xs:double";
        else if (a_flt) out->atomic_type = "xs:float";
        else if (a_dec) out->atomic_type = "xs:decimal";
    }
    free_items(items, cnt);
    free(kinds);
    return out;
}

static struct leptris_xpath_result* fn_avg(XPathContext* c,
        XPathASTNode** a, size_t n) {
    return fn_avg_min_max(c, a, n, 1);
}
static struct leptris_xpath_result* fn_min(XPathContext* c,
        XPathASTNode** a, size_t n) {
    return fn_avg_min_max(c, a, n, 2);
}
static struct leptris_xpath_result* fn_max(XPathContext* c,
        XPathASTNode** a, size_t n) {
    return fn_avg_min_max(c, a, n, 3);
}

/* ---- cardinality checks ---- */

static struct leptris_xpath_result* fn_cardinality(XPathContext* ctx,
        XPathASTNode** args, size_t n, int min, int max) {
    struct leptris_xpath_result* r = xpath_evaluate(ctx, args[0]);
    if (!r) return NULL;
    size_t cnt = 1;
    if (r->type == XPATH_RESULT_NODESET)
        cnt = r->value.nodeset_value ? r->value.nodeset_value->count : 0;
    if ((int)cnt < min || (max >= 0 && (int)cnt > max)) {
        /* F&O 3.1: zero-or-one -> FORG0003, one-or-more -> FORG0004,
         * exactly-one -> FORG0005. */
        const char* code = (min == 0) ? "FORG0003"
                         : (max < 0) ? "FORG0004"
                                     : "FORG0005";
        snprintf(ctx->error_code, sizeof(ctx->error_code), "%s", code);
        snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                 "Cardinality violation: sequence has %zu items", cnt);
        xpath_result_free(r);
        return NULL;
    }
    return r;
}

static struct leptris_xpath_result* fn_zero_or_one(XPathContext* c,
        XPathASTNode** a, size_t n) { return fn_cardinality(c, a, n, 0, 1); }
static struct leptris_xpath_result* fn_one_or_more(XPathContext* c,
        XPathASTNode** a, size_t n) { return fn_cardinality(c, a, n, 1, -1); }
static struct leptris_xpath_result* fn_exactly_one(XPathContext* c,
        XPathASTNode** a, size_t n) { return fn_cardinality(c, a, n, 1, 1); }

/* ---- math ---- */

static struct leptris_xpath_result* fn_math1(XPathContext* ctx,
        XPathASTNode** args, size_t n, double (*f)(double)) {
    struct leptris_xpath_result* r = xpath_evaluate(ctx, args[0]);
    if (!r) return NULL;
    /* ceiling(()) is the empty sequence on the XQuery surface
     * (K-CeilingFunc-3); XPath 1.0 coercion gives NaN. */
    if (ctx->xquery_spelling &&
        r->type == XPATH_RESULT_NODESET &&
        (!r->value.nodeset_value ||
         r->value.nodeset_value->count == 0)) {
        leptris_xpath_result_free(r);
        return xpath_result_new(XPATH_RESULT_NODESET);
    }
    int fl = xpath_result_is_float(r);
    int xq = r->xq_spelling;
    double d = leptris_xpath_result_number(r);
    leptris_xpath_result_free(r);
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_NUMBER);
    if (out && n) {
        /* F&O: ceiling/floor/round of an xs:float stays xs:float —
         * compute in float32 and spell at float precision
         * (fn-ceilingflt1args: the double spelling of the same
         * value differs). */
        if (fl) {
            out->value.number_value = (double)(float)f(d);
            out->atomic_type = "xs:float";
        } else {
            out->value.number_value = f(d);
        }
        out->xq_spelling = xq;
    }
    return out;
}

#define MATH1(NAME, EXPR)                                        \
    static double m_##NAME(double x) { return (EXPR); }          \
    static struct leptris_xpath_result* fn_##NAME(               \
            XPathContext* ctx, XPathASTNode** a, size_t n) {     \
        return fn_math1(ctx, a, n, m_##NAME);                    \
    }

MATH1(sqrt, sqrt(x))
MATH1(exp, exp(x))
MATH1(exp10, pow(10.0, x))
MATH1(log, log(x))
MATH1(log10, log10(x))
MATH1(sin, sin(x))
MATH1(cos, cos(x))
MATH1(tan, tan(x))
MATH1(asin, asin(x))
MATH1(acos, acos(x))
MATH1(atan, atan(x))
MATH1(sinh, sinh(x))
MATH1(cosh, cosh(x))
MATH1(tanh, tanh(x))

static struct leptris_xpath_result* fn_pow(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    struct leptris_xpath_result* a = xpath_evaluate(ctx, args[0]);
    struct leptris_xpath_result* b = xpath_evaluate(ctx, args[1]);
    /* math:pow((), $y) / math:pow($x, ()) is the empty sequence on the
     * XQuery surface (the arguments are xs:double?) — math-pow-001. */
    int empty_arg = 0;
    if (ctx->xquery_spelling) {
        if (a && a->type == XPATH_RESULT_NODESET &&
            (!a->value.nodeset_value ||
             a->value.nodeset_value->count == 0))
            empty_arg = 1;
        if (b && b->type == XPATH_RESULT_NODESET &&
            (!b->value.nodeset_value ||
             b->value.nodeset_value->count == 0))
            empty_arg = 1;
    }
    double x = a ? leptris_xpath_result_number(a) : 0;
    double y = b ? leptris_xpath_result_number(b) : 0;
    if (a) leptris_xpath_result_free(a);
    if (b) leptris_xpath_result_free(b);
    if (empty_arg) return xpath_result_new(XPATH_RESULT_NODESET);
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_NUMBER);
    if (out && n) out->value.number_value = pow(x, y);
    return out;
}

static struct leptris_xpath_result* fn_atan2(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    struct leptris_xpath_result* a = xpath_evaluate(ctx, args[0]);
    struct leptris_xpath_result* b = xpath_evaluate(ctx, args[1]);
    double x = a ? leptris_xpath_result_number(a) : 0;
    double y = b ? leptris_xpath_result_number(b) : 0;
    if (a) leptris_xpath_result_free(a);
    if (b) leptris_xpath_result_free(b);
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_NUMBER);
    if (out && n) out->value.number_value = atan2(x, y);
    return out;
}

static struct leptris_xpath_result* fn_pi(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    (void)ctx; (void)args; (void)n;
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_NUMBER);
    if (out) out->value.number_value = 3.141592653589793;
    return out;
}

/* F&O 4.0 math:e() — the mathematical constant e (0-arity). */
static struct leptris_xpath_result* fn_e(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    (void)ctx; (void)args; (void)n;
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_NUMBER);
    if (out) out->value.number_value = 2.718281828459045;
    return out;
}

/* F&O 4.0 fn:identity($arg) — returns its argument unchanged
 * (including the empty sequence). */
static struct leptris_xpath_result* fn_identity(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    (void)n;
    return xpath_evaluate(ctx, args[0]);
}

static struct leptris_xpath_result* fn_abs(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    struct leptris_xpath_result* r = xpath_evaluate(ctx, args[0]);
    if (!r) return NULL;
    /* fn:abs(()) is the empty sequence (K-ABSFunc-3); XQuery surface
     * only — XPath 1.0 coercion gives NaN. */
    if (ctx->xquery_spelling &&
        r->type == XPATH_RESULT_NODESET &&
        (!r->value.nodeset_value ||
         r->value.nodeset_value->count == 0)) {
        leptris_xpath_result_free(r);
        return xpath_result_new(XPATH_RESULT_NODESET);
    }
    int fl = xpath_result_is_float(r);
    int r_dec = r->atomic_type &&
                strcmp(r->atomic_type, "xs:decimal") == 0;
    int r_dbl = 0;
    /* A FOR-bound argument is a single-item NODESET carrying the
     * typed-scalar MARK (the scalar atomic_type is long gone):
     * read D/O back off the mark (fn-abs-1). */
    if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value &&
        r->value.nodeset_value->count == 1) {
        void* nd = r->value.nodeset_value->nodes[0];
        if ((int)XPATH_NODE_TYPE(nd) == LEPTRIS_NODE_TEXT) {
            const char* mc = ((XPathTextNode*)nd)->content;
            if (mc && mc[0] == '\x03') {
                if (mc[1] == 'D') r_dec = 1;
                else if (mc[1] == 'O') r_dbl = 1;
            }
        }
    }
    int xq = r->xq_spelling;
    int iv_int = r->is_int;
    long long iv = r->int_value;
    double d = leptris_xpath_result_number(r);
    /* A bare-N synthetic (FLWOR-bound plain integer, fn-abs-1's
     * walk over (1, xs:decimal(2), ...)) loses the is_int bit:
     * an integer lexical on an UNLABELED number is an integer. */
    if (!iv_int && !fl && !r_dec && !r->atomic_type && !r_dbl) {
        char* ps = xpath_number_to_string_xq_typed(d, 0);
        if (ps && num_int_lexical(ps)) {
            iv_int = 1;
            iv = (long long)d;
        }
        LEPTRIS_FREE(ps);
    }
    leptris_xpath_result_free(r);
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_NUMBER);
    if (out && n) {
        out->xq_spelling = xq;
        if (iv_int) {
            out->value.number_value = fabs(d);
            out->is_int = 1;
            out->int_value = iv < 0 ? -iv : iv;
        } else {
            if (fl) d = (double)(float)fabs(d);
            out->value.number_value = fabs(d);
        }
        /* F&O: abs preserves the argument type (fn-abs-1 walks
         * integer/decimal/float/double through instance-of). */
        if (fl) {
            out->atomic_type = "xs:float";
        } else if (r_dec) {
            out->atomic_type = "xs:decimal";
        } else if (!iv_int) {
            /* Unlabeled non-integers are doubles (XQuery literal
             * typing also routes exponents here). */
            out->atomic_type = r_dbl ? "xs:double" : "xs:double";
        }
    }
    return out;
}

static struct leptris_xpath_result* fn_rhe_out(double val, int fl,
                                                const char* in_type, int xq) {
    struct leptris_xpath_result* out =
        xpath_result_new(XPATH_RESULT_NUMBER);
    if (!out) return NULL;
    out->value.number_value = val;
    if (in_type && strncmp(in_type, "xs:", 3) == 0)
        out->atomic_type = in_type;
    else if (fl)
        out->atomic_type = "xs:float";
    out->xq_spelling = xq;
    return out;
}

/* A string/boolean argument is not convertible to a numeric type by
 * the F&O function conversion rules (XPTY0004). xpath40 strictness:
 * untypedAtomic atomization still converts. */
static int fn_rhe_numeric_arg_ok(const struct leptris_xpath_result* r) {
    if (r->type == XPATH_RESULT_BOOLEAN) return 0;
    if (r->type == XPATH_RESULT_STRING) {
        const char* at = r->atomic_type;
        if (!at) return 0;   /* untyped literal string is xs:string */
        if (strcmp(at, "xs:untypedAtomic") == 0) return 1;
        if (strncmp(at, "xs:", 3) == 0) {
            const char* n = at + 3;
            if (strcmp(n, "integer") == 0 || strcmp(n, "decimal") == 0 ||
                strcmp(n, "double") == 0 || strcmp(n, "float") == 0 ||
                strcmp(n, "int") == 0 || strcmp(n, "long") == 0 ||
                strcmp(n, "short") == 0 || strcmp(n, "byte") == 0 ||
                strncmp(n, "unsigned", 8) == 0 ||
                strstr(n, "Integer") != NULL)
                return 1;
        }
        return 0;
    }
    return 1;
}

static struct leptris_xpath_result* fn_round_half_even(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    struct leptris_xpath_result* r = xpath_evaluate(ctx, args[0]);
    if (!r) return NULL;
    /* fn:round-half-to-even(()) is the empty sequence (K-RoundEvenFunc-3/4);
     * XQuery surface only — XPath 1.0 coercion gives NaN. */
    if (ctx->xquery_spelling &&
        r->type == XPATH_RESULT_NODESET &&
        (!r->value.nodeset_value ||
         r->value.nodeset_value->count == 0)) {
        leptris_xpath_result_free(r);
        return xpath_result_new(XPATH_RESULT_NODESET);
    }
    if (ctx->xpath40 && !fn_rhe_numeric_arg_ok(r)) {
        leptris_xpath_result_free(r);
        snprintf(ctx->error_code, sizeof(ctx->error_code), "XPTY0004");
        snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                 "round-half-to-even: argument is not numeric");
        return NULL;
    }
    double v = leptris_xpath_result_number(r);
    int fl = xpath_result_is_float(r);
    int xq = r->xq_spelling;
    const char* in_type = r->atomic_type;   /* static literal */
    /* A variable-bound numeric rides a typed sequence carrier
     * ("\x03D"/"\x03O"/"\x03N"/"\x03F" + lexical); recover the
     * argument's numeric subtype so the result preserves it
     * (fn-round-half-to-even-1/2: xs:decimal / xs:double). */
    if (!in_type && r->type == XPATH_RESULT_NODESET &&
        r->value.nodeset_value &&
        r->value.nodeset_value->count == 1) {
        void* nd = r->value.nodeset_value->nodes[0];
        if (nd && (int)XPATH_NODE_TYPE(nd) == LEPTRIS_NODE_TEXT) {
            const char* c = ((XPathTextNode*)nd)->content;
            if (c && c[0] == '\x03') {
                if (c[1] == 'D') in_type = "xs:decimal";
                else if (c[1] == 'O') in_type = "xs:double";
                else if (c[1] == 'N') in_type = "xs:integer";
                else if (c[1] == 'F') in_type = "xs:float";
            }
        }
    }
    leptris_xpath_result_free(r);
    double prec = 0;
    if (n >= 2) {
        struct leptris_xpath_result* p = xpath_evaluate(ctx, args[1]);
        /* F&O signature: $precision as xs:integer. A string or
         * boolean precision argument is an XPTY0004. */
        if (ctx->xpath40 && p && !fn_rhe_numeric_arg_ok(p)) {
            leptris_xpath_result_free(p);
            snprintf(ctx->error_code, sizeof(ctx->error_code), "XPTY0004");
            snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                     "round-half-to-even: precision is not an integer");
            return NULL;
        }
        /* The scale can exceed int range (cbcl-round-half-to-even:
         * 4294967296) — keep it in double throughout; an (int) cast
         * is UB past INT_MAX. */
        prec = p ? leptris_xpath_result_number(p) : 0;
        if (p) leptris_xpath_result_free(p);
    }
    if (prec > 0) {
        /* Positive scale: round(x*10^p)/10^p, ties to even on the
         * scaled integer via fmod (no long-long truncation). A
         * scale beyond the double's precision leaves the value
         * unchanged (pow overflows to INF — cbcl-round-half-to-even
         * rounds at scale 2^32). */
        double scale = pow(10.0, prec);
        if (!(scale < INFINITY))
            return fn_rhe_out(v, fl, in_type, xq);
        double x = v * scale;
        double f = floor(x);
        double diff = x - f;
        double rounded;
        if (diff == 0.5)
            rounded = (fmod(f, 2.0) == 0) ? f : f + 1;
        else
            rounded = floor(x + 0.5);
        return fn_rhe_out(rounded / scale, fl, in_type, xq);
    }
    if (prec < 0) {
        /* Negative scale: round to a multiple of 10^-prec, ties to
         * even on the quotient. A scale beyond double range rounds
         * every finite value to 0 (never 0*INF -> NaN;
         * fn-round-half-to-even-504). */
        double scale = pow(10.0, -prec);
        if (!(scale < INFINITY))
            return fn_rhe_out(0.0, fl, in_type, xq);
        double x = v / scale;
        double f = floor(x);
        double diff = x - f;
        double rounded;
        if (diff == 0.5)
            rounded = (fmod(f, 2.0) == 0) ? f : f + 1;
        else
            rounded = floor(x + 0.5);
        return fn_rhe_out(rounded * scale, fl, in_type, xq);
    }
    /* prec == 0: plain round-half-to-even. */
    double x = v;
    double f = floor(x);
    double diff = x - f;
    double rounded;
    if (diff == 0.5)
        rounded = (fmod(f, 2.0) == 0) ? f : f + 1;   /* tie -> even */
    else
        rounded = floor(x + 0.5);
    return fn_rhe_out(rounded, fl, in_type, xq);
}

/* ---- regex trio ---- */

#ifdef LEPTRIS_HAVE_POSIX_RE
static int re_flags(const char* flags) {
    int cflags = REG_EXTENDED;
    for (const char* p = flags ? flags : ""; *p; p++) {
        if (*p == 'i') cflags |= REG_ICASE;
        else if (*p == 'm') cflags |= REG_NEWLINE;
        else if (*p == 's' || *p == 'x' || *p == 'q') continue;
        else return -1;   /* FORX0001: unknown flag */
    }
    /* F&O dot semantics live entirely in the bracket rewrite below
     * ('.' never matches \n or \r without 's'). REG_NEWLINE is the
     * 'm' flag's job alone: it also moves ^/$ to line boundaries,
     * which F&O keeps whole-string by default. */
    return cflags;
}
#endif

/* ---- XPath-regex -> POSIX ERE translation ---- */

typedef struct {
    char* s;
    size_t len, cap;
} re_buf;

static void re_buf_put(re_buf* b, const char* s, size_t n) {
    if (b->len + n + 1 > b->cap) {
        size_t nc = b->cap ? b->cap * 2 : 64;
        while (b->len + n + 1 > nc) nc *= 2;
        char* g = (char*)realloc(b->s, nc);
        if (!g) return;
        b->s = g;
        b->cap = nc;
    }
    if (!b->s) { b->len = 0; return; }
    memcpy(b->s + b->len, s, n);
    b->len += n;
    b->s[b->len] = 0;
}

static void re_buf_chr(re_buf* b, char c) { re_buf_put(b, &c, 1); }

static void re_buf_str(re_buf* b, const char* s) {
    re_buf_put(b, s, strlen(s));
}

/* Translated pattern. xp is the greedy POSIX ERE equivalent. When
 * the source has a lazy quantifier (POSIX ERE has none), head /
 * atom / tail / qmin describe the FIRST one and matching runs
 * through the bounded-repetition loop (re_lazy_*); deeper lazy
 * quantifiers are rejected. ngroups is the POSIX group count
 * (non-capturing groups included) — regmatch slots = ngroups+1. */
typedef struct {
    char* xp;
    int lazy;
    char* head;
    char* atom;
    char* tail;
    int qmin;
    int ngroups;
} re_xpat;

static void re_xpat_init(re_xpat* x) { memset(x, 0, sizeof(*x)); }

static void re_xpat_free(re_xpat* x) {
    free(x->xp);
    free(x->head);
    free(x->atom);
    free(x->tail);
    re_xpat_init(x);
}

typedef struct {
    int posix_groups;
    int orig_groups;
    /* cap_map[original_group] = POSIX group index, so $N in the
     * replacement survives the (?:...) translation (which keeps the
     * parens for grouping but must not consume a capture slot). */
    int* cap_map;
    size_t map_cap;
    int allow_lazy;
} re_ctx;

static int re_translate_into(const char* pat, const char* flags,
                             re_buf* out, re_ctx* cx, re_xpat* x);

/* 0 ok; -1 error (invalid pattern / nested lazy). */
static int re_translate_into(const char* pat, const char* flags,
                             re_buf* out, re_ctx* cx, re_xpat* x) {
    int xflag = strchr(flags, 'x') != NULL;
    size_t len = strlen(pat);
    int in_class = 0;
    int have_atom = 0;
    size_t last_atom_out = 0;

    if (strchr(flags, 'q')) {
        /* 'q': the pattern is a LITERAL string — escape every
         * character that is special to POSIX ERE. */
        for (const char* p = pat; *p; p++) {
            if (strchr("^.[$()|*+?{\\", *p)) re_buf_chr(out, '\\');
            re_buf_chr(out, *p);
        }
        return 0;
    }

    for (size_t i = 0; i < len; i++) {
        char c = pat[i];
        if (xflag && !in_class && (c == ' ' || c == '\t' || c == '\n'))
            continue;
        if (c == '.' && !in_class) {
            have_atom = 1;
            last_atom_out = out->len;
            /* Bracket rewrite with RAW control bytes — POSIX treats
             * backslash as literal inside brackets, so escapes would
             * silently match 'n'/'r'. NUL cannot live in the
             * C-string pattern and inputs are C strings, so dot-all
             * starts its range at \x01. */
            if (strchr(flags, 's')) {
                re_buf_chr(out, '[');
                re_buf_put(out, "\x01-\x10\x12-\xFF]", 7);
            } else {
                re_buf_str(out, "[^\n\r]");
            }
            continue;
        }
        if (c == '\\' && i + 1 < len) {
            char e = pat[i + 1];
            if (in_class) {
                const char* cls = NULL;
                switch (e) {
                    case 'd': cls = "[:digit:]"; break;
                    case 'D': cls = "[:^digit:]"; break;
                    case 'w': cls = "[:alnum:]_"; break;
                    case 'W': cls = "[:^alnum:]"; break;
                    case 's': cls = "[:space:]"; break;
                    case 'S': cls = "[:^space:]"; break;
                    default: break;
                }
                if (cls) {
                    re_buf_chr(out, '[');
                    re_buf_str(out, cls);
                    re_buf_chr(out, ']');
                } else {
                    /* backslash is literal inside POSIX brackets */
                    re_buf_chr(out, c);
                    re_buf_chr(out, e);
                }
                i++;
                continue;
            }
            have_atom = 1;
            last_atom_out = out->len;
            switch (e) {
                case 't': re_buf_chr(out, '\t'); break;
                case 'n': re_buf_chr(out, '\n'); break;
                case 'r': re_buf_chr(out, '\r'); break;
                case 'd': re_buf_str(out, "[0-9]"); break;
                case 'D': re_buf_str(out, "[^0-9]"); break;
                case 'w': re_buf_str(out, "[_a-zA-Z0-9]"); break;
                case 'W': re_buf_str(out, "[^_a-zA-Z0-9]"); break;
                case 's': re_buf_str(out, "[ \t\r\n]"); break;
                case 'S': re_buf_str(out, "[^ \t\r\n]"); break;
                default:
                    re_buf_chr(out, c);
                    re_buf_chr(out, e);
                    break;
            }
            i++;
            continue;
        }
        if (c == '[' && !in_class) {
            in_class = 1;
            have_atom = 1;
            last_atom_out = out->len;
            re_buf_chr(out, c);
            continue;
        }
        if (c == ']' && in_class) {
            in_class = 0;
            re_buf_chr(out, c);
            continue;
        }
        if (!in_class && (c == '*' || c == '+')) {
            if (!have_atom) return -1;
            if (i + 1 < len && pat[i + 1] == '?') {
                /* LAZY quantifier: split the translation around the
                 * atom and translate the rest (lazy-free) as tail.
                 * xp stays unused on this path — matching goes
                 * through the bounded head/atom/tail engine. */
                if (!cx->allow_lazy) return -1;
                re_buf head = {0}, atom = {0};
                re_buf_put(&head, out->s, last_atom_out);
                re_buf_put(&atom, out->s + last_atom_out,
                           out->len - last_atom_out);
                re_buf tb = {0};
                cx->allow_lazy = 0;
                int rc = re_translate_into(pat + i + 2, flags, &tb,
                                           cx, NULL);
                cx->allow_lazy = 1;
                if (rc != 0) {
                    free(head.s); free(atom.s); free(tb.s);
                    return -1;
                }
                if (x) {
                    x->lazy = 1;
                    x->head = head.s ? head.s : leptris_strdup("");
                    x->atom = atom.s ? atom.s : leptris_strdup("");
                    x->tail = tb.s ? tb.s : leptris_strdup("");
                    x->qmin = (c == '+') ? 1 : 0;
                    x->ngroups = cx->posix_groups;
                } else {
                    free(head.s); free(atom.s); free(tb.s);
                }
                return 0;
            }
            re_buf_chr(out, c);
            have_atom = 0;
            continue;
        }
        if (!in_class && c == '?') {
            if (!have_atom) return -1;
            if (i + 1 < len && pat[i + 1] == '?')
                return -1;   /* lazy '?' — unsupported */
            re_buf_chr(out, c);
            have_atom = 0;
            continue;
        }
        if (!in_class && c == '{') {
            if (!have_atom) return -1;
            re_buf_chr(out, c);
            for (i++; i < len && pat[i] != '}'; i++)
                re_buf_chr(out, pat[i]);
            if (i >= len) return -1;
            re_buf_chr(out, '}');
            have_atom = 0;
            continue;
        }
        if (!in_class && c == '(') {
            int noncap = (i + 2 < len && pat[i + 1] == '?' &&
                          pat[i + 2] == ':');
            cx->posix_groups++;
            if (noncap) {
                i += 2;
            } else {
                cx->orig_groups++;
                if (cx->cap_map &&
                    (size_t)cx->orig_groups < cx->map_cap)
                    cx->cap_map[cx->orig_groups] = cx->posix_groups;
            }
            have_atom = 1;
            last_atom_out = out->len;
            re_buf_chr(out, '(');
            continue;
        }
        if (!in_class && c == '|') {
            re_buf_chr(out, c);
            have_atom = 0;
            continue;
        }
        if (!in_class && (c == '^' || c == '$')) {
            re_buf_chr(out, c);
            have_atom = 0;
            continue;
        }
        if (!in_class) {
            have_atom = 1;
            last_atom_out = out->len;
        }
        re_buf_chr(out, c);
    }
    if (in_class) return -1;
    if (x) x->ngroups = cx->posix_groups;
    return 0;
}

/* Translate an XPath-regex flavor pattern (F&O flags) to POSIX ERE.
 * cap_map (optional) receives original->POSIX group mapping.
 * Returns 0 and fills x (re_xpat_free when done), -1 on error. */
static int re_translate(const char* pat, const char* flags, re_xpat* x,
                        int* cap_map, size_t map_cap) {
    re_xpat_init(x);
    for (const char* p = flags ? flags : ""; *p; p++)
        if (*p != 'i' && *p != 's' && *p != 'm' && *p != 'x' && *p != 'q')
            return -1;
    re_buf b = {0};
    re_ctx cx;
    memset(&cx, 0, sizeof(cx));
    cx.cap_map = cap_map;
    cx.map_cap = map_cap;
    cx.allow_lazy = 1;
    int rc = re_translate_into(pat, flags ? flags : "", &b, &cx, x);
    if (rc != 0 || !b.s) {
        free(b.s);
        re_xpat_free(x);
        return -1;
    }
    if (x->lazy)
        free(b.s);   /* matching uses head/atom/tail, not xp */
    else
        x->xp = b.s;
    x->ngroups = cx.posix_groups;
    return 0;
}

static char* re_str_arg_opt(XPathContext* ctx, XPathASTNode** args,
                            size_t i);

static char* re_str_arg(XPathContext* ctx, XPathASTNode** args, size_t i) {
    struct leptris_xpath_result* r = xpath_evaluate(ctx, args[i]);
    if (!r) return NULL;
    /* Node arguments atomize to their string value (#691 comment:
     * matches(//item[1], ...) — the scalar path returned NULL for
     * nodesets). */
    char* s = (r->type == XPATH_RESULT_NODESET)
                  ? leptris_xpath_result_string(r)
                  : scalar_str(r);
    leptris_xpath_result_free(r);
    return s;
}

#ifdef LEPTRIS_HAVE_POSIX_RE

/* Lazy-quantifier engine: POSIX regexec is greedy/longest, so a
 * lazy `X*?` runs as bounded repetitions `X{qmin,k}` with k
 * ascending. For each start position (ascending) the first k that
 * matches AT that position wins — PCRE's leftmost-then-shortest
 * semantics. Compiled k-patterns are cached across the scan. */
typedef struct {
    const re_xpat* x;
    int cflags;
    size_t kmax;
    regex_t* rxs;
    unsigned char* ready;
} re_lazy;

static void re_lazy_free(re_lazy* e) {
    if (!e->rxs) return;
    for (size_t k = 0; k <= e->kmax; k++)
        if (e->ready[k]) regfree(&e->rxs[k]);
    free(e->rxs);
    free(e->ready);
    e->rxs = NULL;
    e->ready = NULL;
}

/* slen: subject length upper bound (bounds the repetition counts). */
static int re_lazy_init(re_lazy* e, const re_xpat* x, int cflags,
                        size_t slen) {
    e->x = x;
    e->cflags = cflags;
    e->kmax = slen;
    e->rxs = (regex_t*)calloc(slen + 1, sizeof(regex_t));
    e->ready = (unsigned char*)calloc(slen + 1, 1);
    return e->rxs && e->ready ? 0 : -1;
}

/* 0 = match (pm filled, anchored at s[start]); REG_NOMATCH = none. */
static int re_lazy_exec(re_lazy* e, const char* s, size_t start,
                        size_t nm, regmatch_t* pm) {
    const re_xpat* x = e->x;
    size_t slen = strlen(s);
    if (x->qmin > (int)slen) return REG_NOMATCH;
    for (size_t pos = start; pos <= slen; pos++) {
        for (size_t k = (size_t)x->qmin; k <= e->kmax; k++) {
            if (!e->ready[k]) {
                re_buf b = {0};
                re_buf_str(&b, x->head);
                re_buf_str(&b, x->atom);
                char span[48];
                snprintf(span, sizeof(span), "{%d,%zu}", x->qmin, k);
                re_buf_str(&b, span);
                re_buf_str(&b, x->tail);
                int rc = -1;
                if (b.s)
                    rc = regcomp(&e->rxs[k], b.s, e->cflags);
                free(b.s);
                if (rc != 0) continue;   /* this k not compilable */
                e->ready[k] = 1;
            }
            if (regexec(&e->rxs[k], s + pos, nm, pm, 0) == 0 &&
                pm[0].rm_so == 0) {
                /* Rebase the slots onto s+start so callers see the
                 * same offsets regexec(s+start) would produce. */
                size_t delta = pos - start;
                for (size_t gi = 0; gi < nm; gi++) {
                    if (pm[gi].rm_so < 0) continue;
                    pm[gi].rm_so += (regoff_t)delta;
                    pm[gi].rm_eo += (regoff_t)delta;
                }
                return 0;
            }
        }
    }
    return REG_NOMATCH;
}

static struct leptris_xpath_result* fn_matches(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    char* in = re_str_arg(ctx, args, 0);
    char* pat = re_str_arg(ctx, args, 1);
    char* fl = (n >= 3) ? re_str_arg(ctx, args, 2) : leptris_strdup("");
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_BOOLEAN);
    if (!out || !in || !pat) {
        free(in); free(pat); free(fl);
        if (out) { out->value.boolean_value = 0; return out; }
        return NULL;
    }
    re_xpat x;
    re_xpat_init(&x);
    int cflags = re_flags(fl);
    if (cflags < 0 || re_translate(pat, fl, &x, NULL, 0) != 0) {
        snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                 "Invalid regular expression: %s", pat);
        out->value.boolean_value = 0;
        free(in); free(pat); free(fl);
        return out;
    }
    int hit = 0;
    if (x.lazy) {
        re_lazy lz;
        if (re_lazy_init(&lz, &x, cflags, strlen(in)) == 0) {
            regmatch_t zpm;
            hit = re_lazy_exec(&lz, in, 0, 1, &zpm) == 0;
            re_lazy_free(&lz);
        }
    } else {
        regex_t rx;
        if (regcomp(&rx, x.xp, cflags) == 0) {
            hit = regexec(&rx, in, 0, NULL, 0) == 0;
            regfree(&rx);
        } else {
            snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                     "Invalid regular expression: %s", pat);
        }
    }
    re_xpat_free(&x);
    out->value.boolean_value = hit;
    free(in); free(pat); free(fl);
    return out;
}

/* fn:replace — $0 whole match, $N maximal digit run naming an
 * existing group; an unmatched participating group splices empty;
 * a $ that names no group, a lone trailing \, or a pattern matching
 * the empty string is the F&O error (FORX0004 / FORX0003). */
static struct leptris_xpath_result* fn_replace(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    char* in = re_str_arg(ctx, args, 0);
    char* pat = re_str_arg(ctx, args, 1);
    char* rep = re_str_arg(ctx, args, 2);
    char* fl = (n >= 4) ? re_str_arg(ctx, args, 3) : leptris_strdup("");
    int qflag = 0;
    for (const char* fp = fl ? fl : ""; *fp; fp++)
        if (*fp == 'q') qflag = 1;
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_STRING);
    if (!out || !in || !pat || !rep) {
        if (out) out->value.string_value = leptris_strdup("");
        free(in); free(pat); free(rep); free(fl);
        return out;
    }
    out->value.string_value = leptris_strdup("");
    re_xpat x;
    re_xpat_init(&x);
    int cmap[128];
    int cflags = re_flags(fl);
    if (cflags < 0 || re_translate(pat, fl, &x, cmap, 128) != 0) {
        snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                 "Invalid regular expression: %s", pat);
        re_xpat_free(&x);
        free(in); free(pat); free(rep); free(fl);
        leptris_xpath_result_free(out);
        return NULL;
    }
    regex_t rx;
    re_lazy lz;
    int have_rx = 0, have_lz = 0;
    size_t nm = (size_t)x.ngroups + 1;
    int errored = 0;
    if (x.lazy) {
        if (re_lazy_init(&lz, &x, cflags, strlen(in)) == 0) have_lz = 1;
    } else if (regcomp(&rx, x.xp, cflags) == 0) {
        have_rx = 1;
        nm = rx.re_nsub + 1;
    }
    if (have_lz) {
        /* nothing */
    } else if (!have_rx) {
        snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                 "Invalid regular expression: %s", pat);
        re_xpat_free(&x);
        free(in); free(pat); free(rep); free(fl);
        leptris_xpath_result_free(out);
        return NULL;
    }
    {
        regmatch_t* pm = (regmatch_t*)calloc(nm, sizeof(*pm));
        size_t pos = 0, ilen = strlen(in);
        size_t rlen = strlen(rep);
        while (pos <= ilen && pm) {
            int rc = have_lz
                ? re_lazy_exec(&lz, in, pos, nm, pm)
                : regexec(&rx, in + pos, nm, pm, 0);
            if (rc != 0) break;
            regmatch_t* m = &pm[0];
            if (m->rm_so == m->rm_eo) {
                /* F&O: fn:replace forbids patterns that match the
                 * empty string (FORX0003). */
                snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                         "Pattern matches zero-length string: %s", pat);
                errored = 1;
                free(pm);
                pm = NULL;
                break;
            }
            /* literal before the match */
            {
                size_t pre = (size_t)m->rm_so;
                size_t old = strlen(out->value.string_value);
                char* grown = (char*)realloc(
                    out->value.string_value, old + pre + 1);
                if (grown) {
                    memcpy(grown + old, in + pos, pre);
                    grown[old + pre] = 0;
                    out->value.string_value = grown;
                }
            }
            /* Replacement splices. With 'q' the replacement is
             * verbatim (no $ or \ processing). $N takes the maximal
             * digit run that names an existing group, falling back
             * to shorter — "$1520" with 15 groups is group 15 then
             * the literal "20" (QT3 fn-replace-40..42). */
            int qlit = (qflag != 0);
            for (size_t k = 0; k < rlen; k++) {
                if (qlit) {
                    size_t old = strlen(out->value.string_value);
                    char* grown = (char*)realloc(
                        out->value.string_value, old + 2);
                    if (grown) {
                        grown[old] = rep[k];
                        grown[old + 1] = 0;
                        out->value.string_value = grown;
                    }
                    continue;
                }
                if (rep[k] == '$') {
                    if (k + 1 >= rlen) {
                        snprintf(ctx->error_msg,
                                 sizeof(ctx->error_msg),
                                 "Trailing '$' in replacement");
                        errored = 1;
                        free(pm);
                        pm = NULL;
                        break;
                    }
                    if (rep[k + 1] == '$') {
                        size_t old = strlen(out->value.string_value);
                        char* grown = (char*)realloc(
                            out->value.string_value, old + 2);
                        if (grown) {
                            grown[old] = '$';
                            grown[old + 1] = 0;
                            out->value.string_value = grown;
                        }
                        k++;
                        continue;
                    }
                    if (rep[k + 1] < '0' || rep[k + 1] > '9') {
                        snprintf(ctx->error_msg,
                                 sizeof(ctx->error_msg),
                                 "Invalid '$' reference in replacement");
                        errored = 1;
                        free(pm);
                        pm = NULL;
                        break;
                    }
                    /* maximal digit run that names an existing
                     * group ($0 = the whole match) */
                    size_t digits_end = k + 1;
                    long g = 0;
                    while (digits_end < rlen &&
                           rep[digits_end] >= '0' &&
                           rep[digits_end] <= '9') {
                        long cand = g * 10 + (rep[digits_end] - '0');
                        if ((size_t)cand >= nm) break;
                        if (cand == 0 && digits_end > k + 1) break;
                        g = cand;
                        digits_end++;
                    }
                    if (digits_end == k + 1) {
                        /* even the first digit names no group */
                        snprintf(ctx->error_msg,
                                 sizeof(ctx->error_msg),
                                 "No group %c in pattern", rep[k + 1]);
                        errored = 1;
                        free(pm);
                        pm = NULL;
                        break;
                    }
                    size_t gi = (size_t)g;
                    if (gi > 0 && (size_t)g < 128 &&
                        cmap[(size_t)g] > 0)
                        gi = (size_t)cmap[(size_t)g];
                    size_t old = strlen(out->value.string_value);
                    size_t gl = 0;
                    if (pm[gi].rm_so >= 0)
                        gl = (size_t)(pm[gi].rm_eo - pm[gi].rm_so);
                    char* grown = (char*)realloc(
                        out->value.string_value, old + gl + 1);
                    if (grown) {
                        if (gl)
                            memcpy(grown + old,
                                   in + pos + pm[gi].rm_so, gl);
                        grown[old + gl] = 0;
                        out->value.string_value = grown;
                    }
                    k = digits_end - 1;
                } else if (rep[k] == '\\' && k + 1 < rlen) {
                    size_t old = strlen(out->value.string_value);
                    char* grown = (char*)realloc(
                        out->value.string_value, old + 2);
                    if (grown) {
                        grown[old] = rep[k + 1];
                        grown[old + 1] = 0;
                        out->value.string_value = grown;
                    }
                    k++;
                } else if (rep[k] == '\\') {
                    snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                             "Trailing '\\' in replacement");
                    errored = 1;
                    free(pm);
                    pm = NULL;
                    break;
                } else {
                    size_t old = strlen(out->value.string_value);
                    char* grown = (char*)realloc(
                        out->value.string_value, old + 2);
                    if (grown) {
                        grown[old] = rep[k];
                        grown[old + 1] = 0;
                        out->value.string_value = grown;
                    }
                }
            }
            if (!pm) break;
            pos += (size_t)m->rm_eo;
        }
        if (pm && pos <= ilen) {
            size_t old = strlen(out->value.string_value);
            char* grown = (char*)realloc(
                out->value.string_value, old + (ilen - pos) + 1);
            if (grown) {
                memcpy(grown + old, in + pos, ilen - pos);
                grown[old + (ilen - pos)] = 0;
                out->value.string_value = grown;
            }
        }
        free(pm);
        if (have_rx) regfree(&rx);
        if (have_lz) re_lazy_free(&lz);
    }
    re_xpat_free(&x);
    free(in); free(pat); free(rep); free(fl);
    if (errored) {
        leptris_xpath_result_free(out);
        return NULL;
    }
    return out;
}

/* In-place XML-whitespace collapse + trim (the one-argument
 * tokenize rule: equivalent to normalize-space then split on " "). */
static void re_normalize_ws(char* s) {
    char* w = s;
    char* r = s;
    int sp = 0;
    while (*r) {
        unsigned char ch = (unsigned char)*r++;
        if (ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r') {
            sp = 1;
        } else {
            if (sp && w != s) *w++ = ' ';
            sp = 0;
            *w++ = (char)ch;
        }
    }
    *w = 0;
}

/* fn:tokenize — zero-width matches yield EMPTY tokens (Saxon). */
static struct leptris_xpath_result* fn_tokenize(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    char* in = re_str_arg(ctx, args, 0);
    /* One-argument form: split on whitespace — equivalent to
     * tokenize(normalize-space($in), " "). */
    char* pat;
    char* fl;
    if (n == 1) {
        re_normalize_ws(in);
        pat = leptris_strdup(" ");
        fl = leptris_strdup("");
    } else {
        pat = re_str_arg(ctx, args, 1);
        fl = (n >= 3) ? re_str_arg(ctx, args, 2) : leptris_strdup("");
    }
    struct leptris_xpath_result* out = seq_new();
    if (!out || !in || !pat) { free(in); free(pat); free(fl); return out; }
    /* F&O: zero-length input (including the empty sequence) yields
     * an EMPTY sequence, not one empty token. */
    if (in[0] == 0) { free(in); free(pat); free(fl); return out; }
    re_xpat x;
    re_xpat_init(&x);
    int cflags = re_flags(fl);
    if (cflags < 0 || re_translate(pat, fl, &x, NULL, 0) != 0) {
        snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                 "Invalid regular expression: %s", pat);
        re_xpat_free(&x);
        free(in); free(pat); free(fl);
        return out;
    }
    regex_t rx;
    re_lazy lz;
    int have_rx = 0, have_lz = 0;
    if (x.lazy) {
        if (re_lazy_init(&lz, &x, cflags, strlen(in)) == 0) have_lz = 1;
    } else if (regcomp(&rx, x.xp, cflags) == 0) {
        have_rx = 1;
    }
    if (have_rx || have_lz) {
        regmatch_t m;
        size_t pos = 0, ilen = strlen(in);
        while (pos <= ilen) {
            int rc = have_lz
                ? re_lazy_exec(&lz, in, pos, 1, &m)
                : regexec(&rx, in + pos, 1, &m, 0);
            if (rc != 0) break;
            if (m.rm_eo == m.rm_so && pos == 0) {
                /* zero-width at the very start: empty leading token. */
                seq_push_str(out, "");
                pos++;
                continue;
            }
            /* token = text before the match */
            {
                size_t pre = (size_t)m.rm_so;
                char* tok = (char*)malloc(pre + 1);
                if (tok) {
                    memcpy(tok, in + pos, pre);
                    tok[pre] = 0;
                    seq_push_str(out, tok);
                    free(tok);
                }
            }
            pos += (size_t)m.rm_eo;
            if (m.rm_eo == m.rm_so) pos++;
        }
        if (pos <= ilen) {
            size_t rem = ilen - pos;
            char* tok = (char*)malloc(rem + 1);
            if (tok) {
                memcpy(tok, in + pos, rem);
                tok[rem] = 0;
                seq_push_str(out, tok);
                free(tok);
            }
        }
        if (have_rx) regfree(&rx);
        if (have_lz) re_lazy_free(&lz);
    } else {
        snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                 "Invalid regular expression: %s", pat);
    }
    re_xpat_free(&x);
    free(in); free(pat); free(fl);
    return out;
}

#else  /* !_WIN32 */

static struct leptris_xpath_result* re_unavailable(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    (void)args; (void)n;
    snprintf(ctx->error_msg, sizeof(ctx->error_msg),
             "Regex functions unavailable in this platform build "
             "(no regex engine) — issue #686 family");
    return NULL;
}
#define fn_matches re_unavailable
#define fn_replace re_unavailable
#define fn_tokenize re_unavailable

#endif


/* ---- strings / QNames / URIs (TODO.xslt-full/04) ---- */

static const char* k_words_units[] = {
    "zero","one","two","three","four","five","six","seven","eight",
    "nine","ten","eleven","twelve","thirteen","fourteen","fifteen",
    "sixteen","seventeen","eighteen","nineteen"};
static const char* k_words_tens[] = {
    "","","twenty","thirty","forty","fifty","sixty","seventy",
    "eighty","ninety"};

static size_t words999(char* buf, size_t len, long n) {
    if (n >= 100) {
        len += (size_t)snprintf(buf + len, 32, "%s hundred",
                                k_words_units[n / 100]);
        n %= 100;
        if (n) len += (size_t)snprintf(buf + len, 8, " ");
    }
    if (n >= 20) {
        len += (size_t)snprintf(buf + len, 32, "%s", k_words_tens[n / 10]);
        n %= 10;
        if (n) len += (size_t)snprintf(buf + len, 8, "-");
    }
    if (n > 0)
        len += (size_t)snprintf(buf + len, 32, "%s", k_words_units[n]);
    return len;
}

/* fn:format-integer — decimal, 0-pad, a/A, i/I, w/W pictures. */
static struct leptris_xpath_result* fn_format_integer(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    struct leptris_xpath_result* v = xpath_evaluate(ctx, args[0]);
    char* pic = re_str_arg(ctx, args, 1);
    /* F&O 4.6.3: the 3-arg form's $language selects the worded
     * spelling; the engine speaks English only (the Saxon-HE
     * default). Evaluate the argument for its error semantics,
     * then use the English tables — default-language-002's
     * 2-arg-vs-3-arg equality holds. */
    char* lang = (n >= 3) ? re_str_arg(ctx, args, 2) : NULL;
    free(lang);
    long x = v ? (long)leptris_xpath_result_number(v) : 0;
    if (v) leptris_xpath_result_free(v);
    (void)n;
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_STRING);
    if (!out || !pic) {
        if (out) out->value.string_value = leptris_strdup("");
        free(pic);
        return out;
    }
    char buf[256];
    size_t len = 0;
    char p0 = pic[0] ? pic[0] : '0';
    int neg = x < 0;
    long ax = neg ? -x : x;
    if (strchr(pic, 'w') || strchr(pic, 'W')) {
        char wbuf[256] = {0}; size_t wl = 0;
        if (ax == 0) wl = (size_t)snprintf(wbuf, sizeof wbuf, "zero");
        if (ax >= 1000000) {
            wl += (size_t)snprintf(wbuf + wl, 16, "over");
        } else if (ax >= 1000) {
            wl = words999(wbuf, wl, ax / 1000);
            wl += (size_t)snprintf(wbuf + wl, 16, " thousand");
            if (ax % 1000) wl += (size_t)snprintf(wbuf + wl, 8, " ");
            wl = words999(wbuf, wl, ax % 1000);
        } else {
            wl = words999(wbuf, wl, ax);
        }
        if (p0 == 'W') { for (size_t i = 0; i < wl; i++) wbuf[i] = (char)toupper((unsigned char)wbuf[i]); }
        len = (size_t)snprintf(buf, sizeof buf, "%s%s%s",
                               neg ? "minus " : "", wbuf, "");
    } else if (p0 == 'a' || p0 == 'A' || p0 == 'i' || p0 == 'I' ||
               p0 == '0' || p0 == '1' || p0 == '#') {
        if (p0 == 'a' || p0 == 'A') {
            /* bijective base-26 */
            char t[32]; size_t tl = 0;
            long a = ax;
            if (a == 0) t[tl++] = 'a';
            while (a > 0) { a--; t[tl++] = (char)('a' + a % 26); a /= 26; }
            if (neg) buf[len++] = '-';
            while (tl) buf[len++] = t[--tl];
            buf[len] = 0;
            if (p0 == 'A')
                for (size_t i = neg ? 1 : 0; i < len; i++)
                    buf[i] = (char)toupper((unsigned char)buf[i]);
        } else if (p0 == 'i' || p0 == 'I') {
            static const char* rom[] = {"m","cm","d","cd","c","xc","l",
                                        "xl","x","ix","v","iv","i"};
            static const long rv[] = {1000,900,500,400,100,90,50,40,10,9,5,4,1};
            if (neg) buf[len++] = '-';
            long a = ax;
            for (int k = 0; k < 13; k++)
                while (a >= rv[k]) {
                    len += (size_t)snprintf(buf + len, 8, "%s", rom[k]);
                    a -= rv[k];
                }
            buf[len] = 0;
            if (p0 == 'I')
                for (size_t i = neg ? 1 : 0; i < len; i++)
                    buf[i] = (char)toupper((unsigned char)buf[i]);
        } else {
            /* decimal; 0-picture pads to the digit count */
            char num[32];
            int nl = snprintf(num, sizeof num, "%ld", ax);
            size_t zeros = 0;
            for (const char* q = pic; *q == '0'; q++) zeros++;
            len = (size_t)snprintf(buf, sizeof buf, "%s%0*ld",
                                   neg ? "-" : "",
                                   zeros > (size_t)nl ? (int)zeros : nl, ax);
        }
    } else {
        len = (size_t)snprintf(buf, sizeof buf, "%ld", x);
    }
    out->value.string_value = leptris_strdup(buf);
    free(pic);
    return out;
}

static int fn40_ascii_ci_equal(const char* a, const char* b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        unsigned char x = (unsigned char)a[i];
        unsigned char y = (unsigned char)b[i];
        if (x >= 'A' && x <= 'Z') x = (unsigned char)(x + 32);
        if (y >= 'A' && y <= 'Z') y = (unsigned char)(y + 32);
        if (x != y) return 0;
    }
    return 1;
}

static struct leptris_xpath_result* fn_contains_token(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    char* in = re_str_arg(ctx, args, 0);
    char* tok = re_str_arg(ctx, args, 1);
    int ascii_ci = 0;
    if (n >= 3) {
        struct leptris_xpath_result* cr = xpath_evaluate(ctx, args[2]);
        if (!cr) { free(in); free(tok); return NULL; }
        int empty_coll = cr->type == XPATH_RESULT_NODESET &&
                         (!cr->value.nodeset_value ||
                          cr->value.nodeset_value->count == 0);
        if (!empty_coll) {
            char* curi = xpath_to_string(cr);
            if (curi &&
                strcmp(curi,
                       "http://www.w3.org/2005/xpath-functions/"
                       "collation/html-ascii-case-insensitive") == 0) {
                ascii_ci = 1;
            } else if (curi &&
                       strcmp(curi,
                              "http://www.w3.org/2005/xpath-functions/"
                              "collation/codepoint") != 0) {
                snprintf(ctx->error_code, sizeof(ctx->error_code),
                         "FOCH0002");
                snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                         "contains-token(): unknown collation");
                free(curi);
                xpath_result_free(cr);
                free(in);
                free(tok);
                return NULL;
            }
            free(curi);
        }
        xpath_result_free(cr);
    }
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_BOOLEAN);
    if (!out || !in || !tok) {
        if (out) out->value.boolean_value = 0;
        free(in); free(tok);
        return out;
    }
    out->value.boolean_value = 0;
    /* F&O 5.5.5: the token argument is trimmed of leading and
     * trailing whitespace before matching (fn-contains-token-61/62
     * pass " abc  " and tab/CR/LF-wrapped forms). */
    const char* tp = tok;
    while (*tp == ' ' || *tp == '\t' || *tp == '\n' || *tp == '\r') tp++;
    size_t tl = strlen(tp);
    while (tl && (tp[tl - 1] == ' ' || tp[tl - 1] == '\t' ||
                  tp[tl - 1] == '\n' || tp[tl - 1] == '\r'))
        tl--;
    const char* p = in;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
        if (!*p) break;
        const char* st = p;
        while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r')
            p++;
        if ((size_t)(p - st) == tl &&
            (ascii_ci
                 ? fn40_ascii_ci_equal(st, tp, tl)
                 : strncmp(st, tp, tl) == 0)) {
            out->value.boolean_value = 1;
            break;
        }
    }
    free(in); free(tok);
    return out;
}

/* Static-context accessors. The engine has exactly one collation
 * (codepoint) and no language configuration (the Saxon-HE default
 * "en" — format-integer's default language spelling agrees). */
static struct leptris_xpath_result* fn_default_collation(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    (void)ctx; (void)args; (void)n;
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_STRING);
    if (out)
        out->value.string_value = leptris_strdup(
            "http://www.w3.org/2005/xpath-functions/collation/codepoint");
    return out;
}

static struct leptris_xpath_result* fn_default_language(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    (void)ctx; (void)args; (void)n;
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_STRING);
    if (out) out->value.string_value = leptris_strdup("en");
    return out;
}

/* F&O 4.0 strict string argument predicate (defined below). */
static int fn40_string_arg_ok(XPathContext* ctx, XPathASTNode* arg,
                              const char* fname);

/* Minimal UTF-8 decode/encode (codepoints are UCS). */
static struct leptris_xpath_result* fn_string_to_codepoints(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    /* fn:string-to-codepoints($arg as xs:string?) — numeric/boolean
     * atomics and multi-item sequences raise XPTY0004
     * (fn-string-to-codepoints1args-7). */
    if (ctx->xpath40 &&
        !fn40_string_arg_ok(ctx, args[0], "string-to-codepoints"))
        return NULL;
    char* in = re_str_arg(ctx, args, 0);
    struct leptris_xpath_result* out = seq_new();
    if (!out || !in) { free(in); return out; }
    const unsigned char* p = (const unsigned char*)in;
    while (*p) {
        unsigned cp;
        if (*p < 0x80) { cp = *p++; }
        else if ((*p & 0xE0) == 0xC0) { cp = (*p++ & 0x1F) << 6; cp |= (*p++ & 0x3F); }
        else if ((*p & 0xF0) == 0xE0) { cp = (*p++ & 0x0F) << 12; cp |= (*p++ & 0x3F) << 6; cp |= (*p++ & 0x3F); }
        else { cp = (*p++ & 0x07) << 18; cp |= (*p++ & 0x3F) << 12; cp |= (*p++ & 0x3F) << 6; cp |= (*p++ & 0x3F); }
        seq_push_num(out, (double)cp);
    }
    free(in);
    (void)n;
    return out;
}

static struct leptris_xpath_result* fn_codepoints_to_string(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    size_t cnt;
    /* collect_items collapses a parenthesized sequence to ONE
     * scalar (its space-joined spelling) — the codepoint list then
     * strtoul'd only the first number. collect_items_raw keeps the
     * items; typed atoms carry a \x03 mark to strip. */
    char** items = collect_items_raw(ctx, args, n, 0, &cnt);
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_STRING);
    if (!out) { free_items(items, cnt); return NULL; }
    out->value.string_value = (char*)calloc(cnt * 5 + 1, 1);
    size_t o = 0;
    if (items)
        for (size_t k = 0; k < cnt; k++) {
            const char* sv = items[k][0] == '\x03' ? items[k] + 2 : items[k];
            unsigned cp = (unsigned)strtoul(sv, NULL, 10);
            if (cp < 0x80) out->value.string_value[o++] = (char)cp;
            else if (cp < 0x800) {
                out->value.string_value[o++] = (char)(0xC0 | cp >> 6);
                out->value.string_value[o++] = (char)(0x80 | (cp & 0x3F));
            } else if (cp < 0x10000) {
                out->value.string_value[o++] = (char)(0xE0 | cp >> 12);
                out->value.string_value[o++] = (char)(0x80 | ((cp >> 6) & 0x3F));
                out->value.string_value[o++] = (char)(0x80 | (cp & 0x3F));
            } else {
                out->value.string_value[o++] = (char)(0xF0 | cp >> 18);
                out->value.string_value[o++] = (char)(0x80 | ((cp >> 12) & 0x3F));
                out->value.string_value[o++] = (char)(0x80 | ((cp >> 6) & 0x3F));
                out->value.string_value[o++] = (char)(0x80 | (cp & 0x3F));
            }
        }
    free_items(items, cnt);
    return out;
}

/* mode 0: RFC 3986 unreserved kept (encode-for-uri). mode 1:
 * iri-to-uri — the IRI-reference character set is kept instead
 * ('#' included: the fragment delimiter survives, per
 * fn-iri-to-uri-3/1args-1). mode 2: escape-html-uri — every
 * printable US-ASCII byte (0x20-0x7E) is kept and all else
 * percent-encodes byte-wise (the input is UTF-8). */
static int uri_escape(char* dst, const char* s, int mode) {
    static const char* hex = "0123456789ABCDEF";
    size_t o = 0;
    for (const unsigned char* p = (const unsigned char*)s; *p; p++) {
        unsigned char c = *p;
        int keep;
        if (mode == 2) keep = c >= 0x20 && c <= 0x7E;
        else {
            int unres = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '-' || c == '.' ||
                        c == '_' || c == '~';
            int extra = mode == 1 &&
                        (strchr("#;/?:@&=+$,[]-._~!'()*%", c) != NULL);
            keep = unres || extra;
        }
        if (keep) {
            dst[o++] = (char)c;
        } else {
            dst[o++] = '%';
            dst[o++] = hex[c >> 4];
            dst[o++] = hex[c & 15];
        }
    }
    dst[o] = 0;
    return (int)o;
}

/* F&O 4.0 strict string argument (encode-for-uri / escape-html-uri /
 * codepoint-equal reject numeric and boolean atomics with XPTY0004
 * instead of coercing them; enabled in the XPath 4.0 evaluation mode
 * so legacy XPath 1.0 coercions keep their behaviour). */
static int fn40_string_arg_ok(XPathContext* ctx, XPathASTNode* arg,
                              const char* fname) {
    struct leptris_xpath_result* r = xpath_evaluate(ctx, arg);
    if (!r) return 0;
    int ok = 1;
    if (r->type == XPATH_RESULT_NUMBER || r->type == XPATH_RESULT_BOOLEAN) {
        ok = 0;
    } else if (r->type == XPATH_RESULT_STRING && r->atomic_type &&
               strcmp(r->atomic_type, "xs:string") != 0 &&
               strcmp(r->atomic_type, "xs:anyURI") != 0 &&
               strcmp(r->atomic_type, "xs:untypedAtomic") != 0 &&
               strcmp(r->atomic_type, "xs:NCName") != 0 &&
               strcmp(r->atomic_type, "xs:Name") != 0 &&
               strcmp(r->atomic_type, "xs:token") != 0 &&
               strcmp(r->atomic_type, "xs:normalizedString") != 0 &&
               strcmp(r->atomic_type, "xs:language") != 0 &&
               strcmp(r->atomic_type, "xs:NMTOKEN") != 0 &&
               strcmp(r->atomic_type, "xs:ID") != 0 &&
               strcmp(r->atomic_type, "xs:IDREF") != 0 &&
               strcmp(r->atomic_type, "xs:ENTITY") != 0) {
        ok = 0;
    } else if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value) {
        XPathNodeSet* ns = r->value.nodeset_value;
        if (xpath_nodeset_count(ns) > 1) ok = 0;  /* XPTY0004 cardinality */
        for (size_t i = 0; i < ns->count && ok; i++) {
            void* nd = ns->nodes[i];
            if ((int)XPATH_NODE_TYPE(nd) == LEPTRIS_NODE_TEXT) {
                const char* mc = ((XPathTextNode*)nd)->content;
                if (mc && mc[0] == '\x03' && mc[1] &&
                    strchr("NDOFB", mc[1]) &&
                    !(mc[1] == 'F' &&
                      (mc[2] == 'R' ||
                       (mc[2] == 'N' && mc[3] == '\x02'))))
                    ok = 0;
            }
        }
    }
    leptris_xpath_result_free(r);
    if (!ok) {
        snprintf(ctx->error_code, sizeof(ctx->error_code), "XPTY0004");
        snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                 "%s: argument must be a string", fname);
    }
    return ok;
}

static struct leptris_xpath_result* fn_uri_escape(XPathContext* ctx,
        XPathASTNode** args, size_t n, int keep) {
    if (ctx->xpath40 && !fn40_string_arg_ok(ctx, args[0],
                                            "uri escape function"))
        return NULL;
    char* in = re_str_arg(ctx, args, 0);
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_STRING);
    if (!out) { free(in); return NULL; }
    out->value.string_value = (char*)calloc(strlen(in ? in : "") * 3 + 1, 1);
    if (in) uri_escape(out->value.string_value, in, keep);
    free(in);
    (void)n;
    return out;
}

static struct leptris_xpath_result* fn_encode_for_uri(XPathContext* c,
        XPathASTNode** a, size_t n) { return fn_uri_escape(c, a, n, 0); }
static struct leptris_xpath_result* fn_iri_to_uri(XPathContext* c,
        XPathASTNode** a, size_t n) { return fn_uri_escape(c, a, n, 1); }

static struct leptris_xpath_result* fn_escape_html_uri(XPathContext* c,
        XPathASTNode** a, size_t n) { return fn_uri_escape(c, a, n, 2); }

/* QName family — value-level string representation ("prefix:local").
 * The namespace URI rides a thread-local side channel set by the
 * QName() constructor (a structured QName value lands with
 * TODO.xslt-full/07 function items). */
#ifdef _WIN32
#define LEPTRIS_TLS __declspec(thread)
#else
#define LEPTRIS_TLS __thread
#endif
static LEPTRIS_TLS char last_qname_uri[512];
static char* xq_qname_canonical(const char* lexical, const char* uri);

static struct leptris_xpath_result* fn_qname_ctor(XPathContext* ctx,
        XPathASTNode** args, size_t n);
static struct leptris_xpath_result* fn_qname(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    return fn_qname_ctor(ctx, args, n);
}

static int fn40_is_ncname(const char* s) {
    if (!s || !*s) return 0;
    unsigned char c = (unsigned char)*s;
    if (!(isalpha(c) || c == '_' || c >= 0x80)) return 0;
    for (const char* p = s + 1; *p; p++) {
        unsigned char d = (unsigned char)*p;
        if (!(isalnum(d) || d == '_' || d == '-' || d == '.' ||
              d >= 0x80))
            return 0;
    }
    return 1;
}

static int fn40_qname_lexical_ok(const char* qn, int* prefixed,
                                 size_t* plen) {
    *prefixed = 0;
    *plen = 0;
    if (!qn || !*qn) return 0;
    const char* colon = strchr(qn, ':');
    if (colon) {
        if (colon == qn || strchr(colon + 1, ':')) return 0;
        size_t pl = (size_t)(colon - qn);
        if (pl == 0 || pl > 64) return 0;
        char pfx[80];
        memcpy(pfx, qn, pl);
        pfx[pl] = 0;
        if (!fn40_is_ncname(pfx)) return 0;
        *prefixed = 1;
        *plen = pl;
        return fn40_is_ncname(colon + 1);
    }
    return fn40_is_ncname(qn);
}

static struct leptris_xpath_result* fn_qname_part(XPathContext* ctx,
        XPathASTNode** args, size_t n, int which) {
    (void)n;
    struct leptris_xpath_result* r = xpath_evaluate(ctx, args[0]);
    if (!r) return NULL;
    char* lexical = NULL;
    char* canon = NULL;
    int empty = 0;
    if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value) {
        XPathNodeSet* ns = r->value.nodeset_value;
        if (ns->count == 0) {
            empty = 1;
        } else if (ns->count > 1) {
            xpath_result_free(r);
            snprintf(ctx->error_code, sizeof(ctx->error_code), "XPTY0004");
            snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                     "QName accessor expects a single xs:QName");
            return NULL;
        } else {
            void* nd = ns->nodes[0];
            if (nd && (int)XPATH_NODE_TYPE(nd) == (int)LEPTRIS_NODE_TEXT) {
                const char* c = ((XPathTextNode*)nd)->content;
                if (c && c[0] == '\x03' && c[1] == 'Z') {
                    const char* body = c + 2;
                    const char* us = strchr(body, '\x1A');
                    if (us) {
                        size_t ll = (size_t)(us - body);
                        lexical = (char*)malloc(ll + 1);
                        if (lexical) {
                            memcpy(lexical, body, ll);
                            lexical[ll] = 0;
                        }
                        if (us[1]) canon = leptris_strdup(us + 1);
                    } else {
                        lexical = leptris_strdup(body);
                    }
                }
            }
        }
    } else if (r->type == XPATH_RESULT_STRING && r->atomic_type &&
               strcmp(r->atomic_type, "xs:QName") == 0) {
        lexical = leptris_strdup(r->value.string_value
                                     ? r->value.string_value : "");
        if (r->decimal_lex && r->decimal_lex[0] == '{')
            canon = leptris_strdup(r->decimal_lex);
    } else if (r->type == XPATH_RESULT_NODESET &&
               !r->value.nodeset_value) {
        empty = 1;
    }
    xpath_result_free(r);
    if (empty) {
        free(lexical);
        free(canon);
        return seq_new();
    }
    if (!lexical) {
        free(canon);
        snprintf(ctx->error_code, sizeof(ctx->error_code), "XPTY0004");
        snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                 "QName accessor expects an xs:QName");
        return NULL;
    }
    if (!canon) {
        /* Unresolved prefix QName: no expanded name available. */
        free(lexical);
        snprintf(ctx->error_code, sizeof(ctx->error_code), "FONS0004");
        snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                 "QName prefix has not been declared");
        return NULL;
    }
    const char* close = (canon[0] == '{') ? strchr(canon, '}') : NULL;
    const char* local = canon;
    char* uri = NULL;
    if (close) {
        size_t ul = (size_t)(close - (canon + 1));
        uri = (char*)malloc(ul + 1);
        if (uri) {
            memcpy(uri, canon + 1, ul);
            uri[ul] = 0;
        }
        local = close + 1;
    } else {
        uri = leptris_strdup("");
    }
    struct leptris_xpath_result* out =
        xpath_result_new(XPATH_RESULT_STRING);
    if (!out) {
        free(lexical);
        free(canon);
        free(uri);
        return NULL;
    }
    if (which == 1) {          /* local-name */
        out->value.string_value = leptris_strdup(local);
        out->atomic_type = "xs:NCName";
    } else if (which == 3) {   /* namespace-uri */
        out->value.string_value = uri ? uri : leptris_strdup("");
        uri = NULL;
        out->atomic_type = "xs:anyURI";
    } else {                   /* prefix */
        const char* colon = strchr(lexical, ':');
        if (!colon) {
            xpath_result_free(out);
            free(lexical);
            free(canon);
            free(uri);
            return seq_new();
        }
        size_t pl = (size_t)(colon - lexical);
        char* p = (char*)malloc(pl + 1);
        if (p) {
            memcpy(p, lexical, pl);
            p[pl] = 0;
        }
        out->value.string_value = p ? p : leptris_strdup("");
        out->atomic_type = "xs:NCName";
    }
    free(lexical);
    free(canon);
    free(uri);
    return out;
}

static struct leptris_xpath_result* fn_local_from_qname(XPathContext* c,
        XPathASTNode** a, size_t n) { return fn_qname_part(c, a, n, 1); }
static struct leptris_xpath_result* fn_prefix_from_qname(XPathContext* c,
        XPathASTNode** a, size_t n) { return fn_qname_part(c, a, n, 2); }
static struct leptris_xpath_result* fn_ns_from_qname(XPathContext* c,
        XPathASTNode** a, size_t n) { return fn_qname_part(c, a, n, 3); }

/* fn:expanded-QName($value as xs:QName?) as xs:string? (F&O 4.0
 * §10.2.4): string representation Q{uri}local of an xs:QName. */
static struct leptris_xpath_result* fn_expanded_qname(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    (void)n;
    struct leptris_xpath_result* r = xpath_evaluate(ctx, args[0]);
    if (!r) return NULL;
    int empty = 0;
    char* canonical = NULL;
    if (r->type == XPATH_RESULT_NODESET) {
        XPathNodeSet* ns = r->value.nodeset_value;
        if (!ns || ns->count == 0) {
            empty = 1;
        } else if (ns->count > 1) {
            xpath_result_free(r);
            snprintf(ctx->error_code, sizeof(ctx->error_code), "XPTY0004");
            snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                     "expanded-QName: expected a single xs:QName");
            return NULL;
        } else {
            void* nd = ns->nodes[0];
            if (nd && (int)XPATH_NODE_TYPE(nd) == (int)LEPTRIS_NODE_TEXT) {
                const char* c = ((XPathTextNode*)nd)->content;
                if (c && c[0] == '\x03' && c[1] == 'Z') {
                    const char* body = c + 2;
                    const char* us = strchr(body, '\x1A');
                    canonical = leptris_strdup(us ? us + 1 : body);
                }
            }
        }
    } else if (r->type == XPATH_RESULT_STRING && r->atomic_type &&
               strcmp(r->atomic_type, "xs:QName") == 0) {
        if (r->decimal_lex && r->decimal_lex[0] == '{') {
            canonical = leptris_strdup(r->decimal_lex);
        } else {
            const char* lex =
                r->value.string_value ? r->value.string_value : "";
            const char* colon = strchr(lex, ':');
            const char* local = colon ? colon + 1 : lex;
            const char* uri = colon ? last_qname_uri : "";
            size_t need = strlen(uri) + strlen(local) + 4;
            canonical = (char*)malloc(need);
            if (canonical)
                snprintf(canonical, need, "{%s}%s", uri, local);
        }
    }
    if (empty) {
        xpath_result_free(r);
        return seq_new();
    }
    if (!canonical) {
        xpath_result_free(r);
        snprintf(ctx->error_code, sizeof(ctx->error_code), "XPTY0004");
        snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                 "expanded-QName: expected an xs:QName");
        return NULL;
    }
    size_t cl = strlen(canonical);
    char* out = (char*)malloc(cl + 2);
    if (out) {
        out[0] = 'Q';
        memcpy(out + 1, canonical, cl + 1);
    }
    free(canonical);
    xpath_result_free(r);
    if (!out) return NULL;
    struct leptris_xpath_result* res =
        xpath_result_new(XPATH_RESULT_STRING);
    if (!res) { free(out); return NULL; }
    res->value.string_value = out;
    return res;
}

static struct leptris_xpath_result* fn_node_name(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    struct leptris_xpath_result* r = NULL;
    void* nd = NULL;
    if (n == 0) {
        /* arity-0 convenience form: the context item (F&O 4.0
         * context-dependent default; qt4tests call node-name() in
         * path steps). The per-item context_node wins over a stale
         * outer context_value left by the surrounding path eval. */
        nd = ctx->context_node;
        if (!nd && ctx->context_value) {
            XPathNodeSet* cv = (XPathNodeSet*)ctx->context_value;
            nd = (cv->count == 1) ? cv->nodes[0] : NULL;
        }
    } else {
        r = xpath_evaluate(ctx, args[0]);
        if (r && r->type == XPATH_RESULT_NODESET &&
            r->value.nodeset_value && r->value.nodeset_value->count)
            nd = r->value.nodeset_value->nodes[0];
    }
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_STRING);
    if (!out) { if (r) leptris_xpath_result_free(r); return NULL; }
    if (nd) {
        int tag = (int)XPATH_NODE_TYPE(nd);
        const char* nm = NULL;
        const char* uri = NULL;
        if (tag == (int)LEPTRIS_NODE_TYPE_ELEMENT) {
            nm = leptris_element_get_name((LeptrisElement)nd);
            uri = leptris_element_get_namespace_uri((LeptrisElement)nd);
        } else if (tag == (int)LEPTRIS_NODE_ATTRIBUTE) {
            /* Attribute-axis members are the synthetic
             * LeptrisAttributeNode structs (same layout local-name/
             * namespace-uri read) — NOT document LeptrisAttribute
             * records; casting to the latter read garbage and
             * segfaulted on node-name(@attr). */
            LeptrisAttributeNode* an = (LeptrisAttributeNode*)nd;
            nm = an->name;
            uri = an->namespace_uri;
        }
        if (nm && nm[0]) {
            out->value.string_value = leptris_strdup(nm);
            /* xs:QName with the canonical expanded-name lexical so
             * node-name() values dedup and compare across prefixes
             * (#2612 slice 30: map:merge(map:entry(node-name(), …))). */
            out->atomic_type = "xs:QName";
            out->decimal_lex = xq_qname_canonical(nm, uri ? uri : "");
        } else {
            out->value.string_value = leptris_strdup("");
        }
    } else {
        out->value.string_value = leptris_strdup("");
    }
    if (r) leptris_xpath_result_free(r);
    return out;
}


/* ---- dates & durations (TODO.xslt-full/05, first slice) ----
 * Value-level: constructors validate the lexical form lightly and
 * pass it through; extractors parse ISO 8601 fields. */

#include <time.h>

/* fn:doc(uri) — parse the file, return its root as a nodeset
 * (TODO.xslt-full/11). The document anchors on the eval context
 * (XPathContext.owned_docs): the nodeset borrows the root element,
 * so the doc must outlive the result — cleanup frees the anchors. */
#include "../dom/document_node.h"
int xq_anchor_on_source(XPathContext* ctx,
                        struct leptris_document* anchored);
static struct leptris_xpath_result* xq_anchor_owned_doc(
    XPathContext* ctx, struct leptris_document* doc, int fragment);
/* Does s carry a URI scheme (RFC 3986: ALPHA *( ALPHA / DIGIT /
 * "+" / "-" / "." ) ":")? Filesystem-absolute detection rides the
 * caller. */
static int xq_uri_has_scheme(const char* s) {
    if (!isalpha((unsigned char)s[0])) return 0;
    for (const char* p = s + 1; *p; p++) {
        if (*p == ':') return 1;
        if (!isalnum((unsigned char)*p) && *p != '+' && *p != '-' &&
            *p != '.')
            return 0;
    }
    return 0;
}

static struct leptris_xpath_result* fn_doc(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    (void)n;
    char* path = re_str_arg(ctx, args, 0);
    if (!path) return NULL;
    /* #2183/#2278: a relative URI resolves against the query's static
     * base URI (`declare base-uri` — the XSD assertion/CTA lane
     * anchors the SCHEMA DOCUMENT's URI, XQuery §2.1.1). RFC 3986
     * §5.2 via leptris_uri_merge: a document-URI base yields its
     * directory (assert011), a directory base with or without its
     * trailing slash yields itself. */
    if (path[0] && path[0] != '/' && path[0] != '\\' &&
        !xq_uri_has_scheme(path) && ctx->xquery_base_uri &&
        ctx->xquery_base_uri[0]) {
        char merged[8192];
        if (leptris_uri_merge(ctx->xquery_base_uri, path, merged,
                              sizeof(merged)) == 0) {
            char* resolved = leptris_strdup(merged);
            if (resolved) {
                free(path);
                path = resolved;
            }
        }
    }
    LeptrisDocument doc = leptris_parse_file(path, NULL);
    free(path);
    if (!doc) {
        snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                 "doc(): cannot load document");
        snprintf(ctx->error_code, sizeof(ctx->error_code),
                 "FODC0002");
        return NULL;
    }
    LeptrisElement root = leptris_document_root(doc);
    if (!root) {
        leptris_document_free(doc);
        return NULL;
    }
    return xq_anchor_owned_doc(ctx, doc, 0);
}

/* Anchor a caller-parsed document and return its DOCUMENT NODE
 * (XQuery: parse-xml and parse-xml-fragment yield a document node, so
 * /root and absolute paths step from the document level, #692).
 * fragment==1 additionally SPLICES the wrapper's children to the
 * document level (root = first element, doc-children = the fragment
 * chain) so absolute paths hit the fragment nodes.
 *
 * When the evaluation has a source document, anchor the parsed
 * document on it (#691) so a returned node stays valid after the
 * evaluation context is cleaned up (public XPath/XQuery results are
 * published/read AFTER cleanup; the ctx owned_docs chain is freed
 * there, which was an ASAN heap-use-after-free). With no source
 * document the ctx owned_docs chain remains the fallback. Ownership
 * of `doc` is taken on every path; NULL means the document was
 * already released. */
static struct leptris_xpath_result* xq_anchor_owned_doc(
    XPathContext* ctx, struct leptris_document* doc, int fragment) {
    if (fragment) {
        LeptrisElement wrap = leptris_document_root(doc);
        if (wrap) {
            LeptrisNodeRef c = leptris_node_first_child(
                leptris_element_as_node(wrap));
            LeptrisElement first_elem = NULL;
            LeptrisNodeRef last = NULL;
            while (c) {
                LeptrisNodeRef next = leptris_node_get_next_sibling(c);
                if (leptris_node_get_type(c) == LEPTRIS_NODE_TYPE_ELEMENT &&
                    !first_elem)
                    first_elem = (LeptrisElement)c;
                if (!last) doc->doc_children_head = c;
                else leptris_node_set_next_sibling(last, c);
                last = c;
                c = next;
            }
            doc->doc_children_tail = last;
            doc->new_dom_root = first_elem;
        }
    }
    if (ctx->document) {
        if (xq_anchor_on_source(ctx, doc) != 0)
            return NULL; /* helper already freed doc */
    } else {
        if (ctx->n_owned_docs == ctx->cap_owned_docs) {
            size_t ncap = ctx->cap_owned_docs
                              ? ctx->cap_owned_docs * 2 : 4;
            struct leptris_document** grown =
                (struct leptris_document**)realloc(
                    ctx->owned_docs,
                    ncap * sizeof(struct leptris_document*));
            if (!grown) {
                leptris_document_free(doc);
                return NULL;
            }
            ctx->owned_docs = grown;
            ctx->cap_owned_docs = ncap;
        }
        ctx->owned_docs[ctx->n_owned_docs++] = doc;
    }
    LeptrisNode* dn = leptris_document_get_node(doc);
    if (!dn) return NULL;
    struct leptris_xpath_result* out =
        xpath_result_new(XPATH_RESULT_NODESET);
    if (!out) return NULL;
    out->value.nodeset_value = xpath_nodeset_new();
    if (!out->value.nodeset_value) {
        xpath_result_free(out);
        return NULL;
    }
    xpath_nodeset_add(out->value.nodeset_value, dn);
    return out;
}

/* fn:parse-xml (arg: XML string) -> document node sequence (#692).
 * Owned-doc anchored, like doc(). */
static struct leptris_xpath_result* fn_parse_xml(
    XPathContext* ctx, XPathASTNode** args, size_t n) {
    (void)n;
    char* src = re_str_arg(ctx, args, 0);
    if (!src) return NULL;
    LeptrisDocument doc = leptris_parse_string(src, strlen(src), NULL);
    free(src);
    if (!doc) {
        snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                 "parse-xml(): invalid XML");
        snprintf(ctx->error_code, sizeof(ctx->error_code), "FODC0006");
        return NULL;
    }
    return xq_anchor_owned_doc(ctx, doc, 0);
}

/* fn:parse-xml-fragment: multiple top-level nodes are legal — the
 * input is wrapped, and the returned sequence is the wrapper's
 * CHILDREN (borrowed; the owned doc anchors them). */
static struct leptris_xpath_result* fn_parse_xml_fragment(
    XPathContext* ctx, XPathASTNode** args, size_t n) {
    (void)n;
    char* src = re_str_arg(ctx, args, 0);
    if (!src) return NULL;
    size_t sl = strlen(src);
    const char* wrap_open = "<leptris:frag xmlns:leptris='urn:leptris:frag'>";
    const char* wrap_close = "</leptris:frag>";
    size_t ol = strlen(wrap_open), cl = strlen(wrap_close);
    char* wrapped = (char*)malloc(sl + ol + cl + 1);
    if (!wrapped) { free(src); return NULL; }
    memcpy(wrapped, wrap_open, ol);
    memcpy(wrapped + ol, src, sl);
    free(src);
    memcpy(wrapped + ol + sl, wrap_close, cl);
    wrapped[ol + sl + cl] = 0;
    LeptrisDocument doc = leptris_parse_string(wrapped, ol + sl + cl, NULL);
    free(wrapped);
    if (!doc) {
        snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                 "parse-xml-fragment(): invalid XML");
        snprintf(ctx->error_code, sizeof(ctx->error_code), "FODC0006");
        return NULL;
    }
    return xq_anchor_owned_doc(ctx, doc, 1);
}

static const char* xq_qname_prefix_uri(XPathContext* ctx,
                                        const char* pfx, size_t pl) {
    if (ctx)
        for (size_t i = 0; i < ctx->namespace_count; i++) {
            const char* px = ctx->namespace_mappings[i].prefix;
            if (px && strlen(px) == pl && strncmp(px, pfx, pl) == 0)
                return ctx->namespace_mappings[i].uri;
        }
    static const struct { const char* p; const char* u; } k_pre[] = {
        { "fn", "http://www.w3.org/2005/xpath-functions" },
        { "xml", "http://www.w3.org/XML/1998/namespace" },
        { "xs", "http://www.w3.org/2001/XMLSchema" },
        { "xsi", "http://www.w3.org/2001/XMLSchema-instance" },
        { "math", "http://www.w3.org/2005/xpath-functions/math" },
        { "map", "http://www.w3.org/2005/xpath-functions/map" },
        { "array", "http://www.w3.org/2005/xpath-functions/array" },
        { "err", "http://www.w3.org/2005/xqt-errors" },
        { "local", "http://www.w3.org/2005/xquery-local-functions" },
        { NULL, NULL }
    };
    for (int i = 0; k_pre[i].p; i++)
        if (strlen(k_pre[i].p) == pl && strncmp(k_pre[i].p, pfx, pl) == 0)
            return k_pre[i].u;
    return NULL;
}

/* Public within the XPath TUs: evaluator_operators.c resolves the
 * prefix of an XPath 4.0 QName literal (#math:e) through the same
 * mapping as xs:QName(). */
const char* xpath_qname_prefix_uri(XPathContext* ctx, const char* pfx,
                                   size_t pl) {
    return xq_qname_prefix_uri(ctx, pfx, pl);
}

static char* xq_qname_canonical(const char* lexical, const char* uri) {
    const char* colon = lexical ? strchr(lexical, ':') : NULL;
    const char* local = colon ? colon + 1 : (lexical ? lexical : "");
    if (!uri) uri = "";
    size_t n = strlen(uri) + strlen(local) + 4;
    char* out = (char*)malloc(n);
    if (!out) return NULL;
    snprintf(out, n, "{%s}%s", uri, local);
    return out;
}

static struct leptris_xpath_result* fn_qname_ctor(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    /* fn:QName(uri, lexical) / xs:QName(lexical): the string value is
     * the LEXICAL QName (F&O 4.0 §23.1 casting xs:QName to xs:string:
     * prefix ':' local when prefixed, else local). The resolved
     * "{uri}local" expanded name rides decimal_lex — the canonical
     * comparison lexical that sequence carriers and the eq operators
     * read (XSD 1.1 CTA `resolve-QName(@kind,.) = xs:QName('xs:int')`
     * compares expanded names across prefixes). */
    if (ctx->xpath40) {
        if (n > 1) {
            if (!fn40_string_arg_ok(ctx, args[0], "QName") ||
                !fn40_string_arg_ok(ctx, args[1], "QName"))
                return NULL;
            struct leptris_xpath_result* e1 = xpath_evaluate(ctx, args[1]);
            if (!e1) return NULL;
            int empty1 = e1->type == XPATH_RESULT_NODESET &&
                         (!e1->value.nodeset_value ||
                          e1->value.nodeset_value->count == 0);
            xpath_result_free(e1);
            if (empty1) {
                snprintf(ctx->error_code, sizeof(ctx->error_code),
                         "XPTY0004");
                snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                         "QName: lexical argument is required");
                return NULL;
            }
        } else {
            struct leptris_xpath_result* e0 = xpath_evaluate(ctx, args[0]);
            if (!e0) return NULL;
            int empty0 = e0->type == XPATH_RESULT_NODESET &&
                         (!e0->value.nodeset_value ||
                          e0->value.nodeset_value->count == 0);
            xpath_result_free(e0);
            if (empty0) {
                snprintf(ctx->error_code, sizeof(ctx->error_code),
                         "XPTY0004");
                snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                         "QName: lexical argument is required");
                return NULL;
            }
            if (!fn40_string_arg_ok(ctx, args[0], "QName")) return NULL;
        }
    }
    char* in = re_str_arg(ctx, args, n > 1 ? 1 : 0);
    const char* uri = NULL;
    char* uri_owned = NULL;
    if (n > 1) {
        uri_owned = re_str_arg(ctx, args, 0);
        uri = uri_owned;
    } else if (in) {
        const char* colon = strchr(in, ':');
        if (colon)
            uri = xq_qname_prefix_uri(ctx, in, (size_t)(colon - in));
    }
    if (ctx->xpath40) {
        int prefixed = 0;
        size_t plen = 0;
        int bad = !fn40_qname_lexical_ok(in ? in : "", &prefixed, &plen);
        if (!bad && prefixed && (!uri || !uri[0])) bad = 1;
        if (bad) {
            free(in);
            free(uri_owned);
            snprintf(ctx->error_code, sizeof(ctx->error_code), "FOCA0002");
            snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                     "QName: invalid lexical QName or prefix");
            return NULL;
        }
    }
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_STRING);
    if (!out) { free(in); free(uri_owned); return NULL; }
    snprintf(last_qname_uri, sizeof(last_qname_uri), "%s",
             uri && uri[0] ? uri : "");
    /* n>1 always names a namespace (possibly ""); the 1-arg form
     * resolves a prefix, and an unprefixed lexical is in no
     * namespace — both canonicalise. A prefixed lexical whose prefix
     * does not resolve stays lexical (no canon). */
    if (n > 1 || !(in && strchr(in, ':')) || (uri && uri[0])) {
        out->decimal_lex = xq_qname_canonical(in ? in : "",
                                              uri ? uri : "");
    }
    out->value.string_value = in ? in : leptris_strdup("");
    out->atomic_type = "xs:QName";
    free(uri_owned);
    return out;
}

static struct leptris_xpath_result* fn_passthrough_ctor(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    char* in = re_str_arg(ctx, args, 0);
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_STRING);
    if (!out) { free(in); return NULL; }
    out->value.string_value = in ? in : leptris_strdup("");
    (void)n;
    return out;
}

/* Types derived from xs:string: lexical passthrough ctors that
 * carry their atomic type (deep-equal's string class and instance
 * of read it; K2-SeqDeepEqualFunc-35 drives xs:NCName). */
#define TYPED_STRING_CTOR(FN, TY)                                        \
    static struct leptris_xpath_result* FN(XPathContext* ctx,            \
            XPathASTNode** args, size_t n) {                             \
        struct leptris_xpath_result* out =                               \
            fn_passthrough_ctor(ctx, args, n);                           \
        if (out) out->atomic_type = TY;                                  \
        return out;                                                      \
    }
/* Calendar/binary/QName ctors carry their atomic type so the
 * sequence fold tags carriers with their family (equality and
 * grouping keep families apart at identical spellings). */
TYPED_STRING_CTOR(fn_gyear_ctor, "xs:gYear")
TYPED_STRING_CTOR(fn_gyearmonth_ctor, "xs:gYearMonth")
TYPED_STRING_CTOR(fn_gmonthday_ctor, "xs:gMonthDay")
TYPED_STRING_CTOR(fn_gmonth_ctor, "xs:gMonth")
TYPED_STRING_CTOR(fn_gday_ctor, "xs:gDay")
/* Binary constructors: casting between xs:hexBinary and
 * xs:base64Binary converts the octets and re-spells them in the
 * target lexical (XPath 4.0 PR2168); other inputs are lexical
 * passthrough. */
static char* xpath_bin_encode_hex(const unsigned char* b, size_t n) {
    static const char hx[] = "0123456789ABCDEF";
    char* out = (char*)malloc(n * 2 + 1);
    if (!out) return NULL;
    for (size_t i = 0; i < n; i++) {
        out[i * 2] = hx[b[i] >> 4];
        out[i * 2 + 1] = hx[b[i] & 15];
    }
    out[n * 2] = '\0';
    return out;
}

static char* xpath_bin_encode_b64(const unsigned char* b, size_t n) {
    static const char tb[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    char* out = (char*)malloc(((n + 2) / 3) * 4 + 1);
    if (!out) return NULL;
    size_t k = 0, i = 0;
    while (i + 2 < n) {
        unsigned v = ((unsigned)b[i] << 16) | ((unsigned)b[i + 1] << 8) |
                     (unsigned)b[i + 2];
        out[k++] = tb[(v >> 18) & 63];
        out[k++] = tb[(v >> 12) & 63];
        out[k++] = tb[(v >> 6) & 63];
        out[k++] = tb[v & 63];
        i += 3;
    }
    if (i < n) {
        unsigned v = (unsigned)b[i] << 16;
        if (i + 1 < n) v |= (unsigned)b[i + 1] << 8;
        out[k++] = tb[(v >> 18) & 63];
        out[k++] = tb[(v >> 12) & 63];
        if (i + 1 < n) {
            out[k++] = tb[(v >> 6) & 63];
            out[k++] = '=';
        } else {
            out[k++] = '=';
            out[k++] = '=';
        }
    }
    out[k] = '\0';
    return out;
}

static struct leptris_xpath_result* fn_binary_ctor(XPathContext* ctx,
        XPathASTNode** args, size_t n, int to_b64) {
    (void)n;
    const char* target = to_b64 ? "xs:base64Binary" : "xs:hexBinary";
    struct leptris_xpath_result* r = xpath_evaluate(ctx, args[0]);
    if (!r) return NULL;
    int is_hex = r->type == XPATH_RESULT_STRING && r->atomic_type &&
                 strcmp(r->atomic_type, "xs:hexBinary") == 0;
    int is_b64 = r->type == XPATH_RESULT_STRING && r->atomic_type &&
                 strcmp(r->atomic_type, "xs:base64Binary") == 0;
    if ((is_hex || is_b64) && (to_b64 ? is_hex : is_b64) &&
        r->value.string_value) {
        const char* lex = r->value.string_value;
        unsigned char* bytes = NULL;
        size_t nb = 0;
        int ok = xpath_binary_decode(is_b64, lex, strlen(lex), &bytes,
                                     &nb);
        xpath_result_free(r);
        if (!ok) {
            snprintf(ctx->error_code, sizeof(ctx->error_code), "FOCA0002");
            snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                     "%s: invalid binary lexical", target);
            return NULL;
        }
        char* enc = to_b64 ? xpath_bin_encode_b64(bytes, nb)
                           : xpath_bin_encode_hex(bytes, nb);
        free(bytes);
        struct leptris_xpath_result* out =
            xpath_result_new(XPATH_RESULT_STRING);
        if (!out) { free(enc); return NULL; }
        out->value.string_value = enc;
        out->atomic_type = target;
        return out;
    }
    char* s = (r->type == XPATH_RESULT_NODESET)
                  ? leptris_xpath_result_string(r) : scalar_str(r);
    xpath_result_free(r);
    if (s) {
        /* Canonical lexical form: upper-case hexBinary digits and the
         * canonical base64 spelling (the string value of a binary
         * value is its canonical lexical representation). */
        unsigned char* bytes = NULL;
        size_t nb = 0;
        if (xpath_binary_decode(to_b64, s, strlen(s), &bytes, &nb)) {
            char* enc = to_b64 ? xpath_bin_encode_b64(bytes, nb)
                               : xpath_bin_encode_hex(bytes, nb);
            free(bytes);
            if (enc) { free(s); s = enc; }
        }
    }
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_STRING);
    if (!out) { free(s); return NULL; }
    out->value.string_value = s ? s : leptris_strdup("");
    out->atomic_type = target;
    return out;
}

static struct leptris_xpath_result* fn_hexbinary_ctor(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    return fn_binary_ctor(ctx, args, n, 0);
}

static struct leptris_xpath_result* fn_base64binary_ctor(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    return fn_binary_ctor(ctx, args, n, 1);
}
TYPED_STRING_CTOR(fn_duration_ctor, "xs:duration")
TYPED_STRING_CTOR(fn_daytimeduration_ctor, "xs:dayTimeDuration")
TYPED_STRING_CTOR(fn_yearmonthduration_ctor, "xs:yearMonthDuration")
TYPED_STRING_CTOR(fn_ncname_ctor, "xs:NCName")
TYPED_STRING_CTOR(fn_name_ctor, "xs:Name")
TYPED_STRING_CTOR(fn_token_ctor, "xs:token")
TYPED_STRING_CTOR(fn_normalizedstring_ctor, "xs:normalizedString")
TYPED_STRING_CTOR(fn_language_ctor, "xs:language")
TYPED_STRING_CTOR(fn_nmtoken_ctor, "xs:NMTOKEN")
TYPED_STRING_CTOR(fn_id_ctor, "xs:ID")
TYPED_STRING_CTOR(fn_idref_ctor, "xs:IDREF")
TYPED_STRING_CTOR(fn_entity_ctor, "xs:ENTITY")
/* xs:untypedAtomic() constructor: carries atomic_type xs:untypedAtomic
 * on the scalar result (and therefore the \x03U family mark in
 * sequences, matching cast as xs:untypedAtomic) so general
 * comparisons can apply the untypedAtomic casting rules against
 * typed operands (e.g. the binary comparison cast, hexBinary-lt-24)
 * and the numeric aggregate ladder promotes it to xs:double
 * (avg_kind_of). */
static struct leptris_xpath_result* fn_untypedatomic_ctor(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    struct leptris_xpath_result* out = fn_passthrough_ctor(ctx, args, n);
    if (out) out->atomic_type = "xs:untypedAtomic";
    return out;
}

/* Extract an integer field from an ISO date/dateTime/time/duration
 * string. which: 1 year 2 month 3 day 4 hours 5 minutes
 * 6 seconds 7 duration-days 8 duration-hours. */
static int il_arg_empty(XPathContext* ctx, XPathASTNode* arg) {
    struct leptris_xpath_result* r = xpath_evaluate(ctx, arg);
    if (!r) return 0;   /* evaluation error is not an empty signal */
    int empty = (r->type == XPATH_RESULT_NODESET &&
                 (!r->value.nodeset_value ||
                  r->value.nodeset_value->count == 0));
    leptris_xpath_result_free(r);
    return empty;
}

static struct leptris_xpath_result* fn_date_field(XPathContext* ctx,
        XPathASTNode** args, size_t n, int which) {
    /* F&O: the extractor functions take the empty sequence and
     * return the empty sequence (count == 0), not a 0. */
    if (il_arg_empty(ctx, args[0])) return seq_new();
    char* in = re_str_arg(ctx, args, 0);
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_NUMBER);
    if (!out) { free(in); return NULL; }
    if (!in) return out;
    if (in[0] == 'P' || (in[0] == '-' && in[1] == 'P')) {
        /* ISO 8601 duration P[nY][nM][nD][T[nH][nM][nS]]: components
         * normalize to their own units (carry from hours to days,
         * minutes to hours, months to years); the seconds field keeps
         * its fraction (F&O seconds-from-duration returns decimal). */
        int neg = in[0] == '-';
        const char* q = in + (neg ? 2 : 1);
        int in_time = 0;
        double dd = 0, dh = 0, dmin = 0, dsec = 0, dy = 0, dmo = 0;
        while (*q) {
            if (*q == 'T') { in_time = 1; q++; continue; }
            char* end = NULL;
            double num = strtod(q, &end);
            if (end == q) break;
            char unit = *end;
            if (in_time) {
                if (unit == 'H') dh = num;
                else if (unit == 'M') dmin = num;
                else if (unit == 'S') dsec = num;
            } else {
                if (unit == 'Y') dy = num;
                else if (unit == 'M') dmo = num;
                else if (unit == 'D') dd = num;
            }
            q = end + 1;
        }
        double whole = dd * 86400.0 + dh * 3600.0 + dmin * 60.0 +
                       floor(dsec);
        double total = dy * 12.0 + dmo;
        double res = 0;
        if (which == 7) res = floor(whole / 86400.0);
        else if (which == 8)
            res = floor(whole / 3600.0) -
                  24.0 * floor(whole / 86400.0);
        else if (which == 9)
            res = floor(whole / 60.0) - 60.0 * floor(whole / 3600.0);
        else if (which == 10) res = fmod(dsec, 60.0);
        else if (which == 11) res = fmod(total, 12.0);
        else if (which == 12) res = floor(total / 12.0);
        if (neg && res != 0) res = -res;
        out->value.number_value = res;
        free(in);
        return out;
    }
    int y = 0, mo = 0, d = 0, h = 0, mi = 0;
    double se = 0;
    int fy = 0, fmo = 0, fd = 0, ftime = 0;
    const char* t = strstr(in, "T");
    if (sscanf(in, "%d-%d-%d", &y, &mo, &d) == 3) {
        fy = fmo = fd = 1;
        if (t) { sscanf(t, "T%d:%d:%lf", &h, &mi, &se); ftime = 1; }
    } else if (sscanf(in, "%d:%d:%lf", &h, &mi, &se) == 3) {
        /* time-only: no date components */
        ftime = 1;
    } else if (strncmp(in, "---", 3) == 0 &&
               sscanf(in + 3, "%d", &d) == 1) {
        fd = 1;
    } else if (strncmp(in, "--", 2) == 0 &&
               sscanf(in + 2, "%d-%d", &mo, &d) == 2) {
        fmo = fd = 1;
    } else if (strncmp(in, "--", 2) == 0 &&
               sscanf(in + 2, "%d", &mo) == 1) {
        fmo = 1;
    } else if (sscanf(in, "%d-%d", &y, &mo) == 2) {
        fy = fmo = 1;
    } else if (sscanf(in, "%d", &y) == 1) {
        fy = 1;
    }
    if (which >= 1 && which <= 3) {
        int found = (which == 1) ? fy : (which == 2) ? fmo : fd;
        if (!found) {
            xpath_result_free(out);
            free(in);
            return seq_new();
        }
        out->value.number_value = (which == 1) ? (double)y
                                : (which == 2) ? (double)mo
                                               : (double)d;
    } else if (which == 4 || which == 5 || which == 6) {
        /* F&O 4.0: time components of a type without a time part
         * (xs:date, gYear, gYearMonth, gMonth, gMonthDay, gDay) are
         * the empty sequence (fn-hours-from-dateTime-40-01/03..07). */
        if (!ftime) {
            xpath_result_free(out);
            free(in);
            return seq_new();
        }
        out->value.number_value = (which == 4) ? (double)h
                                : (which == 5) ? (double)mi : se;
    } else {
        out->value.number_value = 0;
    }
    free(in);
    (void)n;
    return out;
}

#define DATE_FIELD(NAME, WHICH)                                   \
    static struct leptris_xpath_result* fn_##NAME(                \
            XPathContext* ctx, XPathASTNode** a, size_t n) {      \
        return fn_date_field(ctx, a, n, WHICH);                   \
    }

static long h_days_from_civil(int y, int m, int d);
static void h_civil_from_days(long z, int* y, int* m, int* d);
static int h_dt_parse(const char* in, int* y, int* mo, int* d,
                      int* h, int* mi, double* se, long* off_min,
                      int* has_off);

/* fn:parse-ietf-date (F&O 3.1 9.9.5): RFC 5322/822 date-time to
 * xs:dateTime. Two lexical orders: [Dow ","] Day Month Year
 * HH:MM[:SS[.f]] Zone, and the ctime-ish Month Day HH:MM[:SS]
 * Year. Component separators are runs of space/tab/'-'/','
 * ("20 - Aug - 2014", "Aug-20"). Zones: GMT/UT/UTC/Z -> +00:00,
 * obsolete US names -> their offsets, single military letters ->
 * -00:00, +/-HHMM, absent -> implicit UTC (Saxon-HE parity: fixed
 * UTC). 2-digit years: 00-29 => 20xx, else 19xx. The fraction
 * substring is carried verbatim (the corpus pins .25 and .299). */
static struct leptris_xpath_result* fn_parse_ietf_date(
        XPathContext* ctx, XPathASTNode** a, size_t n) {
    if (il_arg_empty(ctx, a[0])) return seq_new();
    char* in = re_str_arg(ctx, a, 0);
    struct leptris_xpath_result* out =
        xpath_result_new(XPATH_RESULT_STRING);
    if (!out) { free(in); return NULL; }
    out->value.string_value = leptris_strdup("");
    if (!in) return out;
    char buf[48];
    static const char* mons[] = { "jan","feb","mar","apr","may","jun",
                                  "jul","aug","sep","oct","nov","dec" };
    char work[160];
    size_t wl = strlen(in);
    if (wl >= sizeof work) { free(in); return out; }
    memcpy(work, in, wl + 1);
    for (char* q = work; *q; q++)
        *q = (char)tolower((unsigned char)*q);
#define IETF_SEP(q) \
    while (*(q) == ' ' || *(q) == '\t' || *(q) == '-' || *(q) == ',') (q)++
    char* p = work;
    IETF_SEP(p);
    char* end = NULL;
    int mo = 0;
    long day = 0, yr = 0, hh = 0, mm = 0, sec = 0;
    char frac[16];
    frac[0] = '\0';
    /* Leading alpha that is NOT a month name is a day-of-week —
     * consume it (and its separator) and re-dispatch ("Wed, 20
     * Aug..." vs "Aug 20 ..."). */
    if (isalpha((unsigned char)*p)) {
        int is_mon = 0;
        for (int i = 0; i < 12; i++)
            if (strncmp(p, mons[i], 3) == 0) { is_mon = 1; break; }
        if (!is_mon) {
            while (isalpha((unsigned char)*p)) p++;
            IETF_SEP(p);
        }
    }
    if (isalpha((unsigned char)*p)) {
        /* ctime order: Month Day HH:MM[:SS] Year */
        for (int i = 0; i < 12; i++)
            if (strncmp(p, mons[i], 3) == 0) { mo = i + 1; break; }
        if (!mo) { free(in); return out; }
        while (isalpha((unsigned char)*p)) p++;
        IETF_SEP(p);
        day = strtol(p, &end, 10);
        if (end == p || day < 1 || day > 31) { free(in); return out; }
        p = end;
        IETF_SEP(p);
        hh = strtol(p, &end, 10);
        if (end == p || *end != ':') { free(in); return out; }
        p = end + 1;
        mm = strtol(p, &end, 10);
        if (end == p) { free(in); return out; }
        p = end;
        if (*p == ':') {
            p++;
            sec = strtol(p, &end, 10);
            if (end == p) sec = 0; else p = end;
            if (*p == '.') {
                size_t fl = 0;
                p++;
                while (isdigit((unsigned char)*p) && fl < 14)
                    frac[fl++] = *p++;
                frac[fl] = '\0';
            }
        }
        IETF_SEP(p);
        yr = strtol(p, &end, 10);
        if (end == p) { free(in); return out; }
        if (end - p <= 2)
            yr += (yr >= 0 && yr <= 29) ? 2000 : 1900;
        p = end;
    } else {
        /* day-first: [Dow ","] Day Month Year HH:MM[:SS] */
        day = strtol(p, &end, 10);
        if (end == p || day < 1 || day > 31) { free(in); return out; }
        p = end;
        IETF_SEP(p);
        if (isalpha((unsigned char)*p)) {
            for (int i = 0; i < 12; i++)
                if (strncmp(p, mons[i], 3) == 0) { mo = i + 1; break; }
            while (isalpha((unsigned char)*p)) p++;
        }
        if (!mo) { free(in); return out; }
        IETF_SEP(p);
        yr = strtol(p, &end, 10);
        if (end == p) { free(in); return out; }
        if (end - p <= 2)
            yr += (yr >= 0 && yr <= 29) ? 2000 : 1900;
        p = end;
        IETF_SEP(p);
        hh = strtol(p, &end, 10);
        if (end == p || *end != ':') { free(in); return out; }
        p = end + 1;
        mm = strtol(p, &end, 10);
        if (end == p) { free(in); return out; }
        p = end;
        if (*p == ':') {
            p++;
            sec = strtol(p, &end, 10);
            if (end == p) sec = 0; else p = end;
            if (*p == '.') {
                size_t fl = 0;
                p++;
                while (isdigit((unsigned char)*p) && fl < 14)
                    frac[fl++] = *p++;
                frac[fl] = '\0';
            }
        }
    }
#undef IETF_SEP
    /* optional day-of-week may follow EITHER order's date part in
     * some inputs; a trailing pure-alpha token before the zone that
     * is not a zone name is consumed harmlessly by the zone scan
     * below failing. */
    long off = 0;
    int has_zone = 0;
    while (*p == ' ' || *p == '\t') p++;
    if (!*p) {
        has_zone = 1;
    } else if (*p == '+' || *p == '-') {
        int neg = (*p == '-');
        p++;
        if (!isdigit((unsigned char)p[0])) { free(in); return out; }
        char* e2 = NULL;
        long z = strtol(p, &e2, 10);
        if (e2 == p) { free(in); return out; }
        long zh = z / 100, zm = z % 100;
        off = neg ? -(zh * 60 + zm) : (zh * 60 + zm);
        has_zone = 1;
    } else {
        static const struct { const char* nm; long min; } zones[] = {
            {"gmt",0},{"ut",0},{"utc",0},{"z",0},
            {"est",-300},{"edt",-240},{"cst",-360},{"cdt",-300},
            {"mst",-420},{"mdt",-360},{"pst",-480},{"pdt",-420},
        };
        char zn[8];
        int zi = 0;
        while (isalpha((unsigned char)*p) && zi < 7) zn[zi++] = *p++;
        zn[zi] = '\0';
        for (size_t i = 0; i < sizeof zones / sizeof zones[0]; i++)
            if (strcmp(zn, zones[i].nm) == 0) {
                off = zones[i].min;
                has_zone = 1;
                break;
            }
        if (!has_zone && zi == 1) { off = 0; has_zone = 1; }
    }
    if (!has_zone) { free(in); return out; }
    long days = h_days_from_civil((int)yr, mo, (int)day);
    long base = days * 86400L + hh * 3600L + mm * 60L + sec
                - off * 60L;
    long nd = base / 86400, rem = base % 86400;
    if (rem < 0) { rem += 86400; nd--; }
    int ny, nm2, ndd;
    h_civil_from_days(nd, &ny, &nm2, &ndd);
    if (frac[0])
        snprintf(buf, sizeof buf,
                 "%04d-%02d-%02dT%02d:%02d:%02ld.%sZ",
                 ny, nm2, ndd, (int)(rem / 3600),
                 (int)(rem % 3600 / 60), rem % 60, frac);
    else
        snprintf(buf, sizeof buf, "%04d-%02d-%02dT%02d:%02d:%02ldZ",
                 ny, nm2, ndd, (int)(rem / 3600),
                 (int)(rem % 3600 / 60), rem % 60);
    free(out->value.string_value);
    out->value.string_value = leptris_strdup(buf);
    free(in);
    (void)n;
    return out;
}

DATE_FIELD(year_from_dt, 1)
DATE_FIELD(month_from_dt, 2)
DATE_FIELD(day_from_dt, 3)
DATE_FIELD(hours_from_t, 4)
DATE_FIELD(minutes_from_t, 5)
DATE_FIELD(seconds_from_t, 6)
DATE_FIELD(days_from_dur, 7)
DATE_FIELD(hours_from_dur, 8)
DATE_FIELD(minutes_from_dur, 9)
DATE_FIELD(seconds_from_dur, 10)
DATE_FIELD(months_from_dur, 11)
DATE_FIELD(years_from_dur, 12)

/* timezone-from-{date,dateTime,time}: the lexical tail offset as a
 * dayTimeDuration string ("+05:00" -> "PT5H", "Z" -> "PT0S");
 * naive values (no tail) -> empty sequence. */
static struct leptris_xpath_result* fn_timezone_from(
        XPathContext* ctx, XPathASTNode** a, size_t n) {
    struct leptris_xpath_result* ar = xpath_evaluate(ctx, a[0]);
    if (!ar) return NULL;   /* propagate an evaluation error */
    if (ar->type == XPATH_RESULT_NODESET &&
        (!ar->value.nodeset_value || ar->value.nodeset_value->count == 0)) {
        xpath_result_free(ar);
        return seq_new();
    }
    char* in = (ar->type == XPATH_RESULT_NODESET)
                   ? leptris_xpath_result_string(ar)
                   : scalar_str(ar);
    xpath_result_free(ar);
    if (!in) in = leptris_strdup("");
    struct leptris_xpath_result* out =
        xpath_result_new(XPATH_RESULT_STRING);
    if (!out) { free(in); return NULL; }
    out->value.string_value = leptris_strdup("");
    if (!in[0]) { free(in); return out; }
    int y, mo, d, h, mi; double se; long off; int has_off;
    int parsed = h_dt_parse(in, &y, &mo, &d, &h, &mi, &se, &off, &has_off);
    if (!parsed || !has_off) {
        /* Tail-anchored timezone suffix on types h_dt_parse does not
         * parse (F&O 4.0 component forms xs:gYear('2024Z'),
         * xs:gMonthDay('--10-08+05:00'), …). */
        long soff = 0;
        int shas = 0;
        size_t len = strlen(in);
        if (len >= 1 && in[len - 1] == 'Z') {
            shas = 1;
        } else if (len >= 6) {
            const char* p = in + len - 6;
            if ((p[0] == '+' || p[0] == '-') && p[3] == ':' &&
                isdigit((unsigned char)p[1]) &&
                isdigit((unsigned char)p[2]) &&
                isdigit((unsigned char)p[4]) &&
                isdigit((unsigned char)p[5])) {
                int oh = (p[1] - '0') * 10 + (p[2] - '0');
                int om = (p[4] - '0') * 10 + (p[5] - '0');
                soff = (p[0] == '-') ? -(oh * 60 + om)
                                     : (oh * 60 + om);
                shas = 1;
            }
        }
        if (shas) {
            has_off = 1;
            off = soff;
        }
    }
    if (has_off) {
        char buf[24];
        long oh = off / 60, om = off % 60;
        if (off == 0) snprintf(buf, sizeof buf, "PT0S");
        else if (om == 0)
            snprintf(buf, sizeof buf, "%sPT%ldH",
                     off < 0 ? "-" : "", labs(oh));
        else
            snprintf(buf, sizeof buf, "%sPT%ldH%ldM",
                     off < 0 ? "-" : "", labs(oh), labs(om));
        free(out->value.string_value);
        out->value.string_value = leptris_strdup(buf);
    } else {
        /* naive value: the timezone is the empty sequence */
        xpath_result_free(out);
        free(in);
        return seq_new();
    }
    free(in);
    (void)n;
    return out;
}



/* ---- Lane 05 tail: timezone model + current-* + format-date
 * family (2026-09-09). Lexical value model: the date/time values
 * are ISO strings; adjust-* does real instant math via the civil
 * days algorithm; implicit timezone is fixed UTC (Saxon-HE
 * parity needs implicit TZ only). ---- */

static long h_days_from_civil(int y, int m, int d) {
    y -= m <= 2;
    long era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (unsigned)((153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 +
                              d - 1);
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097L + (long)doe - 719468L;
}

static void h_civil_from_days(long z, int* y, int* m, int* d) {
    z += 719468L;
    long era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    long yy = (long)yoe + era * 400;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned mp = (5 * doy + 2) / 153;
    unsigned dd = doy - (153 * mp + 2) / 5 + 1;
    unsigned mm = mp + (mp < 10 ? 3 : -9);
    *y = (int)(yy + (mm <= 2));
    *m = (int)mm;
    *d = (int)dd;
}

/* Parse a lexical date/time: fields found set the out flags. */
static int h_dt_parse(const char* in, int* y, int* mo, int* d,
                      int* h, int* mi, double* se, long* off_min,
                      int* has_off) {
    *y = *mo = *d = 0;
    *h = *mi = 0;
    *se = 0;
    *off_min = 0;
    *has_off = 0;
    const char* t = strstr(in, "T");
    if (sscanf(in, "%d-%d-%d", y, mo, d) == 3) {
        if (t) sscanf(t, "T%d:%d:%lf", h, mi, se);
    } else if (sscanf(in, "%d:%d:%lf", h, mi, se) != 3) {
        return 0;
    }
    /* Tail-anchored offset scan. The old forward walk allowed '-'
     * (a date separator), so it ran THROUGH "-05:00" and never saw
     * the offset — every adjustment treated zoned values as naive
     * (QT3 fn-month-from-dateTime-3: 19:20-05:00 never rolled to
     * the next UTC day). */
    {
        size_t len = strlen(in);
        if (len >= 1 && in[len - 1] == 'Z') {
            *has_off = 1;
        } else if (len >= 6) {
            const char* p = in + len - 6;
            if ((p[0] == '+' || p[0] == '-') && p[3] == ':' &&
                isdigit((unsigned char)p[1]) &&
                isdigit((unsigned char)p[2]) &&
                isdigit((unsigned char)p[4]) &&
                isdigit((unsigned char)p[5])) {
                int oh = (p[1] - '0') * 10 + (p[2] - '0');
                int om = (p[4] - '0') * 10 + (p[5] - '0');
                *off_min = (p[0] == '-') ? -(oh * 60 + om)
                                         : (oh * 60 + om);
                *has_off = 1;
            }
        }
    }
    return 1;
}

static void h_off_str(long off_min, char* buf, size_t cap) {
    if (off_min == 0) {
        snprintf(buf, cap, "Z");
    } else {
        snprintf(buf, cap, "%c%02ld:%02ld", off_min < 0 ? '-' : '+',
                 labs(off_min) / 60, labs(off_min) % 60);
    }
}

/* Parse a dayTimeDuration lexical form to offset minutes (an
 * error returns LONG_MIN). */
static long h_tz_duration_min(const char* in) {
    const char* q = in;
    int neg = 0;
    if (*q == '-') { neg = 1; q++; }
    if (*q != 'P') return LONG_MIN;
    q++;
    if (*q != 'T') return LONG_MIN;
    q++;
    long h = 0, m = 0;
    double sec = 0;
    while (*q) {
        char* end = NULL;
        double num = strtod(q, &end);
        if (end == q) return LONG_MIN;
        if (*end == 'H') h = (long)num;
        else if (*end == 'M') m = (long)num;
        else if (*end == 'S') sec = num;
        else return LONG_MIN;
        q = end + 1;
    }
    if (sec != 0) return LONG_MIN;   /* offsets have no seconds */
    long total = h * 60 + m;
    if (total > 14 * 60) return LONG_MIN;
    return neg ? -total : total;
}

static int dt_arg_empty_result(struct leptris_xpath_result* r);

#define ADJUST_TZ(NAME, WHICH)                                       \
    static struct leptris_xpath_result* fn_##NAME(                   \
            XPathContext* ctx, XPathASTNode** a, size_t n) {         \
        struct leptris_xpath_result* inr = xpath_evaluate(ctx, a[0]); \
        if (!inr) return NULL; \
        if (dt_arg_empty_result(inr)) { \
            leptris_xpath_result_free(inr); \
            return seq_new(); \
        } \
        char* in = (inr->type == XPATH_RESULT_NODESET) \
                       ? leptris_xpath_result_string(inr) \
                       : scalar_str(inr); \
        leptris_xpath_result_free(inr); \
        struct leptris_xpath_result* out =                            \
            xpath_result_new(XPATH_RESULT_STRING);                   \
        if (!out) { free(in); return NULL; }                         \
        out->value.string_value = leptris_strdup("");                \
        if (!in) return out;                                         \
        int y, mo, d, h, mi;                                          \
        double se;                                                    \
        long off;                                                     \
        int has_off;                                                  \
        if (!h_dt_parse(in, &y, &mo, &d, &h, &mi, &se, &off,         \
                        &has_off)) { free(in); return out; } \
        if (ctx->xpath40 && (y > 999999999 || y < -999999999)) { \
            free(in); \
            xpath_result_free(out); \
            snprintf(ctx->error_code, sizeof(ctx->error_code), "FODT0001"); \
            snprintf(ctx->error_msg, sizeof(ctx->error_msg), "date/time overflow"); \
            return NULL; \
        }         \
        long target = 0;                                              \
        int remove = 0;                                               \
        if (!has_off && n < 2) {                                      \
            /* F&O: adjusting a naive value with no explicit zone    \
             * attaches the implicit timezone (fixed UTC here). */   \
            has_off = 1;                                              \
            off = 0;                                                  \
        }                                                             \
        if (n >= 2) {                                                 \
            char* tzs = re_str_arg_opt(ctx, a, 1);                   \
            if (!tzs) {                                              \
                remove = 1;                                          \
            } else {                                                 \
                target = h_tz_duration_min(tzs);                     \
                free(tzs);                                           \
                if (target == LONG_MIN) {                            \
                    free(in);                                        \
                    if (ctx->xpath40) {                              \
                        xpath_result_free(out);                      \
                        snprintf(ctx->error_code,                    \
                                 sizeof(ctx->error_code),            \
                                 "FODT0003");                        \
                        snprintf(ctx->error_msg,                     \
                                 sizeof(ctx->error_msg),             \
                                 "timezone out of range");           \
                        return NULL;                                 \
                    }                                                \
                    return out;                                      \
                }                                                    \
            }                                                        \
        }                                                            \
        char buf[64];                                                \
        long delta_min = 0; \
        if (has_off) { \
            if (!remove) delta_min = target - off; \
        } else { \
            has_off = 1; \
        } \
        if (WHICH == 3) {                                             \
            /* time: shift modulo the day */                          \
            long tot = h * 3600L + mi * 60L + (long)se;              \
            long shifted = tot + delta_min * 60;                     \
            long day = shifted / 86400;                              \
            shifted %= 86400;                                        \
            if (shifted < 0) { shifted += 86400; day--; }            \
            (void)day;                                               \
            if (remove)                                              \
                snprintf(buf, sizeof buf, "%02d:%02d:%02d",          \
                         (int)(shifted / 3600),                      \
                         (int)(shifted % 3600 / 60),                 \
                         (int)(shifted % 60));                        \
            else {                                                   \
                char ob[8];                                          \
                h_off_str(target, ob, sizeof ob);                     \
                snprintf(buf, sizeof buf, "%02d:%02d:%02d%s",        \
                         (int)(shifted / 3600),                      \
                         (int)(shifted % 3600 / 60),                 \
                         (int)(shifted % 60), ob);                    \
            }                                                        \
        } else {                                                      \
            /* date / dateTime: instant shift with day rollover */    \
            long days = (WHICH == 2 || strstr(in, "T") == NULL)       \
                            ? h_days_from_civil(y, mo, d)             \
                            : h_days_from_civil(y, mo, d);            \
            long base = days * 86400L + h * 3600L + mi * 60L +       \
                        (long)se + delta_min * 60L;                         \
            /* delta applied above */                                     \
            long nd = base / 86400;                                  \
            long rem = base % 86400;                                 \
            if (rem < 0) { rem += 86400; nd--; }                      \
            int ny, nm, ndd;                                          \
            h_civil_from_days(nd, &ny, &nm, &ndd);                    \
            if (WHICH == 2 && !strstr(in, "T")) {                     \
                if (remove)                                          \
                    snprintf(buf, sizeof buf, "%04d-%02d-%02d",       \
                             ny, nm, ndd);                            \
                else {                                               \
                    char dob[8];                                     \
                    h_off_str(target, dob, sizeof dob);              \
                    snprintf(buf, sizeof buf, "%04d-%02d-%02d%s",     \
                             ny, nm, ndd, dob);                       \
                }                                                    \
            }                                                        \
            else if (remove)                                          \
                snprintf(buf, sizeof buf,                             \
                         "%04d-%02d-%02dT%02d:%02d:%02d",            \
                         ny, nm, ndd, (int)(rem / 3600),              \
                         (int)(rem % 3600 / 60), (int)(rem % 60));    \
            else {                                                   \
                char ob[8];                                          \
                h_off_str(target, ob, sizeof ob);                     \
                snprintf(buf, sizeof buf,                             \
                         "%04d-%02d-%02dT%02d:%02d:%02d%s",          \
                         ny, nm, ndd, (int)(rem / 3600),              \
                         (int)(rem % 3600 / 60), (int)(rem % 60),     \
                         ob);                                        \
            }                                                        \
        }                                                            \
        free(out->value.string_value);                               \
        out->value.string_value = leptris_strdup(buf);               \
        free(in);                                                    \
        return out;                                                  \
    }

/* op-date family: date/time/dateTime lexical + a signed second
 * delta. Keeps the operand's KIND (date / time / dateTime) and zone
 * suffix; time wraps the day; dates keep the date part. Returns 0
 * when ds is not a lexical date/time. */
int leptris_dt_shift(const char* ds, double delta, char* buf,
                     size_t cap) {
    int y, mo, d, h, mi;
    double se;
    long off;
    int has_off;
    if (!h_dt_parse(ds, &y, &mo, &d, &h, &mi, &se, &off, &has_off))
        return 0;
    char zone[8];
    if (!has_off) zone[0] = '\0';
    else if (off == 0) snprintf(zone, sizeof zone, "Z");
    else {
        int oh = (int)(off / 60), om = (int)(off % 60);
        snprintf(zone, sizeof zone, "%s%02d:%02d",
                 off < 0 ? "-" : "+", oh < 0 ? -oh : oh,
                 om < 0 ? -om : om);
    }
    const char* first_colon = strchr(ds, ':');
    const char* first_dash = strchr(ds, '-');
    int is_time = first_colon &&
                  (!first_dash || first_dash > first_colon);
    char secs[24];
    if (se == (double)(long)se) {
        snprintf(secs, sizeof secs, "%02ld", (long)se);
    } else {
        long ip = (long)se;
        double fr = se - ip;
        char raw[32];
        snprintf(raw, sizeof raw, "%.9f", fr);
        char* dot = strchr(raw, '.');
        char* frac = dot + 1;
        char* last = frac + strlen(frac) - 1;
        while (last > frac && *last == '0') *last-- = '\0';
        if (*frac == '0' && frac[1] == '\0') frac = (char*)"";
        snprintf(secs, sizeof secs, "%02ld.%s", ip, frac);
    }
    if (is_time) {
        long long tot = (long long)(h * 3600L + mi * 60L + se + delta);
        tot %= 86400;
        if (tot < 0) tot += 86400;
        snprintf(buf, cap, "%02d:%02d:%02d%s",
                 (int)(tot / 3600), (int)(tot % 3600 / 60),
                 (int)(tot % 60), zone);
        return 1;
    }
    long long days = (long long)h_days_from_civil(y, mo, d);
    if (strchr(ds, 'T') == NULL) {
        /* date: whole-duration shift, keep the date part (floor) */
        double exact = (days * 86400.0 + delta) / 86400.0;
        long long ndf = (long long)floor(exact);
        int ny, nm, ndd;
        h_civil_from_days(ndf, &ny, &nm, &ndd);
        snprintf(buf, cap, "%04d-%02d-%02d%s", ny, nm, ndd, zone);
        return 1;
    }
    long long base = (long long)(days * 86400.0 + h * 3600.0 + mi * 60.0 +
                       se + delta);
    long long nd = base / 86400, rem = base % 86400;
    if (rem < 0) { rem += 86400; nd--; }
    int ny, nm, ndd;
    h_civil_from_days(nd, &ny, &nm, &ndd);
    /* seconds from the SHIFTED instant; a fractional input second
     * survives the whole-second delta untouched */
    if (se == (double)(long)se)
        snprintf(secs, sizeof secs, "%02lld",
                 (long long)(rem % 60));
    else {
        long ip = rem % 60;
        double fr = se - (double)(long)se;
        char raw[32];
        snprintf(raw, sizeof raw, "%.9f", fr);
        char* dot = strchr(raw, '.');
        char* frac = dot + 1;
        char* last = frac + strlen(frac) - 1;
        while (last > frac && *last == '0') *last-- = '\0';
        snprintf(secs, sizeof secs, "%02ld.%s", ip, frac);
    }
    snprintf(buf, cap, "%04d-%02d-%02dT%02d:%02d:%s%s",
             ny, nm, ndd, (int)(rem / 3600), (int)(rem % 3600 / 60),
             secs, zone);
    return 1;
}

/* Epoch seconds for a lexical date/dateTime (UTC-normalised; naive
 * values use the implicit UTC zone). Used for dateTime subtraction
 * (op-date family). Returns 0 when `ds` is not a date/dateTime
 * lexical. */
int leptris_dt_epoch_seconds(const char* ds, double* out) {
    if (!ds || !out) return 0;
    if (!(isdigit((unsigned char)ds[0]) && isdigit((unsigned char)ds[1]) &&
          isdigit((unsigned char)ds[2]) && isdigit((unsigned char)ds[3]) &&
          ds[4] == '-' && isdigit((unsigned char)ds[5]) &&
          isdigit((unsigned char)ds[6]) && ds[7] == '-' &&
          isdigit((unsigned char)ds[8]) && isdigit((unsigned char)ds[9])))
        return 0;
    int y = 0, mo = 0, d = 0, h = 0, mi = 0;
    double se = 0;
    long off = 0;
    int has_off = 0;
    if (!h_dt_parse(ds, &y, &mo, &d, &h, &mi, &se, &off, &has_off))
        return 0;
    if (mo < 1 || mo > 12 || d < 1 || d > 31) return 0;
    long days = h_days_from_civil(y, mo, d);
    double secs = (double)days * 86400.0 + (double)h * 3600.0 +
                  (double)mi * 60.0 + se;
    if (has_off) secs -= (double)off * 60.0;
    *out = secs;
    return 1;
}

/* Epoch-style seconds for a time-only lexical (HH:MM:SS[.f][Z|±HH:MM])
 * normalized by its timezone offset. Returns 0 when `ts` is not a
 * time lexical. */
int leptris_time_epoch_seconds(const char* ts, double* out) {
    if (!ts || !out) return 0;
    if (!isdigit((unsigned char)ts[0]) || !strchr(ts, ':') ||
        strchr(ts, 'T'))
        return 0;
    int y = 0, mo = 0, d = 0, h = 0, mi = 0;
    double se = 0;
    long off = 0;
    int has_off = 0;
    if (!h_dt_parse(ts, &y, &mo, &d, &h, &mi, &se, &off, &has_off))
        return 0;
    double secs = (double)h * 3600.0 + (double)mi * 60.0 + se;
    if (has_off) secs -= (double)off * 60.0;
    *out = secs;
    return 1;
}

/* Canonical yearMonthDuration: PnYnM (zero -> P0M). */
void leptris_dur_format_months(double months, char* buf, size_t cap) {
    int neg = months < 0;
    if (neg) months = -months;
    long long y = (long long)(months / 12);
    long long m = (long long)(months - (double)y * 12);
    /* rounding residue: fractional months only arise from divide;
     * the corpus divides to whole months or expects P0M. */
    if (months == 0 || (y == 0 && m == 0)) {
        snprintf(buf, cap, "P0M");
        return;
    }
    if (y && m)
        snprintf(buf, cap, "%sP%lldY%lldM", neg ? "-" : "", y, m);
    else if (y)
        snprintf(buf, cap, "%sP%lldY", neg ? "-" : "", y);
    else
        snprintf(buf, cap, "%sP%lldM", neg ? "-" : "", m);
}

/* Month shift for date/dateTime lexicals: add delta months with
 * month-end clamping (Jan 31 + P1M = Feb 28/29); the day-of-month
 * never exceeds the target month's length; time and zone ride
 * through untouched. */
int leptris_dt_shift_months(const char* ds, double delta_months,
                            char* buf, size_t cap) {
    int y, mo, d, h, mi;
    double se;
    long off;
    int has_off;
    if (!h_dt_parse(ds, &y, &mo, &d, &h, &mi, &se, &off, &has_off))
        return 0;
    if (strchr(ds, '-') == NULL) return 0;   /* time-only: no months */
    long long total = (long long)y * 12 + (mo - 1) +
                      (long long)delta_months;
    long long ny = total / 12;
    long long nm = total % 12;
    if (nm < 0) { nm += 12; ny--; }
    static const int mlen[] = { 31,28,31,30,31,30,31,31,30,31,30,31 };
    int leap = ((ny % 4 == 0 && ny % 100 != 0) || ny % 400 == 0);
    int maxd = mlen[nm];
    if (nm == 1 && leap) maxd = 29;
    int nd = d > maxd ? maxd : d;
    char zone[8];
    if (!has_off) zone[0] = '\0';
    else if (off == 0) snprintf(zone, sizeof zone, "Z");
    else {
        int oh = (int)(off / 60), om = (int)(off % 60);
        snprintf(zone, sizeof zone, "%s%02d:%02d",
                 off < 0 ? "-" : "+", oh < 0 ? -oh : oh,
                 om < 0 ? -om : om);
    }
    if (strchr(ds, 'T')) {
        char secs[24];
        if (se == (double)(long)se)
            snprintf(secs, sizeof secs, "%02d", (int)se);
        else {
            long ip = (long)se;
            double fr = se - ip;
            char raw[32];
            snprintf(raw, sizeof raw, "%.9f", fr);
            char* dot = strchr(raw, '.');
            char* frac = dot + 1;
            char* last = frac + strlen(frac) - 1;
            while (last > frac && *last == '0') *last-- = '\0';
            snprintf(secs, sizeof secs, "%02ld.%s", ip, frac);
        }
        snprintf(buf, cap, "%s%04lld-%02lld-%02lldT%02d:%02d:%s%s",
                 ny < 0 ? "-" : "", ny < 0 ? -ny : ny,
                 nm + 1, (long long)nd, h, mi, secs, zone);
    } else {
        snprintf(buf, cap, "%s%04lld-%02lld-%02lld%s",
                 ny < 0 ? "-" : "", ny < 0 ? -ny : ny,
                 nm + 1, (long long)nd, zone);
    }
    return 1;
}

/* xs:time as a NORMALIZING constructor: folds the 24:00:00
 * midnight form to 00:00:00 so every downstream comparison (eq,
 * switch cases, min/max) agrees with the spec. */
static struct leptris_xpath_result* fn_time_ctor(
        XPathContext* ctx, XPathASTNode** a, size_t n) {
    char* in = re_str_arg(ctx, a, 0);
    struct leptris_xpath_result* out =
        xpath_result_new(XPATH_RESULT_STRING);
    if (!out) { free(in); return NULL; }
    out->atomic_type = "xs:time";
    /* xs:time(xs:dateTime): take the time part (and its timezone) */
    char* base = in;
    if (in) {
        char* tp = strchr(in, 'T');
        if (tp) base = tp + 1;
    }
    if (base && base[0] == '2' && base[1] == '4' && base[2] == ':') {
        char* norm = (char*)malloc(strlen(base) + 3);
        if (norm) {
            snprintf(norm, strlen(base) + 3, "00%s", base + 2);
            out->value.string_value = norm;
        } else {
            out->value.string_value = leptris_strdup("");
        }
        free(in);
    } else {
        out->value.string_value = base ? leptris_strdup(base)
                                       : leptris_strdup("");
        free(in);
    }
    (void)n;
    return out;
}

ADJUST_TZ(adjust_dttz, 1)
ADJUST_TZ(adjust_dtetz, 2)
ADJUST_TZ(adjust_ttz, 3)

static const char* const k_month_names[] = {
    "January", "February", "March", "April", "May", "June", "July",
    "August", "September", "October", "November", "December"};
static const char* const k_day_names[] = {
    "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday",
    "Friday", "Saturday"};

/* format-date/time/dateTime picture subset (XPath 3.1 9.7):
 * [Y|M|D|d|H|h|m|s] with numeric presentation modifiers (width
 * from the modifier digits, e.g. 01 / 0001), [MNn]/[DNn] names,
 * [Z] timezone offset. Unknown markers pass through verbatim. */
#define FORMAT_DATE_FN(NAME, WHICH)                                  \
    static struct leptris_xpath_result* fn_##NAME(                   \
            XPathContext* ctx, XPathASTNode** a, size_t n) {         \
        char* in = re_str_arg(ctx, a, 0);                            \
        char* pic = re_str_arg(ctx, a, 1);                           \
        struct leptris_xpath_result* out =                            \
            xpath_result_new(XPATH_RESULT_STRING);                   \
        if (!out) { free(in); free(pic); return NULL; }              \
        out->value.string_value = leptris_strdup("");                \
        int y, mo, d, h, mi;                                          \
        double se;                                                    \
        long off;                                                     \
        int has_off;                                                  \
        if (!in || !pic || !h_dt_parse(in, &y, &mo, &d, &h, &mi,    \
                                       &se, &off, &has_off)) {       \
            free(in); free(pic); return out;                         \
        }                                                            \
        size_t rcap = strlen(pic) * 4 + 64;                             \
        char* res = (char*)calloc(rcap, 1);                            \
        size_t rl = 0;                                                 \
        for (const char* p = pic; *p;) {                               \
            int nw = 0;                                                \
            if (*p != '[') {                                           \
                nw = snprintf(res + rl, rcap - rl, "%c", *p);          \
                p++;                                                   \
            } else {                                                   \
                const char* close = strchr(p, ']');                    \
                if (!close) {                                          \
                    nw = snprintf(res + rl, rcap - rl, "%c", *p);      \
                    p++;                                               \
                } else {                                               \
                    char mark[16];                                     \
                    size_t ml = (size_t)(close - p - 1);               \
                    if (ml >= sizeof mark) ml = sizeof mark - 1;       \
                    memcpy(mark, p + 1, ml);                           \
                    mark[ml] = 0;                                      \
                    p = close + 1;                                     \
                    const char* mod = mark + 1;                        \
                    char letter = mark[0];                             \
                    int w = mod[0] ? (int)strlen(mod) : 1;             \
                    if (letter == 'Y') {                               \
                        nw = snprintf(res + rl, rcap - rl,             \
                                      "%0*d", w, y);                   \
                    } else if (letter == 'M' &&                        \
                               strstr(mark, "Nn")) {                   \
                        nw = snprintf(res + rl, rcap - rl, "%s",       \
                                      k_month_names[mo >= 1 &&         \
                                        mo <= 12 ? mo - 1 : 0]);       \
                    } else if (letter == 'M') {                        \
                        nw = snprintf(res + rl, rcap - rl,             \
                                      "%0*d", w, mo);                  \
                    } else if (letter == 'D' &&                        \
                               strstr(mark, "Nn")) {                   \
                        long dse = h_days_from_civil(y, mo, d);        \
                        int dow = (int)(((dse % 7) + 7 + 4) % 7);      \
                        nw = snprintf(res + rl, rcap - rl, "%s",       \
                                      k_day_names[dow]);               \
                    } else if (letter == 'D') {                        \
                        nw = snprintf(res + rl, rcap - rl,             \
                                      "%0*d", w, d);                   \
                    } else if (letter == 'H') {                        \
                        nw = snprintf(res + rl, rcap - rl,             \
                                      "%0*d", w, h);                   \
                    } else if (letter == 'h') {                        \
                        int hh = h % 12;                               \
                        if (hh == 0) hh = 12;                          \
                        nw = snprintf(res + rl, rcap - rl,             \
                                      "%0*d", w, hh);                  \
                    } else if (letter == 'm') {                        \
                        nw = snprintf(res + rl, rcap - rl,             \
                                      "%0*d", w, mi);                  \
                    } else if (letter == 's') {                        \
                        nw = snprintf(res + rl, rcap - rl,             \
                                      "%0*d", w, (int)se);             \
                    } else if (letter == 'Z') {                        \
                        char ob[8];                                    \
                        h_off_str(off, ob, sizeof ob);                 \
                        nw = snprintf(res + rl, rcap - rl, "%s", ob);  \
                    } else {                                           \
                        nw = snprintf(res + rl, rcap - rl,             \
                                      "[%s]", mark);                   \
                    }                                                  \
                }                                                      \
            }                                                          \
            if (nw > 0 && rl + (size_t)nw < rcap) rl += (size_t)nw;    \
            else if (rl + 1 < rcap) rl = rcap - 1;                     \
        }                                                              \
        res[rl] = 0;                                                   \
        free(out->value.string_value);                               \
        out->value.string_value = leptris_strdup(res);               \
        free(res);                                                   \
        free(in); free(pic);                                         \
        (void)n;                                                     \
        return out;                                                  \
    }

FORMAT_DATE_FN(format_dttz, 1)
FORMAT_DATE_FN(format_dtetz, 2)
FORMAT_DATE_FN(format_ttz, 3)

/* current-* : UTC wall clock, Saxon lexical forms. F&O stability: one
 * instant per evaluation (ctx-stamped). The injected clock
 * (leptris_xpath_eval_with_options) overrides the system clock and
 * supplies the implicit timezone offset. */
static long long h_ctx_clock(XPathContext* ctx, int* tz_min, int* has_tz) {
    *tz_min = 0;
    *has_tz = 1;   /* default: UTC, rendered "Z" */
    if (ctx && ctx->clock_injected) {
        if (ctx->clock_has_tz) *tz_min = ctx->clock_tz_min;
        return ctx->clock_sec;
    }
    if (ctx && ctx->now_cached) return (long long)ctx->now_sec;
    time_t now = time(NULL);
    if (ctx) {
        ctx->now_sec = (long)now;
        ctx->now_cached = 1;
    }
    return (long long)now;
}

static void h_tz_suffix(int tz_min, int has_tz, char* out, size_t cap) {
    if (!has_tz || tz_min == 0) {
        snprintf(out, cap, "Z");
        return;
    }
    int a = tz_min < 0 ? -tz_min : tz_min;
    snprintf(out, cap, "%c%02d:%02d", tz_min < 0 ? '-' : '+',
             a / 60, a % 60);
}

static struct leptris_xpath_result* h_current_value(XPathContext* ctx,
                                                    const char* form,
                                                    const char* atype) {
    struct leptris_xpath_result* out =
        xpath_result_new(XPATH_RESULT_STRING);
    if (!out) return NULL;
    int tz_min = 0, has_tz = 1;
    long long sec = h_ctx_clock(ctx, &tz_min, &has_tz);
    time_t local = (time_t)(sec + (long long)tz_min * 60);
    struct tm tmv;
#ifdef _WIN32
    gmtime_s(&tmv, &local);
#else
    gmtime_r(&local, &tmv);
#endif
    char buf[48];
    strftime(buf, sizeof buf, form, &tmv);
    size_t bl = strlen(buf);
    char suf[16];
    h_tz_suffix(tz_min, has_tz, suf, sizeof suf);
    snprintf(buf + bl, sizeof buf - bl, "%s", suf);
    out->value.string_value = leptris_strdup(buf);
    /* the F&O return type rides the result so relational comparisons
     * classify the value (the assertion-facet $value channel compares
     * against these temporally, #2154) */
    out->atomic_type = atype;
    return out;
}

static struct leptris_xpath_result* fn_current_dt(
        XPathContext* ctx, XPathASTNode** a, size_t n) {
    (void)a; (void)n;
    return h_current_value(ctx, "%Y-%m-%dT%H:%M:%S", "xs:dateTime");
}

static struct leptris_xpath_result* fn_current_date(
        XPathContext* ctx, XPathASTNode** a, size_t n) {
    (void)a; (void)n;
    return h_current_value(ctx, "%Y-%m-%d", "xs:date");
}

static struct leptris_xpath_result* fn_current_time(
        XPathContext* ctx, XPathASTNode** a, size_t n) {
    (void)a; (void)n;
    return h_current_value(ctx, "%H:%M:%S", "xs:time");
}

static struct leptris_xpath_result* fn_implicit_tz(
        XPathContext* ctx, XPathASTNode** a, size_t n) {
    struct leptris_xpath_result* out =
        xpath_result_new(XPATH_RESULT_STRING);
    if (!out) return NULL;
    int tz_min = 0;
    if (ctx && ctx->clock_injected && ctx->clock_has_tz)
        tz_min = ctx->clock_tz_min;
    char buf[32];
    if (tz_min == 0) {
        snprintf(buf, sizeof buf, "PT0S");
    } else {
        int am = tz_min < 0 ? -tz_min : tz_min;
        int hh = am / 60, mm = am % 60;
        char body[24];
        if (mm && hh)
            snprintf(body, sizeof body, "PT%dH%dM", hh, mm);
        else if (hh)
            snprintf(body, sizeof body, "PT%dH", hh);
        else
            snprintf(body, sizeof body, "PT%dM", mm);
        snprintf(buf, sizeof buf, "%s%s", tz_min < 0 ? "-" : "", body);
    }
    out->value.string_value = leptris_strdup(buf);
    (void)a; (void)n;
    return out;
}

/* ---- xs: atomic constructors (TODO.xslt-full/06; Saxon-HE 12.7
 * ground truth banked /tmp/probe9/g6.xsl) ---- value-level casts:
 * the numeric family converts through number() with xs:integer
 * truncating toward zero; xs:boolean follows the XPath boolean()
 * rules; xs:string/xs:anyURI take the string value (the same shape
 * as the date passthrough constructors above). */

static struct leptris_xpath_result* fn_xs_number_ctor(XPathContext* ctx,
        XPathASTNode** args, size_t n, int integer_only) {
    struct leptris_xpath_result* r = xpath_evaluate(ctx, args[0]);
    if (!r) return NULL;
    double d;
    if (r->type == XPATH_RESULT_STRING) {
        /* XSD lexical form (#739): leading/trailing whitespace is
         * allowed, the rest must convert whole — a silent NaN on
         * invalid input is the silent-wrong class. */
        const char* s = r->value.string_value ? r->value.string_value
                                              : "";
        while (isspace((unsigned char)*s)) s++;
        const char* e = s + strlen(s);
        while (e > s && isspace((unsigned char)e[-1])) e--;
        size_t len = (size_t)(e - s);
        int bad = (!len || len >= 120);
        char buf[120];
        if (!bad) {
            memcpy(buf, s, len);
            buf[len] = 0;
            if (integer_only) {
                const char* p = (buf[0] == '+' || buf[0] == '-')
                                    ? buf + 1 : buf;
                bad = !*p || strspn(p, "0123456789") != strlen(p);
            } else {
                char* endp = NULL;
                d = strtod(buf, &endp);
                bad = !endp || *endp;
            }
        }
        if (bad) {
            snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                     "Invalid lexical form for xs:%s",
                     integer_only ? "integer" : "double");
            leptris_xpath_result_free(r);
            return NULL;
        }
        if (integer_only) {
            /* int64 fidelity: keep the exact lexical value — a
             * double roundtrip collapses 999999999999999999 to
             * 1e+18. Out-of-range lexicals demote to double. */
            errno = 0;
            char* endp = NULL;
            long long iv = strtoll(buf, &endp, 10);
            if (!errno && endp && !*endp) {
                leptris_xpath_result_free(r);
                struct leptris_xpath_result* out =
                    xpath_result_new(XPATH_RESULT_NUMBER);
                if (!out) return NULL;
                out->value.number_value = (double)iv;
                out->is_int = 1;
                out->int_value = iv;
                (void)n;
                return out;
            }
            d = strtod(buf, NULL);
        }
    } else {
        d = leptris_xpath_result_number(r);
        if (integer_only) {
            d = (d < 0) ? ceil(d) : floor(d);
            if (d >= -9.2233720368547758e18 &&
                d <= 9.2233720368547758e18 && d == (double)(long long)d) {
                long long iv = (long long)d;
                leptris_xpath_result_free(r);
                struct leptris_xpath_result* out =
                    xpath_result_new(XPATH_RESULT_NUMBER);
                if (!out) return NULL;
                out->value.number_value = d;
                out->is_int = 1;
                out->int_value = iv;
                (void)n;
                return out;
            }
        }
    }
    leptris_xpath_result_free(r);
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_NUMBER);
    if (!out) return NULL;
    out->value.number_value = d;
    (void)n;
    return out;
}

static struct leptris_xpath_result* fn_xs_integer(XPathContext* ctx,
        XPathASTNode** a, size_t n) {
    return fn_xs_number_ctor(ctx, a, n, 1);
}
static struct leptris_xpath_result* fn_xs_double(XPathContext* ctx,
        XPathASTNode** a, size_t n) {
    struct leptris_xpath_result* r = fn_xs_number_ctor(ctx, a, n, 0);
    if (r) r->atomic_type = "xs:double";
    return r;
}

static struct leptris_xpath_result* fn_xs_float(XPathContext* ctx,
        XPathASTNode** a, size_t n) {
    struct leptris_xpath_result* r = fn_xs_number_ctor(ctx, a, n, 0);
    if (r) {
        /* xs:float keeps float32 precision: the value is the float
         * nearest the lexical form, widened for the double carrier
         * (deep-equal's widening compare is then exact). */
        r->value.number_value = (double)((float)r->value.number_value);
        r->atomic_type = "xs:float";
    }
    return r;
}

static struct leptris_xpath_result* fn_xs_date_t(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    struct leptris_xpath_result* out = fn_passthrough_ctor(ctx, args, n);
    if (out && out->value.string_value) {
        /* xs:date(xs:dateTime): keep the date part and timezone */
        char* t = strchr(out->value.string_value, 'T');
        if (t) {
            size_t dl = (size_t)(t - out->value.string_value);
            const char* rest = t + 1;
            const char* zone = "";
            size_t zl = 0;
            size_t rl = strlen(rest);
            if (rl >= 1 && rest[rl - 1] == 'Z') {
                zone = rest + rl - 1;
                zl = 1;
            } else if (rl >= 6) {
                const char* p = rest + rl - 6;
                if ((p[0] == '+' || p[0] == '-') && p[3] == ':') {
                    zone = p;
                    zl = 6;
                }
            }
            char* nv = (char*)malloc(dl + zl + 1);
            if (nv) {
                memcpy(nv, out->value.string_value, dl);
                memcpy(nv + dl, zone, zl);
                nv[dl + zl] = 0;
                free(out->value.string_value);
                out->value.string_value = nv;
            }
        }
        out->atomic_type = "xs:date";
    }
    return out;
}

static struct leptris_xpath_result* fn_xs_datetime_t(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    struct leptris_xpath_result* out = fn_passthrough_ctor(ctx, args, n);
    if (out) out->atomic_type = "xs:dateTime";
    return out;
}

static struct leptris_xpath_result* fn_xs_datetimestamp_t(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    struct leptris_xpath_result* out = fn_passthrough_ctor(ctx, args, n);
    if (out) out->atomic_type = "xs:dateTimeStamp";
    return out;
}

/* ---- integer-subtype constructors (QT3 fn/concat): the same
 * int64 fidelity as xs:integer, each with its type bounds.
 * xs:unsignedLong is int64-backed — literals beyond LLONG_MAX
 * are out of range (documented boundary). ---- */
static struct leptris_xpath_result* xs_int_bound(
        XPathContext* ctx, XPathASTNode** args, size_t n,
        long long lo, long long hi, const char* tname) {
    struct leptris_xpath_result* r = xpath_evaluate(ctx, args[0]);
    if (!r) return NULL;
    long long iv = 0;
    int have = 0;
    if (r->type == XPATH_RESULT_STRING) {
        const char* s = r->value.string_value ? r->value.string_value
                                              : "";
        while (isspace((unsigned char)*s)) s++;
        const char* e = s + strlen(s);
        while (e > s && isspace((unsigned char)e[-1])) e--;
        const char* p = (s < e && (*s == '+' || *s == '-')) ? s + 1 : s;
        if (e > p && strspn(p, "0123456789") == (size_t)(e - p) &&
            (size_t)(e - s) < 40) {
            char buf[40];
            memcpy(buf, s, (size_t)(e - s));
            buf[e - s] = 0;
            errno = 0;
            char* endp = NULL;
            iv = strtoll(buf, &endp, 10);
            have = !errno && endp && !*endp;
        }
        if (!have) {
            snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                     "Invalid lexical form for %s", tname);
            leptris_xpath_result_free(r);
            return NULL;
        }
    } else {
        double d = leptris_xpath_result_number(r);
        d = (d < 0) ? ceil(d) : floor(d);
        if (d >= -9.2233720368547758e18 &&
            d <= 9.2233720368547758e18 && d == (double)(long long)d) {
            iv = (long long)d;
            have = 1;
        } else {
            snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                     "Value out of range for %s", tname);
            leptris_xpath_result_free(r);
            return NULL;
        }
    }
    leptris_xpath_result_free(r);
    if (iv < lo || iv > hi) {
        snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                 "Value out of range for %s", tname);
        return NULL;
    }
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_NUMBER);
    if (!out) return NULL;
    out->value.number_value = (double)iv;
    out->is_int = 1;
    out->int_value = iv;
    out->atomic_type = tname;
    (void)n;
    return out;
}

#define XS_INT_SUB(FN, LO, HI, TNAME)                                   \
    static struct leptris_xpath_result* FN(                             \
            XPathContext* ctx, XPathASTNode** a, size_t n) {            \
        return xs_int_bound(ctx, a, n, LO, HI, TNAME);                  \
    }

XS_INT_SUB(fn_xs_byte, -128, 127, "xs:byte")
XS_INT_SUB(fn_xs_ubyte, 0, 255, "xs:unsignedByte")
XS_INT_SUB(fn_xs_uint, 0, 4294967295LL, "xs:unsignedInt")
XS_INT_SUB(fn_xs_int, -2147483647LL - 1, 2147483647LL, "xs:int")
XS_INT_SUB(fn_xs_long, LLONG_MIN, LLONG_MAX, "xs:long")
XS_INT_SUB(fn_xs_short, -32768, 32767, "xs:short")
XS_INT_SUB(fn_xs_ushort, 0, 65535, "xs:unsignedShort")
XS_INT_SUB(fn_xs_ulong, 0, LLONG_MAX, "xs:unsignedLong")
XS_INT_SUB(fn_xs_negint, LLONG_MIN, -1, "xs:negativeInteger")
XS_INT_SUB(fn_xs_posint, 1, LLONG_MAX, "xs:positiveInteger")
XS_INT_SUB(fn_xs_nonpos, LLONG_MIN, 0, "xs:nonPositiveInteger")
XS_INT_SUB(fn_xs_nonneg, 0, LLONG_MAX, "xs:nonNegativeInteger")

/* xs:decimal: an all-integer lexical keeps int64 fidelity
 * (QT3 fn/concatdec2args); fractions ride the double ctor. */
/* Canonical xs:decimal lexical (XSD canonical mapping): sign only
 * when negative-nonzero, no leading int zeros, no trailing
 * fraction zeros, integral values carry no point ("5.0" -> "5",
 * "-0.0" -> "0", ".5" -> "0.5"). NULL when s is not an xs:decimal
 * lexical (no exponent allowed). The double carrier cannot hold 30
 * significant digits, so eq-based functions key on this form. */
static char* decimal_canonical(const char* s, size_t len) {
    if (!len || len > 120) return NULL;
    size_t i = 0;
    int neg = 0;
    if (s[0] == '+' || s[0] == '-') {
        neg = s[0] == '-';
        i = 1;
    }
    size_t int_start = i, int_end = i;
    while (int_end < len && isdigit((unsigned char)s[int_end]))
        int_end++;
    size_t frac_start = int_end, frac_end = int_end;
    if (int_end < len && s[int_end] == '.') {
        frac_start = int_end + 1;
        frac_end = frac_start;
        while (frac_end < len && isdigit((unsigned char)s[frac_end]))
            frac_end++;
    }
    if (frac_end != len) return NULL;
    if (int_end == int_start && frac_end == frac_start) return NULL;
    while (int_start < int_end && s[int_start] == '0') int_start++;
    while (frac_end > frac_start && s[frac_end - 1] == '0') frac_end--;
    int nonzero = int_start < int_end;
    for (size_t k = frac_start; !nonzero && k < frac_end; k++)
        if (s[k] != '0') nonzero = 1;
    char* out = (char*)malloc(len + 4);
    if (!out) return NULL;
    size_t w = 0;
    if (neg && nonzero) out[w++] = '-';
    if (int_start == int_end && frac_end > frac_start) out[w++] = '0';
    if (int_start < int_end) {
        memcpy(out + w, s + int_start, int_end - int_start);
        w += int_end - int_start;
    }
    if (frac_end > frac_start) {
        out[w++] = '.';
        memcpy(out + w, s + frac_start, frac_end - frac_start);
        w += frac_end - frac_start;
    }
    if (!w) out[w++] = '0';
    out[w] = 0;
    return out;
}

/* Public alias for the canonical decimal lexical (#2612 slice 30:
 * evaluator scalar carriers keep xs:decimal precision but spell the
 * canonical lexical, dropping -0 / trailing zeros). */
char* xpath_decimal_canonical(const char* s, size_t len) {
    return decimal_canonical(s, len);
}

static struct leptris_xpath_result* fn_xs_decimal_impl(XPathContext* ctx,
        XPathASTNode** a, size_t n) {
    struct leptris_xpath_result* r = xpath_evaluate(ctx, a[0]);
    if (!r) return NULL;
    char* lex = NULL;
    if (r->type == XPATH_RESULT_STRING) {
        const char* s = r->value.string_value ? r->value.string_value
                                              : "";
        while (isspace((unsigned char)*s)) s++;
        const char* e = s + strlen(s);
        while (e > s && isspace((unsigned char)e[-1])) e--;
        const char* p = (s < e && (*s == '+' || *s == '-')) ? s + 1 : s;
        int all_digits = e > p &&
                         strspn(p, "0123456789") == (size_t)(e - p);
        lex = decimal_canonical(s, (size_t)(e - s));
        leptris_xpath_result_free(r);
        if (all_digits) {
            free(lex);
            return xs_int_bound(ctx, a, n, LLONG_MIN, LLONG_MAX,
                                "xs:decimal");
        }
    } else {
        leptris_xpath_result_free(r);
    }
    struct leptris_xpath_result* out = fn_xs_number_ctor(ctx, a, n, 0);
    if (out && lex) {
        out->decimal_lex = lex;
    } else {
        free(lex);
    }
    return out;
}

static struct leptris_xpath_result* fn_xs_decimal(XPathContext* ctx,
        XPathASTNode** a, size_t n) {
    struct leptris_xpath_result* r = fn_xs_decimal_impl(ctx, a, n);
    if (r) r->atomic_type = "xs:decimal";
    return r;
}

static struct leptris_xpath_result* fn_xs_boolean(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    struct leptris_xpath_result* r = xpath_evaluate(ctx, args[0]);
    if (!r) return NULL;
    int b = 0;
    if (r->type == XPATH_RESULT_NODESET) {
        XPathNodeSet* ns = r->value.nodeset_value;
        int handled = 0;
        /* A single synthetic typed carrier casts by its VALUE: the
         * \x03B boolean mark (t/f), the numeric marks (0/NaN ->
         * false), and \x03U untypedAtomic lexicals — predicate
         * contexts like (true(), false(), true())[xs:boolean(.)]
         * (internalcontextitem-7/8/16/17) present each item as one
         * carrier node. */
        if (ns && ns->count == 1 && ns->nodes[0] &&
            (int)XPATH_NODE_TYPE(ns->nodes[0]) == (int)LEPTRIS_NODE_TEXT) {
            const char* c = ((XPathTextNode*)ns->nodes[0])->content;
            if (c && c[0] == '\x03' && c[1] == 'B') {
                b = (c[2] == 't' || c[2] == 'T' || c[2] == '1');
                handled = 1;
            } else if (c && c[0] == '\x03' &&
                       (c[1] == 'N' || c[1] == 'D' || c[1] == 'O' ||
                        (c[1] == 'F' && c[2] != 'R' &&
                         !(c[2] == 'N' && c[3] == '\x02')))) {
                const char* t = c + 2;
                if (*t == '\x02') t++;
                double d = strtod(t, NULL);
                b = (d == d) && d != 0;
                handled = 1;
            }
        }
        if (!handled) b = ns && ns->count > 0;
    }
    else if (r->type == XPATH_RESULT_STRING) {
        /* XSD lexical mapping (#739): only true/1/false/0 (with
         * optional whitespace) cast from a string. */
        const char* s = r->value.string_value ? r->value.string_value
                                              : "";
        while (isspace((unsigned char)*s)) s++;
        const char* e = s + strlen(s);
        while (e > s && isspace((unsigned char)e[-1])) e--;
        size_t len = (size_t)(e - s);
        if ((len == 4 && strncmp(s, "true", 4) == 0) ||
            (len == 1 && *s == '1'))
            b = 1;
        else if ((len == 5 && strncmp(s, "false", 5) == 0) ||
                 (len == 1 && *s == '0'))
            b = 0;
        else {
            snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                     "Cannot cast '%s' to xs:boolean",
                     r->value.string_value);
            leptris_xpath_result_free(r);
            return NULL;
        }
    }
    else if (r->type == XPATH_RESULT_BOOLEAN)
        b = r->value.boolean_value;
    else {
        double d = r->value.number_value;
        b = (d == d) && d != 0;   /* NaN casts to false */
    }
    leptris_xpath_result_free(r);
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_BOOLEAN);
    if (out) out->value.boolean_value = b;
    (void)n;
    return out;
}

/* ---- maps (TODO.xslt-full/08, first slice) ----
 * Value-level: a map is ONE synthetic text node whose content is
 * "\x03MAP" + per entry "\x02"key"\x01"value (insertion order) —
 * the XPATH_OP_MAP_CONSTRUCTOR encoding. Accessors decode here. */

extern XPathTextNode* xpath_synth_text(const char* content, size_t len);

/* Entry list + shared encoder — the ONE representation authority
 * for value-level maps (constructor, xsl:map, and the map:*
 * combiners all go through it). */
typedef struct {
    char** k;
    char** v;
    size_t n, cap;
} MapEntries;

static void map_entries_push(MapEntries* e, const char* k, size_t kn,
                             const char* v, size_t vn) {
    if (e->n == e->cap) {
        e->cap = e->cap ? e->cap * 2 : 8;
        e->k = (char**)realloc(e->k, e->cap * sizeof(char*));
        e->v = (char**)realloc(e->v, e->cap * sizeof(char*));
        if (!e->k || !e->v) { e->n = 0; e->cap = 0; return; }
    }
    e->k[e->n] = LEPTRIS_ALLOC_N(char, kn + 1);
    e->v[e->n] = LEPTRIS_ALLOC_N(char, vn + 1);
    if (!e->k[e->n] || !e->v[e->n]) return;
    if (kn) memcpy(e->k[e->n], k, kn);
    e->k[e->n][kn] = '\0';
    if (vn) memcpy(e->v[e->n], v, vn);
    e->v[e->n][vn] = '\0';
    e->n++;
}

static void map_entries_free(MapEntries* e) {
    for (size_t i = 0; i < e->n; i++) {
        if (e->k) free(e->k[i]);
        if (e->v) free(e->v[i]);
    }
    free(e->k);
    free(e->v);
    e->k = e->v = NULL;
    e->n = e->cap = 0;
}

/* Decode ONE map node's content (after the "\x03MAP" marker). */
static void map_entries_decode(MapEntries* e, const char* p) {
    while (p && *p == '\x02') {
        const char* ke = strchr(p + 1, '\x01');
        if (!ke) break;
        const char* ve = ke + 1;
        const char* en = ve;
        while (*en && *en != '\x02') en++;
        map_entries_push(e, p + 1, (size_t)(ke - (p + 1)),
                         ve, (size_t)(en - ve));
        p = en;
    }
}

/* Content pointer of a SYNTHETIC XPath text node (node type
 * LEPTRIS_NODE_TEXT, value 8), or NULL for every other node kind.
 * A nodeset member can be a REAL DOM node (element/comment/PI/text/
 * attribute) or a synthetic attribute/namespace node whose struct
 * layout is NOT an XPathTextNode: casting it blind and reading
 * ->content yields a garbage pointer and segfaults (the
 * serialize(comment {" hi "}, map {"method": "json"}) crash). Every
 * aggregate-carrier reader classifies with the shared node-type tag
 * first. */
static const char* xpath_synth_content(void* nd) {
    if (!nd || (int)XPATH_NODE_TYPE(nd) != (int)LEPTRIS_NODE_TEXT)
        return NULL;
    return ((XPathTextNode*)nd)->content;
}

/* Evaluate argument i into entries: a single map node, or a
 * sequence of map nodes (map:merge input). Returns 1 on success and 0
 * when the argument evaluation itself failed (the caller propagates
 * the error rather than masking it as an empty map). */
static int map_entries_arg(XPathContext* ctx, XPathASTNode** args,
                           size_t i, MapEntries* e) {
    struct leptris_xpath_result* r = xpath_evaluate(ctx, args[i]);
    if (!r) return 0;
    if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value) {
        for (size_t i = 0; i < r->value.nodeset_value->count; i++) {
            const char* c = xpath_synth_content(
                r->value.nodeset_value->nodes[i]);
            if (c && xpath_carrier_is_agg(c))
                map_entries_decode(e, c + 4);
        }
    }
    leptris_xpath_result_free(r);
    return 1;
}

/* Encode entries into the aggregate representation string (\x03MAP for
 * maps, \x03LST for arrays + per entry "\x02"key"\x01"value).
 * Returns malloc'd content. */
static char* xpath_agg_encode(const MapEntries* e, int is_array) {
    size_t cap = 32, len = 4;
    char* buf = (char*)malloc(cap);
    if (!buf) return NULL;
    memcpy(buf, is_array ? "\x03LST" : "\x03MAP", 4);
    for (size_t i = 0; i < e->n; i++) {
        size_t kn = strlen(e->k[i]), vn = strlen(e->v[i]);
        while (len + kn + vn + 3 > cap) {
            cap *= 2;
            char* nb = (char*)realloc(buf, cap);
            if (!nb) { free(buf); return NULL; }
            buf = nb;
        }
        buf[len++] = '\x02';
        if (kn) { memcpy(buf + len, e->k[i], kn); len += kn; }
        buf[len++] = '\x01';
        if (vn) { memcpy(buf + len, e->v[i], vn); len += vn; }
    }
    buf[len] = '\0';
    return buf;
}

char* xpath_map_encode(const MapEntries* e) {
    return xpath_agg_encode(e, 0);
}

char* xpath_array_encode(const MapEntries* e) {
    return xpath_agg_encode(e, 1);
}

/* Encode entries into the aggregate VALUE (nodeset of one synthetic
 * text node). */
static struct leptris_xpath_result* xpath_agg_value(const MapEntries* e,
                                                    int is_array) {
    char* content = xpath_agg_encode(e, is_array);
    if (!content) return NULL;
    XPathNodeSet* out = xpath_nodeset_new();
    if (!out) { free(content); return NULL; }
    out->owns_synthetic_text = 1;
    out->is_sequence = 1;
    XPathTextNode* tn = xpath_synth_text(content, strlen(content));
    free(content);
    if (!tn) { xpath_nodeset_free(out); return NULL; }
    xpath_nodeset_add(out, tn);
    struct leptris_xpath_result* r = xpath_result_new(XPATH_RESULT_NODESET);
    if (!r) { xpath_nodeset_free(out); return NULL; }
    r->value.nodeset_value = out;
    return r;
}

/* Encode entries into the map VALUE (nodeset of one synthetic
 * text node) — the shape map:* results and xsl:map produce. */
struct leptris_xpath_result* xpath_map_value(const MapEntries* e) {
    return xpath_agg_value(e, 0);
}

/* Array VALUE (nodeset of one "\x03LST" carrier text node). */
static struct leptris_xpath_result* xpath_array_value(const MapEntries* e) {
    return xpath_agg_value(e, 1);
}

/* Incremental builder over the shared representation — the XSLT
 * exec's xsl:map seam (entries arrive one instruction at a time). */
void* xpath_map_builder_new(void) {
    MapEntries* e = (MapEntries*)calloc(1, sizeof(*e));
    return e;
}

void xpath_map_builder_add(void* b, const char* k, const char* v) {
    MapEntries* e = (MapEntries*)b;
    if (!e || !k) return;
    map_entries_push(e, k, strlen(k), v ? v : "", v ? strlen(v) : 0);
}

struct leptris_xpath_result* xpath_map_builder_finish(void* b) {
    MapEntries* e = (MapEntries*)b;
    if (!e) return NULL;
    struct leptris_xpath_result* r = xpath_map_value(e);
    map_entries_free(e);
    free(e);
    return r;
}

/* Array builder (#2612 slice 17): same incremental seam, "\x03LST"
 * carrier. Used by the array constructors, array:* combiners and
 * parse-json / xml-to-json arrays. */
void* xpath_array_builder_new(void) {
    return xpath_map_builder_new();
}

void xpath_array_builder_add(void* b, const char* k, const char* v) {
    xpath_map_builder_add(b, k, v);
}

struct leptris_xpath_result* xpath_array_builder_finish(void* b) {
    MapEntries* e = (MapEntries*)b;
    if (!e) return NULL;
    struct leptris_xpath_result* r = xpath_array_value(e);
    map_entries_free(e);
    free(e);
    return r;
}

/* ---- sequence-valued map entries (#2612 slice 13) ----
 * A map entry whose value is the empty sequence or a multi-item
 * sequence rides a "\x05"-prefixed marker: "\x05" alone for the empty
 * sequence, otherwise "\x05" followed by one framed item per member:
 * "\x0B" <index> "\x0C" <escaped item>.  The frame bytes (\x0B/\x0C)
 * are distinct from the outer map entry separators (\x02/\x01), so
 * the outer entry scan stops only at real entry boundaries; item
 * bytes escape \x02 -> \x1E, \x01 -> \x1F, \x0B -> \x1C,
 * \x0C -> \x1D.  Items keep their raw synthetic content (numeric
 * marks included); element members ride their markup.  Plain
 * single-item values are unchanged (no marker). */
static void map_seq_append_raw(char** buf, size_t* len, size_t* cap,
                               const char* s, size_t n) {
    while (*len + n + 1 > *cap) {
        size_t nc = *cap ? *cap * 2 : 32;
        while (nc < *len + n + 1) nc *= 2;
        char* nb = (char*)realloc(*buf, nc);
        if (!nb) return;
        *buf = nb;
        *cap = nc;
    }
    if (n) memcpy(*buf + *len, s, n);
    *len += n;
    (*buf)[*len] = '\0';
}

/* Nested map/array carrier escaping: byte-stuffing with ESC \x0E
 * (see xpath_carrier.h — bijective at any nesting depth). */
static void map_seq_append_escaped(char** buf, size_t* len, size_t* cap,
                                   const char* s, size_t n) {
    while (*len + 2 * n + 1 > *cap) {
        size_t nc = *cap ? *cap * 2 : 32;
        while (nc < *len + 2 * n + 1) nc *= 2;
        char* nb = (char*)realloc(*buf, nc);
        if (!nb) return;
        *buf = nb;
        *cap = nc;
    }
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (xpath_agg_is_special(c)) {
            (*buf)[(*len)++] = XPATH_AGG_ESC;
            (*buf)[(*len)++] = xpath_agg_esc_code(c);
        } else {
            (*buf)[(*len)++] = (char)c;
        }
    }
    (*buf)[*len] = '\0';
}

/* Sequence-item escaping: outer separators + the envelope frame.  The
 * escapes use \x1E/\x1F/\x1C/\x1D — never \x0E/\x0F, which the nested
 * map wrap un-escapes back to \x02/\x01. */
static void map_seq_append_item(char** buf, size_t* len, size_t* cap,
                                const char* s, size_t n) {
    while (*len + n + 1 > *cap) {
        size_t nc = *cap ? *cap * 2 : 32;
        while (nc < *len + n + 1) nc *= 2;
        char* nb = (char*)realloc(*buf, nc);
        if (!nb) return;
        *buf = nb;
        *cap = nc;
    }
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        (*buf)[(*len)++] = c == '\x02' ? '\x1E'
                         : c == '\x01' ? '\x1F'
                         : c == '\x0B' ? '\x1C'
                         : c == '\x0C' ? '\x1D' : c;
    }
    (*buf)[*len] = '\0';
}

static char* map_encode_empty_seq(void) {
    char* e = (char*)malloc(2);
    if (e) { e[0] = '\x05'; e[1] = '\0'; }
    return e;
}

/* Type name for a 2-byte atomic mark ("\x03N1999" etc.) stored inside
 * a map entry value (#2612 slice 25). Mirrors the sequence-carrier
 * marks (evaluator_types.c get_node_text / xp40_classify_atomic_raw). */
static const char* map_atom_type_for_mark(char m) {
    switch (m) {
        case 'N': return "xs:integer";
        case 'D': return "xs:decimal";
        case 'O': return "xs:double";
        case 'F': return "xs:float";
        case 'B': return "xs:boolean";
        case 'd': return "xs:dayTimeDuration";
        case 'T': return "xs:dateTime";
        case 'E': return "xs:date";
        case 't': return "xs:time";
        case 'Y': return "xs:gYear";
        case 'J': return "xs:gYearMonth";
        case 'K': return "xs:gMonthDay";
        case 'Q': return "xs:gDay";
        case 'H': return "xs:gMonth";
        case 'X': return "xs:hexBinary";
        case 'W': return "xs:base64Binary";
        case 'Z': return "xs:QName";
        case 'U': return "xs:untypedAtomic";
        default: return NULL;
    }
}

/* A stored map-entry value carrying an atomic mark: strip the 2-byte
 * mark and report its atomic type. Plain / carrier values return a
 * copy with *atype_out NULL. */
char* xpath_map_value_decode_atom(const char* raw, const char** atype_out) {
    if (atype_out) *atype_out = NULL;
    if (!raw) return leptris_strdup("");
    if (raw[0] != '\x03' || !raw[1]) return leptris_strdup(raw);
    if (xpath_carrier_is_agg(raw) || xpath_carrier_is_fn(raw) ||
        strncmp(raw, "\x03SEQ", 4) == 0 || raw[1] == 'P')
        return leptris_strdup(raw);
    /* bare empty-sequence marker, not an atom */
    if (raw[1] == 'E' && (raw[2] == '\0' || raw[2] == '\x01' ||
                          raw[2] == '\x02'))
        return leptris_strdup(raw);
    const char* t = map_atom_type_for_mark(raw[1]);
    if (!t) return leptris_strdup(raw);
    if (atype_out) *atype_out = t;
    /* Boolean values store the short "t"/"f" carrier payload; the
     * decoded lexical is always the canonical xs:boolean spelling. */
    if (raw[1] == 'B') {
        int truth = raw[2] == 't' || raw[2] == 'T' || raw[2] == '1';
        return leptris_strdup(truth ? "true" : "false");
    }
    return leptris_strdup(raw + 2);
}

/* Boolean value of a stored map-entry string: plain "true"/"false"
 * or the 2-byte \x03B mark (short "t"/"f", or the full words).
 * Returns 1 when recognized and stores 1/0 in *out, else 0. */
static int map_bool_raw(const char* raw, int* out) {
    if (!raw) return 0;
    const char* p = raw;
    int marked = 0;
    if (p[0] == '\x03' && p[1] == 'B') {
        p += 2;
        marked = 1;
    }
    if (strcmp(p, "true") == 0 || (marked && strcmp(p, "t") == 0)) {
        *out = 1;
        return 1;
    }
    if (strcmp(p, "false") == 0 || (marked && strcmp(p, "f") == 0)) {
        *out = 0;
        return 1;
    }
    return 0;
}

char* xpath_map_encode_value(struct leptris_xpath_result* vr) {
    if (!vr) return map_encode_empty_seq();
    if (vr->type == XPATH_RESULT_NODESET && vr->value.nodeset_value) {
        XPathNodeSet* ns = vr->value.nodeset_value;
        if (ns->count == 0) return map_encode_empty_seq();
        if (ns->count == 1) {
            void* nd = ns->nodes[0];
            int mt = nd ? (int)XPATH_NODE_TYPE(nd) : -1;
            if (mt == (int)LEPTRIS_NODE_TEXT) {
                const char* mc = ((XPathTextNode*)nd)->content;
                if (mc && (xpath_carrier_is_agg(mc) ||
                           xpath_carrier_is_fn(mc))) {
                    /* Nested map/array or function item: escaped
                     * carrier so the outer entry scan cannot stop
                     * inside it (a closure carrier embeds \x02/\x01
                     * separators); lookups un-escape on carrier wrap
                     * (#692, #2612 slice 23). */
                    char* buf = NULL;
                    size_t len = 0, cap = 0;
                    map_seq_append_escaped(&buf, &len, &cap, mc,
                                           strlen(mc));
                    return buf ? buf : leptris_strdup("");
                }
            } else if (mt == (int)LEPTRIS_NODE_TYPE_ELEMENT) {
                /* Element values ride their serialized markup (#181). */
                return ctor_member_markup(nd);
            }
        } else {
            char* buf = NULL;
            size_t len = 0, cap = 0;
            map_seq_append_raw(&buf, &len, &cap, "\x05", 1);
            for (size_t j = 0; buf && j < ns->count; j++) {
                void* nd = ns->nodes[j];
                int mt = nd ? (int)XPATH_NODE_TYPE(nd) : -1;
                char* owned = NULL;
                const char* it = "";
                if (mt == (int)LEPTRIS_NODE_TEXT) {
                    const char* c = ((XPathTextNode*)nd)->content;
                    it = c ? c : "";
                } else if (mt == (int)LEPTRIS_NODE_TYPE_ELEMENT) {
                    owned = ctor_member_markup(nd);
                    it = owned ? owned : "";
                } else {
                    owned = get_node_text(nd);
                    it = owned ? owned : "";
                }
                char idx[32];
                int il = snprintf(idx, sizeof(idx), "\x0B%zu\x0C", j + 1);
                map_seq_append_raw(&buf, &len, &cap, idx, (size_t)il);
                map_seq_append_item(&buf, &len, &cap, it, strlen(it));
                free(owned);
            }
            return buf ? buf : leptris_strdup("");
        }
    }
    /* Scalar decimals / doubles / floats keep their atomic type as a
     * 2-byte mark (#2612 slice 25): fn:build-dateTime's coercion rules
     * distinguish a double from a decimal (double is not coercible to
     * xs:integer; decimal relabels when integral), and the exact
     * decimal lexical survives beyond the double carrier. */
    if (vr->type == XPATH_RESULT_NUMBER) {
        const char* at = vr->atomic_type;
        char mark = 0;
        char* body = NULL;
        if (at && strcmp(at, "xs:double") == 0) {
            mark = 'O';
            body = xpath_number_to_string_xq_typed(
                vr->value.number_value, 0);
        } else if (at && strcmp(at, "xs:float") == 0) {
            mark = 'F';
            body = xpath_number_to_string_xq_typed(
                vr->value.number_value, 1);
        } else if (at && strcmp(at, "xs:decimal") == 0) {
            mark = 'D';
            if (vr->decimal_lex) {
                char* c = decimal_canonical(
                    vr->decimal_lex, strlen(vr->decimal_lex));
                body = c ? c : xpath_to_string(vr);
            } else {
                body = xpath_to_string(vr);
            }
        } else {
            /* Integer values keep the xs:integer type mark: a map
             * value read back by map:items / ? is an integer item
             * (map-build-006..009, map-items-015). Unlabeled numeric
             * literals take the same mark (integral strings). */
            mark = 'N';
            if (vr->is_int)
                body = xpath_int_to_string(vr->int_value);
            else
                body = xpath_to_string(vr);
        }
        if (mark && body) {
            size_t bl = strlen(body);
            char* out = (char*)malloc(bl + 3);
            if (!out) { free(body); return NULL; }
            out[0] = '\x03';
            out[1] = mark;
            memcpy(out + 2, body, bl + 1);
            free(body);
            return out;
        }
        free(body);
    }
    if (vr->type == XPATH_RESULT_BOOLEAN)
        return leptris_strdup(vr->value.boolean_value ? "\x03" "Bt"
                                                      : "\x03" "Bf");
    if (vr->type == XPATH_RESULT_STRING && vr->atomic_type &&
        strcmp(vr->atomic_type, "xs:QName") == 0) {
        /* QName map values keep their type as a dual carrier
         * "\x03Z<lexical>\x1A<canonical>" (the sequence/scalar carrier
         * form): map-to-element recognises the #fn:null nilled marker
         * and string consumers still see the lexical name. */
        const char* lex = vr->value.string_value ? vr->value.string_value
                                                  : "";
        const char* canon = vr->decimal_lex ? vr->decimal_lex : lex;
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
    return xpath_to_string(vr);
}

/* Array member value encoding: node-valued members keep their node
 * identity through a pointer carrier; all other values use the
 * shared map value encoding (sequences, nested carriers, atoms). */
char* xpath_array_encode_value(struct leptris_xpath_result* vr) {
    if (vr && vr->type == XPATH_RESULT_NODESET && vr->value.nodeset_value &&
        vr->value.nodeset_value->count == 1) {
        void* nd = vr->value.nodeset_value->nodes[0];
        int mt = nd ? (int)XPATH_NODE_TYPE(nd) : -1;
        if (mt == (int)LEPTRIS_NODE_TYPE_ELEMENT ||
            mt == (int)LEPTRIS_NODE_TYPE_COMMENT ||
            mt == (int)LEPTRIS_NODE_TYPE_PI ||
            mt == (int)LEPTRIS_NODE_TYPE_DOCUMENT) {
            char pc[24];
            snprintf(pc, sizeof(pc), "\x03P%016llx",
                     (unsigned long long)(uintptr_t)nd);
            return leptris_strdup(pc);
        }
    }
    return xpath_map_encode_value(vr);
}

/* Decode a "\x05"-marked sequence value: returns 1 and fills *items
 * (malloc'd unescaped item strings, positional order) / *n.  The
 * empty sequence is 1 with *n = 0.  Returns 0 when the value is not a
 * sequence-marked value. */
int xpath_map_seq_items(const char* raw, char*** items, size_t* n) {
    *items = NULL;
    *n = 0;
    if (!raw || raw[0] != '\x05') return 0;
    const char* p = raw + 1;
    char** arr = NULL;
    size_t cnt = 0, cap = 0;
    while (*p == '\x0B') {
        const char* ke = strchr(p + 1, '\x0C');
        if (!ke) break;
        const char* ve = ke + 1;
        const char* en = ve;
        while (*en && *en != '\x0B') en++;
        size_t vn = (size_t)(en - ve);
        char* sv = (char*)malloc(vn + 1);
        if (!sv) break;
        for (size_t i = 0; i < vn; i++) {
            char c = ve[i];
            sv[i] = c == '\x1E' ? '\x02'
                  : c == '\x1F' ? '\x01'
                  : c == '\x1C' ? '\x0B'
                  : c == '\x1D' ? '\x0C' : c;
        }
        sv[vn] = '\0';
        if (cnt == cap) {
            size_t nc = cap ? cap * 2 : 8;
            char** grown = (char**)realloc(arr, nc * sizeof(char*));
            if (!grown) { free(sv); break; }
            arr = grown;
            cap = nc;
        }
        arr[cnt++] = sv;
        p = en;
    }
    *items = arr;
    *n = cnt;
    return 1;
}

/* Build a sequence-valued NODESET result from a "\x05"-marked raw
 * value (owned synthetic text nodes in item order).  Returns NULL
 * when raw is not a sequence-marked value. */
struct leptris_xpath_result* xpath_map_decode_seq_value(const char* raw) {
    char** items = NULL;
    size_t n = 0;
    if (!xpath_map_seq_items(raw, &items, &n)) return NULL;
    XPathNodeSet* out = xpath_nodeset_new();
    if (!out) {
        for (size_t i = 0; i < n; i++) free(items[i]);
        free(items);
        return NULL;
    }
    out->owns_synthetic_text = 1;
    out->is_sequence = 1;
    for (size_t i = 0; i < n; i++) {
        XPathTextNode* tn = xpath_synth_text(items[i], strlen(items[i]));
        if (tn) xpath_nodeset_add(out, tn);
        free(items[i]);
    }
    free(items);
    struct leptris_xpath_result* r = xpath_result_new(XPATH_RESULT_NODESET);
    if (!r) {
        xpath_nodeset_free(out);
        return NULL;
    }
    r->value.nodeset_value = out;
    return r;
}

/* ---- FLWOR for member / key / value helpers (#2612 slice 17) ---- */

/* Decode an aggregate carrier's entries in stored order (maps are
 * key-sorted by the constructor; arrays positional). Returns 1 and
 * malloc'd key/value strings; the caller frees each string and the
 * two arrays. 0 when the carrier is not an aggregate. */
int xpath_agg_entries_raw(const char* carrier, char*** keys_out,
                          char*** vals_out, size_t* n_out) {
    *keys_out = NULL;
    *vals_out = NULL;
    *n_out = 0;
    if (!xpath_carrier_is_agg(carrier)) return 0;
    MapEntries e = {0};
    map_entries_decode(&e, carrier + 4);
    size_t n = e.n;
    char** ks = (char**)calloc(n ? n : 1, sizeof(char*));
    char** vs = (char**)calloc(n ? n : 1, sizeof(char*));
    if (!ks || !vs) {
        free(ks);
        free(vs);
        map_entries_free(&e);
        return 0;
    }
    for (size_t i = 0; i < n; i++) {
        ks[i] = leptris_strdup(e.k[i] ? e.k[i] : "");
        vs[i] = leptris_strdup(e.v[i] ? e.v[i] : "");
    }
    map_entries_free(&e);
    *keys_out = ks;
    *vals_out = vs;
    *n_out = n;
    return 1;
}

/* One synthetic-text item result carrying `raw` verbatim (marks and
 * carriers kept). */
struct leptris_xpath_result* xpath_text_item_result(const char* raw) {
    const char* r = raw ? raw : "";
    void* cn = xpath_carrier_node_of(r);
    if (cn) {
        XPathNodeSet* pns = xpath_nodeset_new();
        if (!pns) return NULL;
        pns->is_sequence = 1;
        xpath_nodeset_add(pns, (LeptrisNode*)cn);
        struct leptris_xpath_result* res =
            xpath_result_new(XPATH_RESULT_NODESET);
        if (!res) {
            xpath_nodeset_free(pns);
            return NULL;
        }
        res->value.nodeset_value = pns;
        return res;
    }
    XPathNodeSet* out = xpath_nodeset_new();
    if (!out) return NULL;
    out->owns_synthetic_text = 1;
    out->is_sequence = 1;
    char* content = leptris_strdup(r);
    if ((xpath_carrier_is_agg(r) || xpath_carrier_is_fn(r)) && content)
        xpath_agg_unescape_inplace(content);
    XPathTextNode* tn =
        content ? xpath_synth_text(content, strlen(content)) : NULL;
    free(content);
    if (!tn) {
        xpath_nodeset_free(out);
        return NULL;
    }
    xpath_nodeset_add(out, tn);
    struct leptris_xpath_result* res =
        xpath_result_new(XPATH_RESULT_NODESET);
    if (!res) {
        xpath_nodeset_free(out);
        return NULL;
    }
    res->value.nodeset_value = out;
    return res;
}

/* Turn one stored aggregate value (array member / map value) into an
 * item sequence result: a "\x05"-framed sequence decodes to its items;
 * a nested aggregate carrier (escaped) decodes to a carrier item;
 * anything else is one synthetic-text item carrying the raw lexical
 * (numeric marks kept). */
struct leptris_xpath_result* xpath_agg_value_result(const char* raw) {
    const char* r = raw ? raw : "";
    if (r[0] == '\x05') {
        struct leptris_xpath_result* seqr = xpath_map_decode_seq_value(r);
        if (seqr) return seqr;
        r = "";
    }
    return xpath_text_item_result(r);
}

/* Whether a 2-byte "\x03X" sequence mark prefixes a map key lexical
 * (the same mark set get_node_text strips; never a function carrier). */
static int map_key_marked(const char* s, size_t n) {
    if (n < 2 || s[0] != '\x03') return 0;
    char c = s[1];
    if (c == 'N' || c == 'D' || c == 'O' || c == 'B' || c == 'U') return 1;
    if (c == 'F')
        return !(n >= 4 && s[2] == 'N' && s[3] == '\x02') &&
               !(n >= 3 && (s[2] == 'R' || s[2] == 'P'));
    return c && strchr("ETtYJKQHXWZd", c) != NULL;
}

/* Exact numeric same-key comparison (#2612 slice 30): implemented
 * after the Fn40Num exact-decimal helpers (fn40_num_of_marked /
 * fn40_num_equal) further down this file. */
static int map_num_keys_equal(const char* ma, const char* pa, size_t pla,
                              const char* mb, const char* pb, size_t plb);

/* Decode one map key slice: mark is the 2-byte "\x03<mark>" family
 * byte, or 0 for the string class (plain, xs:string, xs:anyURI and
 * xs:untypedAtomic all share the string class under same-key
 * comparison). */
static void map_key_decode(const char* s, size_t n, char* mark,
                           const char** payload, size_t* plen) {
    *mark = 0;
    *payload = s ? s : "";
    *plen = n;
    if (n >= 2 && map_key_marked(s, n)) {
        char m = s[1];
        if (m == 'U') return;    /* untypedAtomic compares as string */
        *mark = m;
        *payload = s + 2;
        *plen = n - 2;
    }
}

/* Map key carrier spelling for a result value (#2612 slice 30):
 * typed atoms carry their 2-byte \x03<mark> prefix (numbers N/D/O/F,
 * boolean B, duration d, QName Z with the canonical expanded name,
 * hex/base64 X/W, calendar families); string-class atoms (xs:string,
 * xs:anyURI, xs:untypedAtomic, NCName and the other xs:string
 * derivatives, atomized nodes) stay plain. This keeps
 * xs:untypedAtomic("12") the string "12" — distinct from the integer
 * key 12 — while xs:float("3.0"), 3 and 3.0e0 all normalize to the
 * same numeric key. */
char* xpath_map_key_from_result(struct leptris_xpath_result* r) {
    if (!r) return leptris_strdup("");
    if (r->type == XPATH_RESULT_NODESET) {
        /* A variable-bound single synthetic item keeps its raw key
         * carrier (typed marks, QName canonical payload): `map{$v: …}`
         * with $v bound from a FLWOR for/member keeps the key's
         * atomic type (#2612 slice 30: map-merge-027, map-for-each-016). */
        if (r->value.nodeset_value && r->value.nodeset_value->count == 1) {
            void* nd = r->value.nodeset_value->nodes[0];
            if (nd && (int)XPATH_NODE_TYPE(nd) == (int)LEPTRIS_NODE_TEXT) {
                const char* mc = ((XPathTextNode*)nd)->content;
                if (mc && mc[0] == '\x03' && mc[1]) {
                    if (mc[1] == 'A') {
                        const char* sep = strchr(mc, '\x01');
                        return leptris_strdup(sep ? sep + 1 : "");
                    }
                    if (mc[1] == 'E' &&
                        (mc[2] == '\0' || mc[2] == '\x01' ||
                         mc[2] == '\x02'))
                        return leptris_strdup("");
                    if (!xpath_carrier_is_agg(mc) &&
                        !xpath_carrier_is_fn(mc) && mc[1] != 'P')
                        return leptris_strdup(mc);
                }
                if (mc && mc[0] != '\x03') return leptris_strdup(mc);
            }
            if (nd) return get_node_text(nd);
        }
        return leptris_xpath_result_string(r);
    }
    char mark = 0;
    if (r->type == XPATH_RESULT_NUMBER) {
        const char* at = r->atomic_type;
        mark = (at && strcmp(at, "xs:float") == 0)   ? 'F'
             : (at && strcmp(at, "xs:decimal") == 0) ? 'D'
             : (at && strcmp(at, "xs:double") == 0)  ? 'O' : 'N';
    } else if (r->type == XPATH_RESULT_BOOLEAN) {
        mark = 'B';
    } else if (r->type == XPATH_RESULT_STRING) {
        const char* at = r->atomic_type;
        if (at && strcmp(at, "xs:QName") == 0)
            mark = 'Z';
        else if (at && strcmp(at, "xs:string") != 0 &&
                 strcmp(at, "xs:anyURI") != 0 &&
                 strcmp(at, "xs:untypedAtomic") != 0)
            mark = xpath_atomic_mark_for_type(at);
    } else {
        /* function items / other non-atomics: no meaningful key */
        return leptris_strdup("");
    }
    char* body = NULL;
    if (r->type == XPATH_RESULT_NUMBER) {
        /* Exact decimal lexicals survive the double carrier
         * (1.0000000000100000000001 vs 1.00000000001). */
        body = r->decimal_lex ? leptris_strdup(r->decimal_lex)
                              : scalar_str(r);
    } else if (r->type == XPATH_RESULT_BOOLEAN) {
        body = leptris_strdup(r->value.boolean_value ? "t" : "f");
    } else if (mark == 'Z' && r->decimal_lex) {
        body = leptris_strdup(r->decimal_lex);
    } else {
        body = leptris_strdup(r->value.string_value
                                  ? r->value.string_value : "");
    }
    if (!body) return NULL;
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

static int map_hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* Decode xs:hexBinary lexical to bytes. */
static int map_hex_decode(const char* s, size_t n, unsigned char** out,
                          size_t* outn) {
    *out = NULL;
    *outn = 0;
    unsigned char* buf = (unsigned char*)malloc(n / 2 + 1);
    if (!buf) return 0;
    size_t k = 0;
    int hi = -1;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') continue;
        int v = map_hex_nibble(c);
        if (v < 0) { free(buf); return 0; }
        if (hi < 0) hi = v;
        else { buf[k++] = (unsigned char)((hi << 4) | v); hi = -1; }
    }
    if (hi >= 0) { free(buf); return 0; }
    *out = buf;
    *outn = k;
    return 1;
}

static int map_b64_val(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

/* Decode xs:base64Binary lexical to bytes (whitespace ignored). */
static int map_b64_decode(const char* s, size_t n, unsigned char** out,
                          size_t* outn) {
    *out = NULL;
    *outn = 0;
    unsigned char* buf = (unsigned char*)malloc(n * 3 / 4 + 4);
    if (!buf) return 0;
    size_t k = 0;
    int vals[4];
    size_t nv = 0;
    int pad = 0;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') continue;
        if (c == '=') {
            if (nv == 0) { free(buf); return 0; }
            vals[nv++] = 0;
            pad++;
        } else {
            int v = map_b64_val(c);
            if (v < 0) { free(buf); return 0; }
            if (pad) { free(buf); return 0; }
            if (nv < 4) vals[nv++] = v;
            else { free(buf); return 0; }
        }
        if (nv == 4) {
            buf[k++] = (unsigned char)((vals[0] << 2) | (vals[1] >> 4));
            if (pad < 2)
                buf[k++] = (unsigned char)(((vals[1] & 15) << 4) |
                                           (vals[2] >> 2));
            if (pad < 1)
                buf[k++] = (unsigned char)(((vals[2] & 3) << 6) | vals[3]);
            nv = 0;
            pad = 0;
        }
    }
    if (nv != 0) { free(buf); return 0; }
    *out = buf;
    *outn = k;
    return 1;
}

/* Binary same-key comparison: xs:hexBinary and xs:base64Binary compare
 * by octet value in XPath 4.0 (PR2168), so hexBinary("ff") matches
 * base64Binary("/w=="). */
static int map_bin_keys_equal(char ma, const char* a, size_t al,
                              char mb, const char* b, size_t bl) {
    unsigned char* ba = NULL;
    unsigned char* bb = NULL;
    size_t na = 0, nb = 0;
    int oka = ma == 'X' ? map_hex_decode(a, al, &ba, &na)
                        : map_b64_decode(a, al, &ba, &na);
    int okb = mb == 'X' ? map_hex_decode(b, bl, &bb, &nb)
                        : map_b64_decode(b, bl, &bb, &nb);
    int eq = oka && okb && na == nb &&
             (na == 0 || memcmp(ba, bb, na) == 0);
    free(ba);
    free(bb);
    return eq;
}

/* Public binary value-space helpers (functions.h): decode, octet
 * equality across the two binary families, and octet ordering. */
int xpath_binary_decode(int is_b64, const char* s, size_t n,
                        unsigned char** out, size_t* outn) {
    return is_b64 ? map_b64_decode(s, n, out, outn)
                  : map_hex_decode(s, n, out, outn);
}

int xpath_binary_lexical_equal(int b64_a, const char* a, int b64_b,
                               const char* b) {
    if (!a || !b) return 0;
    return map_bin_keys_equal(b64_a ? 'W' : 'X', a, strlen(a),
                              b64_b ? 'W' : 'X', b, strlen(b));
}

int xpath_binary_compare(int b64_a, const char* a, int b64_b,
                         const char* b) {
    if (!a || !b) return -2;
    unsigned char* ba = NULL;
    unsigned char* bb = NULL;
    size_t na = 0, nb = 0;
    int oka = xpath_binary_decode(b64_a, a, strlen(a), &ba, &na);
    int okb = xpath_binary_decode(b64_b, b, strlen(b), &bb, &nb);
    int cmp = -2;
    if (oka && okb) {
        size_t m = na < nb ? na : nb;
        int c = m ? memcmp(ba, bb, m) : 0;
        cmp = c ? (c < 0 ? -1 : 1) : (na < nb ? -1 : na > nb ? 1 : 0);
    }
    free(ba);
    free(bb);
    return cmp;
}

/* Canonical expanded-name slice of a QName key payload: a synthetic
 * QName carrier may embed "<lexical>\x1A<canonical>" (path-step
 * node-name()/distinct-values keep the original lexical for display
 * and the {uri}local expanded name for comparison); a stored QName
 * key is canonical-only. */
static const char* map_key_qname_canon(const char* p, size_t n,
                                       size_t* clen) {
    const char* sep = (const char*)memchr(p, '\x1A', n);
    if (sep) {
        *clen = n - (size_t)(sep + 1 - p);
        return sep + 1;
    }
    *clen = n;
    return p;
}

int xpath_map_key_equal(const char* a, size_t al, const char* b, size_t bl) {
    if (al == bl && memcmp(a, b, al) == 0) return 1;
    char ma = 0, mb = 0;
    const char* pa = NULL;
    const char* pb = NULL;
    size_t pla = 0, plb = 0;
    map_key_decode(a, al, &ma, &pa, &pla);
    map_key_decode(b, bl, &mb, &pb, &plb);
    if (!ma && !mb)
        return pla == plb && (pla == 0 || memcmp(pa, pb, pla) == 0);
    /* Numeric family: exact same-key comparison across xs:integer,
     * xs:decimal, xs:double and xs:float (NaN is equal to NaN as a
     * map key; a bare 1 differs from the string "1"). */
    int na_num = (ma == 'N' || ma == 'D' || ma == 'O' || ma == 'F');
    int nb_num = (mb == 'N' || mb == 'D' || mb == 'O' || mb == 'F');
    if (na_num && nb_num)
        return map_num_keys_equal(&ma, pa, pla, &mb, pb, plb);
    if (ma != mb) {
        /* binary family is comparable across its two lexical forms */
        if ((ma == 'X' || ma == 'W') && (mb == 'X' || mb == 'W'))
            return map_bin_keys_equal(ma, pa, pla, mb, pb, plb);
        return 0;
    }
    if (!ma) return pla == plb && memcmp(pa, pb, pla) == 0;
    if (ma == 'B') {
        /* boolean same-key: canonical true/false and short t/f (or
         * lexical 1/0) are the same key. */
        int va = pla > 0 && (pa[0] == 't' || pa[0] == 'T' || pa[0] == '1');
        int vb = plb > 0 && (pb[0] == 't' || pb[0] == 'T' || pb[0] == '1');
        return va == vb;
    }
    if (ma == 'X' || ma == 'W')
        return map_bin_keys_equal(ma, pa, pla, mb, pb, plb);
    if (ma == 'Z') {
        size_t ca = 0, cb = 0;
        const char* qa = map_key_qname_canon(pa, pla, &ca);
        const char* qb = map_key_qname_canon(pb, plb, &cb);
        return ca == cb && (ca == 0 || memcmp(qa, qb, ca) == 0);
    }
    if (ma == 'd') {
        /* duration family value space: P1Y and P12M are the same key.
         * dur_ms_parse needs NUL-terminated lexicals: the key slices
         * point into the entry carrier, so copy them out first. */
        char* da = (char*)malloc(pla + 1);
        char* db = (char*)malloc(plb + 1);
        int eq = 0;
        if (da && db) {
            if (pla) memcpy(da, pa, pla);
            da[pla] = '\0';
            if (plb) memcpy(db, pb, plb);
            db[plb] = '\0';
            double m1, s1, m2, s2;
            if (dur_ms_parse(da, &m1, &s1) &&
                dur_ms_parse(db, &m2, &s2))
                eq = (m1 == m2 && s1 == s2);
            else
                eq = pla == plb && memcmp(pa, pb, pla) == 0;
        }
        free(da);
        free(db);
        return eq;
    }
    /* QName (canonical {uri}local lexicals), calendar families: equal
     * spellings. */
    return pla == plb && (pla == 0 || memcmp(pa, pb, pla) == 0);
}

/* Marked key lexical from a scalar result: numeric results carry the
 * 2-byte atomic type mark, booleans \x03B, strings plain. */
static char* map_scalar_key(struct leptris_xpath_result* r) {
    if (!r) return leptris_strdup("");
    if (r->type == XPATH_RESULT_NUMBER) {
        char* sc = r->is_int
                       ? xpath_int_to_string(r->int_value)
                       : xpath_number_to_string_xq(r->value.number_value);
        if (!sc) sc = leptris_strdup("");
        size_t sl = strlen(sc);
        char* m = (char*)malloc(sl + 3);
        if (!m) { free(sc); return NULL; }
        m[0] = '\x03';
        m[1] = (r->atomic_type && strcmp(r->atomic_type, "xs:float") == 0)
                   ? 'F'
               : (r->atomic_type && strcmp(r->atomic_type, "xs:decimal") == 0)
                   ? 'D'
               : (r->atomic_type && strcmp(r->atomic_type, "xs:double") == 0)
                   ? 'O' : 'N';
        memcpy(m + 2, sc, sl + 1);
        free(sc);
        return m;
    }
    if (r->type == XPATH_RESULT_BOOLEAN)
        return leptris_strdup(r->value.boolean_value ? "\x03" "Bt"
                                                     : "\x03" "Bf");
    if (r->type == XPATH_RESULT_STRING)
        return leptris_strdup(r->value.string_value
                                  ? r->value.string_value : "");
    return leptris_strdup("");
}

/* Decode a stored map entry value (raw carrier content, or NULL) into
 * a result: sequence-valued entries ("\x05"-framed) expand to their
 * items, nested aggregate / function-item carriers unescape and return
 * as a carrier nodeset member, plain values decode their atomic mark
 * into a STRING result with atomic_type. Takes ownership of val. */
static struct leptris_xpath_result* map_value_to_result(char* val) {
    if (!val) val = leptris_strdup("");
    if (val && val[0] == '\x05') {
        struct leptris_xpath_result* seqr = xpath_map_decode_seq_value(val);
        free(val);
        if (seqr) return seqr;
        val = leptris_strdup("");
    }
    if (val && val[0] == '\x03' && val[1] == 'P') {
        void* cn = xpath_carrier_node_of(val);
        if (cn) {
            free(val);
            XPathNodeSet* pns = xpath_nodeset_new();
            if (pns) {
                pns->is_sequence = 1;
                xpath_nodeset_add(pns, (LeptrisNode*)cn);
                struct leptris_xpath_result* pr =
                    xpath_result_new(XPATH_RESULT_NODESET);
                if (pr) {
                    pr->value.nodeset_value = pns;
                    return pr;
                }
                xpath_nodeset_free(pns);
            }
            return NULL;
        }
    }
    if (val && (xpath_carrier_is_agg(val) || xpath_carrier_is_fn(val))) {
        xpath_agg_unescape_inplace(val);
        XPathNodeSet* ns = xpath_nodeset_new();
        if (ns) {
            ns->owns_synthetic_text = 1;
            ns->is_sequence = 1;
            XPathTextNode* tn = xpath_synth_text(val, strlen(val));
            free(val);
            val = NULL;
            if (tn) {
                xpath_nodeset_add(ns, tn);
                struct leptris_xpath_result* rr =
                    xpath_result_new(XPATH_RESULT_NODESET);
                if (rr) {
                    rr->value.nodeset_value = ns;
                    return rr;
                }
            }
            xpath_nodeset_free(ns);
        } else {
            free(val);
            val = NULL;
        }
    }
    const char* atype = NULL;
    if (val) {
        char* clean = xpath_map_value_decode_atom(val, &atype);
        if (clean) {
            free(val);
            val = clean;
        }
    }
    struct leptris_xpath_result* out =
        xpath_result_new(XPATH_RESULT_STRING);
    if (out) {
        out->value.string_value = val ? val : leptris_strdup("");
        out->atomic_type = atype;
    } else {
        free(val);
    }
    return out;
}

/* Evaluate a `$map` argument: must be exactly one map item (F&O
 * map:get/contains/put/entry/remove signature `map(*)`). Returns a
 * malloc'd copy of the carrier content and 1 on success; on failure
 * sets XPTY0004 (or leaves the propagated evaluation error) and
 * returns 0. */
static int map_arg_content(XPathContext* ctx, XPathASTNode** args, size_t i,
                           char** content_out) {
    *content_out = NULL;
    struct leptris_xpath_result* r = xpath_evaluate(ctx, args[i]);
    if (!r) return 0;
    const char* content = NULL;
    if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value &&
        r->value.nodeset_value->count == 1) {
        content = xpath_synth_content(r->value.nodeset_value->nodes[0]);
    }
    if (!content || !xpath_carrier_is_map(content)) {
        snprintf(ctx->error_code, sizeof(ctx->error_code), "XPTY0004");
        snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                 "map argument must be a single map");
        leptris_xpath_result_free(r);
        return 0;
    }
    *content_out = leptris_strdup(content);
    leptris_xpath_result_free(r);
    return *content_out != NULL;
}

/* Evaluate a map key argument: must be a single atomic item (a node
 * atomizes to its string value). Returns the typed key carrier
 * spelling (#2612 slice 30); on failure sets XPTY0004 (or propagates
 * the evaluation error) and returns NULL. */
static char* map_key_arg_content(XPathContext* ctx, XPathASTNode** args,
                                 size_t i) {
    struct leptris_xpath_result* kr = xpath_evaluate(ctx, args[i]);
    if (!kr) return NULL;
    char* key = NULL;
    int ok = 1;
    if (kr->type == XPATH_RESULT_NODESET) {
        XPathNodeSet* ns = kr->value.nodeset_value;
        if (!ns || ns->count != 1) {
            ok = 0;
        } else {
            void* nd = ns->nodes[0];
            const char* mc = xpath_synth_content(nd);
            if (mc && (xpath_carrier_is_agg(mc) || xpath_carrier_is_fn(mc)))
                ok = 0;
            else if (mc)
                /* Synthetic text members already carry their typed key
                 * mark (or stay plain for the string class). */
                key = leptris_strdup(mc);
            else
                key = get_node_text(nd);   /* untyped node string value */
        }
    } else {
        key = xpath_map_key_from_result(kr);
        if (!key) ok = 0;
    }
    if (!ok) {
        snprintf(ctx->error_code, sizeof(ctx->error_code), "XPTY0004");
        snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                 "map key must be a single atomic item");
    }
    leptris_xpath_result_free(kr);
    return ok ? key : NULL;
}

static struct leptris_xpath_result* map_empty_result(XPathContext* ctx) {
    XPathNodeSet* ens = xpath_nodeset_new_ctx(ctx);
    struct leptris_xpath_result* er =
        xpath_result_new_ctx(ctx, XPATH_RESULT_NODESET);
    if (!er) { xpath_nodeset_free_ctx(ctx, ens); return NULL; }
    if (ens) ens->is_sequence = 1;
    er->value.nodeset_value = ens;
    return er;
}

static struct leptris_xpath_result* fn_map_get(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    char* content = NULL;
    if (!map_arg_content(ctx, args, 0, &content)) return NULL;
    char* key = map_key_arg_content(ctx, args, 1);
    if (!key) { free(content); return NULL; }
    char* val = NULL;
    const char* p = content + 4;
    size_t kl = strlen(key);
    while (*p == '\x02') {
        const char* ke = strchr(p + 1, '\x01');
        if (!ke) break;
        size_t klen = (size_t)(ke - (p + 1));
        const char* ve = ke + 1;
        const char* en = ve;
        while (*en && *en != '\x02') en++;
        if (xpath_map_key_equal(p + 1, klen, key, kl)) {
            val = LEPTRIS_ALLOC_N(char, (size_t)(en - ve) + 1);
            if (val) {
                memcpy(val, ve, (size_t)(en - ve));
                val[en - ve] = '\0';
            }
            break;
        }
        p = en;
    }
    free(content);
    free(key);
    if (!val) {
        /* F&O 4.0 map:get($map, $key, $default): the default is the
         * result when the key is absent (any item sequence). */
        if (n >= 3) return xpath_evaluate(ctx, args[2]);
        return map_empty_result(ctx);
    }
    return map_value_to_result(val);
}

static struct leptris_xpath_result* fn_map_size(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    struct leptris_xpath_result* r = xpath_evaluate(ctx, args[0]);
    size_t count = 0;
    int is_agg = 0;
    if (r && r->type == XPATH_RESULT_NODESET && r->value.nodeset_value &&
        r->value.nodeset_value->count > 0) {
        const char* content =
            xpath_synth_content(r->value.nodeset_value->nodes[0]);
        if (content && xpath_carrier_is_agg(content)) {
            is_agg = 1;
            const char* p = content + 4;
            while (*p == '\x02') {
                count++;
                p++;
                const char* ke = strchr(p, '\x01');
                if (!ke) break;
                p = ke + 1;
                while (*p && *p != '\x02') p++;
            }
        }
    }
    if (r) leptris_xpath_result_free(r);
    if (!is_agg) {
        /* map:size / array:size require a map or an array (#2612
         * slice 17: array:size(1) is an XPTY0004, not 0). */
        snprintf(ctx->error_code, sizeof(ctx->error_code), "XPTY0004");
        snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                 "map:size/array:size requires a map or an array");
        return NULL;
    }
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_NUMBER);
    if (out) out->value.number_value = (double)count;
    (void)n;
    return out;
}

static struct leptris_xpath_result* fn_map_keys(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_NODESET);
    if (!out) return NULL;
    out->value.nodeset_value = xpath_nodeset_new();
    if (!out->value.nodeset_value) return out;
    out->value.nodeset_value->owns_synthetic_text = 1;
    out->value.nodeset_value->is_sequence = 1;
    struct leptris_xpath_result* r = xpath_evaluate(ctx, args[0]);
    if (!r) {
        /* Propagate the argument's evaluation error (e.g. the map
         * constructor's XQDY0137 duplicate-key error in
         * map-keys-007) instead of masking it as an empty key
         * sequence. */
        xpath_result_free(out);
        return NULL;
    }
    if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value &&
        r->value.nodeset_value->count > 0) {
        const char* content =
            xpath_synth_content(r->value.nodeset_value->nodes[0]);
        if (content && strncmp(content, "\x03MAP", 4) == 0) {
            const char* p = content + 4;
            while (*p == '\x02') {
                const char* ke = strchr(p + 1, '\x01');
                if (!ke) break;
                XPathTextNode* kn =
                    xpath_synth_text(p + 1, (size_t)(ke - (p + 1)));
                if (kn) xpath_nodeset_add(out->value.nodeset_value, kn);
                const char* en = ke + 1;
                while (*en && *en != '\x02') en++;
                p = en;
            }
        }
    }
    leptris_xpath_result_free(r);
    (void)n;
    return out;
}

static struct leptris_xpath_result* fn_map_contains(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    char* content = NULL;
    if (!map_arg_content(ctx, args, 0, &content)) return NULL;
    char* key = map_key_arg_content(ctx, args, 1);
    if (!key) { free(content); return NULL; }
    int found = 0;
    const char* p = content + 4;
    size_t kl = strlen(key);
    while (*p == '\x02') {
        const char* ke = strchr(p + 1, '\x01');
        if (!ke) break;
        if (xpath_map_key_equal(p + 1, (size_t)(ke - (p + 1)), key, kl)) {
            found = 1;
            break;
        }
        const char* en = ke + 1;
        while (*en && *en != '\x02') en++;
        p = en;
    }
    free(content);
    free(key);
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_BOOLEAN);
    if (out) out->value.boolean_value = found;
    (void)n;
    return out;
}

static struct leptris_xpath_result* fn_map_put(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    char* content = NULL;
    if (!map_arg_content(ctx, args, 0, &content)) return NULL;
    char* key = map_key_arg_content(ctx, args, 1);
    if (!key) { free(content); return NULL; }
    /* Value encoding preserves sequence-valued and nested-map entries
     * (#2612 slice 13): evaluate the value expression and encode it
     * with the shared encoder instead of stringifying. */
    char* val = NULL;
    if (n >= 3) {
        struct leptris_xpath_result* vr = xpath_evaluate(ctx, args[2]);
        if (!vr) { free(content); free(key); return NULL; }
        val = xpath_map_encode_value(vr);
        leptris_xpath_result_free(vr);
    } else {
        val = leptris_strdup("");
    }
    MapEntries e = {0};
    map_entries_decode(&e, content + 4);
    free(content);
    int replaced = 0;
    for (size_t i = 0; i < e.n; i++) {
        if (xpath_map_key_equal(e.k[i], strlen(e.k[i]), key, strlen(key))) {
            free(e.v[i]);
            e.v[i] = val ? val : leptris_strdup("");
            val = NULL;   /* ownership moved */
            replaced = 1;
            break;
        }
    }
    if (!replaced)
        map_entries_push(&e, key, strlen(key),
                         val ? val : "", val ? strlen(val) : 0);
    free(val);
    free(key);
    struct leptris_xpath_result* out = xpath_map_value(&e);
    map_entries_free(&e);
    return out;
}

/* map:entry(key, value) — a single-entry map (#2612 slice 13). */
static struct leptris_xpath_result* fn_map_entry(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    char* key = map_key_arg_content(ctx, args, 0);
    if (!key) return NULL;
    struct leptris_xpath_result* vr = xpath_evaluate(ctx, args[1]);
    if (!vr) { free(key); return NULL; }
    char* val = xpath_map_encode_value(vr);
    leptris_xpath_result_free(vr);
    MapEntries e = {0};
    map_entries_push(&e, key, strlen(key), val ? val : "",
                     val ? strlen(val) : 0);
    free(key);
    free(val);
    struct leptris_xpath_result* out = xpath_map_value(&e);
    map_entries_free(&e);
    (void)n;
    return out;
}

static char* map_atomize_raw_item(XPathContext* ctx, const char* raw);

/* map:remove($map, $keys): $keys is a sequence of keys (F&O 4.0
 * §17.4.15 — bug 29660); every entry matching any key is removed. */
static struct leptris_xpath_result* fn_map_remove(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    size_t kcnt = 0;
    char** kraw = collect_items_raw(ctx, args, n, 1, &kcnt);
    if (!kraw) return NULL;
    char** keys = kcnt ? (char**)calloc(kcnt, sizeof(char*)) : NULL;
    size_t nkeys = 0;
    for (size_t i = 0; i < kcnt; i++) {
        char* k = map_atomize_raw_item(ctx, kraw[i]);
        if (k) keys[nkeys++] = k;
    }
    free_items(kraw, kcnt);
    MapEntries src = {0};
    if (!map_entries_arg(ctx, args, 0, &src)) {
        for (size_t j = 0; j < nkeys; j++) free(keys[j]);
        free(keys);
        return NULL;
    }
    MapEntries dst;
    memset(&dst, 0, sizeof(dst));
    for (size_t i = 0; i < src.n; i++) {
        int drop = 0;
        for (size_t j = 0; j < nkeys; j++)
            if (xpath_map_key_equal(src.k[i], strlen(src.k[i]), keys[j],
                                    strlen(keys[j]))) { drop = 1; break; }
        if (drop) continue;
        map_entries_push(&dst, src.k[i], strlen(src.k[i]),
                         src.v[i], strlen(src.v[i]));
    }
    for (size_t j = 0; j < nkeys; j++) free(keys[j]);
    free(keys);
    struct leptris_xpath_result* out = xpath_map_value(&dst);
    map_entries_free(&src);
    map_entries_free(&dst);
    (void)n;
    return out;
}

static struct leptris_xpath_result* fn40_err(XPathContext* ctx,
                                             const char* code,
                                             const char* msg);

static void map_strlist_free(char** v, size_t n) {
    if (!v) return;
    for (size_t i = 0; i < n; i++) free(v[i]);
    free(v);
}

/* map:merge 'duplicates':'combine' (F&O 4.0 §17.4.12): concatenate the
 * two stored entry values as sequences.  A sequence-valued entry
 * ("\x05"-framed) or a single raw value each become an item list; the
 * combined list re-encodes with the sequence framing (["\x05" + framed
 * escaped items], or the bare item when one value results). */
static char* map_value_combine(const char* a, const char* b) {
    char** ia = NULL;
    char** ib = NULL;
    size_t na = 0, nb = 0;
    int sa = xpath_map_seq_items(a ? a : "", &ia, &na);
    int sb = xpath_map_seq_items(b ? b : "", &ib, &nb);
    char** va = NULL;
    char** vb = NULL;
    size_t nva = 0, nvb = 0;
    if (sa) {
        va = ia; nva = na;
    } else {
        va = (char**)calloc(1, sizeof(char*));
        if (va) { va[0] = leptris_strdup(a ? a : ""); nva = 1; }
    }
    if (sb) {
        vb = ib; nvb = nb;
    } else {
        vb = (char**)calloc(1, sizeof(char*));
        if (vb) { vb[0] = leptris_strdup(b ? b : ""); nvb = 1; }
    }
    size_t tot = nva + nvb;
    char* out = NULL;
    if (tot == 0) {
        out = map_encode_empty_seq();
    } else if (tot == 1) {
        out = leptris_strdup(nva ? va[0] : vb[0]);
    } else {
        char* buf = NULL;
        size_t len = 0, cap = 0;
        map_seq_append_raw(&buf, &len, &cap, "\x05", 1);
        size_t pos = 0;
        for (int pass = 0; pass < 2 && buf; pass++) {
            char** vv = pass == 0 ? va : vb;
            size_t nn = pass == 0 ? nva : nvb;
            for (size_t j = 0; j < nn && buf; j++) {
                pos++;
                char idx[32];
                int il = snprintf(idx, sizeof(idx), "\x0B%zu\x0C", pos);
                map_seq_append_raw(&buf, &len, &cap, idx, (size_t)il);
                map_seq_append_item(&buf, &len, &cap, vv[j] ? vv[j] : "",
                                    vv[j] ? strlen(vv[j]) : 0);
            }
        }
        out = buf ? buf : map_encode_empty_seq();
    }
    map_strlist_free(va, nva);
    map_strlist_free(vb, nvb);
    return out;
}

/* map:merge($maps, $options?) — F&O 4.0 §17.4.12: combine maps in
 * order; the optional $options map's 'duplicates' selects use-first
 * (the default for map:merge), use-last, combine, reject (FOJS0003),
 * or use-any (= first); an unknown value is FOJS0005. */
static int map_cb_arity(const char* cc);
extern struct leptris_xpath_result* xpath_call_function_item(
    XPathContext* ctx, const char* cc, char** argv, size_t argc);

static struct leptris_xpath_result* fn_map_merge(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    MapEntries e = {0};
    map_entries_arg(ctx, args, 0, &e);
    enum { MM_FIRST, MM_LAST, MM_COMBINE, MM_REJECT, MM_FUNC } mode =
        MM_FIRST;
    char* dup_fn = NULL;
    if (n >= 2) {
        MapEntries opt = {0};
        map_entries_arg(ctx, args, 1, &opt);
        for (size_t i = 0; i < opt.n; i++) {
            if (strcmp(opt.k[i], "duplicates") != 0) continue;
            char* dvbuf = leptris_strdup(opt.v[i] ? opt.v[i] : "");
            if (dvbuf) xpath_agg_unescape_inplace(dvbuf);
            const char* dv = dvbuf ? dvbuf : "";
            if (dvbuf && xpath_carrier_is_fn(dvbuf)) {
                free(dup_fn);
                dup_fn = dvbuf;
                dvbuf = NULL;
                mode = MM_FUNC;
            } else if (dvbuf && (xpath_carrier_is_map(dvbuf) ||
                                 xpath_carrier_is_array(dvbuf))) {
                free(dvbuf);
                map_entries_free(&opt);
                map_entries_free(&e);
                free(dup_fn);
                return fn40_err(ctx, "XPTY0004",
                                "map:merge: duplicates option must be a function item");
            } else if (strcmp(dv, "use-first") == 0 ||
                       strcmp(dv, "use-any") == 0) {
                mode = MM_FIRST;
            } else if (strcmp(dv, "use-last") == 0) {
                mode = MM_LAST;
            } else if (strcmp(dv, "combine") == 0) {
                mode = MM_COMBINE;
            } else if (strcmp(dv, "reject") == 0) {
                mode = MM_REJECT;
            } else {
                free(dvbuf);
                map_entries_free(&opt);
                map_entries_free(&e);
                free(dup_fn);
                return fn40_err(ctx, "FOJS0005",
                                "map:merge: invalid value for duplicates option");
            }
            free(dvbuf);
        }
        map_entries_free(&opt);
    }
    if (mode == MM_FUNC) {
        int ar = map_cb_arity(dup_fn);
        if (ar < 0 || ar > 2) {
            free(dup_fn);
            map_entries_free(&e);
            return fn40_err(ctx, "XPTY0004",
                            "map:merge: duplicates function takes two arguments");
        }
    }

    MapEntries dst;
    memset(&dst, 0, sizeof(dst));
    int ok = 1;
    for (size_t i = 0; i < e.n && ok; i++) {
        size_t found = (size_t)-1;
        for (size_t j = 0; j < dst.n; j++)
            if (xpath_map_key_equal(dst.k[j], strlen(dst.k[j]),
                                    e.k[i], strlen(e.k[i]))) {
                found = j;
                break;
            }
        if (found == (size_t)-1) {
            map_entries_push(&dst, e.k[i], strlen(e.k[i]), e.v[i],
                             strlen(e.v[i]));
            continue;
        }
        switch (mode) {
        case MM_FIRST:
            break;
        case MM_LAST:
            free(dst.v[found]);
            dst.v[found] = leptris_strdup(e.v[i] ? e.v[i] : "");
            break;
        case MM_COMBINE: {
            char* merged = map_value_combine(dst.v[found], e.v[i]);
            if (merged) { free(dst.v[found]); dst.v[found] = merged; }
            break;
        }
        case MM_REJECT:
            ok = 0;
            break;
        case MM_FUNC: {
            int ar = map_cb_arity(dup_fn);
            char* argv2[2] = { dst.v[found], e.v[i] };
            size_t na = ar == 0 ? 0 : (ar == 1 ? 1 : 2);
            struct leptris_xpath_result* r =
                xpath_call_function_item(ctx, dup_fn, argv2, na);
            if (!r) { ok = 0; break; }
            char* enc = xpath_map_encode_value(r);
            xpath_result_free(r);
            if (!enc) { ok = 0; break; }
            free(dst.v[found]);
            dst.v[found] = enc;
            break;
        }
        }
    }
    free(dup_fn);
    map_entries_free(&e);
    if (!ok) {
        map_entries_free(&dst);
        return fn40_err(ctx, "FOJS0003", "map:merge: duplicate key");
    }
    struct leptris_xpath_result* out = xpath_map_value(&dst);
    map_entries_free(&dst);
    return out;
}


/* ==== F&O 4.0 map functions (#2612 slice 27) ====
 * map:build (§17.4.7), map:empty (§17.4.8), map:entries (§17.4.9),
 * map:filter (§17.4.10), map:find (§17.4.11), map:items (§17.4.13).
 * Value model: same "\x03MAP" carrier / MapEntries authority as the
 * existing map:* family; insertion order is preserved. */

extern struct leptris_xpath_result* xpath_call_function_item(
    XPathContext* ctx, const char* cc, char** argv, size_t argc);
static char* fn_item_content(XPathContext* ctx, XPathASTNode** args,
                             size_t i);
static void fn40_push_raw(struct leptris_xpath_result* seq, const char* s);
static int fn40_item_arity(const char* cc);
static int fn40_bool_class(const struct leptris_xpath_result* r);
static int fn40_is_fn_carrier(const char* c);
static int fn40_items_equal(const char* a, const char* b, int coll);
static int fn40_collation_arg(XPathContext* ctx, XPathASTNode** args,
                              size_t i, int* mode);

typedef struct {
    char** v;
    size_t n, cap;
} MapStrVec;

static void map_vec_push(MapStrVec* l, char* s) {
    if (!l || !s) { free(s); return; }
    if (l->n == l->cap) {
        size_t nc = l->cap ? l->cap * 2 : 8;
        char** g = (char**)realloc(l->v, nc * sizeof(char*));
        if (!g) { free(s); return; }
        l->v = g;
        l->cap = nc;
    }
    l->v[l->n++] = s;
}

static void map_vec_free(MapStrVec* l) {
    if (l->v)
        for (size_t i = 0; i < l->n; i++) free(l->v[i]);
    free(l->v);
    l->v = NULL;
    l->n = l->cap = 0;
}

/* Evaluate a function argument and require exactly one map item;
 * decode the entries into *out. XPTY0004 for (), a non-map, or a
 * sequence of maps. */
static int map_single_map_arg(XPathContext* ctx, XPathASTNode* arg,
                              MapEntries* out) {
    memset(out, 0, sizeof(*out));
    struct leptris_xpath_result* r = xpath_evaluate(ctx, arg);
    if (!r) return 0;
    int ok = 0;
    if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value &&
        r->value.nodeset_value->count == 1) {
        const char* content =
            xpath_synth_content(r->value.nodeset_value->nodes[0]);
        if (content && strncmp(content, "\x03MAP", 4) == 0) {
            map_entries_decode(out, content + 4);
            ok = 1;
        }
    }
    xpath_result_free(r);
    if (!ok) fn40_err(ctx, "XPTY0004", "expected a single map item");
    return ok;
}

/* Arity of a callback function-item carrier in the map positions:
 * closures / named references / builtin closures / partial
 * applications via the shared arity helpers; maps and dense arrays
 * are 1-argument function items (a key lookup / member lookup). */
static int map_cb_arity(const char* cc) {
    if (!cc) return -1;
    if (xpath_carrier_is_map(cc) || xpath_carrier_is_array(cc)) return 1;
    int a = fn40_item_arity(cc);
    if (a >= 0) return a;
    if (fn40_is_fn_carrier(cc) || xpath_carrier_is_fn(cc))
        return (int)xpath_fn_carrier_arity(cc);
    return -1;
}

/* Evaluate a callback argument. An empty sequence selects the
 * default (is_default=1); any other value must be a function item
 * carrier (stored in *out, malloc'd). */
static int map_cb_arg(XPathContext* ctx, XPathASTNode* arg, char** out,
                      int* is_default) {
    *out = NULL;
    *is_default = 0;
    struct leptris_xpath_result* r = xpath_evaluate(ctx, arg);
    if (!r) return 0;
    if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value &&
        r->value.nodeset_value->count == 0) {
        *is_default = 1;
        xpath_result_free(r);
        return 1;
    }
    char* c = NULL;
    if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value &&
        r->value.nodeset_value->count > 0) {
        void* nd = r->value.nodeset_value->nodes[0];
        if (nd && (int)XPATH_NODE_TYPE(nd) == (int)LEPTRIS_NODE_TEXT) {
            const char* mc = ((XPathTextNode*)nd)->content;
            c = leptris_strdup(mc ? mc : "");
        }
    }
    if (!c && r->type == XPATH_RESULT_STRING)
        c = leptris_strdup(r->value.string_value
                               ? r->value.string_value : "");
    xpath_result_free(r);
    if (!c) {
        fn40_err(ctx, "XPTY0004", "expected a function item");
        return 0;
    }
    *out = c;
    return 1;
}

/* Atomized key strings from a key-function result (item()*): every
 * item is atomized to its lexical string; a bare empty marker is
 * skipped; a map / array / function item is not a valid map key
 * (XPTY0004). */
static int map_result_keys(XPathContext* ctx,
                           struct leptris_xpath_result* r, MapStrVec* keys) {
    if (!r) return 0;
    if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value) {
        XPathNodeSet* ns = r->value.nodeset_value;
        for (size_t i = 0; i < ns->count; i++) {
            void* nd = ns->nodes[i];
            int tag = nd ? (int)XPATH_NODE_TYPE(nd) : -1;
            if (tag == (int)LEPTRIS_NODE_TEXT) {
                const char* c = ((XPathTextNode*)nd)->content;
                if (!c) c = "";
                if (c[0] == '\x03' && c[1] == 'E' &&
                    (c[2] == '\0' || c[2] == '\x01' || c[2] == '\x02'))
                    continue;   /* empty-sequence marker */
                void* cn = xpath_carrier_node_of(c);
                if (cn) {
                    map_vec_push(keys, get_node_text(cn));
                    continue;
                }
                if (xpath_carrier_is_agg(c) || xpath_carrier_is_fn(c)) {
                    fn40_err(ctx, "XPTY0004",
                             "map key cannot be a map, array, or function item");
                    return 0;
                }
                /* Preserve a typed mark on the key (numeric / boolean
                 * key items), else the plain string lexical. */
                if (map_key_marked(c, strlen(c)))
                    map_vec_push(keys, leptris_strdup(c));
                else
                    map_vec_push(keys, get_node_text(nd));
                (void)ctx;
            } else if (tag >= 0) {
                map_vec_push(keys, get_node_text(nd));
            }
        }
        return 1;
    }
    char* s = map_scalar_key(r);
    if (!s) {
        fn40_err(ctx, "XPTY0004", "map key cannot be atomized");
        return 0;
    }
    map_vec_push(keys, s);
    return 1;
}

/* Atomized key lexical from a raw item carrier: pointer carriers
 * resolve to the node's string value; typed marks strip; aggregate /
 * function carriers are rejected (XPTY0004); element markup snapshots
 * parse and take their string value. */
static char* map_atomize_raw_item(XPathContext* ctx, const char* raw) {
    if (!raw) return leptris_strdup("");
    void* cn = xpath_carrier_node_of(raw);
    if (cn) return get_node_text(cn);
    if (raw[0] == '\x03') {
        if (xpath_carrier_is_agg(raw) || xpath_carrier_is_fn(raw)) {
            fn40_err(ctx, "XPTY0004",
                     "map key cannot be a map, array, or function item");
            return NULL;
        }
        if (raw[1] == 'A') {
            const char* sep = strchr(raw, '\x01');
            return leptris_strdup(sep ? sep + 1 : "");
        }
        if (raw[1] == 'E' &&
            (raw[2] == '\0' || raw[2] == '\x01' || raw[2] == '\x02'))
            return leptris_strdup("");
        /* Keep the typed mark on the key: map:keys then reports the
         * key's atomic type (xs:numeric / xs:integer / xs:double) and
         * the same-key comparison unmarks for plain lookups. */
        if (map_key_marked(raw, strlen(raw)))
            return leptris_strdup(raw);
    }
    if (raw[0] == '<') {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument d = leptris_parse_string(raw, strlen(raw), &st);
        if (d) {
            LeptrisElement root = leptris_document_root(d);
            char* t = root ? leptris_element_get_text_content(root) : NULL;
            leptris_document_free(d);
            return t ? t : leptris_strdup("");
        }
    }
    return leptris_strdup(raw);
}

/* Encode a raw item carrier as a map entry value: pointer carriers
 * become the node's markup snapshot / string value (like a map
 * literal element value); aggregate and function carriers escape one
 * level; everything else keeps its raw encoding (numeric marks
 * included, so map:items preserves the item's atomic type). */
static char* map_encode_raw_item_value(const char* raw) {
    if (!raw) return map_encode_empty_seq();
    void* cn = xpath_carrier_node_of(raw);
    if (cn) return leptris_strdup(raw);   /* keep the node pointer carrier */
    if (raw[0] == '\x03' &&
        (xpath_carrier_is_agg(raw) || xpath_carrier_is_fn(raw))) {
        char* buf = NULL;
        size_t len = 0, cap = 0;
        map_seq_append_escaped(&buf, &len, &cap, raw, strlen(raw));
        return buf ? buf : leptris_strdup("");
    }
    if (raw[0] == '\x03' && raw[1] == 'E' &&
        (raw[2] == '\0' || raw[2] == '\x01' || raw[2] == '\x02'))
        return map_encode_empty_seq();
    return leptris_strdup(raw);
}

/* Evaluate arg as an item()* input sequence, producing raw item
 * carriers: synthetic text keeps its content, real/synthetic nodes
 * ride "\x03P" pointer carriers (the evaluated result is returned in
 * *keep so synthetic attribute nodes stay alive for the whole build). */
static int map_input_items(XPathContext* ctx, XPathASTNode* arg,
                           MapStrVec* items,
                           struct leptris_xpath_result** keep) {
    *keep = NULL;
    struct leptris_xpath_result* r = xpath_evaluate(ctx, arg);
    if (!r) return 0;
    if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value) {
        XPathNodeSet* ns = r->value.nodeset_value;
        for (size_t i = 0; i < ns->count; i++) {
            void* nd = ns->nodes[i];
            int tag = nd ? (int)XPATH_NODE_TYPE(nd) : -1;
            if (tag == (int)LEPTRIS_NODE_TEXT) {
                const char* c = ((XPathTextNode*)nd)->content;
                if (!c) c = "";
                if (c[0] == '\x03' && c[1] == 'E' &&
                    (c[2] == '\0' || c[2] == '\x01' || c[2] == '\x02'))
                    continue;   /* empty-sequence marker */
                map_vec_push(items, leptris_strdup(c));
            } else if (nd) {
                char pc[24];
                snprintf(pc, sizeof(pc), "\x03P%016llx",
                         (unsigned long long)(uintptr_t)nd);
                map_vec_push(items, leptris_strdup(pc));
            }
        }
        *keep = r;
        return 1;
    }
    if (r->type == XPATH_RESULT_NUMBER) {
        char* sc = r->decimal_lex
                       ? leptris_strdup(r->decimal_lex)
                       : ((ctx->xquery_spelling && !r->is_int)
                              ? xpath_number_to_string_xq_typed(
                                    r->value.number_value,
                                    r->atomic_type &&
                                        strcmp(r->atomic_type,
                                               "xs:float") == 0)
                              : scalar_str(r));
        size_t sl = sc ? strlen(sc) : 0;
        char* m = (char*)malloc(sl + 3);
        if (m) {
            m[0] = '\x03';
            m[1] = (r->atomic_type &&
                    strcmp(r->atomic_type, "xs:float") == 0) ? 'F'
                 : (r->atomic_type &&
                    strcmp(r->atomic_type, "xs:decimal") == 0) ? 'D'
                 : (r->atomic_type &&
                    strcmp(r->atomic_type, "xs:double") == 0) ? 'O'
                 : 'N';
            if (sl) memcpy(m + 2, sc, sl);
            m[2 + sl] = '\0';
            map_vec_push(items, m);
        }
        free(sc);
    } else if (r->type == XPATH_RESULT_BOOLEAN) {
        map_vec_push(items, leptris_strdup(r->value.boolean_value
                                               ? "\x03" "Bt"
                                               : "\x03" "Bf"));
    } else {
        map_vec_push(items, scalar_str(r));
    }
    xpath_result_free(r);
    return 1;
}

/* Encode a value-function result as an entry value: a single real
 * element/document node rides its pointer carrier (so a lookup yields
 * the node itself); everything else uses the shared value encoding. */
static char* map_encode_callback_value(struct leptris_xpath_result* vr) {
    if (vr && vr->type == XPATH_RESULT_NODESET && vr->value.nodeset_value &&
        vr->value.nodeset_value->count == 1) {
        void* nd = vr->value.nodeset_value->nodes[0];
        int tag = nd ? (int)XPATH_NODE_TYPE(nd) : -1;
        if (tag == (int)LEPTRIS_NODE_TYPE_ELEMENT ||
            tag == (int)LEPTRIS_NODE_TYPE_DOCUMENT) {
            char pc[24];
            snprintf(pc, sizeof(pc), "\x03P%016llx",
                     (unsigned long long)(uintptr_t)nd);
            return leptris_strdup(pc);
        }
    }
    return xpath_map_encode_value(vr);
}

/* map:build($input, $key?, $value?, $options?) — F&O 4.0 §17.4.7.
 * Each input item is mapped to zero or more keys (default: the
 * atomized item); each key gets the item (default) or the value
 * function's result, with the 1-based position passed as the second
 * parameter when the callback takes two. Duplicate keys default to
 * 'combine' (concatenating the values as a sequence); 'duplicates'
 * options: use-first / use-last / use-any / combine / reject
 * (FOJS0003) or a two-argument combine function item. Insertion order
 * is preserved. */
static struct leptris_xpath_result* fn_map_build(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    if (n < 1) return fn40_err(ctx, "XPST0017",
                               "map:build requires an input argument");
    /* options */
    enum { MB_COMBINE = 0, MB_FIRST, MB_LAST, MB_REJECT, MB_FUNC };
    int dup_mode = MB_COMBINE;
    char* dup_fn = NULL;
    if (n >= 4) {
        struct leptris_xpath_result* orr = xpath_evaluate(ctx, args[3]);
        if (!orr) return NULL;
        int is_empty = (orr->type == XPATH_RESULT_NODESET &&
                        orr->value.nodeset_value &&
                        orr->value.nodeset_value->count == 0);
        int ok_opt = is_empty;
        MapEntries opt;
        memset(&opt, 0, sizeof(opt));
        if (!is_empty && orr->type == XPATH_RESULT_NODESET &&
            orr->value.nodeset_value &&
            orr->value.nodeset_value->count == 1) {
            const char* c = xpath_synth_content(
                orr->value.nodeset_value->nodes[0]);
            if (c && strncmp(c, "\x03MAP", 4) == 0) {
                map_entries_decode(&opt, c + 4);
                ok_opt = 1;
            }
        }
        xpath_result_free(orr);
        if (!ok_opt) {
            map_entries_free(&opt);
            return fn40_err(ctx, "XPTY0004",
                            "map:build: options must be a map");
        }
        for (size_t i = 0; i < opt.n; i++) {
            if (strcmp(opt.k[i], "duplicates") != 0) continue;
            char* val = leptris_strdup(opt.v[i] ? opt.v[i] : "");
            if (val) xpath_agg_unescape_inplace(val);
            if (val && xpath_carrier_is_fn(val)) {
                free(dup_fn);
                dup_fn = val;
                dup_mode = MB_FUNC;
                continue;
            }
            if (val && (xpath_carrier_is_map(val) ||
                        xpath_carrier_is_array(val))) {
                free(val);
                map_entries_free(&opt);
                free(dup_fn);
                return fn40_err(ctx, "XPTY0004",
                                "map:build: duplicates option function required");
            }
            const char* dv = val ? val : "";
            if (strcmp(dv, "use-first") == 0 ||
                strcmp(dv, "use-any") == 0)
                dup_mode = MB_FIRST;
            else if (strcmp(dv, "use-last") == 0)
                dup_mode = MB_LAST;
            else if (strcmp(dv, "combine") == 0)
                dup_mode = MB_COMBINE;
            else if (strcmp(dv, "reject") == 0)
                dup_mode = MB_REJECT;
            else {
                free(val);
                map_entries_free(&opt);
                free(dup_fn);
                return fn40_err(ctx, "FOJS0005",
                                "map:build: invalid duplicates option");
            }
            free(val);
        }
        map_entries_free(&opt);
    }
    if (dup_mode == MB_FUNC) {
        int ar = map_cb_arity(dup_fn);
        if (ar < 0 || ar > 2) {
            free(dup_fn);
            return fn40_err(ctx, "XPTY0004",
                            "map:build: duplicates function takes two arguments");
        }
    }
    /* key / value callbacks */
    char* key_cb = NULL;
    char* val_cb = NULL;
    int key_default = 1, val_default = 1;
    int k_arity = 1, v_arity = 1;
    if (n >= 2) {
        if (!map_cb_arg(ctx, args[1], &key_cb, &key_default)) {
            free(dup_fn);
            return NULL;
        }
        if (!key_default) {
            k_arity = map_cb_arity(key_cb);
            if (k_arity < 0 || k_arity > 2) {
                free(key_cb);
                free(dup_fn);
                return fn40_err(ctx, "XPTY0004",
                                "map:build: key function takes at most two arguments");
            }
        }
    }
    if (n >= 3) {
        if (!map_cb_arg(ctx, args[2], &val_cb, &val_default)) {
            free(key_cb);
            free(dup_fn);
            return NULL;
        }
        if (!val_default) {
            v_arity = map_cb_arity(val_cb);
            if (v_arity < 0 || v_arity > 2) {
                free(val_cb);
                free(key_cb);
                free(dup_fn);
                return fn40_err(ctx, "XPTY0004",
                                "map:build: value function takes at most two arguments");
            }
        }
    }
    MapStrVec items = {0};
    struct leptris_xpath_result* keep = NULL;
    if (!map_input_items(ctx, args[0], &items, &keep)) {
        free(key_cb);
        free(val_cb);
        free(dup_fn);
        return NULL;
    }
    MapEntries dst;
    memset(&dst, 0, sizeof(dst));
    int ok = 1;
    for (size_t idx = 0; idx < items.n && ok; idx++) {
        const char* raw = items.v[idx];
        char posbuf[32];
        snprintf(posbuf, sizeof(posbuf), "\x03N%zu", idx + 1);
        MapStrVec keys = {0};
        if (key_default) {
            char* k = map_atomize_raw_item(ctx, raw);
            if (!k) { ok = 0; break; }
            map_vec_push(&keys, k);
        } else {
            char* argv2[2] = { (char*)raw, posbuf };
            size_t na = k_arity == 0 ? 0 : (k_arity == 1 ? 1 : 2);
            struct leptris_xpath_result* kr =
                xpath_call_function_item(ctx, key_cb, argv2, na);
            if (!kr) { ok = 0; break; }
            if (!map_result_keys(ctx, kr, &keys)) ok = 0;
            xpath_result_free(kr);
        }
        if (!ok) { map_vec_free(&keys); break; }
        if (keys.n == 0) { map_vec_free(&keys); continue; }
        char* venc = NULL;
        if (val_default) {
            venc = map_encode_raw_item_value(raw);
        } else {
            char* argv2[2] = { (char*)raw, posbuf };
            size_t na = v_arity == 0 ? 0 : (v_arity == 1 ? 1 : 2);
            struct leptris_xpath_result* vr =
                xpath_call_function_item(ctx, val_cb, argv2, na);
            if (!vr) { ok = 0; map_vec_free(&keys); break; }
            venc = map_encode_callback_value(vr);
            xpath_result_free(vr);
        }
        if (!venc) { ok = 0; map_vec_free(&keys); break; }
        for (size_t ki = 0; ki < keys.n && ok; ki++) {
            const char* key = keys.v[ki];
            size_t found = (size_t)-1;
            for (size_t j = 0; j < dst.n; j++)
                if (xpath_map_key_equal(dst.k[j], strlen(dst.k[j]), key,
                                        strlen(key))) {
                    found = j;
                    break;
                }
            if (found == (size_t)-1) {
                map_entries_push(&dst, key, strlen(key), venc,
                                 strlen(venc));
                continue;
            }
            switch (dup_mode) {
            case MB_FIRST:
                break;
            case MB_LAST:
                free(dst.v[found]);
                dst.v[found] = leptris_strdup(venc);
                break;
            case MB_COMBINE: {
                char* merged = map_value_combine(dst.v[found], venc);
                if (merged) {
                    free(dst.v[found]);
                    dst.v[found] = merged;
                }
                break;
            }
            case MB_REJECT:
                ok = 0;
                fn40_err(ctx, "FOJS0003",
                         "map:build: duplicate key");
                break;
            case MB_FUNC: {
                int ar = map_cb_arity(dup_fn);
                char* argv2[2] = { dst.v[found], venc };
                size_t na = ar == 0 ? 0 : (ar == 1 ? 1 : 2);
                struct leptris_xpath_result* r =
                    xpath_call_function_item(ctx, dup_fn, argv2, na);
                if (!r) { ok = 0; break; }
                char* enc = xpath_map_encode_value(r);
                xpath_result_free(r);
                if (!enc) { ok = 0; break; }
                free(dst.v[found]);
                dst.v[found] = enc;
                break;
            }
            }
        }
        free(venc);
        map_vec_free(&keys);
    }
    free(key_cb);
    free(val_cb);
    free(dup_fn);
    if (keep) xpath_result_free(keep);
    map_vec_free(&items);
    if (!ok) {
        map_entries_free(&dst);
        return NULL;
    }
    struct leptris_xpath_result* out = xpath_map_value(&dst);
    map_entries_free(&dst);
    return out;
}

/* map:empty($map) — F&O 4.0 §17.4.8: true when the map has no
 * entries; XPTY0004 for anything but a single map. */
static struct leptris_xpath_result* fn_map_empty(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    (void)n;
    MapEntries e = {0};
    if (!map_single_map_arg(ctx, args[0], &e)) return NULL;
    int empty = (e.n == 0);
    map_entries_free(&e);
    struct leptris_xpath_result* out =
        xpath_result_new(XPATH_RESULT_BOOLEAN);
    if (out) out->value.boolean_value = empty;
    return out;
}

/* map:entries($map) — F&O 4.0 §17.4.9: the map's entries as a
 * sequence of singleton maps, in map order. */
static struct leptris_xpath_result* fn_map_entries(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    (void)n;
    MapEntries e = {0};
    if (!map_single_map_arg(ctx, args[0], &e)) return NULL;
    struct leptris_xpath_result* out = seq_new();
    if (out) {
        for (size_t i = 0; i < e.n; i++) {
            size_t kl = strlen(e.k[i]), vl = strlen(e.v[i]);
            char* c = (char*)malloc(kl + vl + 8);
            if (!c) continue;
            memcpy(c, "\x03MAP\x02", 5);
            memcpy(c + 5, e.k[i], kl);
            c[5 + kl] = '\x01';
            memcpy(c + 6 + kl, e.v[i], vl);
            c[6 + kl + vl] = '\0';
            fn40_push_raw(out, c);
            free(c);
        }
    }
    map_entries_free(&e);
    return out;
}

/* map:items($map) — F&O 4.0 §17.4.13: the map's values as a
 * sequence in map order; a sequence-valued entry expands to its
 * items, a nested map/array stays one item (carrier). */
static struct leptris_xpath_result* fn_map_items(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    (void)n;
    MapEntries e = {0};
    if (!map_single_map_arg(ctx, args[0], &e)) return NULL;
    struct leptris_xpath_result* out = seq_new();
    if (out) {
        for (size_t i = 0; i < e.n; i++) {
            const char* raw = e.v[i] ? e.v[i] : "";
            if (raw[0] == '\x05') {
                char** its = NULL;
                size_t ni = 0;
                if (xpath_map_seq_items(raw, &its, &ni)) {
                    for (size_t j = 0; j < ni; j++) {
                        fn40_push_raw(out, its[j]);
                        free(its[j]);
                    }
                    free(its);
                }
                continue;
            }
            char* c = leptris_strdup(raw);
            if (c) {
                xpath_agg_unescape_inplace(c);
                fn40_push_raw(out, c);
                free(c);
            }
        }
    }
    map_entries_free(&e);
    return out;
}

/* map:filter($map, $predicate) — F&O 4.0 §17.4.10: keep the entries
 * for which $predicate($key, $value, $pos) returns true. The
 * predicate is called with its declared arity (0..3; more is
 * XPTY0004) and must return xs:boolean (XPTY0004 otherwise). */
static struct leptris_xpath_result* fn_map_filter(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    (void)n;
    MapEntries e = {0};
    if (!map_single_map_arg(ctx, args[0], &e)) return NULL;
    char* cc = fn_item_content(ctx, args, 1);
    if (!cc) {
        map_entries_free(&e);
        return fn40_err(ctx, "XPTY0004",
                        "map:filter: predicate must be a function item");
    }
    int arity = map_cb_arity(cc);
    if (arity < 0 || arity > 3) {
        free(cc);
        map_entries_free(&e);
        return fn40_err(ctx, "XPTY0004",
                        "map:filter: predicate takes at most three arguments");
    }
    MapEntries dst;
    memset(&dst, 0, sizeof(dst));
    for (size_t i = 0; i < e.n; i++) {
        char posbuf[32];
        snprintf(posbuf, sizeof(posbuf), "\x03N%zu", i + 1);
        char* argv3[3] = { e.k[i], e.v[i], posbuf };
        size_t na = arity == 0 ? 0 : (size_t)arity;
        struct leptris_xpath_result* r =
            xpath_call_function_item(ctx, cc, argv3, na);
        if (!r) {
            map_entries_free(&e);
            map_entries_free(&dst);
            free(cc);
            return NULL;
        }
        int bc = fn40_bool_class(r);
        xpath_result_free(r);
        if (bc == -2) {
            map_entries_free(&e);
            map_entries_free(&dst);
            free(cc);
            return fn40_err(ctx, "XPTY0004",
                            "map:filter: predicate must return xs:boolean");
        }
        if (bc == 1)
            map_entries_push(&dst, e.k[i], strlen(e.k[i]), e.v[i],
                             strlen(e.v[i]));
    }
    free(cc);
    map_entries_free(&e);
    struct leptris_xpath_result* out = xpath_map_value(&dst);
    map_entries_free(&dst);
    return out;
}

/* map:find($input, $key) — F&O 4.0 §17.4.11: an array of the values
 * of every entry whose key equals $key, at any depth inside maps and
 * arrays (non-container items are ignored). */
static void map_find_walk_carrier(const char* carrier, const char* key,
                                  size_t kn, MapEntries* out);

static void map_find_walk_value(const char* raw, const char* key,
                                size_t kn, MapEntries* out) {
    if (!raw) return;
    if (raw[0] == '\x05') {
        char** its = NULL;
        size_t ni = 0;
        if (xpath_map_seq_items(raw, &its, &ni)) {
            for (size_t j = 0; j < ni; j++) {
                if (xpath_carrier_is_agg(its[j]))
                    map_find_walk_carrier(its[j], key, kn, out);
                free(its[j]);
            }
            free(its);
        }
        return;
    }
    char* c = leptris_strdup(raw);
    if (!c) return;
    xpath_agg_unescape_inplace(c);
    if (xpath_carrier_is_agg(c))
        map_find_walk_carrier(c, key, kn, out);
    free(c);
}

static void map_find_push(MapEntries* out, const char* raw) {
    char kbuf[32];
    snprintf(kbuf, sizeof(kbuf), "%zu", out->n + 1);
    map_entries_push(out, kbuf, strlen(kbuf), raw ? raw : "",
                     raw ? strlen(raw) : 0);
}

static void map_find_walk_carrier(const char* carrier, const char* key,
                                  size_t kn, MapEntries* out) {
    MapEntries e = {0};
    map_entries_decode(&e, carrier + 4);
    if (xpath_carrier_is_map(carrier)) {
        for (size_t i = 0; i < e.n; i++) {
            if (xpath_map_key_equal(e.k[i], strlen(e.k[i]), key, kn))
                map_find_push(out, e.v[i]);
            map_find_walk_value(e.v[i], key, kn, out);
        }
    } else {
        for (size_t i = 0; i < e.n; i++)
            map_find_walk_value(e.v[i], key, kn, out);
    }
    map_entries_free(&e);
}

static struct leptris_xpath_result* fn_map_find(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    (void)n;
    char* key = map_key_arg_content(ctx, args, 1);
    if (!key) return NULL;
    MapStrVec inputs = {0};
    struct leptris_xpath_result* keep = NULL;
    if (!map_input_items(ctx, args[0], &inputs, &keep)) {
        free(key);
        return NULL;
    }
    MapEntries found;
    memset(&found, 0, sizeof(found));
    size_t kn = strlen(key);
    for (size_t i = 0; i < inputs.n; i++) {
        /* A top-level map/array carrier already has its own entry
         * separators unescaped; only its nested values are escaped. */
        const char* c = inputs.v[i];
        if (c && xpath_carrier_is_agg(c))
            map_find_walk_carrier(c, key, kn, &found);
    }
    free(key);
    map_vec_free(&inputs);
    if (keep) xpath_result_free(keep);
    struct leptris_xpath_result* out = xpath_array_value(&found);
    map_entries_free(&found);
    return out;
}

/* ---- arrays (TODO.xslt-full/08C) ----
 * Value-level arrays ride the aggregate representation with positional
 * keys "1".."n" under the "\x03LST" magic (#2612 slice 17; maps keep
 * "\x03MAP"): every accessor is the map operation with a formatted
 * index — one entry encoding, two vocabularies. */

/* Shared lookup core extracted from fn_map_get: evaluates args[0],
 * returns the entry value for `key` (malloc'd "" when absent), with
 * any 2-byte atomic mark decoded into *atype_out (NULL for plain /
 * carrier values). The plain xpath_map_lookup_result wrapper strips
 * the mark so internal option readers see clean lexicals. */
char* xpath_map_lookup_typed(struct leptris_xpath_result* r,
                             const char* key, const char** atype_out) {
    if (atype_out) *atype_out = NULL;
    char* val = NULL;
    if (r && r->type == XPATH_RESULT_NODESET && r->value.nodeset_value &&
        r->value.nodeset_value->count > 0) {
        const char* content =
            xpath_synth_content(r->value.nodeset_value->nodes[0]);
        if (content && xpath_carrier_is_agg(content)) {
            const char* p = content + 4;
            while (*p == '\x02') {
                const char* ke = strchr(p + 1, '\x01');
                if (!ke) break;
                const char* ve = ke + 1;
                const char* en = ve;
                while (*en && *en != '\x02') en++;
                if (key && xpath_map_key_equal(p + 1,
                                               (size_t)(ke - (p + 1)),
                                               key, strlen(key))) {
                    val = LEPTRIS_ALLOC_N(char, (size_t)(en - ve) + 1);
                    if (val) {
                        memcpy(val, ve, (size_t)(en - ve));
                        val[en - ve] = '\0';
                    }
                    break;
                }
                p = en;
            }
        }
    }
    if (val && val[0] == '\x03') {
        const char* at = NULL;
        char* clean = xpath_map_value_decode_atom(val, &at);
        if (clean) {
            free(val);
            val = clean;
        }
        if (atype_out) *atype_out = at;
    }
    return val;
}

char* xpath_map_lookup_result(struct leptris_xpath_result* r,
                              const char* key) {
    return xpath_map_lookup_typed(r, key, NULL);
}

/* ---- array utility helpers (#2612 slice 32) ----
 * Every accessor takes exactly one array item (XPTY0004 otherwise),
 * works on the raw entry values so sequence-valued and nested
 * array/map/function members round-trip unchanged, and renumbers the
 * positional keys 1..n on output. */

static int array_single_array_arg(XPathContext* ctx, XPathASTNode* arg,
                                  MapEntries* out) {
    memset(out, 0, sizeof(*out));
    struct leptris_xpath_result* r = xpath_evaluate(ctx, arg);
    if (!r) return 0;
    int ok = 0;
    if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value &&
        r->value.nodeset_value->count == 1) {
        const char* content =
            xpath_synth_content(r->value.nodeset_value->nodes[0]);
        if (content && xpath_carrier_is_array(content)) {
            map_entries_decode(out, content + 4);
            ok = 1;
        }
    }
    xpath_result_free(r);
    if (!ok) fn40_err(ctx, "XPTY0004", "expected a single array item");
    return ok;
}

static void array_entries_push_raw(MapEntries* e, const char* raw) {
    char key[24];
    snprintf(key, sizeof(key), "%zu", e->n + 1);
    map_entries_push(e, key, strlen(key), raw ? raw : "",
                     raw ? strlen(raw) : 0);
}

static int array_raw_to_int(const char* raw, long long* out);

/* Evaluate an integer-valued argument. Integral numeric results are
 * accepted (xs:integer / integral decimal / unsigned constructors);
 * non-integral, non-numeric, multi-item and empty arguments raise
 * XPTY0004; an out-of-long-long range raises FOAY0001/FOAR0002. */
static int array_eval_int(XPathContext* ctx, XPathASTNode* arg,
                          long long* out) {
    struct leptris_xpath_result* r = xpath_evaluate(ctx, arg);
    if (!r) return 0;
    int ok = 0;
    if (r->type == XPATH_RESULT_NUMBER) {
        if (r->is_int) {
            *out = r->int_value;
            ok = 1;
        } else {
            double d = r->value.number_value;
            if (isnan(d) || isinf(d)) {
                fn40_err(ctx, "FOAR0002", "array index is not finite");
            } else if (floor(d) != d) {
                fn40_err(ctx, "XPTY0004",
                         "array index must be an integer");
            } else if (d > 9.0e18 || d < -9.0e18) {
                fn40_err(ctx, "FOAY0001",
                         "array index out of range");
            } else {
                *out = (long long)d;
                ok = 1;
            }
        }
    } else if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value &&
               r->value.nodeset_value->count == 1) {
        void* nd = r->value.nodeset_value->nodes[0];
        const char* raw = xpath_synth_content(nd);
        char* owned = NULL;
        if (!raw) {
            owned = get_node_text(nd);
            raw = owned;
        }
        long long v = 0;
        if (raw && array_raw_to_int(raw, &v)) {
            *out = v;
            ok = 1;
        } else {
            fn40_err(ctx, "XPTY0004", "array index must be an integer");
        }
        free(owned);
    } else {
        fn40_err(ctx, "XPTY0004", "array index must be an integer");
    }
    xpath_result_free(r);
    return ok;
}

/* Parse a stored/reported numeric item as an integer position. */
static int array_raw_to_int(const char* raw, long long* out) {
    if (!raw) return 0;
    const char* p = raw;
    if (p[0] == '\x03' && p[1]) {
        char mk = p[1];
        if (mk == 'N' || mk == 'D' || mk == 'O' || mk == 'F') {
            if (mk == 'F' && (p[2] == 'N' || p[2] == 'R')) return 0;
            p += 2;
        } else {
            return 0;
        }
    }
    if (!*p) return 0;
    char* end = NULL;
    errno = 0;
    long double v = strtold(p, &end);
    if (errno || !end || *end != '\0' || strchr(p, ' ')) return 0;
    if (isnan((double)v) || isinf((double)v) ||
        v != floorl(v) || v < -9.0e18L || v > 9.0e18L)
        return 0;
    *out = (long long)v;
    return 1;
}

/* Callback argument string for one array member: sequence-valued
 * members decode to their items (single item raw; 2+ items a
 * "\x03SEQ" carrier; empty "\x03E"); nested aggregate/function
 * carriers unwrap one escaping level. */
static char* array_member_cb_arg(const char* raw) {
    const char* r = raw ? raw : "";
    if (r[0] == '\x05') {
        struct leptris_xpath_result* sres = xpath_map_decode_seq_value(r);
        if (!sres) return leptris_strdup("\x03" "E");
        size_t cnt = 0;
        char* arg = NULL;
        if (sres->type == XPATH_RESULT_NODESET && sres->value.nodeset_value) {
            XPathNodeSet* ns = sres->value.nodeset_value;
            cnt = ns->count;
            if (cnt == 0) {
                arg = leptris_strdup("\x03" "E");
            } else if (cnt == 1) {
                const char* c = xpath_synth_content(ns->nodes[0]);
                arg = leptris_strdup(c ? c : "");
            } else {
                arg = xpath_seq_carrier_of(sres);
                if (!arg) arg = leptris_strdup("\x03" "E");
            }
        } else {
            arg = leptris_strdup("\x03" "E");
        }
        xpath_result_free(sres);
        return arg;
    }
    char* c = leptris_strdup(r);
    if (c && (xpath_carrier_is_agg(c) || xpath_carrier_is_fn(c)))
        xpath_agg_unescape_inplace(c);
    return c ? c : leptris_strdup("");
}

/* Call a member callback with the declared arity (0..max_arity):
 * 0 -> no arguments, 1 -> member, 2 -> member + 1-based position. */
static struct leptris_xpath_result* array_call_member_cb(
        XPathContext* ctx, const char* cc, int arity, const char* member_raw,
        size_t pos1, size_t max_arity) {
    if (arity < 0 || (size_t)arity > max_arity) {
        fn40_err(ctx, "XPTY0004",
                 "array callback arity is not supported");
        return NULL;
    }
    char* ma = NULL;
    char posbuf[32];
    snprintf(posbuf, sizeof(posbuf), "\x03N%zu", pos1);
    char* argv[2];
    if (arity >= 1) {
        ma = array_member_cb_arg(member_raw);
        argv[0] = ma;
    }
    if (arity >= 2) argv[1] = posbuf;
    struct leptris_xpath_result* r =
        xpath_call_function_item(ctx, cc, argv, (size_t)arity);
    free(ma);
    return r;
}

/* Evaluate an arbitrary value argument and return its stored entry
 * encoding (sequence/nested carriers included). */
static char* array_encode_arg_value(XPathContext* ctx, XPathASTNode* arg) {
    struct leptris_xpath_result* vr = xpath_evaluate(ctx, arg);
    if (!vr) return NULL;
    char* v = xpath_array_encode_value(vr);
    xpath_result_free(vr);
    return v;
}

static struct leptris_xpath_result* array_value_result_ctx(
        XPathContext* ctx, const char* raw);

static struct leptris_xpath_result* fn_array_get(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    MapEntries e = {0};
    if (!array_single_array_arg(ctx, args[0], &e)) return NULL;
    long long idx = 0;
    if (!array_eval_int(ctx, args[1], &idx)) {
        map_entries_free(&e);
        return NULL;
    }
    if (idx < 1 || (unsigned long long)idx > (unsigned long long)e.n) {
        map_entries_free(&e);
        if (n >= 3) return xpath_evaluate(ctx, args[2]);
        fn40_err(ctx, "FOAY0001", "array index out of bounds");
        return NULL;
    }
    char key[24];
    snprintf(key, sizeof(key), "%lld", idx);
    const char* raw = NULL;
    for (size_t i = 0; i < e.n; i++) {
        if (strcmp(e.k[i], key) == 0) {
            raw = e.v[i];
            break;
        }
    }
    if (!raw && (size_t)idx <= e.n) raw = e.v[idx - 1];
    struct leptris_xpath_result* out =
        array_value_result_ctx(ctx, raw ? raw : "");
    map_entries_free(&e);
    return out;
}

static struct leptris_xpath_result* fn_array_append(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    MapEntries e = {0};
    if (!array_single_array_arg(ctx, args[0], &e)) return NULL;
    char* v = array_encode_arg_value(ctx, args[1]);
    if (!v) {
        map_entries_free(&e);
        return NULL;
    }
    MapEntries out = {0};
    for (size_t i = 0; i < e.n; i++)
        array_entries_push_raw(&out, e.v[i]);
    array_entries_push_raw(&out, v);
    free(v);
    struct leptris_xpath_result* r = xpath_array_value(&out);
    map_entries_free(&out);
    map_entries_free(&e);
    (void)n;
    return r;
}

/* Numeric positions argument (array:remove): accepts an empty
 * sequence (no positions), a single integer, or a sequence of
 * integers; any non-integer raises XPTY0004. */
static int array_eval_positions(XPathContext* ctx, XPathASTNode* arg,
                                long long** out, size_t* out_n) {
    *out = NULL;
    *out_n = 0;
    struct leptris_xpath_result* r = xpath_evaluate(ctx, arg);
    if (!r) return 0;
    long long* arr = NULL;
    size_t n = 0, cap = 0;
    int ok = 1;
    if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value) {
        XPathNodeSet* ns = r->value.nodeset_value;
        for (size_t i = 0; i < ns->count && ok; i++) {
            const char* raw = xpath_synth_content(ns->nodes[i]);
            char* owned = NULL;
            if (!raw) {
                owned = get_node_text(ns->nodes[i]);
                raw = owned;
            }
            long long v = 0;
            if (!array_raw_to_int(raw, &v)) {
                fn40_err(ctx, "XPTY0004",
                         "array positions must be integers");
                ok = 0;
                free(owned);
                break;
            }
            free(owned);
            if (n == cap) {
                cap = cap ? cap * 2 : 8;
                long long* g = (long long*)realloc(arr,
                                                   cap * sizeof(long long));
                if (!g) { ok = 0; break; }
                arr = g;
            }
            arr[n++] = v;
        }
    } else if (r->type == XPATH_RESULT_NUMBER) {
        long long v = 0;
        if (r->is_int) {
            v = r->int_value;
        } else {
            double d = r->value.number_value;
            if (isnan(d) || isinf(d) || floor(d) != d) {
                fn40_err(ctx, "XPTY0004",
                         "array positions must be integers");
                ok = 0;
            } else if (d > 9.0e18 || d < -9.0e18) {
                fn40_err(ctx, "FOAY0001", "array position out of range");
                ok = 0;
            } else {
                v = (long long)d;
            }
        }
        if (ok) {
            arr = (long long*)malloc(sizeof(long long));
            if (arr) { arr[0] = v; n = 1; }
            else ok = 0;
        }
    } else if (!(r->type == XPATH_RESULT_NODESET)) {
        fn40_err(ctx, "XPTY0004", "array positions must be integers");
        ok = 0;
    }
    xpath_result_free(r);
    if (!ok) {
        free(arr);
        return 0;
    }
    *out = arr;
    *out_n = n;
    return 1;
}

/* array:remove($array, $positions) — drop the given 1-based positions
 * and renumber 1..m; duplicates are tolerated, any out-of-range
 * position is FOAY0001, the empty position sequence is a no-op. */
static struct leptris_xpath_result* fn_array_remove(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    MapEntries e = {0};
    if (!array_single_array_arg(ctx, args[0], &e)) return NULL;
    long long* positions = NULL;
    size_t npos = 0;
    if (!array_eval_positions(ctx, args[1], &positions, &npos)) {
        map_entries_free(&e);
        return NULL;
    }
    unsigned char* drop = (unsigned char*)calloc(e.n + 1, 1);
    if (!drop) {
        free(positions);
        map_entries_free(&e);
        return NULL;
    }
    for (size_t j = 0; j < npos; j++) {
        if (positions[j] < 1 ||
            (unsigned long long)positions[j] > (unsigned long long)e.n) {
            fn40_err(ctx, "FOAY0001", "array position out of bounds");
            free(drop);
            free(positions);
            map_entries_free(&e);
            return NULL;
        }
        drop[positions[j]] = 1;
    }
    free(positions);
    MapEntries out = {0};
    for (size_t i = 0; i < e.n; i++) {
        long k = i + 1;
        long parsed = strtol(e.k[i], NULL, 10);
        if (parsed >= 1 && (size_t)parsed <= e.n) k = parsed;
        if (k <= (long)e.n && drop[k]) continue;
        array_entries_push_raw(&out, e.v[i]);
    }
    free(drop);
    struct leptris_xpath_result* r = xpath_array_value(&out);
    map_entries_free(&out);
    map_entries_free(&e);
    (void)n;
    return r;
}

/* array:join($arrays as array(*)*) — concatenate the arrays in the
 * argument sequence into one dense array; every item must be an
 * array (XPTY0004), an empty argument sequence yields []. */
static struct leptris_xpath_result* fn_array_join(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    MapEntries out = {0};
    struct leptris_xpath_result* r = xpath_evaluate(ctx, args[0]);
    if (!r) return NULL;
    int ok = 1;
    if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value) {
        XPathNodeSet* ns = r->value.nodeset_value;
        for (size_t i = 0; i < ns->count && ok; i++) {
            const char* c = xpath_synth_content(ns->nodes[i]);
            if (!c || !xpath_carrier_is_array(c)) {
                fn40_err(ctx, "XPTY0004",
                         "array:join arguments must be arrays");
                ok = 0;
                break;
            }
            MapEntries e = {0};
            map_entries_decode(&e, c + 4);
            for (size_t j = 0; j < e.n; j++)
                array_entries_push_raw(&out, e.v[j]);
            map_entries_free(&e);
        }
    } else {
        fn40_err(ctx, "XPTY0004",
                 "array:join arguments must be arrays");
        ok = 0;
    }
    leptris_xpath_result_free(r);
    if (!ok) {
        map_entries_free(&out);
        return NULL;
    }
    struct leptris_xpath_result* res = xpath_array_value(&out);
    map_entries_free(&out);
    (void)n;
    return res;
}

/* array:subarray($array, $start, $length?) — positional slice with
 * 1-based start, renumbered 1..m; start must be in 1..n+1, a
 * negative length is FOAY0002 and an out-of-range length is
 * FOAY0001 (an empty-sequence length means "to the end"). */
static struct leptris_xpath_result* fn_array_subarray(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    MapEntries e = {0};
    if (!array_single_array_arg(ctx, args[0], &e)) return NULL;
    long long start = 0;
    if (!array_eval_int(ctx, args[1], &start)) {
        map_entries_free(&e);
        return NULL;
    }
    if (start < 1 || (unsigned long long)start > (unsigned long long)e.n + 1) {
        map_entries_free(&e);
        fn40_err(ctx, "FOAY0001", "array start position out of bounds");
        return NULL;
    }
    long long len = (long long)e.n - (start - 1);
    int has_len = n >= 3;
    if (has_len) {
        struct leptris_xpath_result* lr = xpath_evaluate(ctx, args[2]);
        if (!lr) {
            map_entries_free(&e);
            return NULL;
        }
        int is_empty = lr->type == XPATH_RESULT_NODESET &&
                       (!lr->value.nodeset_value ||
                        lr->value.nodeset_value->count == 0);
        xpath_result_free(lr);
        if (!is_empty) {
            if (!array_eval_int(ctx, args[2], &len)) {
                map_entries_free(&e);
                return NULL;
            }
            if (len < 0) {
                map_entries_free(&e);
                fn40_err(ctx, "FOAY0002", "array subarray length negative");
                return NULL;
            }
            long long avail = (long long)e.n - (start - 1);
            if (len > avail) {
                map_entries_free(&e);
                fn40_err(ctx, "FOAY0001",
                         "array subarray length out of bounds");
                return NULL;
            }
        }
    }
    MapEntries out = {0};
    for (long long pos = start; pos < start + len; pos++) {
        size_t idx = (size_t)(pos - 1);
        if (idx < e.n) array_entries_push_raw(&out, e.v[idx]);
    }
    struct leptris_xpath_result* r = xpath_array_value(&out);
    map_entries_free(&out);
    map_entries_free(&e);
    return r;
}

static struct leptris_xpath_result* fn_array_put(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    MapEntries e = {0};
    if (!array_single_array_arg(ctx, args[0], &e)) return NULL;
    long long idx = 0;
    if (!array_eval_int(ctx, args[1], &idx)) {
        map_entries_free(&e);
        return NULL;
    }
    if (idx < 1 || (unsigned long long)idx > (unsigned long long)e.n) {
        map_entries_free(&e);
        fn40_err(ctx, "FOAY0001", "array position out of bounds");
        return NULL;
    }
    char* v = array_encode_arg_value(ctx, args[2]);
    if (!v) {
        map_entries_free(&e);
        return NULL;
    }
    MapEntries out = {0};
    for (size_t i = 0; i < e.n; i++) {
        long parsed = strtol(e.k[i], NULL, 10);
        size_t p = (parsed >= 1 && (size_t)parsed <= e.n) ? (size_t)parsed
                                                          : i + 1;
        array_entries_push_raw(&out, p == (size_t)idx ? v : e.v[i]);
    }
    free(v);
    struct leptris_xpath_result* outv = xpath_array_value(&out);
    map_entries_free(&out);
    map_entries_free(&e);
    (void)n;
    return outv;
}

/* ---- parse-json (TODO.xslt-full/08D) ----
 * Compact recursive-descent JSON parser producing the shared
 * map/array representation: objects → keyed entries, arrays →
 * positional keys, scalars → their string form (value-level). */

typedef struct { const char* p; int ok; } JsonScan;

static void json_ws(JsonScan* s) {
    while (*s->p == ' ' || *s->p == '\t' || *s->p == '\n' || *s->p == '\r')
        s->p++;
}

/* Parse a JSON string literal into `out` (malloc'd, escapes
 * resolved for the common set). */
static int json_string(JsonScan* s, char** out) {
    *out = NULL;
    if (*s->p != '"') { s->ok = 0; return 0; }
    s->p++;
    size_t cap = 16, len = 0;
    char* b = (char*)malloc(cap);
    if (!b) { s->ok = 0; return 0; }
    while (*s->p && *s->p != '"') {
        char c = *s->p++;
        if (c == '\\' && *s->p) {
            char e = *s->p++;
            if (e == 'n') c = '\n';
            else if (e == 't') c = '\t';
            else if (e == 'r') c = '\r';
            else if (e == 'b') c = '\b';
            else if (e == 'f') c = '\f';
            else c = e;   /* \\ " / uXXXX (kept verbatim v1) */
        }
        if (len + 2 > cap) {
            cap *= 2;
            char* nb = (char*)realloc(b, cap);
            if (!nb) { free(b); s->ok = 0; return 0; }
            b = nb;
        }
        b[len++] = c;
    }
    if (*s->p != '"') { free(b); s->ok = 0; return 0; }
    s->p++;
    b[len] = '\0';
    *out = b;
    return 1;
}

/* Member value under `key`: scalars land directly; nested
 * containers are encoded as value strings (flat maps/arrays are
 * exact; nested-container RE-building is the documented v1 limit). */
static void json_value(JsonScan* s, void* b, const char* key);
static struct leptris_xpath_result* json_root(JsonScan* s);

static void json_value(JsonScan* s, void* b, const char* key) {
    json_ws(s);
    if (*s->p == '{' || *s->p == '[') {
        struct leptris_xpath_result* sub = json_root(s);
        if (sub) {
            char* sv = leptris_xpath_result_string(sub);
            if (b && key) {
                /* Nested container value: escape the aggregate
                 * carrier's entry separators (\x02/\x01) so the outer
                 * entry scan cannot stop inside it (the member/`?`
                 * wrap un-escapes on decode). */
                if (sv && xpath_carrier_is_agg(sv)) {
                    char* esc = NULL;
                    size_t el = 0, ec = 0;
                    map_seq_append_escaped(&esc, &el, &ec, sv, strlen(sv));
                    xpath_map_builder_add(b, key, esc ? esc : "");
                    free(esc);
                } else {
                    xpath_map_builder_add(b, key, sv ? sv : "");
                }
            }
            free(sv);
            leptris_xpath_result_free(sub);
            return;
        }
        s->ok = 0;
        return;
    }
    if (*s->p == '"') {
        char* v = NULL;
        if (json_string(s, &v)) {
            if (b && key) xpath_map_builder_add(b, key, v);
            free(v);
            return;
        }
        s->ok = 0;
        return;
    }
    const char* st = s->p;
    while (*s->p && *s->p != ',' && *s->p != '}' && *s->p != ']' &&
           *s->p != ' ' && *s->p != '\n')
        s->p++;
    if (s->p == st) { s->ok = 0; return; }
    size_t n = (size_t)(s->p - st);
    if (n == 4 && memcmp(st, "null", 4) == 0) {
        /* F&O default null option: the empty sequence. */
        if (b && key) xpath_map_builder_add(b, key, "\x05");
        return;
    }
    char* v = LEPTRIS_ALLOC_N(char, n + 1);
    if (v) {
        memcpy(v, st, n);
        v[n] = '\0';
        if (b && key) xpath_map_builder_add(b, key, v);
        free(v);
    }
}

/* Root value: a container's members parse DIRECTLY into the result
 * (never wrapped under a key — wrapping embedded a whole encoding
 * inside another, and the size/get delimiter scans then counted the
 * nested entries too). */
static struct leptris_xpath_result* json_root(JsonScan* s) {
    json_ws(s);
    if (*s->p == '{' || *s->p == '[') {
        int obj = (*s->p == '{');
        s->p++;
        void* b = obj ? xpath_map_builder_new() : xpath_array_builder_new();
        if (!b) { s->ok = 0; return NULL; }
        size_t idx = 1;
        json_ws(s);
        if ((obj && *s->p != '}') || (!obj && *s->p != ']')) {
            for (;;) {
                json_ws(s);
                char k[32];
                if (obj) {
                    char* ks = NULL;
                    if (!json_string(s, &ks)) break;
                    snprintf(k, sizeof(k), "%s", ks);
                    free(ks);
                    json_ws(s);
                    if (*s->p == ':') s->p++;
                } else {
                    snprintf(k, sizeof(k), "%zu", idx++);
                }
                json_value(s, b, k);
                json_ws(s);
                if (*s->p == ',') { s->p++; continue; }
                break;
            }
        }
        if ((obj && *s->p == '}') || (!obj && *s->p == ']')) s->p++;
        else s->ok = 0;
        return obj ? xpath_map_builder_finish(b)
                   : xpath_array_builder_finish(b);
    }
    if (*s->p == '"') {
        char* v = NULL;
        struct leptris_xpath_result* out = NULL;
        if (json_string(s, &v)) {
            out = xpath_result_new(XPATH_RESULT_STRING);
            if (out) out->value.string_value = v;
            else free(v);
        }
        return out;
    }
    const char* st = s->p;
    while (*s->p && *s->p != ' ' && *s->p != '\n' && *s->p != '}' &&
           *s->p != ']' && *s->p != ',')
        s->p++;
    if (s->p == st) { s->ok = 0; return NULL; }
    if ((size_t)(s->p - st) == 4 && memcmp(st, "null", 4) == 0) {
        /* F&O default null option: the empty sequence. */
        struct leptris_xpath_result* empty =
            xpath_result_new(XPATH_RESULT_NODESET);
        if (empty) empty->value.nodeset_value = xpath_nodeset_new();
        return empty;
    }
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_STRING);
    if (out) {
        out->value.string_value = LEPTRIS_ALLOC_N(
            char, (size_t)(s->p - st) + 1);
        if (out->value.string_value) {
            memcpy(out->value.string_value, st, (size_t)(s->p - st));
            out->value.string_value[s->p - st] = '\0';
        }
    }
    return out;
}

static struct leptris_xpath_result* fn_parse_json(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    char* in = re_str_arg(ctx, args, 0);
    struct leptris_xpath_result* out = NULL;
    if (in) {
        JsonScan s = { in, 1 };
        out = json_root(&s);
        free(in);
    }
    if (!out) {
        out = xpath_result_new(XPATH_RESULT_NODESET);
        if (out) out->value.nodeset_value = xpath_nodeset_new();
    }
    (void)n;
    return out;
}

/* json-to-xml (08 final slice): canonical fn: vocabulary. Values
 * classify by lexical form; the XML is built as text and parsed
 * into a scratch doc; the ROOT ELEMENT rides the nodeset. */
static void xml_esc(char** buf, size_t* len, size_t* cap,
                    const char* s) {
    for (const char* p = s ? s : ""; *p; p++) {
        const char* rep = NULL;
        if (*p == '&') rep = "&amp;";
        else if (*p == '<') rep = "&lt;";
        else if (*p == '>') rep = "&gt;";
        else if (*p == '"') rep = "&quot;";
        size_t need = rep ? strlen(rep) : 1;
        while (*len + need + 1 > *cap) {
            *cap *= 2;
            char* nb = (char*)realloc(*buf, *cap);
            if (!nb) return;
            *buf = nb;
        }
        if (rep) { memcpy(*buf + *len, rep, need); *len += need; }
        else (*buf)[(*len)++] = *p;
    }
    (*buf)[*len] = '\0';
}

static void xml_add(char** buf, size_t* len, size_t* cap,
                    const char* s) {
    size_t need = strlen(s);
    while (*len + need + 1 > *cap) {
        *cap *= 2;
        char* nb = (char*)realloc(*buf, *cap);
        if (!nb) return;
        *buf = nb;
    }
    memcpy(*buf + *len, s, need);
    *len += need;
    (*buf)[*len] = '\0';
}

static const char* jtype_of(const char* v) {
    if (!v || !*v) return "string";
    if (strcmp(v, "true") == 0 || strcmp(v, "false") == 0)
        return "boolean";
    if (strcmp(v, "null") == 0) return "null";
    char* end = NULL;
    strtod(v, &end);
    return (end && *end == '\0') ? "number" : "string";
}

static struct leptris_xpath_result* fn_json_to_xml(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    char* in = re_str_arg(ctx, args, 0);
    struct leptris_xpath_result* out =
        xpath_result_new(XPATH_RESULT_NODESET);
    if (!out) { free(in); return NULL; }
    out->value.nodeset_value = xpath_nodeset_new();
    if (!out->value.nodeset_value) { free(in); return out; }
    if (!in) return out;
    JsonScan s = { in, 1 };
    struct leptris_xpath_result* root = json_root(&s);
    free(in);
    if (!root) return out;
    size_t cap = 256, len = 0;
    char* xml = (char*)malloc(cap);
    if (!xml) { leptris_xpath_result_free(root); return out; }
    xml[0] = '\0';
    if (root->type == XPATH_RESULT_STRING &&
        root->value.string_value) {
        const char* ty = jtype_of(root->value.string_value);
        xml_add(&xml, &len, &cap, "<string>");
        xml_esc(&xml, &len, &cap, root->value.string_value);
        xml_add(&xml, &len, &cap, "</string>");
        (void)ty;
    } else if (root->type == XPATH_RESULT_NODESET &&
               root->value.nodeset_value &&
               root->value.nodeset_value->count > 0) {
        const char* content =
            xpath_synth_content(root->value.nodeset_value->nodes[0]);
        MapEntries e = {0};
        if (content && strncmp(content, "\x03MAP", 4) == 0)
            map_entries_decode(&e, content + 4);
        xml_add(&xml, &len, &cap,
                "<map xmlns=\"http://www.w3.org/2005/xpath-functions\">");
        for (size_t i = 0; i < e.n; i++) {
            const char* tag = jtype_of(e.v[i]);
            xml_add(&xml, &len, &cap, "<");
            xml_add(&xml, &len, &cap, tag);
            xml_add(&xml, &len, &cap, " key=\"");
            xml_esc(&xml, &len, &cap, e.k[i]);
            xml_add(&xml, &len, &cap, "\">");
            xml_esc(&xml, &len, &cap, e.v[i]);
            xml_add(&xml, &len, &cap, "</");
            xml_add(&xml, &len, &cap, tag);
            xml_add(&xml, &len, &cap, ">");
        }
        xml_add(&xml, &len, &cap, "</map>");
        map_entries_free(&e);
    }
    leptris_xpath_result_free(root);
    LeptrisDocument doc = leptris_parse_string(xml, len, NULL);
    free(xml);
    if (doc) {
        LeptrisElement rel = leptris_document_root(doc);
        if (rel) xpath_nodeset_add(out->value.nodeset_value,
                                   (LeptrisNodeRef)rel);
    }
    (void)n;
    return out;
}

/* ---- registration (OCP: one call from the standard init) ---- */


/* xml-to-json (08): walk the canonical fn: vocabulary back into
 * the shared map representation — members add under @key; nested
 * map/array elements recurse; scalars take the element text. */
static void fnxml_walk(LeptrisElement el, void* b);

static void fnxml_children(LeptrisElement el, void* b) {
    for (LeptrisElement c = leptris_element_first_child_any(el); c;
         c = (LeptrisElement)leptris_element_next_sibling_any(c)) {
        if (leptris_node_get_type((LeptrisNodeRef)c) ==
            LEPTRIS_NODE_TYPE_ELEMENT)
            fnxml_walk(c, b);
    }
}

static void fnxml_walk(LeptrisElement el, void* b) {
    const char* name = leptris_element_name(el);
    if (!name) return;
    const char* key = leptris_element_attribute(el, "key");
    if (strcmp(name, "map") == 0 || strcmp(name, "array") == 0) {
        int is_array = (strcmp(name, "array") == 0);
        void* sub = is_array ? xpath_array_builder_new()
                             : xpath_map_builder_new();
        fnxml_children(el, sub);
        struct leptris_xpath_result* r = is_array
            ? xpath_array_builder_finish(sub)
            : xpath_map_builder_finish(sub);
        if (r) {
            char* sv = leptris_xpath_result_string(r);
            if (b && key) {
                if (sv && xpath_carrier_is_agg(sv)) {
                    char* esc = NULL;
                    size_t el = 0, ec = 0;
                    map_seq_append_escaped(&esc, &el, &ec, sv, strlen(sv));
                    xpath_map_builder_add(b, key, esc ? esc : "");
                    free(esc);
                } else {
                    xpath_map_builder_add(b, key, sv ? sv : "");
                }
            }
            free(sv);
            leptris_xpath_result_free(r);
        }
        return;
    }
    const char* t = leptris_element_text(el);
    if (b && key) xpath_map_builder_add(b, key, t ? t : "");
}

static struct leptris_xpath_result* fn_xml_to_json(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    struct leptris_xpath_result* r = xpath_evaluate(ctx, args[0]);
    struct leptris_xpath_result* out =
        xpath_result_new(XPATH_RESULT_NODESET);
    if (!out) { if (r) leptris_xpath_result_free(r); return NULL; }
    out->value.nodeset_value = xpath_nodeset_new();
    if (!out->value.nodeset_value) {
        if (r) leptris_xpath_result_free(r);
        return out;
    }
    if (r && r->type == XPATH_RESULT_NODESET && r->value.nodeset_value) {
        for (size_t i = 0; i < r->value.nodeset_value->count; i++) {
            LeptrisNodeRef nd = r->value.nodeset_value->nodes[i];
            if (!nd || leptris_node_get_type(nd) !=
                           LEPTRIS_NODE_TYPE_ELEMENT)
                continue;
            void* b = xpath_map_builder_new();
            fnxml_children((LeptrisElement)nd, b);
            struct leptris_xpath_result* m = xpath_map_builder_finish(b);
            if (m && m->value.nodeset_value &&
                m->value.nodeset_value->count > 0) {
                /* Ownership transfer: m's nodeset OWNS the synthetic
                 * map node — moving the pointer to `out` without
                 * disowning left a dangling free (map:get read a
                 * freed node and found nothing). */
                xpath_nodeset_add(out->value.nodeset_value,
                                  m->value.nodeset_value->nodes[0]);
                m->value.nodeset_value->count = 0;
                m->value.nodeset_value->owns_synthetic_text = 0;
                out->value.nodeset_value->owns_synthetic_text = 1;
                out->value.nodeset_value->is_sequence = 1;
            }
            if (m) leptris_xpath_result_free(m);
        }
    }
    if (r) leptris_xpath_result_free(r);
    (void)n;
    return out;
}

/* fn:serialize (08 final / F&O 3.1 §14.3.3 JSON output method):
 * recursive JSON serialization over the shared aggregate
 * representation:
 *   map carrier   "\x03MAP" + entries            -> {"key":value,...}
 *   array carrier "\x03LST" + positional entries -> [value,...]
 *   sequence value "\x05"-framed items           -> null (empty), the
 *                                                   item (one), SERE0023
 *                                                   (more than one)
 *   atomic lexical                               -> number/boolean/null
 *                                                   literal or JSON string
 *   node                                         -> JSON string holding
 *                                                   the node's XML
 *                                                   serialization
 *                                                   (json-node-output-method
 *                                                   default "xml")
 * Other output methods keep v1 string() of the item. */
static int json_reserve(char** buf, size_t* len, size_t* cap, size_t need) {
    if (*len + need + 1 <= *cap) return 1;
    size_t nc = *cap ? *cap : 64;
    while (nc < *len + need + 1) nc *= 2;
    char* nb = (char*)realloc(*buf, nc);
    if (!nb) return 0;
    *buf = nb;
    *cap = nc;
    return 1;
}

static void json_ch(char** buf, size_t* len, size_t* cap, char c) {
    if (!json_reserve(buf, len, cap, 1)) return;
    (*buf)[(*len)++] = c;
    (*buf)[*len] = '\0';
}

static void json_raw(char** buf, size_t* len, size_t* cap, const char* s) {
    size_t n = strlen(s);
    if (!json_reserve(buf, len, cap, n)) return;
    memcpy(*buf + *len, s, n);
    *len += n;
    (*buf)[*len] = '\0';
}

/* JSON string escaping (RFC 8259; solidus escaped as \/ like the
 * reference serializers' default) — writes INTO the buffer without
 * the surrounding quotes. */
static void json_out(char** buf, size_t* len, size_t* cap,
                     const char* s) {
    for (const char* p = s ? s : ""; *p; p++) {
        const char* rep = NULL;
        char unibuf[8];
        unsigned char uc = (unsigned char)*p;
        if (uc == '"') rep = "\\\"";
        else if (uc == '\\') rep = "\\\\";
        else if (uc == '/') rep = "\\/";
        else if (uc == '\n') rep = "\\n";
        else if (uc == '\t') rep = "\\t";
        else if (uc == '\r') rep = "\\r";
        else if (uc == '\b') rep = "\\b";
        else if (uc == '\f') rep = "\\f";
        else if (uc < 0x20) {
            snprintf(unibuf, sizeof(unibuf), "\\u%04x", (unsigned)uc);
            rep = unibuf;
        }
        if (rep) {
            size_t need = strlen(rep);
            if (!json_reserve(buf, len, cap, need)) return;
            memcpy(*buf + *len, rep, need);
            *len += need;
        } else {
            if (!json_reserve(buf, len, cap, 1)) return;
            (*buf)[(*len)++] = (char)uc;
        }
    }
    if (*buf) (*buf)[*len] = '\0';
}

static void json_quoted(char** buf, size_t* len, size_t* cap,
                        const char* s) {
    json_ch(buf, len, cap, '"');
    json_out(buf, len, cap, s);
    json_ch(buf, len, cap, '"');
}

/* XML serialization of one XPath node (json-node-output-method
 * "xml"): elements via the DOM serializer, comment/PI markup,
 * text/CDATA content, synthetic attribute name="value". Returns a
 * malloc'd string. */
static char* json_node_xml(void* nd) {
    if (!nd) return leptris_strdup("");
    int ty = (int)XPATH_NODE_TYPE(nd);
    switch (ty) {
        case LEPTRIS_NODE_TYPE_ELEMENT: {
            char* s = leptris_element_serialize((LeptrisElement)nd, NULL);
            return s ? s : leptris_strdup("");
        }
        case LEPTRIS_NODE_TYPE_TEXT: {
            const char* t =
                leptris_text_node_get_content((LeptrisNodeRef)nd);
            return leptris_strdup(t ? t : "");
        }
        case LEPTRIS_NODE_TYPE_COMMENT: {
            const char* c =
                leptris_comment_node_get_content((LeptrisNodeRef)nd);
            const char* t = c ? c : "";
            size_t tn = strlen(t);
            char* out = (char*)malloc(tn + 8);
            if (!out) return NULL;
            memcpy(out, "<!--", 4);
            memcpy(out + 4, t, tn);
            memcpy(out + 4 + tn, "-->", 4);
            return out;
        }
        case LEPTRIS_NODE_TYPE_CDATA: {
            const char* c =
                leptris_cdata_node_get_content((LeptrisNodeRef)nd);
            const char* t = c ? c : "";
            size_t tn = strlen(t);
            char* out = (char*)malloc(tn + 14);
            if (!out) return NULL;
            memcpy(out, "<![CDATA[", 9);
            memcpy(out + 9, t, tn);
            memcpy(out + 9 + tn, "]]>", 4);
            return out;
        }
        case LEPTRIS_NODE_TYPE_PI: {
            const char* tg =
                leptris_pi_node_get_target((LeptrisNodeRef)nd);
            const char* d =
                leptris_pi_node_get_data((LeptrisNodeRef)nd);
            const char* tgs = tg ? tg : "";
            const char* ds = d ? d : "";
            size_t tgl = strlen(tgs), dl = strlen(ds);
            int sp = (dl > 0) ? 1 : 0;
            char* out = (char*)malloc(tgl + dl + 6);
            if (!out) return NULL;
            memcpy(out, "<?", 2);
            memcpy(out + 2, tgs, tgl);
            if (sp) out[2 + tgl] = ' ';
            memcpy(out + 2 + tgl + sp, ds, dl);
            memcpy(out + 2 + tgl + sp + dl, "?>", 3);
            return out;
        }
        case LEPTRIS_NODE_ATTRIBUTE: {
            LeptrisAttributeNode* a = (LeptrisAttributeNode*)nd;
            const char* nm = a->name ? a->name : "";
            const char* vl = a->value ? a->value : "";
            size_t nl = strlen(nm), vll = strlen(vl);
            char* out = (char*)malloc(nl + vll + 4);
            if (!out) return NULL;
            memcpy(out, nm, nl);
            out[nl] = '=';
            out[nl + 1] = '"';
            memcpy(out + nl + 2, vl, vll);
            out[nl + 2 + vll] = '"';
            out[nl + 3 + vll] = '\0';
            return out;
        }
        case LEPTRIS_NODE_NAMESPACE: {
            LeptrisNamespaceNode* ns = (LeptrisNamespaceNode*)nd;
            return leptris_strdup(ns->uri ? ns->uri : "");
        }
        default:
            return get_node_text(nd);
    }
}

/* Serialize one stored aggregate VALUE (map entry value / array
 * member) as JSON. A nested map/array is stored one-level escaped
 * (byte-stuffing ESC, xpath_carrier.h) — unwrap exactly one level and
 * recurse on the raw carrier. Returns 0 when the value is a sequence
 * of more than one item (SERE0023 — the caller reports the error). */
static int json_ser_value(char** buf, size_t* len, size_t* cap,
                          const char* v, int depth);
static int json_ser_child(char** buf, size_t* len, size_t* cap,
                          const char* stored, int depth) {
    if (stored && stored[0] == '\x03' &&
        (xpath_carrier_is_map(stored) || xpath_carrier_is_array(stored))) {
        char* raw = leptris_strdup(stored);
        if (!raw) return 0;
        xpath_agg_unescape_inplace(raw);
        int ok = json_ser_value(buf, len, cap, raw, depth);
        free(raw);
        return ok;
    }
    return json_ser_value(buf, len, cap, stored, depth);
}
static int json_ser_value(char** buf, size_t* len, size_t* cap,
                          const char* v, int depth) {
    if (depth > 32) return 0;
    v = v ? v : "";
    /* stored atomic marks keep type info for coercion; JSON sees the
     * clean lexical (numbers stay unquoted). Boolean values carry the
     * short \x03B mark payload and serialize as JSON literals. */
    if (v[0] == '\x03' && v[1] == 'B') {
        int truth = v[2] == 't' || v[2] == 'T' || v[2] == '1';
        json_raw(buf, len, cap, truth ? "true" : "false");
        return 1;
    }
    if (v[0] == '\x03' && v[1] && map_atom_type_for_mark(v[1]) &&
        !xpath_carrier_is_agg(v) && !xpath_carrier_is_fn(v) &&
        !(v[1] == 'E' && (v[2] == '\0' || v[2] == '\x01' ||
                          v[2] == '\x02')))
        v += 2;
    if (v[0] == '\x05') {
        char** items = NULL;
        size_t n = 0;
        if (xpath_map_seq_items(v, &items, &n)) {
            int ok = 1;
            if (n == 0) json_raw(buf, len, cap, "null");
            else if (n == 1)
                ok = json_ser_value(buf, len, cap, items[0], depth + 1);
            else
                ok = 0;
            for (size_t i = 0; i < n; i++) free(items[i]);
            free(items);
            return ok;
        }
    }
    if (v[0] == '\x03' &&
        (xpath_carrier_is_map(v) || xpath_carrier_is_array(v))) {
        MapEntries e = {0};
        map_entries_decode(&e, v + 4);
        int ok = 1;
        if (xpath_carrier_is_array(v)) {
            size_t maxi = 0;
            for (size_t i = 0; i < e.n; i++) {
                long k = strtol(e.k[i], NULL, 10);
                if (k > 0 && (size_t)k > maxi) maxi = (size_t)k;
            }
            json_ch(buf, len, cap, '[');
            for (size_t idx = 1; idx <= maxi && ok; idx++) {
                char key[24];
                snprintf(key, sizeof(key), "%zu", idx);
                const char* val = "";
                for (size_t i = 0; i < e.n; i++)
                    if (strcmp(e.k[i], key) == 0) { val = e.v[i]; break; }
                if (idx > 1) json_ch(buf, len, cap, ',');
                ok = json_ser_child(buf, len, cap, val, depth + 1);
            }
            json_ch(buf, len, cap, ']');
        } else {
            json_ch(buf, len, cap, '{');
            for (size_t i = 0; i < e.n && ok; i++) {
                if (i) json_ch(buf, len, cap, ',');
                json_quoted(buf, len, cap, e.k[i]);
                json_ch(buf, len, cap, ':');
                ok = json_ser_child(buf, len, cap, e.v[i], depth + 1);
            }
            json_ch(buf, len, cap, '}');
        }
        map_entries_free(&e);
        return ok;
    }
    const char* ty = jtype_of(v);
    if (strcmp(ty, "string") == 0) {
        json_quoted(buf, len, cap, v);
        return 1;
    }
    json_raw(buf, len, cap, v);
    return 1;
}

static int fn40_ser_put(char** buf, size_t* len, size_t* cap,
                        const char* s, size_t n) {
    if (!s || !n) return 1;
    if (*len + n + 1 > *cap) {
        size_t nc = *cap ? *cap : 64;
        while (nc < *len + n + 1) nc *= 2;
        char* g = (char*)realloc(*buf, nc);
        if (!g) return 0;
        *buf = g;
        *cap = nc;
    }
    memcpy(*buf + *len, s, n);
    *len += n;
    (*buf)[*len] = '\0';
    return 1;
}

static struct leptris_xpath_result* fn_serialize(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    struct leptris_xpath_result* item = xpath_evaluate(ctx, args[0]);
    if (!item) return NULL;
    int json = 0;
    if (n >= 2) {
        char* key = leptris_strdup("method");
        struct leptris_xpath_result* opt =
            xpath_evaluate(ctx, args[1]);
        char* m = xpath_map_lookup_result(opt, key);
        free(key);
        if (opt) leptris_xpath_result_free(opt);
        json = m && strcmp(m, "json") == 0;
        free(m);
    }
    if (!json) {
        /* XML output method: real DOM nodes serialize as their markup
         * (element subtree / comment / PI / text / document children);
         * atomic and synthetic-carrier values keep their string value. */
        char* sv = NULL;
        if (item->type == XPATH_RESULT_NODESET &&
            item->value.nodeset_value) {
            XPathNodeSet* ns = item->value.nodeset_value;
            int any_real = 0;
            for (size_t i = 0; i < ns->count; i++) {
                int ty = (int)XPATH_NODE_TYPE(ns->nodes[i]);
                if (ty != (int)LEPTRIS_NODE_TEXT) {
                    any_real = 1;
                    break;
                }
            }
            if (any_real) {
                char* b = NULL;
                size_t bl = 0, bc = 0;
                int ok = 1;
                for (size_t i = 0; i < ns->count && ok; i++) {
                    void* nd = ns->nodes[i];
                    int ty = (int)XPATH_NODE_TYPE(nd);
                    if (ty == (int)LEPTRIS_NODE_TYPE_DOCUMENT) {
                        for (LeptrisNodeRef c =
                                 leptris_node_first_child((LeptrisNodeRef)nd);
                             c && ok; c = leptris_node_next_sibling(c)) {
                            char* part = json_node_xml(c);
                            ok = part &&
                                 fn40_ser_put(&b, &bl, &bc, part,
                                              strlen(part));
                            free(part);
                        }
                    } else if (ty == (int)LEPTRIS_NODE_TEXT) {
                        char* part = get_node_text(nd);
                        ok = part &&
                             fn40_ser_put(&b, &bl, &bc, part,
                                          strlen(part));
                        free(part);
                    } else {
                        char* part = json_node_xml(nd);
                        ok = part &&
                             fn40_ser_put(&b, &bl, &bc, part,
                                          strlen(part));
                        free(part);
                    }
                }
                if (ok) sv = b ? b : leptris_strdup("");
                else free(b);
            }
        }
        if (!sv) sv = leptris_xpath_result_string(item);
        leptris_xpath_result_free(item);
        struct leptris_xpath_result* out =
            xpath_result_new(XPATH_RESULT_STRING);
        if (out) out->value.string_value = sv ? sv : leptris_strdup("");
        return out;
    }
    size_t cap = 64, len = 0;
    char* buf = (char*)malloc(cap);
    if (!buf) { leptris_xpath_result_free(item); return NULL; }
    buf[0] = '\0';
    int ok = 1;
    const char* ecode = "SERE0023";
    const char* emsg = "serialize: JSON output expects a single item";
    if (item->type == XPATH_RESULT_NODESET) {
        XPathNodeSet* ns = item->value.nodeset_value;
        size_t cnt = ns ? ns->count : 0;
        if (cnt == 0) {
            json_raw(&buf, &len, &cap, "null");
        } else if (cnt > 1) {
            ok = 0;
        } else {
            void* nd = ns->nodes[0];
            const char* content = xpath_synth_content(nd);
            if (content && xpath_carrier_is_agg(content)) {
                ok = json_ser_value(&buf, &len, &cap, content, 0);
            } else if (content && content[0] == '\x03' &&
                       content[1] == 'P') {
                void* cn = xpath_carrier_node_of(content);
                char* xml = json_node_xml(cn ? cn : nd);
                json_quoted(&buf, &len, &cap, xml ? xml : "");
                free(xml);
            } else if (content) {
                if (content[0] == '\x05')
                    ok = json_ser_value(&buf, &len, &cap, content, 0);
                else {
                    char* t = get_node_text(nd);
                    json_quoted(&buf, &len, &cap, t ? t : "");
                    free(t);
                }
            } else {
                char* xml = json_node_xml(nd);
                json_quoted(&buf, &len, &cap, xml ? xml : "");
                free(xml);
            }
        }
    } else if (item->type == XPATH_RESULT_STRING) {
        json_quoted(&buf, &len, &cap, item->value.string_value);
    } else if (item->type == XPATH_RESULT_BOOLEAN) {
        json_raw(&buf, &len, &cap,
                 item->value.boolean_value ? "true" : "false");
    } else if (item->type == XPATH_RESULT_NUMBER) {
        double d = item->value.number_value;
        if (isnan(d) || isinf(d)) {
            ok = 0;
            ecode = "SERE0020";
            emsg = "serialize: NaN/Infinity is not a JSON number";
        } else {
            char* t = xpath_number_to_string(d);
            json_raw(&buf, &len, &cap, t ? t : "0");
            free(t);
        }
    } else {
        char* sv = leptris_xpath_result_string(item);
        json_quoted(&buf, &len, &cap, sv ? sv : "");
        free(sv);
    }
    leptris_xpath_result_free(item);
    if (!ok) {
        free(buf);
        return fn40_err(ctx, ecode, emsg);
    }
    struct leptris_xpath_result* out =
        xpath_result_new(XPATH_RESULT_STRING);
    if (!out) { free(buf); return NULL; }
    out->value.string_value = buf;
    return out;
}

/* ---- function items: metadata + HOF combiners (TODO 07B) ---- */

/* Shared call seam (evaluator_operators.c): dispatch a closure
 * content string with string arguments. */
extern struct leptris_xpath_result* xpath_call_function_item(
    XPathContext* ctx, const char* cc, char** argv, size_t argc);

/* Closure content of a function-item argument (first sequence
 * member's text), or NULL. Caller frees. */
static char* fn_item_content(XPathContext* ctx, XPathASTNode** args,
                             size_t i) {
    struct leptris_xpath_result* r = xpath_evaluate(ctx, args[i]);
    if (!r) return NULL;
    char* out = NULL;
    if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value &&
        r->value.nodeset_value->count > 0) {
        out = get_node_text(r->value.nodeset_value->nodes[0]);
    }
    xpath_result_free(r);
    return out;
}

static int fn_result_truthy(const struct leptris_xpath_result* r) {
    if (!r) return 0;
    switch (r->type) {
        case XPATH_RESULT_BOOLEAN:
            return r->value.boolean_value;
        case XPATH_RESULT_NUMBER:
            return r->value.number_value != 0.0 &&
                   !isnan(r->value.number_value);
        case XPATH_RESULT_STRING:
            return r->value.string_value && r->value.string_value[0];
        case XPATH_RESULT_NODESET:
            return r->value.nodeset_value &&
                   r->value.nodeset_value->count > 0;
        default:
            return 0;
    }
}

/* fn:function-lookup(name, arity): the named function as an item,
 * or the empty sequence. The name may carry an fn: prefix (the
 * XPath 3.x argument is a QName in the fn namespace). */
static struct leptris_xpath_result* fn_function_lookup(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    (void)n;
    struct leptris_xpath_result* nr = xpath_evaluate(ctx, args[0]);
    if (!nr) return NULL;
    /* A QName atom carries the resolved expanded name in decimal_lex:
     * prefer it so a prefix bound to the xpath-functions namespace
     * (xs:QName('p:abs') with p -> fn-ns) still names the standard
     * registry; unresolvable QNames fall back to the lexical. */
    char* name = nr->decimal_lex ? leptris_strdup(nr->decimal_lex)
                                 : scalar_str(nr);
    xpath_result_free(nr);
    if (!name) return NULL;

    double arity = 0;
    struct leptris_xpath_result* ar = xpath_evaluate(ctx, args[1]);
    if (ar) {
        if (ar->type == XPATH_RESULT_NUMBER) {
            arity = ar->value.number_value;
        } else {
            char* s = scalar_str(ar);
            if (s) { arity = atof(s); free(s); }
        }
        xpath_result_free(ar);
    }

    const char* bare = name;
    char math_bare[192];
    int known_ns = 1;
    if (strncmp(bare, "fn:", 3) == 0) {
        bare += 3;
    } else if (bare[0] == '{') {
        /* xs:QName('fn:abs') carries the canonical Clark form
         * {uri}local since the XSD CTA QName work (4b3919b8); the
         * function-lookup argument is an xs:QName, so resolve the
         * braced URI: the fn namespace names the default function
         * registry and the math namespace its "math:" family keys. */
        const char* close = strchr(bare + 1, '}');
        if (close) {
            static const char k_fn_ns[] =
                "http://www.w3.org/2005/xpath-functions";
            static const char k_math_ns[] =
                "http://www.w3.org/2005/xpath-functions/math";
            size_t ul = (size_t)(close - (bare + 1));
            if (ul == sizeof(k_fn_ns) - 1 &&
                strncmp(bare + 1, k_fn_ns, ul) == 0) {
                bare = close + 1;
            } else if (ul == sizeof(k_math_ns) - 1 &&
                       strncmp(bare + 1, k_math_ns, ul) == 0) {
                snprintf(math_bare, sizeof(math_bare), "math:%s",
                         close + 1);
                bare = math_bare;
            } else {
                known_ns = 0;
            }
        }
    }

    struct leptris_xpath_result* out = seq_new();
    if (out && known_ns) {
        XPathFunctionDef* def = ctx->function_registry
            ? xpath_function_registry_get(ctx->function_registry, bare)
            : NULL;
        /* fn:error is dispatched specially on call paths and is not
         * in the registry; expose its arity-0..3 function items here
         * (fn-error-40-003: function-lookup(xs:QName('fn:error'), 1)). */
        int known_error = strcmp(bare, "error") == 0 &&
                          arity >= 0 && arity <= 3;
        if (known_error ||
            (def && arity >= (double)def->min_args &&
             (def->max_args < 0 || arity <= (double)def->max_args))) {
            char ref[192];
            snprintf(ref, sizeof(ref), "\x03" "FR%s#%ld", bare,
                     arity < 0 ? 0 : (long)arity);
            seq_push_str(out, ref);
        }
    }
    free(name);
    return out;
}

/* fn:function-name($f): fn:local-name for named references; the
 * empty sequence for anonymous closures. */
static struct leptris_xpath_result* fn_function_name(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    (void)n;
    char* cc = fn_item_content(ctx, args, 0);
    struct leptris_xpath_result* out;
    if (cc && strncmp(cc, "\x03" "FR", 3) == 0) {
        const char* nm = cc + 3;
        const char* hash = strchr(nm, '#');
        size_t len = hash ? (size_t)(hash - nm) : strlen(nm);
        out = xpath_result_new(XPATH_RESULT_STRING);
        if (out) {
            /* The stored name is the lexical QName verbatim
             * ("fn:node-name" / "local:add") — no fn: prefixing:
             * QT3 pins fn:node-name#0 -> "fn:node-name", and a
             * user function must keep its own prefix. */
            char* buf = LEPTRIS_ALLOC_N(char, len + 1);
            if (buf) {
                memcpy(buf, nm, len);
                buf[len] = 0;
                out->value.string_value = buf;
                /* F&O xs:QName result: resolve the prefix to the
                 * canonical expanded name ({uri}local) that QName
                 * equality and map keys compare (#2612 slice 30:
                 * function-name(abs#1) = xs:QName("fn:abs")). */
                const char* uri = NULL;
                const char* colon = (const char*)memchr(nm, ':', len);
                char prefix[40];
                if (colon) {
                    size_t pl = (size_t)(colon - nm);
                    if (pl >= sizeof(prefix)) pl = sizeof(prefix) - 1;
                    memcpy(prefix, nm, pl);
                    prefix[pl] = '\0';
                    if (strcmp(prefix, "fn") == 0)
                        uri = "http://www.w3.org/2005/xpath-functions";
                    else if (strcmp(prefix, "math") == 0)
                        uri = "http://www.w3.org/2005/xpath-functions/math";
                    else if (strcmp(prefix, "local") == 0)
                        uri = "http://www.w3.org/2005/xquery-local-functions";
                    else if (ctx)
                        uri = xq_qname_prefix_uri(ctx, prefix, pl);
                } else if (len > 0 && nm[0] != '{') {
                    /* unprefixed built-in reference (abs#1, concat#2) */
                    uri = "http://www.w3.org/2005/xpath-functions";
                }
                out->atomic_type = "xs:QName";
                if (len > 0 && nm[0] == '{') {
                    out->decimal_lex = LEPTRIS_ALLOC_N(char, len + 1);
                    if (out->decimal_lex) {
                        memcpy(out->decimal_lex, nm, len);
                        out->decimal_lex[len] = '\0';
                    }
                } else if (uri) {
                    out->decimal_lex = xq_qname_canonical(buf, uri);
                }
            }
        }
    } else {
        out = seq_new();
    }
    free(cc);
    return out;
}

/* ---- fn:partial-apply ($function, $args) — XPath 4.0 ----
 * Carrier: "\x03FP" + "<base_len>:<base><nbind>:" + per binding
 * "<pos>:<vlen>:<vbytes>".  base is the original function-item
 * carrier (\x03FR name#arity, \x03FN closure, or a dense-array
 * \x03MAP item callable); positions outside 1..base_arity were
 * dropped at construction, and the resulting arity is
 * base_arity - nbind. */
int xpath_partial_unpack(const char* cc, char** base_out, long** pos_out,
                         char*** val_out, size_t* n_out) {
    if (base_out) *base_out = NULL;
    if (pos_out) *pos_out = NULL;
    if (val_out) *val_out = NULL;
    if (n_out) *n_out = 0;
    if (!cc || strncmp(cc, "\x03" "FP", 3) != 0) return 0;
    const char* p = cc + 3;
    char* end = NULL;
    unsigned long bl = strtoul(p, &end, 10);
    if (end == p || *end != ':') return 0;
    p = end + 1;
    if (strlen(p) < bl) return 0;
    char* base = (char*)malloc(bl + 1);
    if (!base) return 0;
    memcpy(base, p, bl);
    base[bl] = '\0';
    p += bl;
    unsigned long nb = strtoul(p, &end, 10);
    if (end == p || *end != ':') { free(base); return 0; }
    p = end + 1;
    long* pos = nb ? (long*)calloc(nb, sizeof(long)) : NULL;
    char** val = nb ? (char**)calloc(nb, sizeof(char*)) : NULL;
    if (nb && (!pos || !val)) { free(base); free(pos); free(val); return 0; }
    for (unsigned long i = 0; i < nb; i++) {
        long k = strtol(p, &end, 10);
        if (end == p || *end != ':') goto pa_fail;
        p = end + 1;
        unsigned long vl = strtoul(p, &end, 10);
        if (end == p || *end != ':') goto pa_fail;
        p = end + 1;
        if (strlen(p) < vl) goto pa_fail;
        char* v = (char*)malloc(vl + 1);
        if (!v) goto pa_fail;
        memcpy(v, p, vl);
        v[vl] = '\0';
        p += vl;
        pos[i] = k;
        val[i] = v;
    }
    if (base_out) *base_out = base; else free(base);
    if (pos_out) *pos_out = pos; else free(pos);
    if (val_out) *val_out = val;
    else { for (unsigned long i = 0; i < nb; i++) free(val[i]); free(val); }
    if (n_out) *n_out = (size_t)nb;
    return 1;
pa_fail:
    free(base);
    if (pos) free(pos);
    if (val) { for (unsigned long i = 0; i < nb; i++) free(val[i]); free(val); }
    return 0;
}

/* Arity of a function-item carrier: FR name#arity, FN closure params,
 * dense-array item (1), or a partial-application carrier (base arity
 * minus the in-range bound positions). */
size_t xpath_fn_carrier_arity(const char* cc) {
    if (!cc) return 0;
    if (strncmp(cc, "\x03" "FP", 3) == 0) {
        char* base = NULL;
        long* pos = NULL;
        char** val = NULL;
        size_t n = 0;
        if (!xpath_partial_unpack(cc, &base, &pos, &val, &n)) return 0;
        size_t full = xpath_fn_carrier_arity(base);
        size_t inrange = 0;
        for (size_t i = 0; i < n; i++)
            if (pos[i] >= 1 && (size_t)pos[i] <= full) inrange++;
        free(base);
        free(pos);
        for (size_t i = 0; i < n; i++) free(val[i]);
        free(val);
        return full > inrange ? full - inrange : 0;
    }
    if (strncmp(cc, "\x03" "FR", 3) == 0) {
        const char* hash = strchr(cc + 3, '#');
        return hash ? (size_t)atol(hash + 1) : 0;
    }
    if (strncmp(cc, "\x03" "FB", 3) == 0) {
        /* Builtin closure: "\x03FB" + "<arity>:" + payload. */
        const char* colon = strchr(cc + 3, ':');
        return colon ? (size_t)atol(cc + 3) : 0;
    }
    if (strncmp(cc, "\x03" "FN", 3) == 0) {
        const char* p = cc + 4;
        const char* pe = strchr(p, '\x02');
        if (pe && pe > p) {
            if (pe - p == 1 && p[0] == '\x04') return 1;
            size_t a = 1;
            for (const char* q = p; q < pe; q++)
                if (*q == '\x01') a++;
            return a;
        }
        return 0;
    }
    if (xpath_carrier_is_array(cc)) return 1;
    /* A map is callable as a 1-argument function (key lookup). */
    if (xpath_carrier_is_map(cc)) return 1;
    return 0;
}

static int fn40_is_fn_carrier(const char* c);

static struct leptris_xpath_result* fn_partial_apply(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    if (n < 2) {
        snprintf(ctx->error_code, sizeof(ctx->error_code), "XPTY0004");
        snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                 "partial-apply requires a function and an argument map");
        return NULL;
    }
    char* base = fn_item_content(ctx, args, 0);
    if (!base) return NULL;
    if (!fn40_is_fn_carrier(base) && !xpath_carrier_is_array(base)) {
        snprintf(ctx->error_code, sizeof(ctx->error_code), "XPTY0004");
        snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                 "partial-apply: first argument is not a function item");
        free(base);
        return NULL;
    }
    size_t arity = xpath_fn_carrier_arity(base);
    struct leptris_xpath_result* mr = xpath_evaluate(ctx, args[1]);
    const char* mcar = NULL;
    if (mr && mr->type == XPATH_RESULT_NODESET && mr->value.nodeset_value &&
        mr->value.nodeset_value->count == 1) {
        void* nd = mr->value.nodeset_value->nodes[0];
        if (nd && (int)XPATH_NODE_TYPE(nd) == (int)LEPTRIS_NODE_TEXT) {
            const char* c = ((XPathTextNode*)nd)->content;
            if (c && strncmp(c, "\x03MAP", 4) == 0) mcar = c;
        }
    }
    if (!mcar) {
        snprintf(ctx->error_code, sizeof(ctx->error_code), "XPTY0004");
        snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                 "partial-apply: second argument is not a map");
        if (mr) leptris_xpath_result_free(mr);
        free(base);
        return NULL;
    }
    MapEntries me = {0};
    map_entries_decode(&me, mcar + 4);
    leptris_xpath_result_free(mr);
    /* keep only in-range numeric positions; multi-item bindings are an
     * error (a bound value is one item) */
    long* pos = me.n ? (long*)calloc(me.n, sizeof(long)) : NULL;
    char** val = me.n ? (char**)calloc(me.n, sizeof(char*)) : NULL;
    size_t nb = 0;
    int bad = 0;
    for (size_t i = 0; i < me.n && !bad; i++) {
        /* Position keys are xs:integer: typed numeric keys carry the
         * 2-byte \x03N mark (#2612 slice 30); non-integer typed keys
         * are invalid bindings. */
        char km = 0;
        const char* kp = NULL;
        size_t kpl = 0;
        map_key_decode(me.k[i], strlen(me.k[i]), &km, &kp, &kpl);
        if (km && km != 'N') { bad = 1; break; }
        char* end = NULL;
        long k = strtol(kp, &end, 10);
        if (end == kp || *end != '\0') { bad = 1; break; }
        if (k < 1 || (size_t)k > arity) continue;
        const char* raw = me.v[i];
        if (raw[0] == '\x05') {
            char** items = NULL;
            size_t ni = 0;
            if (xpath_map_seq_items(raw, &items, &ni)) {
                if (ni > 1) bad = 1;
                for (size_t q = 0; q < ni; q++) free(items[q]);
                free(items);
                if (bad) break;
            }
        }
        pos[nb] = k;
        /* XDM function conversion: a node-valued binding atomizes to
         * its string value (markup -> element text; pointer carrier ->
         * node text), so local:u($x as xs:string) sees "Banana". */
        char* norm = NULL;
        void* cn = xpath_carrier_node_of(raw);
        if (cn) {
            const char* sv = leptris_element_text((LeptrisElement)cn);
            norm = leptris_strdup(sv ? sv : "");
        } else if (raw[0] == '<') {
            LeptrisStatus pst = LEPTRIS_OK;
            LeptrisDocument nd = leptris_parse_string(raw, strlen(raw), &pst);
            if (nd) {
                LeptrisElement rt = leptris_document_root(nd);
                if (rt) {
                    const char* sv = leptris_element_text(rt);
                    norm = leptris_strdup(sv ? sv : "");
                }
                leptris_document_free(nd);
            }
        }
        val[nb] = norm ? norm : leptris_strdup(raw);
        nb++;
    }
    map_entries_free(&me);
    if (bad) {
        snprintf(ctx->error_code, sizeof(ctx->error_code), "XPTY0004");
        snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                 "partial-apply: invalid or multi-item binding");
        free(base);
        free(pos);
        for (size_t i = 0; i < nb; i++) free(val[i]);
        free(val);
        return NULL;
    }
    /* encode the carrier */
    size_t bl = strlen(base);
    char hdr[48];
    int hl = snprintf(hdr, sizeof(hdr), "\x03" "FP%zu:", bl);
    size_t cap = (size_t)hl + bl + 32;
    for (size_t i = 0; i < nb; i++) cap += 48 + strlen(val[i]);
    char* content = (char*)malloc(cap);
    if (!content) {
        free(base); free(pos);
        for (size_t i = 0; i < nb; i++) free(val[i]);
        free(val);
        return NULL;
    }
    size_t len = 0;
    memcpy(content + len, hdr, (size_t)hl);
    len += (size_t)hl;
    memcpy(content + len, base, bl);
    len += bl;
    len += (size_t)snprintf(content + len, cap - len, "%zu:", nb);
    for (size_t i = 0; i < nb; i++) {
        size_t vl = strlen(val[i]);
        len += (size_t)snprintf(content + len, cap - len, "%ld:%zu:",
                                pos[i], vl);
        memcpy(content + len, val[i], vl);
        len += vl;
    }
    content[len] = '\0';
    free(base);
    free(pos);
    for (size_t i = 0; i < nb; i++) free(val[i]);
    free(val);
    XPathNodeSet* out = xpath_nodeset_new();
    if (!out) { free(content); return NULL; }
    out->owns_synthetic_text = 1;
    out->is_sequence = 1;
    XPathTextNode* tn = xpath_synth_text(content, len);
    free(content);
    if (!tn) { xpath_nodeset_free(out); return NULL; }
    xpath_nodeset_add(out, tn);
    struct leptris_xpath_result* r = xpath_result_new(XPATH_RESULT_NODESET);
    if (!r) { xpath_nodeset_free(out); return NULL; }
    r->value.nodeset_value = out;
    return r;
}

/* fn:function-arity($f): #N for named references; the closure's
 * parameter count for inline functions; reduced arity for a
 * partial-application carrier. */
static struct leptris_xpath_result* fn_function_arity(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    (void)n;
    struct leptris_xpath_result* r = xpath_evaluate(ctx, args[0]);
    if (!r) return NULL;
    char* cc = NULL;
    if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value) {
        XPathNodeSet* ns = r->value.nodeset_value;
        if (ns->count == 1 && ns->nodes[0]) {
            const char* c = xpath_synth_content(ns->nodes[0]);
            if (c) cc = leptris_strdup(c);
        }
        if (ns->count != 1) {
            xpath_result_free(r);
            return fn40_err(ctx, "XPTY0004",
                            "function-arity: expected a single function item");
        }
    }
    xpath_result_free(r);
    if (!cc || !(xpath_carrier_is_fn(cc) ||
                 xpath_carrier_is_agg(cc))) {
        free(cc);
        return fn40_err(ctx, "XPTY0004",
                        "function-arity: expected a function item");
    }
    if (strncmp(cc, "\x03" "FR", 3) == 0) {
        const char* hash = strchr(cc + 3, '#');
        if (hash && strspn(hash + 1, "0123456789") > 18) {
            free(cc);
            return fn40_err(ctx, "FOAR0002",
                            "function-arity: arity out of range");
        }
    }
    double arity = (double)xpath_fn_carrier_arity(cc);
    free(cc);
    struct leptris_xpath_result* out =
        xpath_result_new(XPATH_RESULT_NUMBER);
    if (out) {
        out->value.number_value = arity;
        out->is_int = 1;
        out->int_value = (long long)arity;
        out->atomic_type = "xs:integer";
    }
    return out;
}

/* fn:for-each(sequence, $f) */
/* Push a callback RESULT onto the output sequence: a nodeset
 * contributes one item per member (for-each-pair-027: the callback
 * returns ($a1, $a2)); scalars stringify as before. */
static void seq_push_result(struct leptris_xpath_result* out,
                            struct leptris_xpath_result* r) {
    if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value) {
        XPathNodeSet* ns = r->value.nodeset_value;
        for (size_t j = 0; j < ns->count; j++) {
            void* nd = ns->nodes[j];
            int ty = (int)XPATH_NODE_TYPE(nd);
            if (ty == (int)LEPTRIS_NODE_TYPE_ELEMENT ||
                ty == (int)LEPTRIS_NODE_TYPE_DOCUMENT) {
                /* Element / document members keep their markup: a
                 * pointer carrier decodes in seq_push_str to the
                 * node's serialized form, so a callback returning a
                 * constructed element contributes its markup to an
                 * enclosing constructor (index-where-50) instead of
                 * collapsing to the element's text content. */
                char pc[24];
                snprintf(pc, sizeof(pc), "\x03P%016llx",
                         (unsigned long long)(uintptr_t)nd);
                seq_push_str(out, pc);
                continue;
            }
            char* t = get_node_text(nd);
            seq_push_str(out, t ? t : "");
            if (t) free(t);
        }
        return;
    }
    char* s = xpath_to_string(r);
    seq_push_str(out, s ? s : "");
    free(s);
}

static struct leptris_xpath_result* fn_for_each(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    (void)n;
    size_t cnt;
    char** items = collect_items_raw(ctx, args, 1, 0, &cnt);
    if (!items) return NULL;
    char* cc = fn_item_content(ctx, args, 1);
    struct leptris_xpath_result* out = seq_new();
    if (cc && out) {
        for (size_t k = 0; k < cnt; k++) {
            char* argv[1] = { items[k] };
            struct leptris_xpath_result* r =
                xpath_call_function_item(ctx, cc, argv, 1);
            if (r) {
                seq_push_result(out, r);
                xpath_result_free(r);
            }
        }
    }
    free(cc);
    free_items(items, cnt);
    return out;
}

/* fn:filter(sequence, $f) — members whose mapped result is truthy */
static struct leptris_xpath_result* fn_filter(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    (void)n;
    size_t cnt;
    char** items = collect_items(ctx, args, 1, 0, &cnt, NULL, 0, NULL);
    if (!items) return NULL;
    char* cc = fn_item_content(ctx, args, 1);
    struct leptris_xpath_result* out = seq_new();
    if (cc && out) {
        for (size_t k = 0; k < cnt; k++) {
            char* argv[1] = { items[k] };
            struct leptris_xpath_result* r =
                xpath_call_function_item(ctx, cc, argv, 1);
            if (r) {
                if (fn_result_truthy(r)) seq_push_str(out, items[k]);
                xpath_result_free(r);
            }
        }
    }
    free(cc);
    free_items(items, cnt);
    return out;
}

/* ---- fn:every / fn:some (F&O 4.0 §2.5.4 / §2.5.17) ----
 * #1 returns true/false by the effective boolean value of each input
 * item; #2 applies a predicate function (arity 0, 1, or 2 with a
 * 1-based position) whose result must be xs:boolean?, with
 * xs:untypedAtomic/node results cast by boolean lexical. */
static int fn_every_lex_bool(const char* s, int* out) {
    const char* p = s ? s : "";
    while (isspace((unsigned char)*p)) p++;
    const char* e = p + strlen(p);
    while (e > p && isspace((unsigned char)e[-1])) e--;
    size_t n = (size_t)(e - p);
    if ((n == 4 && memcmp(p, "true", 4) == 0) ||
        (n == 1 && p[0] == '1')) {
        *out = 1;
        return 1;
    }
    if ((n == 5 && memcmp(p, "false", 5) == 0) ||
        (n == 1 && p[0] == '0')) {
        *out = 0;
        return 1;
    }
    return 0;
}

static int fn_every_item_ebv(XPathContext* ctx, const char* item, int* out) {
    const char* s = item ? item : "";
    if (s[0] == '\x03') {
        if (xpath_carrier_is_agg(s) || xpath_carrier_is_fn(s)) {
            fn40_err(ctx, "FORG0006",
                     "every/some: item has no effective boolean value");
            return 0;
        }
        char mk = s[1];
        if (mk == 'B') { *out = s[2] == 't'; return 1; }
        if (mk == 'P') {
            void* nd = xpath_carrier_node_of(s);
            *out = nd != NULL;
            return 1;
        }
        if (mk == 'N' || mk == 'D' || mk == 'O' || mk == 'F') {
            double d = strtod(s + 2, NULL);
            *out = (d != 0.0 && !isnan(d));
            return 1;
        }
        if (mk == 'E') { *out = 0; return 1; }
        fn40_err(ctx, "FORG0006",
                 "every/some: item has no effective boolean value");
        return 0;
    }
    if (s[0] == '<') { *out = 1; return 1; }
    *out = s[0] != '\0';
    return 1;
}

static int fn_every_pred_truth(XPathContext* ctx,
                               struct leptris_xpath_result* r, int* out) {
    if (!r) return 0;
    if (r->type == XPATH_RESULT_BOOLEAN) {
        *out = r->value.boolean_value ? 1 : 0;
        return 1;
    }
    if (r->type == XPATH_RESULT_NODESET) {
        XPathNodeSet* ns = r->value.nodeset_value;
        if (!ns || ns->count == 0) { *out = 0; return 1; }
        if (ns->count > 1) {
            fn40_err(ctx, "XPTY0004",
                     "every/some: predicate must return a single boolean");
            return 0;
        }
        void* nd = ns->nodes[0];
        int mt = nd ? (int)XPATH_NODE_TYPE(nd) : -1;
        if (mt == (int)LEPTRIS_NODE_TEXT) {
            const char* c = ((XPathTextNode*)nd)->content;
            if (c && c[0] == '\x03') {
                if (c[1] == 'B') { *out = c[2] == 't'; return 1; }
                if (c[1] == 'E') { *out = 0; return 1; }
                if (c[1] == 'P') {
                    void* cn = xpath_carrier_node_of(c);
                    if (!cn) { *out = 0; return 1; }
                    char* sv = get_node_text(cn);
                    int okc = fn_every_lex_bool(sv, out);
                    free(sv);
                    if (!okc) {
                        fn40_err(ctx, "XPTY0004",
                                 "every/some: predicate result not boolean");
                        return 0;
                    }
                    return 1;
                }
                fn40_err(ctx, "XPTY0004",
                         "every/some: predicate result not boolean");
                return 0;
            }
            if (!fn_every_lex_bool(c, out)) {
                fn40_err(ctx, "XPTY0004",
                         "every/some: predicate result not boolean");
                return 0;
            }
            return 1;
        }
        if (nd) {
            char* sv = get_node_text(nd);
            int okc = fn_every_lex_bool(sv, out);
            free(sv);
            if (!okc) {
                fn40_err(ctx, "XPTY0004",
                         "every/some: predicate result not boolean");
                return 0;
            }
            return 1;
        }
        *out = 0;
        return 1;
    }
    if (r->type == XPATH_RESULT_STRING) {
        if (!fn_every_lex_bool(
                r->value.string_value ? r->value.string_value : "", out)) {
            fn40_err(ctx, "XPTY0004",
                     "every/some: predicate result not boolean");
            return 0;
        }
        return 1;
    }
    fn40_err(ctx, "XPTY0004",
             "every/some: predicate result not boolean");
    return 0;
}

static struct leptris_xpath_result* fn_every_some(XPathContext* ctx,
        XPathASTNode** args, size_t n, int is_every) {
    if (n < 1) return NULL;
    size_t cnt = 0;
    char** items = collect_items_raw(ctx, args, n, 0, &cnt);
    if (!items) return NULL;
    char* cc = NULL;
    int is_default = 1;
    if (n >= 2) {
        if (!map_cb_arg(ctx, args[1], &cc, &is_default)) {
            free(cc);
            free_items(items, cnt);
            return NULL;
        }
    }
    int arity = 0;
    if (!is_default) {
        arity = map_cb_arity(cc);
        if (arity < 0 || arity > 2) {
            free(cc);
            free_items(items, cnt);
            return fn40_err(ctx, "XPTY0004",
                            "every/some: predicate arity not supported");
        }
    }
    int outcome = is_every ? 1 : 0;
    int ok = 1;
    for (size_t k = 0; k < cnt && ok; k++) {
        int b = 0;
        if (is_default) {
            if (!fn_every_item_ebv(ctx, items[k], &b)) {
                ok = 0;
                break;
            }
        } else {
            char posbuf[32];
            snprintf(posbuf, sizeof(posbuf), "\x03N%zu", k + 1);
            char* argv[2] = { items[k], posbuf };
            struct leptris_xpath_result* pr =
                xpath_call_function_item(ctx, cc, argv, (size_t)arity);
            if (!pr) { ok = 0; break; }
            if (!fn_every_pred_truth(ctx, pr, &b)) {
                xpath_result_free(pr);
                ok = 0;
                break;
            }
            xpath_result_free(pr);
        }
        if (is_every && !b) { outcome = 0; break; }
        if (!is_every && b) { outcome = 1; break; }
    }
    free(cc);
    free_items(items, cnt);
    if (!ok) return NULL;
    struct leptris_xpath_result* out =
        xpath_result_new(XPATH_RESULT_BOOLEAN);
    if (!out) return NULL;
    out->value.boolean_value = outcome ? 1 : 0;
    return out;
}

static struct leptris_xpath_result* fn_every(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    return fn_every_some(ctx, args, n, 1);
}

static struct leptris_xpath_result* fn_some(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    return fn_every_some(ctx, args, n, 0);
}

/* Decode a fold accumulator carrier into the final result:
 * \x03B boolean, \x03E empty sequence, \x03P node pointer,
 * \x03M member sequence, scalar marks stripped for the string
 * result. */
static struct leptris_xpath_result* fold_result_of(char* acc) {
    struct leptris_xpath_result* out = NULL;
    if (acc && acc[0] == '\x03') {
        char mk = acc[1];
        if (xpath_carrier_is_agg(acc)) {
            /* Aggregate carrier (map / array): the fold result IS the
             * aggregate item — return its carrier as one synthetic node
             * (never expand or strip it; partition's spec-equivalent
             * fold-left accumulates arrays). */
            out = xpath_result_new(XPATH_RESULT_NODESET);
            XPathNodeSet* ans = out ? xpath_nodeset_new() : NULL;
            XPathTextNode* atn =
                ans ? xpath_synth_text(acc, strlen(acc)) : NULL;
            if (out && ans && atn) {
                ans->owns_synthetic_text = 1;
                ans->is_sequence = 1;
                xpath_nodeset_add(ans, atn);
                out->value.nodeset_value = ans;
            } else {
                xpath_result_free(out);
                out = NULL;
                if (ans) xpath_nodeset_free(ans);
            }
            free(acc);
            return out;
        }
        if (mk == 'B') {
            out = xpath_result_new(XPATH_RESULT_BOOLEAN);
            if (out) out->value.boolean_value = acc[2] == 't';
            free(acc);
            return out;
        }
        if (mk == 'E') {
            free(acc);
            out = xpath_result_new(XPATH_RESULT_NODESET);
            if (out) {
                out->value.nodeset_value = xpath_nodeset_new();
                if (!out->value.nodeset_value) {
                    xpath_result_free(out);
                    return NULL;
                }
            }
            return out;
        }
        if (mk == 'P') {
            /* carrier-by-pointer: the fold result IS the node —
             * path steps and text() resolve on the real node
             * (fold-left-016's $result/text()). */
            void* cn = xpath_carrier_node_of(acc);
            free(acc);
            out = xpath_result_new(XPATH_RESULT_NODESET);
            if (out) {
                out->value.nodeset_value = xpath_nodeset_new();
                if (!out->value.nodeset_value) {
                    xpath_result_free(out);
                    return NULL;
                }
                if (cn)
                    xpath_nodeset_add(out->value.nodeset_value,
                                      (LeptrisNode*)cn);
            }
            return out;
        }
        if (mk == 'L' || mk == 'S') {
            char** mem = NULL;
            size_t mn = 0;
            int okm = (mk == 'L')
                          ? (xpath_array_members_of(acc, &mem, &mn) && mn)
                          : (xpath_seq_members_of(acc, &mem, &mn) && mn);
            if (okm) {
                out = xpath_result_new(XPATH_RESULT_NODESET);
                if (out) {
                    out->value.nodeset_value = xpath_nodeset_new();
                    if (out->value.nodeset_value)
                        out->value.nodeset_value->owns_synthetic_text = 1;
                    for (size_t j = 0; j < mn && out->value.nodeset_value;
                         j++) {
                        /* carrier-by-pointer members decode to
                         * their NODE, before the generic mark
                         * strip could eat the pointer. */
                        void* cn = xpath_carrier_node_of(mem[j]);
                        if (cn) {
                            xpath_nodeset_add(
                                out->value.nodeset_value,
                                (LeptrisNode*)cn);
                            free(mem[j]);
                            continue;
                        }
                        const char* body = mem[j];
                        size_t bl = strlen(body);
                        /* Aggregate carriers (map / array) are items —
                         * keep the carrier verbatim (never strip the
                         * \x03 magic: an array in a fold accumulator
                         * must stay an array). Scalar marks strip. */
                        if (!xpath_carrier_is_agg(body) &&
                            body[0] == '\x03' && bl >= 2) {
                            body += 2;
                            bl -= 2;
                        }
                        XPathTextNode* tn =
                            xpath_synth_text(body, bl);
                        if (tn)
                            xpath_nodeset_add(
                                out->value.nodeset_value, tn);
                        free(mem[j]);
                    }
                }
                free(mem);
                free(acc);
                return out;
            }
            if (mem) free(mem);
        }
        /* Scalar typed mark: strip it for the string result. */
        char* stripped = leptris_strdup(acc + 2);
        free(acc);
        acc = stripped ? stripped : acc;
        if (acc != stripped) { /* strdup failed: keep marked */ }
    }
    out = xpath_result_new(XPATH_RESULT_STRING);
    if (out) {
        out->value.string_value = acc;
    } else {
        free(acc);
    }
    return out;
}

/* fn:fold-left(sequence, zero, $f) — f(acc, item) left to right */
/* Argv string for closure calls: booleans ride the \x03B mark so
 * param bindings keep falsiness; everything else stringifies. */
char* xpath_seq_carrier_of(struct leptris_xpath_result* vr);

/* Public alias: closure-callback argument stringification (the
 * DYN_CALL evaluator shares this carrier discipline). */
char* xpath_item_arg_string(struct leptris_xpath_result* r);

/* Synthetic attribute nodes are heap-owned by the nodeset that made
 * them (their pointer dangles/park-disposes with it), so the argument
 * channel carries a self-contained copy of the fields and the binding
 * side rebuilds an equivalent synthetic attribute node. Format:
 * "\x03@" name "\x1F" ns "\x1F" value "\x1F" owner-hex. XML 1.0
 * forbids U+001F in text, so the separator cannot collide. */
static char* xp_attr_carrier_encode(void* nd) {
    if (!nd || (int)XPATH_NODE_TYPE(nd) != (int)LEPTRIS_NODE_ATTRIBUTE)
        return NULL;
    LeptrisAttributeNode* a = (LeptrisAttributeNode*)nd;
    const char* nm = a->name ? a->name : "";
    const char* ns = a->namespace_uri ? a->namespace_uri : "";
    const char* val = a->value ? a->value : "";
    size_t need = 2 + strlen(nm) + 1 + strlen(ns) + 1 + strlen(val) + 1 +
                  16 + 1;
    char* out = (char*)malloc(need);
    if (!out) return NULL;
    snprintf(out, need, "\x03@%s\x1F%s\x1F%s\x1F%016llx", nm, ns, val,
             (unsigned long long)(uintptr_t)a->owner);
    return out;
}

static char* fn_item_arg_string(struct leptris_xpath_result* r) {
    if (r && r->type == XPATH_RESULT_BOOLEAN) {
        char* m = (char*)malloc(4);
        if (m) {
            m[0] = '\x03';
            m[1] = 'B';
            m[2] = r->value.boolean_value ? 't' : 'f';
            m[3] = 0;
        }
        return m;
    }
    /* Empty sequence: an explicit carrier, NOT "" — a string zero
     * is one empty item (fold-left-019/020, fold-right-020:
     * empty($acc) must see the empty sequence). */
    if (!r || (r->type == XPATH_RESULT_NODESET &&
               (!r->value.nodeset_value ||
                r->value.nodeset_value->count == 0))) {
        char* m = (char*)malloc(3);
        if (m) {
            m[0] = '\x03';
            m[1] = 'E';
            m[2] = 0;
        }
        return m;
    }
    /* A single marked member keeps its RAW content — the boolean
     * mark survives into the next binding ($a and $b on a marked
     * false() must stay falsy; declared-fold recursion round-trips
     * the accumulator through a var, fold-left/right-104). */
    if (r->type == XPATH_RESULT_NODESET &&
        r->value.nodeset_value &&
        r->value.nodeset_value->count == 1) {
        void* nd = r->value.nodeset_value->nodes[0];
        if ((int)XPATH_NODE_TYPE(nd) == (int)LEPTRIS_NODE_TEXT) {
            const char* mc = ((XPathTextNode*)nd)->content;
            if (mc && mc[0] == '\x03') return leptris_strdup(mc);
        }
        if ((int)XPATH_NODE_TYPE(nd) == (int)LEPTRIS_NODE_ATTRIBUTE) {
            char* ac = xp_attr_carrier_encode(nd);
            if (ac) return ac;
        }
        /* carrier-by-pointer: a lone ELEMENT or DOCUMENT node rides its
         * pointer — the string-value fallback collapses every node to
         * its text and node identity/children die (fold-left-016's
         * context arg; element-to-map-plan's $equivalent($doc)). */
        if ((int)XPATH_NODE_TYPE(nd) ==
                (int)LEPTRIS_NODE_TYPE_ELEMENT ||
            (int)XPATH_NODE_TYPE(nd) ==
                (int)LEPTRIS_NODE_TYPE_DOCUMENT) {
            char pc[24];
            snprintf(pc, sizeof(pc), "\x03P%016llx",
                     (unsigned long long)(uintptr_t)nd);
            return leptris_strdup(pc);
        }
    }
    /* Multi-item all-text results ride the sequence carrier so the
     * next call's params bind one node per member (for-each-pair
     * -027: callbacks returning ($a1, $a2)). */
    if (r->type == XPATH_RESULT_NODESET) {
        char* m = xpath_seq_carrier_of(r);
        if (m) return m;
    }
    return xpath_to_string(r);
}

char* xpath_item_arg_string(struct leptris_xpath_result* r) {
    return fn_item_arg_string(r);
}

static struct leptris_xpath_result* fn_fold_left(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    (void)n;
    size_t cnt;
    char** items = collect_items_raw(ctx, args, 1, 0, &cnt);
    if (!items) return NULL;
    char* cc = fn_item_content(ctx, args, 2);
    size_t arity = cc ? xpath_fn_carrier_arity(cc) : 2;
    struct leptris_xpath_result* zr = xpath_evaluate(ctx, args[1]);
    char* acc = fn_item_arg_string(zr);
    if (zr) xpath_result_free(zr);
    if (!acc) acc = leptris_strdup("");
    if (cc && acc) {
        for (size_t k = 0; k < cnt; k++) {
            char* argv[2] = { acc, items[k] };
            struct leptris_xpath_result* r =
                xpath_call_function_item(ctx, cc, argv,
                                         arity == 0 ? 0 : 2);
            char* ns = fn_item_arg_string(r);
            if (r) xpath_result_free(r);
            free(acc);
            acc = ns ? ns : leptris_strdup("");
        }
    }
    struct leptris_xpath_result* out = fold_result_of(acc);
    free(cc);
    free_items(items, cnt);
    return out;
}

/* fn:fold-right(sequence, zero, $f) — f(item, acc) right to left */
static struct leptris_xpath_result* fn_fold_right(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    (void)n;
    size_t cnt;
    char** items = collect_items_raw(ctx, args, 1, 0, &cnt);
    if (!items) return NULL;
    char* cc = fn_item_content(ctx, args, 2);
    size_t arity = cc ? xpath_fn_carrier_arity(cc) : 2;
    struct leptris_xpath_result* zr = xpath_evaluate(ctx, args[1]);
    char* acc = fn_item_arg_string(zr);
    if (zr) xpath_result_free(zr);
    if (!acc) acc = leptris_strdup("");
    if (cc && acc) {
        for (size_t k = cnt; k > 0; k--) {
            char* argv[2] = { items[k - 1], acc };
            struct leptris_xpath_result* r =
                xpath_call_function_item(ctx, cc, argv,
                                         arity == 0 ? 0 : 2);
            char* ns = fn_item_arg_string(r);
            if (r) xpath_result_free(r);
            free(acc);
            acc = ns ? ns : leptris_strdup("");
        }
    }
    struct leptris_xpath_result* out = fold_result_of(acc);
    free(cc);
    free_items(items, cnt);
    return out;
}


/* Numeric-aware ordering for fn:sort: two typed-numeric items compare
 * by value (so 20 < 100), otherwise the atomized strings compare
 * codepoint-wise. */
static int fn_sort_cmp(const char* ra, const char* rb,
                       const char* sa, const char* sb) {
    int na = ra && ra[0] == '\x03' &&
             (ra[1] == 'N' || ra[1] == 'O' || ra[1] == 'D' ||
              (ra[1] == 'F' && !(ra[2] == 'R' ||
                                 (ra[2] == 'N' && ra[3] == '\x02'))));
    int nb = rb && rb[0] == '\x03' &&
             (rb[1] == 'N' || rb[1] == 'O' || rb[1] == 'D' ||
              (rb[1] == 'F' && !(rb[2] == 'R' ||
                                 (rb[2] == 'N' && rb[3] == '\x02'))));
    if (na && nb) {
        const char* la = ra + 2;
        const char* lb = rb + 2;
        if (la[0] == '\x02') la++;
        if (lb[0] == '\x02') lb++;
        double da = 0, db = 0;
        int oka = 1, okb = 1;
        if (strcmp(la, "INF") == 0) da = INFINITY;
        else if (strcmp(la, "-INF") == 0) da = -INFINITY;
        else if (strcmp(la, "NaN") == 0) da = NAN;
        else { char* e = NULL; da = strtod(la, &e); oka = e && *e == 0; }
        if (strcmp(lb, "INF") == 0) db = INFINITY;
        else if (strcmp(lb, "-INF") == 0) db = -INFINITY;
        else if (strcmp(lb, "NaN") == 0) db = NAN;
        else { char* e = NULL; db = strtod(lb, &e); okb = e && *e == 0; }
        if (oka && okb) {
            int an = isnan(da), bn = isnan(db);
            if (an || bn) return an == bn ? 0 : (an ? -1 : 1);
            if (da < db) return -1;
            if (da > db) return 1;
            return 0;
        }
    }
    return strcmp(sa ? sa : "", sb ? sb : "");
}

/* fn:sort helpers: preserve the typed carrier of a key function's
 * result (\x03N/\x03D/... marks) so numeric keys order numerically
 * (identity-004) and strip marks for display/collation compares. */
static int fn40_sort_num_mark(const char* k) {
    if (!k || k[0] != '\x03' || !k[1]) return 0;
    if (k[1] == 'N' || k[1] == 'D' || k[1] == 'O') return 1;
    if (k[1] == 'F' && k[2] != 'R' &&
        !(k[2] == 'N' && k[3] == '\x02') && k[2] != 'P')
        return 1;
    return 0;
}

static const char* fn40_sort_payload(const char* k) {
    if (!k) return "";
    if (k[0] != '\x03' || !k[1]) return k;
    char m = k[1];
    if (m == 'P' || m == 'A' || m == 'M' || m == 'L' ||
        (m == 'F' && (k[2] == 'R' ||
                      (k[2] == 'N' && k[3] == '\x02') || k[2] == 'P')))
        return k;
    if (m == 'Z') {
        const char* sep = strchr(k + 2, '\x1A');
        return sep ? sep + 1 : k + 2;
    }
    const char* p = k + 2;
    if (fn40_sort_num_mark(k) && *p == '\x02') p++;
    return p;
}

static char* fn40_sort_key_raw(struct leptris_xpath_result* r) {
    if (!r) return NULL;
    if (r->type == XPATH_RESULT_NUMBER) {
        char* s = r->decimal_lex ? leptris_strdup(r->decimal_lex)
                                 : scalar_str(r);
        if (!s) return NULL;
        char mark = 'N';
        if (r->atomic_type &&
            strcmp(r->atomic_type, "xs:double") == 0) mark = 'O';
        else if (r->atomic_type &&
                 strcmp(r->atomic_type, "xs:float") == 0) mark = 'F';
        else if (r->atomic_type &&
                 strcmp(r->atomic_type, "xs:decimal") == 0) mark = 'D';
        size_t l = strlen(s);
        char* m = (char*)malloc(l + 3);
        if (!m) { free(s); return NULL; }
        m[0] = '\x03';
        m[1] = mark;
        memcpy(m + 2, s, l + 1);
        free(s);
        return m;
    }
    if (r->type == XPATH_RESULT_STRING && r->atomic_type &&
        strncmp(r->atomic_type, "xs:", 3) == 0) {
        char mark = xpath_atomic_mark_for_type(r->atomic_type);
        if (mark) {
            char* s = scalar_str(r);
            if (!s) return NULL;
            size_t l = strlen(s);
            char* m = (char*)malloc(l + 3);
            if (!m) { free(s); return NULL; }
            m[0] = '\x03';
            m[1] = mark;
            memcpy(m + 2, s, l + 1);
            free(s);
            return m;
        }
    }
    if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value &&
        r->value.nodeset_value->count == 1) {
        const char* content =
            xpath_synth_content(r->value.nodeset_value->nodes[0]);
        if (content && content[0] == '\x03' && content[1] &&
            content[1] != 'A' && content[1] != 'M' &&
            content[1] != 'L' && content[1] != 'P')
            return leptris_strdup(content);
    }
    return xpath_to_string(r);
}

static int fn40_sort_key_cmp(const char* a, const char* b) {
    if (fn40_sort_num_mark(a) && fn40_sort_num_mark(b)) {
        double da = strtod(fn40_sort_payload(a), NULL);
        double db = strtod(fn40_sort_payload(b), NULL);
        int an = isnan(da), bn = isnan(db);
        if (an || bn) return an == bn ? 0 : (an ? -1 : 1);
        if (da < db) return -1;
        if (da > db) return 1;
        return 0;
    }
    return strcmp(fn40_sort_payload(a), fn40_sort_payload(b));
}

/* fn:sort(seq, key?, collation?) — lane 07 tail: codepoint order,
 * stable; an optional key function item computes the sort key
 * per item; the collation argument (when DUCET is compiled in) routes
 * the string comparison through the collation, and with no explicit
 * argument the XQuery `declare default collation` prolog applies. */
static struct leptris_xpath_result* fn_sort_seq(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    size_t c = 0;
    char** xs = collect_items(ctx, args, 1, 0, &c, NULL, 0, NULL);
    struct leptris_xpath_result* out = seq_new();
    if (!xs || !out) {
        free_items(xs, c);
        return out;
    }
    char** keys = NULL;
    char** raw = NULL;
    size_t raw_n = 0;
    /* Signature order: XPath 3.1/F&O 3.1 is sort($input, $key?,
     * $collation?) while F&O 4.0 is sort($input, $collation?, $key?).
     * A function-item third argument selects the 4.0 order (identity-
     * 004); otherwise the legacy order applies. */
    size_t key_idx = (n >= 2) ? 1 : 0;
    size_t coll_idx = (n > 2) ? 2 : 0;
    if (n >= 3) {
        char* c2 = fn_item_content(ctx, args, 2);
        if (c2 && fn40_is_fn_carrier(c2)) {
            key_idx = 2;
            coll_idx = 1;
        }
        free(c2);
    }
    int coll_empty = 0;
    if (key_idx == 2 && coll_idx == 1) {
        /* F&O 4.0 sort(seq, (), key): the empty collation slot means
         * the default collation, not an unknown URI. */
        struct leptris_xpath_result* er = xpath_evaluate(ctx, args[1]);
        if (er) {
            if (er->type == XPATH_RESULT_NODESET &&
                er->value.nodeset_value) {
                XPathNodeSet* ens = er->value.nodeset_value;
                if (ens->count == 0) coll_empty = 1;
                else if (ens->count == 1) {
                    const char* ec = xpath_synth_content(ens->nodes[0]);
                    if (ec && ec[0] == '\x03' && ec[1] == 'E' &&
                        ec[2] == '\0')
                        coll_empty = 1;
                }
            }
            xpath_result_free(er);
        }
    }
    /* Raw items keep typed-numeric markers for value ordering and
     * typed callback arguments (identity-004). */
    raw = collect_items_raw(ctx, args, 1, 0, &raw_n);
    if (raw && raw_n != c) {
        free_items(raw, raw_n);
        raw = NULL;
    }
    if (key_idx) {
        char* cc = fn_item_content(ctx, args, key_idx);
        if (cc) {
            keys = (char**)calloc(c, sizeof(char*));
            for (size_t k = 0; k < c; k++) {
                char* argv[1] = { (raw && raw[k]) ? raw[k] : xs[k] };
                struct leptris_xpath_result* r =
                    xpath_call_function_item(ctx, cc, argv, 1);
                if (r) {
                    keys[k] = fn40_sort_key_raw(r);
                    xpath_result_free(r);
                }
                if (!keys[k]) keys[k] = leptris_strdup("");
            }
            free(cc);
        }
    }
#if LEPTRIS_HAS_DUCET
    leptris_collation sc;
    int sc_routed = 0;
    if (coll_idx && !coll_empty &&
        collation_arg_maybe(ctx, args, coll_idx, &sc, &sc_routed) != 0) {
        if (raw) free_items(raw, raw_n);
        free_items(xs, c);
        return NULL;
    }
    /* XQuery `declare default collation`: with no explicit collation
     * argument the static default drives the string-key ordering (the
     * explicit URI above still wins). Same routing as an explicit URI. */
    if ((!coll_idx || (key_idx == 2 && sc_routed == 0)) &&
        ctx->xquery_default_collation &&
        ctx->xquery_default_collation[0] &&
        leptris_collation_from_uri(ctx->xquery_default_collation, &sc) == 0) {
        sc_routed = (sc.kind == LEPTRIS_COLL_UCA ||
                     sc.kind == LEPTRIS_COLL_ASCII_CI);
    }
#if LEPTRIS_HAS_DUCET
    if (sc_routed < 0) {
        for (size_t k = 0; k < c; k++)
            if (plain_str(xs[k])) {
                collation_needed_error(ctx);
                if (raw) free_items(raw, raw_n);
                free_items(xs, c);
                return NULL;
            }
        sc_routed = 0; /* only non-strings: the URI is unneeded */
    }
#endif
#else
    (void)n;
#endif
    /* stable insertion sort by key (or the item itself; raw items
     * order typed numerics by value) */
    for (size_t i = 1; i < c; i++) {
        char* it = xs[i];
        char* kt = keys ? keys[i] : it;
        char* rt = raw ? raw[i] : NULL;
        size_t j = i;
        while (j > 0) {
            int cmp;
#if LEPTRIS_HAS_DUCET
            if (sc_routed) {
                const char* ka = keys ? fn40_sort_payload(keys[j - 1])
                                      : xs[j - 1];
                const char* kb = keys ? fn40_sort_payload(kt) : kt;
                cmp = leptris_collation_compare(ka, strlen(ka),
                                                kb, strlen(kb), &sc);
            } else
#endif
            if (keys) {
                cmp = fn40_sort_key_cmp(keys[j - 1], kt);
            } else if (raw) {
                cmp = fn_sort_cmp(raw[j - 1], rt, xs[j - 1], kt);
            } else {
                cmp = strcmp(xs[j - 1], kt);
            }
            if (cmp <= 0) break;
            xs[j] = xs[j - 1];
            if (keys) keys[j] = keys[j - 1];
            if (raw) raw[j] = raw[j - 1];
            j--;
        }
        xs[j] = it;
        if (keys) keys[j] = kt;
        if (raw) raw[j] = rt;
    }
    for (size_t k = 0; k < c; k++) {
        /* Keep typed-atom marks on the sorted output (an integer key
         * stays xs:integer for deep-equal/instance-of); node pointer
         * carriers and aggregate carriers keep their prior stringified
         * channel. */
        const char* sv = xs[k];
        if (raw && raw[k] && raw[k][0] == '\x03' && raw[k][1] &&
            raw[k][1] != 'P' && raw[k][1] != 'A' &&
            !xpath_carrier_is_agg(raw[k]) && !xpath_carrier_is_fn(raw[k]))
            sv = raw[k];
        seq_push_str(out, sv);
    }
    if (keys) {
        for (size_t k = 0; k < c; k++) free(keys[k]);
        free(keys);
    }
    if (raw) free_items(raw, raw_n);
    free_items(xs, c);
    return out;
}

/* fn:for-each-pair(seq1, seq2, $f) — zip; the shorter input wins */
static struct leptris_xpath_result* fn_for_each_pair(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    (void)n;
    size_t c1, c2;
    char** xs = collect_items_raw(ctx, args, 1, 0, &c1);
    if (!xs) return NULL;
    char** ys = collect_items_raw(ctx, args, 1, 1, &c2);
    if (!ys) { free_items(xs, c1); return NULL; }
    char* cc = fn_item_content(ctx, args, 2);
    struct leptris_xpath_result* out = seq_new();
    if (cc && out) {
        size_t cnt = c1 < c2 ? c1 : c2;
        for (size_t k = 0; k < cnt; k++) {
            char* argv[2] = { xs[k], ys[k] };
            struct leptris_xpath_result* r =
                xpath_call_function_item(ctx, cc, argv, 2);
            if (r) {
                seq_push_result(out, r);
                xpath_result_free(r);
            }
        }
    }
    free(cc);
    free_items(xs, c1);
    free_items(ys, c2);
    return out;
}

/* fn:apply($f, array) — call with the array's members as the
 * argument list. */
/* Encode one multi-item argument as a dense sub-carrier so the
 * call paths pass it as a sequence (fn-apply-03/07, declared-fold
 * recursion over tail()). Text items only; returns NULL when the
 * member holds non-text nodes. */
char* xpath_seq_carrier_of(struct leptris_xpath_result* vr) {
    if (!vr || vr->type != XPATH_RESULT_NODESET ||
        !vr->value.nodeset_value ||
        vr->value.nodeset_value->count < 2)
        return NULL;
    XPathNodeSet* mns = vr->value.nodeset_value;
    void* b = NULL;
    b = xpath_map_builder_new();
    if (!b) return NULL;
    for (size_t j = 0; j < mns->count; j++) {
        char* mc;
        int mtype = (int)XPATH_NODE_TYPE(mns->nodes[j]);
        if (mtype == (int)LEPTRIS_NODE_TEXT) {
            const char* raw_mc =
                ((XPathTextNode*)mns->nodes[j])->content;
            /* Nested map/array carriers contain the outer entry
             * separators (\x02/\x01) — escape them so a sequence of
             * maps/arrays survives the sequence carrier (#2612:
             * record tests pass map sequences to declared functions). */
            if (raw_mc && xpath_agg_needs_escape(raw_mc)) {
                size_t rl = strlen(raw_mc);
                mc = (char*)malloc(2 * rl + 1);
                if (mc) {
                    size_t w = 0;
                    for (size_t q = 0; q < rl; q++) {
                        unsigned char c = (unsigned char)raw_mc[q];
                        if (xpath_agg_is_special(c)) {
                            mc[w++] = XPATH_AGG_ESC;
                            mc[w++] = xpath_agg_esc_code(c);
                        } else {
                            mc[w++] = (char)c;
                        }
                    }
                    mc[w] = '\0';
                }
            } else {
                mc = leptris_strdup(raw_mc);
            }
        } else if (mtype == (int)LEPTRIS_NODE_ATTRIBUTE) {
            /* attribute members: self-contained attribute carrier
             * (owner nodeset may be disposed before the callback
             * binds the parameter). */
            mc = xp_attr_carrier_encode(mns->nodes[j]);
            if (!mc) {
                struct leptris_xpath_result* rel =
                    xpath_map_builder_finish(b);
                if (rel) xpath_result_free(rel);
                return NULL;
            }
        } else if (mtype == (int)LEPTRIS_NODE_TYPE_ELEMENT) {
            /* carrier-by-pointer (fold-left-009/016): element
             * members ride their NODE POINTER, not markup — the
             * callback's $foundSoFar intersect $this dedups by
             * node identity, which a reparse can never restore.
             * The pointer is eval-safe: ctor docs anchor on the
             * source document (#691), parsed docs outlive the
             * eval; consumers recover markup or the string value
             * via xpath_carrier_node_of. */
            char pc[24];
            snprintf(pc, sizeof(pc), "\x03P%016llx",
                     (unsigned long long)(uintptr_t)mns->nodes[j]);
            mc = leptris_strdup(pc);
        } else {
            struct leptris_xpath_result* rel =
                xpath_map_builder_finish(b);
            if (rel) xpath_result_free(rel);
            return NULL;
        }
        /* Member marks SURVIVE the carrier: the next call's FN
         * binding needs them (declared-fold recursion re-collects
         * typed/untyped items, cbcl-distinct-values-002). The FR
         * (named-call) expansion strips instead. */
        char key[24];
        snprintf(key, sizeof(key), "%zu", j + 1);
        xpath_map_builder_add(b, key, mc ? mc : "");
        free(mc);
    }
    struct leptris_xpath_result* subr = xpath_map_builder_finish(b);
    char* out = NULL;
    if (subr && subr->type == XPATH_RESULT_NODESET &&
        subr->value.nodeset_value &&
        subr->value.nodeset_value->count == 1) {
        const char* rc = ((XPathTextNode*)
            subr->value.nodeset_value->nodes[0])->content;
        out = leptris_strdup(rc ? rc : "");
        /* SEQUENCE carrier marker: the same dense entries under the
         * "\x03SEQ" tag, so the callback binding expands a sequence
         * argument into its items while a dense-ARRAY item
         * ("\x03MAP") binds as the array itself (#2612). */
        if (out && strncmp(out, "\x03MAP", 4) == 0) {
            out[1] = 'S';
            out[2] = 'E';
            out[3] = 'Q';
        }
    }
    if (subr) xpath_result_free(subr);
    return out;
}

static struct leptris_xpath_result* fn_apply(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    (void)n;
    char* cc = fn_item_content(ctx, args, 0);
    if (!cc) return NULL;
    struct leptris_xpath_result* out = NULL;
    char** argv = NULL;
    char** conv = NULL;
    size_t argc = 0;
    size_t cap = 0;
    MapEntries e = {0};
    XPathASTNode* arr = args[1];
    if (arr && arr->type == XPATH_AST_OPERATOR &&
        (XPathOperatorType)arr->number_value ==
            XPATH_OP_ARRAY_CONSTRUCTOR &&
        arr->child_count >= 1) {
        /* Literal square-array argument: evaluate each MEMBER
         * expression directly so a multi-item member stays a
         * SEQUENCE argument (a stored array flattens members to
         * their first item — fn-apply-03/07). */
        cap = arr->child_count;
        argv = (char**)calloc(cap, sizeof(char*));
        conv = (char**)calloc(cap, sizeof(char*));
        if (!argv || !conv) goto done;
        for (size_t i = 0; i < cap; i++) {
            struct leptris_xpath_result* vr =
                xpath_evaluate(ctx, arr->children[i]);
            if (!vr) goto done;
            char* v = xpath_seq_carrier_of(vr);
            if (!v) v = xpath_to_string(vr);
            xpath_result_free(vr);
            /* XDM function conversion: node-valued arguments
             * atomize to their string value (fn-apply-14/15). */
            {
                void* cn = xpath_carrier_node_of(v);
                if (cn) {
                    const char* sv =
                        leptris_element_text((LeptrisElement)cn);
                    char* c = leptris_strdup(sv ? sv : "");
                    if (c) {
                        free(v);
                        v = c;
                    }
                } else if (v && v[0] == '<') {
                    LeptrisStatus st = LEPTRIS_OK;
                    LeptrisDocument nd = leptris_parse_string(
                        v, strlen(v), &st);
                    if (nd) {
                        LeptrisElement rt = leptris_document_root(nd);
                        if (rt) {
                            const char* sv = leptris_element_text(rt);
                            char* c = leptris_strdup(sv ? sv : "");
                            if (c) {
                                free(v);
                                v = c;
                            }
                        }
                        leptris_document_free(nd);
                    }
                }
            }
            argv[i] = v;
            conv[i] = v;
            argc++;
        }
    } else {
        map_entries_arg(ctx, args, 1, &e);
        cap = e.n ? e.n : 1;
        argv = (char**)calloc(cap, sizeof(char*));
        conv = (char**)calloc(cap, sizeof(char*));
        if (!argv || !conv) goto done;
        for (size_t i = 0; i < e.n; i++) {
            long idx = strtol(e.k[i], NULL, 10);
            if (idx >= 1 && (size_t)idx <= e.n)
                argv[idx - 1] = e.v[i];
        }
        for (size_t i = 0; i < e.n; i++)
            if (argv[i]) argv[argc++] = argv[i];
        /* XDM function conversion: a node-valued argument atomizes
         * to its string value. Node members ride their
         * serialization ("<a>ABC</a>" — the array stores lexical
         * members) or the \x03P pointer carrier; parse/decode and
         * take the string value so lower-case#1 sees "ABC", not
         * the member spelling (fn-apply-14/15). */
        for (size_t i = 0; i < argc; i++) {
            void* cn = xpath_carrier_node_of(argv[i]);
            if (cn) {
                const char* sv =
                    leptris_element_text((LeptrisElement)cn);
                char* c = leptris_strdup(sv ? sv : "");
                if (c) {
                    argv[i] = c;
                    conv[i] = c;
                }
            } else if (argv[i] && argv[i][0] == '<') {
                LeptrisStatus st = LEPTRIS_OK;
                LeptrisDocument nd = leptris_parse_string(
                    argv[i], strlen(argv[i]), &st);
                if (nd) {
                    LeptrisElement rt = leptris_document_root(nd);
                    if (rt) {
                        const char* sv = leptris_element_text(rt);
                        char* c = leptris_strdup(sv ? sv : "");
                        if (c) {
                            argv[i] = c;
                            conv[i] = c;
                        }
                    }
                    leptris_document_free(nd);
                }
            }
        }
    }
    /* An empty array is a legal argument list: zero-arity callees
     * must still run (fn-apply-02: apply(true#0, array {})). */
    out = xpath_call_function_item(ctx, cc, argv, argc);
done:
    if (conv) {
        for (size_t i = 0; i < cap; i++)
            if (conv[i]) free(conv[i]);
        free(conv);
    }
    free(argv);
    map_entries_free(&e);
    free(cc);
    return out;
}

/* Push one map:for-each callback result onto the output sequence:
 * nodeset members keep their raw carrier content (attribute carriers
 * `\x03A…` hoist into an enclosing element constructor, typed marks
 * survive), element/document nodes ride pointer carriers, scalars
 * keep their atomic type marks so assert-deep-eq sees numbers. */
static void map_fe_push_result(struct leptris_xpath_result* out,
                               struct leptris_xpath_result* r) {
    if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value) {
        XPathNodeSet* ns = r->value.nodeset_value;
        for (size_t j = 0; j < ns->count; j++) {
            void* nd = ns->nodes[j];
            int ty = nd ? (int)XPATH_NODE_TYPE(nd) : -1;
            if (ty == (int)LEPTRIS_NODE_TEXT) {
                const char* mc = ((XPathTextNode*)nd)->content;
                seq_push_str(out, mc ? mc : "");
                continue;
            }
            if (ty == (int)LEPTRIS_NODE_TYPE_ELEMENT ||
                ty == (int)LEPTRIS_NODE_TYPE_DOCUMENT) {
                char pc[24];
                snprintf(pc, sizeof(pc), "\x03P%016llx",
                         (unsigned long long)(uintptr_t)nd);
                seq_push_str(out, pc);
                continue;
            }
            char* t = get_node_text(nd);
            seq_push_str(out, t ? t : "");
            free(t);
        }
        return;
    }
    if (r->type == XPATH_RESULT_NUMBER) {
        char* s = r->decimal_lex ? leptris_strdup(r->decimal_lex)
                                 : scalar_str(r);
        if (s) {
            char mark = (r->atomic_type &&
                         strcmp(r->atomic_type, "xs:float") == 0)   ? 'F'
                      : (r->atomic_type &&
                         strcmp(r->atomic_type, "xs:decimal") == 0) ? 'D'
                      : (r->atomic_type &&
                         strcmp(r->atomic_type, "xs:double") == 0)  ? 'O'
                                                                  : 'N';
            size_t sl = strlen(s);
            char* m = (char*)malloc(sl + 3);
            if (m) {
                m[0] = '\x03';
                m[1] = mark;
                memcpy(m + 2, s, sl + 1);
                seq_push_str(out, m);
                free(m);
            }
            free(s);
            return;
        }
    }
    if (r->type == XPATH_RESULT_BOOLEAN) {
        seq_push_str(out, r->value.boolean_value ? "\x03" "Bt"
                                                 : "\x03" "Bf");
        return;
    }
    char* s = xpath_to_string(r);
    seq_push_str(out, s ? s : "");
    free(s);
}

/* map:for-each(map, $f) — f(key, value[, position]) per entry, in
 * insertion order. F&O 4.0 arity coercion (PR2225): callbacks of
 * arity 0..3 are accepted (0 = no args, 1 = key, 2 = key+value,
 * 3 = key+value+1-based position); a 4+-arity function raises
 * XPTY0004. Maps and arrays are 1-argument callbacks (key lookup).
 * A sequence-valued entry is passed as a sequence argument. */
static struct leptris_xpath_result* fn_map_for_each(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    (void)n;
    MapEntries e = {0};
    if (!map_entries_arg(ctx, args, 0, &e)) {
        map_entries_free(&e);
        return NULL;
    }
    char* cc = fn_item_content(ctx, args, 1);
    struct leptris_xpath_result* out = seq_new();
    if (!out) {
        free(cc);
        map_entries_free(&e);
        return NULL;
    }
    if (cc) {
        size_t ca = xpath_fn_carrier_arity(cc);
        if (ca > 3) {
            snprintf(ctx->error_code, sizeof(ctx->error_code), "XPTY0004");
            snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                     "map:for-each callback arity must be at most 3");
            xpath_result_free_ctx(ctx, out);
            free(cc);
            map_entries_free(&e);
            return NULL;
        }
        for (size_t i = 0; i < e.n; i++) {
            char pos[24];
            snprintf(pos, sizeof(pos), "\x03N%zu", i + 1);
            char* valarg = NULL;
            if (e.v[i] && e.v[i][0] == '\x05') {
                struct leptris_xpath_result* sres =
                    xpath_map_decode_seq_value(e.v[i]);
                size_t sn = 0;
                if (sres && sres->type == XPATH_RESULT_NODESET &&
                    sres->value.nodeset_value)
                    sn = sres->value.nodeset_value->count;
                if (sres && sn == 0) {
                    valarg = leptris_strdup("\x03" "E");
                } else if (sres) {
                    valarg = xpath_seq_carrier_of(sres);
                }
                if (sres) xpath_result_free(sres);
            }
            char* argv[3];
            argv[0] = e.k[i];
            argv[1] = valarg ? valarg : e.v[i];
            argv[2] = pos;
            size_t argc = ca;
            struct leptris_xpath_result* r =
                xpath_call_function_item(ctx, cc, argv, argc);
            free(valarg);
            if (!r) {
                xpath_result_free_ctx(ctx, out);
                free(cc);
                map_entries_free(&e);
                return NULL;
            }
            map_fe_push_result(out, r);
            xpath_result_free_ctx(ctx, r);
        }
    }
    free(cc);
    map_entries_free(&e);
    return out;
}

/* The atomizing view of a dense-array carrier ("\x03MAP" +
 * integer keys exactly 1..n): members in positional order,
 * recursing into nested dense arrays ([[1,2],[3]] -> 1,2,3).
 * fn:avg/sum/min/max take xs:anyAtomicType*, so an array
 * argument contributes its members; maps and sparse carriers
 * stay single items. Dense: returns 1 and sets *out (malloc'd
 * array of malloc'd strings, free with free_items; NULL when the
 * array is empty) and *out_n. Otherwise returns 0. */
int xpath_array_members_of(const char* content, char*** out, size_t* out_n) {
    *out = NULL;
    *out_n = 0;
    if (!content || !xpath_carrier_is_array(content)) return 0;
    MapEntries e = {0};
    map_entries_decode(&e, content + 4);
    size_t n = e.n;
    char** slots = (char**)calloc(n ? n : 1, sizeof(char*));
    if (!slots) { map_entries_free(&e); return 0; }
    for (size_t j = 0; j < n; j++) {
        char* kend;
        long idx = strtol(e.k[j], &kend, 10);
        if (kend == e.k[j] || *kend != '\0' || idx < 1 ||
            (size_t)idx > n || slots[idx - 1]) {
            for (size_t q = 0; q < n; q++) free(slots[q]);
            free(slots);
            map_entries_free(&e);
            return 0;
        }
        slots[idx - 1] = leptris_strdup(e.v[j] ? e.v[j] : "");
    }
    map_entries_free(&e);
    char** flat = NULL;
    size_t fn_ = 0, fcap = 0;
    for (size_t j = 0; j < n; j++) {
        char** sub = NULL;
        size_t sn = 0;
        char* probe = slots[j] ? leptris_strdup(slots[j]) : NULL;
        if (probe && (xpath_carrier_is_agg(probe) ||
                      xpath_carrier_is_fn(probe)))
            xpath_agg_unescape_inplace(probe);
        int dense = probe && xpath_array_members_of(probe, &sub, &sn);
        size_t take = dense ? sn : 1;
        if (fn_ + take > fcap) {
            while (fn_ + take > fcap) fcap = fcap ? fcap * 2 : 8;
            char** grown = (char**)realloc(flat, fcap * sizeof(char*));
            if (!grown) {
                if (dense) free_items(sub, sn);
                free(probe);
                free(slots[j]);
                for (size_t r = j + 1; r < n; r++) free(slots[r]);
                free(slots);
                free_items(flat, fn_);
                return 0;
            }
            flat = grown;
        }
        if (dense) {
            free(probe);
            for (size_t q = 0; q < sn; q++) flat[fn_++] = sub[q];
            free(sub);
            free(slots[j]);
        } else {
            free(slots[j]);
            slots[j] = probe;
            flat[fn_++] = slots[j];
        }
    }
    free(slots);
    *out = flat;
    *out_n = fn_;
    return 1;
}

/* XSLT value-of / string conversion of an array carrier: members
 * flattened into one space-separated string (array:for-each([10,20],
 * function($n){$n+1}) displays "11 21"). Typed 2-byte marks strip;
 * node pointer carriers contribute their string value; nested
 * sequence-valued entries expand. Returns a malloc'd string, or NULL
 * when content is not an array carrier. */
static void array_str_append(char** out, size_t* len, size_t* cap,
                             const char* item) {
    if (!item) return;
    const char* s = item;
    char* owned = NULL;
    if (s[0] == '\x03' && s[1] == 'P') {
        void* nd = xpath_carrier_node_of(s);
        owned = nd ? get_node_text(nd) : NULL;
        s = owned;
    } else if (s[0] == '\x05') {
        char** its = NULL;
        size_t n = 0;
        if (xpath_map_seq_items(s, &its, &n)) {
            for (size_t i = 0; i < n; i++)
                array_str_append(out, len, cap, its[i]);
            for (size_t i = 0; i < n; i++) free(its[i]);
            free(its);
            return;
        }
    } else if (s[0] == '\x03' && s[1] && !xpath_carrier_is_agg(s) &&
               strncmp(s, "\x03SEQ", 4) != 0 && s[1] != 'P') {
        s += 2;
    }
    if (s) {
        size_t sl = strlen(s);
        if (*len + sl + 2 > *cap) {
            size_t nc = *cap ? *cap : 64;
            while (nc < *len + sl + 2) nc *= 2;
            char* g = (char*)realloc(*out, nc);
            if (!g) { free(owned); return; }
            *out = g;
            *cap = nc;
        }
        if (*len) (*out)[(*len)++] = ' ';
        memcpy(*out + *len, s, sl);
        *len += sl;
        (*out)[*len] = '\0';
    }
    free(owned);
}

char* xpath_array_string_value(const char* content) {
    char** mem = NULL;
    size_t mn = 0;
    if (!content || !xpath_carrier_is_array(content)) return NULL;
    if (!xpath_array_members_of(content, &mem, &mn)) return NULL;
    char* out = NULL;
    size_t len = 0, cap = 0;
    for (size_t i = 0; i < mn; i++)
        array_str_append(&out, &len, &cap, mem[i]);
    for (size_t i = 0; i < mn; i++) free(mem[i]);
    free(mem);
    return out ? out : leptris_strdup("");
}

/* Members of a SEQUENCE carrier ("\x03SEQ" + the same "\x02"k"\x01"v
 * entries as the map encoding, keys 1..n) — the closure-call argument
 * encoding xpath_seq_carrier_of produces for multi-item sequences
 * (fold accumulators, apply's multi-item members, XQuery declared
 * function arguments). Distinct from the dense-array carrier
 * ("\x03MAP…"), which is an ITEM (an array): the callback binding
 * expands SEQ carriers into a sequence and binds a MAP carrier as a
 * single array item. Returns 1 with *out (malloc'd member strings in
 * positional order) and *out_n; 0 when content is not a SEQ carrier. */
int xpath_seq_members_of(const char* content, char*** out, size_t* out_n) {
    *out = NULL;
    *out_n = 0;
    if (!content || strncmp(content, "\x03SEQ", 4) != 0) return 0;
    MapEntries e = {0};
    map_entries_decode(&e, content + 4);
    size_t n = e.n;
    char** slots = (char**)calloc(n ? n : 1, sizeof(char*));
    if (!slots) { map_entries_free(&e); return 0; }
    for (size_t j = 0; j < n; j++) {
        char* kend;
        long idx = strtol(e.k[j], &kend, 10);
        if (kend == e.k[j] || *kend != '\0' || idx < 1 ||
            (size_t)idx > n || slots[idx - 1]) {
            for (size_t q = 0; q < n; q++) free(slots[q]);
            free(slots);
            map_entries_free(&e);
            return 0;
        }
        slots[idx - 1] = leptris_strdup(e.v[j] ? e.v[j] : "");
        /* Unescape nested map/array carriers (one level; bijective
         * escape — see xpath_carrier.h) written by xpath_seq_carrier_of. */
        if (slots[idx - 1]) xpath_agg_unescape_inplace(slots[idx - 1]);
    }
    map_entries_free(&e);
    *out = slots;
    *out_n = n;
    return 1;
}

/* Push one item value onto an output sequence: element/comment/PI
 * markup snapshots materialize into real anchored nodes (so path
 * steps and data() see the node), other carriers push raw. */
static void array_push_raw_value(XPathContext* ctx,
                                 struct leptris_xpath_result* out,
                                 const char* s) {
    if (s && s[0] == '<' && s[1] && ctx && out &&
        out->value.nodeset_value) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument d = leptris_parse_string(s, strlen(s), &st);
        if (d) {
            LeptrisElement rt = leptris_document_root(d);
            void* node = rt ? (void*)rt
                            : (void*)leptris_node_first_child(
                                  (LeptrisNodeRef)d);
            if (node && xq_anchor_on_source(ctx, d) == 0) {
                xpath_nodeset_add(out->value.nodeset_value,
                                  (LeptrisNode*)node);
                return;
            }
            leptris_document_free(d);
        }
    }
    fn40_push_raw(out, s ? s : "");
}

/* Push one array member's item sequence onto an output sequence:
 * "\x05"-framed members expand to their items, nested aggregate /
 * function carriers unwrap one escaping level, scalar marks stay. */
static void array_seq_push_member_ctx(XPathContext* ctx,
                                      struct leptris_xpath_result* out,
                                      const char* raw) {
    const char* r = raw ? raw : "";
    if (r[0] == '\x05') {
        char** its = NULL;
        size_t ni = 0;
        if (xpath_map_seq_items(r, &its, &ni)) {
            for (size_t j = 0; j < ni; j++) {
                array_push_raw_value(ctx, out, its[j]);
                free(its[j]);
            }
            free(its);
        }
        return;
    }
    char* c = leptris_strdup(r);
    if (c && (xpath_carrier_is_agg(c) || xpath_carrier_is_fn(c)))
        xpath_agg_unescape_inplace(c);
    array_push_raw_value(ctx, out, c ? c : "");
    free(c);
}

/* Stored member value -> result sequence with markup snapshots
 * materialized to real nodes. */
static struct leptris_xpath_result* array_value_result_ctx(
        XPathContext* ctx, const char* raw) {
    const char* r = raw ? raw : "";
    if (r[0] == '\x05') {
        struct leptris_xpath_result* out = seq_new();
        if (out) array_seq_push_member_ctx(ctx, out, r);
        return out;
    }
    char* c = leptris_strdup(r);
    if (c && (xpath_carrier_is_agg(c) || xpath_carrier_is_fn(c)))
        xpath_agg_unescape_inplace(c);
    if (c && c[0] == '<') {
        struct leptris_xpath_result* out = seq_new();
        if (out) array_push_raw_value(ctx, out, c);
        free(c);
        return out;
    }
    if (c && c[0] == '\x03' && c[1] == 'P') {
        struct leptris_xpath_result* out = seq_new();
        if (out) array_push_raw_value(ctx, out, c);
        free(c);
        return out;
    }
    free(c);
    return xpath_agg_value_result(raw);
}

/* Raw item list of one array member (caller frees items with
 * free_items). */
static int array_member_items_raw(const char* raw, char*** out,
                                  size_t* out_n) {
    *out = NULL;
    *out_n = 0;
    const char* r = raw ? raw : "";
    if (r[0] == '\x05') return xpath_map_seq_items(r, out, out_n);
    char** its = (char**)calloc(1, sizeof(char*));
    if (!its) return 0;
    char* c = leptris_strdup(r);
    if (!c) { free(its); return 0; }
    if (xpath_carrier_is_agg(c) || xpath_carrier_is_fn(c))
        xpath_agg_unescape_inplace(c);
    its[0] = c;
    *out = its;
    *out_n = 1;
    return 1;
}

static int array_coll_eq(const char* a, const char* b, int coll) {
    if (coll == 1) {
        while (*a && *b) {
            int ca = (unsigned char)*a, cb = (unsigned char)*b;
            if (ca >= 'A' && ca <= 'Z') ca += 32;
            if (cb >= 'A' && cb <= 'Z') cb += 32;
            if (ca != cb) return 0;
            a++;
            b++;
        }
        return *a == *b;
    }
    return strcmp(a, b) == 0;
}

static char* array_markup_text(const char* markup) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument d = leptris_parse_string(markup, strlen(markup), &st);
    if (!d) return leptris_strdup("");
    LeptrisElement rt = leptris_document_root(d);
    const char* txt = rt ? leptris_element_text(rt) : "";
    char* out = leptris_strdup(txt ? txt : "");
    leptris_document_free(d);
    return out;
}

/* Markup of an arbitrary node for structural comparison: document
 * nodes concatenate their children's markup. */
static char* array_node_tree_markup(void* cn) {
    if (!cn) return NULL;
    if ((int)XPATH_NODE_TYPE(cn) == (int)LEPTRIS_NODE_TYPE_DOCUMENT) {
        char* buf = NULL;
        size_t len = 0, cap = 0;
        for (LeptrisNodeRef ch =
                 leptris_node_first_child((LeptrisNodeRef)cn);
             ch; ch = leptris_node_next_sibling(ch)) {
            char* m = ctor_member_markup(ch);
            if (m) {
                map_seq_append_raw(&buf, &len, &cap, m, strlen(m));
                free(m);
            }
        }
        return buf ? buf : leptris_strdup("");
    }
    return ctor_member_markup(cn);
}

/* One aligned item comparison for array:index-of: structural
 * deep-equal for node markups (attribute order insignificant),
 * value-space numeric equality, and collation-aware string compare. */
static int array_item_raw_equal(const char* a, const char* b, int coll) {
    char* ma = NULL;
    char* mb = NULL;
    if (a && strncmp(a, "\x03" "P", 2) == 0) {
        void* cn = xpath_carrier_node_of(a);
        if (cn) { ma = array_node_tree_markup(cn); if (ma) a = ma; }
    }
    if (b && strncmp(b, "\x03" "P", 2) == 0) {
        void* cn = xpath_carrier_node_of(b);
        if (cn) { mb = array_node_tree_markup(cn); if (mb) b = mb; }
    }
    int eq = 0;
    if (a && b && a[0] == '<' && b[0] == '<') {
        if (coll == 1) {
            char* ta = array_markup_text(a);
            char* tb = array_markup_text(b);
            eq = ta && tb && array_coll_eq(ta, tb, coll);
            free(ta);
            free(tb);
        } else {
            eq = xpath_markup_deep_equal(a, b);
        }
    } else {
        eq = fn40_items_equal(a ? a : "", b ? b : "", coll);
    }
    free(ma);
    free(mb);
    return eq;
}

/* Predicate result classification: 1/0, empty sequence = false,
 * STRING atomic_type xs:boolean (map callbacks) accepted; with
 * allow_untyped, xs:untypedAtomic boolean lexicals accepted. */
static int array_pred_truth(XPathContext* ctx,
                            const struct leptris_xpath_result* r,
                            int allow_untyped, int* out) {
    int bc = fn40_bool_class(r);
    if (bc == 0 || bc == 1) { *out = bc; return 1; }
    if (bc == -1) { *out = 0; return 1; }
    if (r && r->type == XPATH_RESULT_STRING) {
        const char* s = r->value.string_value ? r->value.string_value : "";
        int ty = r->atomic_type &&
                 (strcmp(r->atomic_type, "xs:boolean") == 0 ||
                  (allow_untyped &&
                   strcmp(r->atomic_type, "xs:untypedAtomic") == 0));
        if (allow_untyped && (!r->atomic_type ||
                              (r->atomic_type &&
                               strcmp(r->atomic_type, "xs:untypedAtomic") == 0)))
            ty = 1;
        if (ty) {
            if (strcmp(s, "true") == 0 || strcmp(s, "1") == 0) {
                *out = 1;
                return 1;
            }
            if (strcmp(s, "false") == 0 || strcmp(s, "0") == 0) {
                *out = 0;
                return 1;
            }
        }
    }
    if (allow_untyped && r && r->type == XPATH_RESULT_NODESET &&
        r->value.nodeset_value && r->value.nodeset_value->count == 1) {
        const char* c =
            xpath_synth_content(r->value.nodeset_value->nodes[0]);
        if (c && c[0] == '\x03' && c[1] == 'U') {
            if (strcmp(c + 2, "true") == 0 || strcmp(c + 2, "1") == 0) {
                *out = 1;
                return 1;
            }
            if (strcmp(c + 2, "false") == 0 || strcmp(c + 2, "0") == 0) {
                *out = 0;
                return 1;
            }
        }
    }
    fn40_err(ctx, "XPTY0004", "array predicate must return xs:boolean");
    return 0;
}

/* ---- array utility family (#2612 slice 32) ---- */

static struct leptris_xpath_result* fn_array_empty(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    MapEntries e = {0};
    if (!array_single_array_arg(ctx, args[0], &e)) return NULL;
    int empty = (e.n == 0);
    map_entries_free(&e);
    struct leptris_xpath_result* out =
        xpath_result_new(XPATH_RESULT_BOOLEAN);
    if (out) out->value.boolean_value = empty;
    (void)n;
    return out;
}

static struct leptris_xpath_result* fn_array_size(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    MapEntries e = {0};
    if (!array_single_array_arg(ctx, args[0], &e)) return NULL;
    long long sz = (long long)e.n;
    map_entries_free(&e);
    struct leptris_xpath_result* out =
        xpath_result_new(XPATH_RESULT_NUMBER);
    if (out) {
        out->value.number_value = (double)sz;
        out->is_int = 1;
        out->int_value = sz;
    }
    (void)n;
    return out;
}

static struct leptris_xpath_result* fn_array_head(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    MapEntries e = {0};
    if (!array_single_array_arg(ctx, args[0], &e)) return NULL;
    if (e.n == 0) {
        map_entries_free(&e);
        fn40_err(ctx, "FOAY0001", "array:head on an empty array");
        return NULL;
    }
    struct leptris_xpath_result* out = array_value_result_ctx(ctx, e.v[0]);
    map_entries_free(&e);
    (void)n;
    return out;
}

static struct leptris_xpath_result* fn_array_foot(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    MapEntries e = {0};
    if (!array_single_array_arg(ctx, args[0], &e)) return NULL;
    if (e.n == 0) {
        map_entries_free(&e);
        fn40_err(ctx, "FOAY0001", "array:foot on an empty array");
        return NULL;
    }
    struct leptris_xpath_result* out =
        array_value_result_ctx(ctx, e.v[e.n - 1]);
    map_entries_free(&e);
    (void)n;
    return out;
}

static struct leptris_xpath_result* fn_array_tail(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    MapEntries e = {0};
    if (!array_single_array_arg(ctx, args[0], &e)) return NULL;
    if (e.n == 0) {
        map_entries_free(&e);
        fn40_err(ctx, "FOAY0001", "array:tail on an empty array");
        return NULL;
    }
    MapEntries out = {0};
    for (size_t i = 1; i < e.n; i++)
        array_entries_push_raw(&out, e.v[i]);
    struct leptris_xpath_result* r = xpath_array_value(&out);
    map_entries_free(&out);
    map_entries_free(&e);
    (void)n;
    return r;
}

static struct leptris_xpath_result* fn_array_trunk(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    MapEntries e = {0};
    if (!array_single_array_arg(ctx, args[0], &e)) return NULL;
    if (e.n == 0) {
        map_entries_free(&e);
        fn40_err(ctx, "FOAY0001", "array:trunk on an empty array");
        return NULL;
    }
    MapEntries out = {0};
    for (size_t i = 0; i + 1 < e.n; i++)
        array_entries_push_raw(&out, e.v[i]);
    struct leptris_xpath_result* r = xpath_array_value(&out);
    map_entries_free(&out);
    map_entries_free(&e);
    (void)n;
    return r;
}

static struct leptris_xpath_result* fn_array_reverse(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    MapEntries e = {0};
    if (!array_single_array_arg(ctx, args[0], &e)) return NULL;
    MapEntries out = {0};
    for (size_t i = e.n; i > 0; i--)
        array_entries_push_raw(&out, e.v[i - 1]);
    struct leptris_xpath_result* r = xpath_array_value(&out);
    map_entries_free(&out);
    map_entries_free(&e);
    (void)n;
    return r;
}

static struct leptris_xpath_result* fn_array_insert_before(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    MapEntries e = {0};
    if (!array_single_array_arg(ctx, args[0], &e)) return NULL;
    long long pos = 0;
    if (!array_eval_int(ctx, args[1], &pos)) {
        map_entries_free(&e);
        return NULL;
    }
    if (pos < 1 || (unsigned long long)pos > (unsigned long long)e.n + 1) {
        map_entries_free(&e);
        fn40_err(ctx, "FOAY0001",
                 "array:insert-before position out of bounds");
        return NULL;
    }
    char* v = array_encode_arg_value(ctx, args[2]);
    if (!v) {
        map_entries_free(&e);
        return NULL;
    }
    MapEntries out = {0};
    for (size_t i = 0; i < e.n; i++) {
        if ((long long)i + 1 == pos) array_entries_push_raw(&out, v);
        array_entries_push_raw(&out, e.v[i]);
    }
    if ((long long)e.n + 1 == pos) array_entries_push_raw(&out, v);
    free(v);
    struct leptris_xpath_result* r = xpath_array_value(&out);
    map_entries_free(&out);
    map_entries_free(&e);
    (void)n;
    return r;
}

static struct leptris_xpath_result* fn_array_items(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    MapEntries e = {0};
    if (!array_single_array_arg(ctx, args[0], &e)) return NULL;
    struct leptris_xpath_result* out = seq_new();
    if (out) {
        for (size_t i = 0; i < e.n; i++)
            array_seq_push_member_ctx(ctx, out, e.v[i]);
    }
    map_entries_free(&e);
    (void)n;
    return out;
}

static struct leptris_xpath_result* fn_array_split(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    MapEntries e = {0};
    if (!array_single_array_arg(ctx, args[0], &e)) return NULL;
    struct leptris_xpath_result* out = seq_new();
    for (size_t i = 0; out && i < e.n; i++) {
        MapEntries one = {0};
        array_entries_push_raw(&one, e.v[i]);
        char* carrier = xpath_agg_encode(&one, 1);
        map_entries_free(&one);
        if (carrier) {
            fn40_push_raw(out, carrier);
            free(carrier);
        }
    }
    map_entries_free(&e);
    (void)n;
    return out;
}

static void array_flatten_push(XPathContext* ctx,
                               struct leptris_xpath_result* out,
                               const char* raw);
static void array_flatten_member(XPathContext* ctx,
                                 struct leptris_xpath_result* out,
                                 const char* raw) {
    const char* r = raw ? raw : "";
    if (r[0] == '\x05') {
        char** its = NULL;
        size_t ni = 0;
        if (xpath_map_seq_items(r, &its, &ni)) {
            for (size_t j = 0; j < ni; j++) {
                array_flatten_push(ctx, out, its[j]);
                free(its[j]);
            }
            free(its);
        }
        return;
    }
    char* c = leptris_strdup(r);
    if (c && (xpath_carrier_is_agg(c) || xpath_carrier_is_fn(c)))
        xpath_agg_unescape_inplace(c);
    array_flatten_push(ctx, out, c ? c : "");
    free(c);
}

static void array_flatten_push(XPathContext* ctx,
                               struct leptris_xpath_result* out,
                               const char* raw) {
    const char* r = raw ? raw : "";
    if (r[0] == '\x03' && xpath_carrier_is_array(r)) {
        MapEntries e = {0};
        map_entries_decode(&e, r + 4);
        for (size_t i = 0; i < e.n; i++)
            array_flatten_member(ctx, out, e.v[i]);
        map_entries_free(&e);
        return;
    }
    array_push_raw_value(ctx, out, r);
}

static struct leptris_xpath_result* fn_array_flatten(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    (void)n;
    size_t cnt = 0;
    char** items = collect_items_raw(ctx, args, n, 0, &cnt);
    if (!items) return NULL;
    struct leptris_xpath_result* out = seq_new();
    if (out) {
        for (size_t i = 0; i < cnt; i++)
            array_flatten_push(ctx, out, items[i]);
    }
    free_items(items, cnt);
    return out;
}

static struct leptris_xpath_result* fn_array_index_of(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    MapEntries e = {0};
    if (!array_single_array_arg(ctx, args[0], &e)) return NULL;
    int coll = 0;
    if (n >= 3 && !fn40_collation_arg(ctx, args, 2, &coll)) {
        map_entries_free(&e);
        return NULL;
    }
    size_t scnt = 0;
    char** sitems = collect_items_raw(ctx, args, n, 1, &scnt);
    if (!sitems) {
        map_entries_free(&e);
        return NULL;
    }
    struct leptris_xpath_result* out = seq_new();
    for (size_t i = 0; out && i < e.n; i++) {
        char** mitems = NULL;
        size_t mcnt = 0;
        if (!array_member_items_raw(e.v[i], &mitems, &mcnt)) continue;
        int eq = (mcnt == scnt);
        for (size_t k = 0; eq && k < scnt; k++)
            eq = array_item_raw_equal(mitems[k], sitems[k], coll);
        free_items(mitems, mcnt);
        if (eq) {
            char pos[32];
            snprintf(pos, sizeof(pos), "\x03N%zu", i + 1);
            fn40_push_raw(out, pos);
        }
    }
    free_items(sitems, scnt);
    map_entries_free(&e);
    return out;
}

static struct leptris_xpath_result* fn_array_index_where(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    MapEntries e = {0};
    if (!array_single_array_arg(ctx, args[0], &e)) return NULL;
    char* cc = fn_item_content(ctx, args, 1);
    if (!cc) {
        map_entries_free(&e);
        return fn40_err(ctx, "XPTY0004",
                        "array:index-where predicate must be a function item");
    }
    int arity = map_cb_arity(cc);
    if (arity < 0 || arity > 2) {
        free(cc);
        map_entries_free(&e);
        return fn40_err(ctx, "XPTY0004",
                        "array:index-where predicate arity not supported");
    }
    struct leptris_xpath_result* out = seq_new();
    int ok = 1;
    for (size_t i = 0; out && i < e.n && ok; i++) {
        struct leptris_xpath_result* r = array_call_member_cb(
            ctx, cc, arity, e.v[i], i + 1, 2);
        if (!r) { ok = 0; break; }
        int truth = 0;
        if (!array_pred_truth(ctx, r, 1, &truth)) {
            xpath_result_free(r);
            ok = 0;
            break;
        }
        xpath_result_free(r);
        if (truth) {
            char pos[32];
            snprintf(pos, sizeof(pos), "\x03N%zu", i + 1);
            fn40_push_raw(out, pos);
        }
    }
    free(cc);
    map_entries_free(&e);
    if (!ok) {
        if (out) xpath_result_free(out);
        return NULL;
    }
    (void)n;
    return out;
}

static struct leptris_xpath_result* fn_array_for_each(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    MapEntries e = {0};
    if (!array_single_array_arg(ctx, args[0], &e)) return NULL;
    char* cc = fn_item_content(ctx, args, 1);
    if (!cc) {
        map_entries_free(&e);
        return fn40_err(ctx, "XPTY0004",
                        "array:for-each action must be a function item");
    }
    int arity = map_cb_arity(cc);
    if (arity < 0 || arity > 2) {
        free(cc);
        map_entries_free(&e);
        return fn40_err(ctx, "XPTY0004",
                        "array:for-each action arity not supported");
    }
    MapEntries out = {0};
    int ok = 1;
    for (size_t i = 0; i < e.n && ok; i++) {
        struct leptris_xpath_result* r = array_call_member_cb(
            ctx, cc, arity, e.v[i], i + 1, 2);
        if (!r) { ok = 0; break; }
        char* enc = xpath_array_encode_value(r);
        xpath_result_free(r);
        if (!enc) { ok = 0; break; }
        array_entries_push_raw(&out, enc);
        free(enc);
    }
    free(cc);
    map_entries_free(&e);
    if (!ok) {
        map_entries_free(&out);
        return NULL;
    }
    struct leptris_xpath_result* res = xpath_array_value(&out);
    map_entries_free(&out);
    (void)n;
    return res;
}

static struct leptris_xpath_result* fn_array_filter(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    MapEntries e = {0};
    if (!array_single_array_arg(ctx, args[0], &e)) return NULL;
    char* cc = fn_item_content(ctx, args, 1);
    if (!cc) {
        map_entries_free(&e);
        return fn40_err(ctx, "XPTY0004",
                        "array:filter predicate must be a function item");
    }
    int arity = map_cb_arity(cc);
    if (arity < 0 || arity > 2) {
        free(cc);
        map_entries_free(&e);
        return fn40_err(ctx, "XPTY0004",
                        "array:filter predicate arity not supported");
    }
    MapEntries out = {0};
    int ok = 1;
    for (size_t i = 0; i < e.n && ok; i++) {
        struct leptris_xpath_result* r = array_call_member_cb(
            ctx, cc, arity, e.v[i], i + 1, 2);
        if (!r) { ok = 0; break; }
        int truth = 0;
        if (!array_pred_truth(ctx, r, 0, &truth)) {
            xpath_result_free(r);
            ok = 0;
            break;
        }
        xpath_result_free(r);
        if (truth) array_entries_push_raw(&out, e.v[i]);
    }
    free(cc);
    map_entries_free(&e);
    if (!ok) {
        map_entries_free(&out);
        return NULL;
    }
    struct leptris_xpath_result* res = xpath_array_value(&out);
    map_entries_free(&out);
    (void)n;
    return res;
}

static struct leptris_xpath_result* fn_array_for_each_pair(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    MapEntries a = {0}, b = {0};
    if (!array_single_array_arg(ctx, args[0], &a)) return NULL;
    if (!array_single_array_arg(ctx, args[1], &b)) {
        map_entries_free(&a);
        return NULL;
    }
    char* cc = fn_item_content(ctx, args, 2);
    if (!cc) {
        map_entries_free(&a);
        map_entries_free(&b);
        return fn40_err(ctx, "XPTY0004",
                        "array:for-each-pair action must be a function item");
    }
    int arity = map_cb_arity(cc);
    if (arity < 0 || arity > 3) {
        free(cc);
        map_entries_free(&a);
        map_entries_free(&b);
        return fn40_err(ctx, "XPTY0004",
                        "array:for-each-pair action arity not supported");
    }
    size_t pairs = a.n < b.n ? a.n : b.n;
    MapEntries out = {0};
    int ok = 1;
    for (size_t i = 0; i < pairs && ok; i++) {
        char* ma = NULL;
        char* mb = NULL;
        char posbuf[32];
        snprintf(posbuf, sizeof(posbuf), "\x03N%zu", i + 1);
        char* argv[3] = { NULL, NULL, posbuf };
        if (arity >= 1) { ma = array_member_cb_arg(a.v[i]); argv[0] = ma; }
        if (arity >= 2) { mb = array_member_cb_arg(b.v[i]); argv[1] = mb; }
        struct leptris_xpath_result* r =
            xpath_call_function_item(ctx, cc, argv, (size_t)arity);
        free(ma);
        free(mb);
        if (!r) { ok = 0; break; }
        char* enc = xpath_array_encode_value(r);
        xpath_result_free(r);
        if (!enc) { ok = 0; break; }
        array_entries_push_raw(&out, enc);
        free(enc);
    }
    free(cc);
    map_entries_free(&a);
    map_entries_free(&b);
    if (!ok) {
        map_entries_free(&out);
        return NULL;
    }
    struct leptris_xpath_result* res = xpath_array_value(&out);
    map_entries_free(&out);
    (void)n;
    return res;
}

/* array:fold-left(array, zero, $f) — f(acc, member), left to right;
 * the callback's declared arity is honoured (0..2). */
static struct leptris_xpath_result* fn_array_fold_left(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    MapEntries e = {0};
    if (!array_single_array_arg(ctx, args[0], &e)) return NULL;
    char* cc = fn_item_content(ctx, args, 2);
    if (!cc) {
        map_entries_free(&e);
        return fn40_err(ctx, "XPTY0004",
                        "array:fold-left action must be a function item");
    }
    int arity = map_cb_arity(cc);
    if (arity < 0 || arity > 2) {
        free(cc);
        map_entries_free(&e);
        return fn40_err(ctx, "XPTY0004",
                        "array:fold-left action arity not supported");
    }
    struct leptris_xpath_result* zr = xpath_evaluate(ctx, args[1]);
    if (!zr) {
        free(cc);
        map_entries_free(&e);
        return NULL;
    }
    if (e.n == 0) {
        free(cc);
        map_entries_free(&e);
        return zr;
    }
    char* acc = xpath_item_arg_string(zr);
    xpath_result_free(zr);
    if (!acc) acc = leptris_strdup("");
    struct leptris_xpath_result* result = NULL;
    int ok = (acc != NULL);
    for (size_t i = 0; i < e.n && ok; i++) {
        char* ma = NULL;
        char* argv[2] = { acc, NULL };
        if (arity >= 2) {
            ma = array_member_cb_arg(e.v[i]);
            argv[1] = ma;
        }
        struct leptris_xpath_result* r =
            xpath_call_function_item(ctx, cc, argv, (size_t)arity);
        free(ma);
        if (!r) { ok = 0; break; }
        char* ns = xpath_item_arg_string(r);
        free(acc);
        acc = ns ? ns : leptris_strdup("");
        if (result) xpath_result_free(result);
        result = r;
    }
    free(acc);
    free(cc);
    map_entries_free(&e);
    if (!ok) {
        if (result) xpath_result_free(result);
        return NULL;
    }
    (void)n;
    return result;
}

/* array:fold-right(array, zero, $f) — f(member, acc), right to left;
 * the callback's declared arity is honoured (0..2). */
static struct leptris_xpath_result* fn_array_fold_right(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    MapEntries e = {0};
    if (!array_single_array_arg(ctx, args[0], &e)) return NULL;
    char* cc = fn_item_content(ctx, args, 2);
    if (!cc) {
        map_entries_free(&e);
        return fn40_err(ctx, "XPTY0004",
                        "array:fold-right action must be a function item");
    }
    int arity = map_cb_arity(cc);
    if (arity < 0 || arity > 2) {
        free(cc);
        map_entries_free(&e);
        return fn40_err(ctx, "XPTY0004",
                        "array:fold-right action arity not supported");
    }
    struct leptris_xpath_result* zr = xpath_evaluate(ctx, args[1]);
    if (!zr) {
        free(cc);
        map_entries_free(&e);
        return NULL;
    }
    if (e.n == 0) {
        free(cc);
        map_entries_free(&e);
        return zr;
    }
    char* acc = xpath_item_arg_string(zr);
    xpath_result_free(zr);
    if (!acc) acc = leptris_strdup("");
    struct leptris_xpath_result* result = NULL;
    int ok = (acc != NULL);
    for (size_t i = e.n; i > 0 && ok; i--) {
        char* ma = NULL;
        char* argv[2] = { NULL, acc };
        if (arity >= 1) {
            ma = array_member_cb_arg(e.v[i - 1]);
            argv[0] = ma;
        }
        struct leptris_xpath_result* r =
            xpath_call_function_item(ctx, cc, argv, (size_t)arity);
        free(ma);
        if (!r) { ok = 0; break; }
        char* ns = xpath_item_arg_string(r);
        free(acc);
        acc = ns ? ns : leptris_strdup("");
        if (result) xpath_result_free(result);
        result = r;
    }
    free(acc);
    free(cc);
    map_entries_free(&e);
    if (!ok) {
        if (result) xpath_result_free(result);
        return NULL;
    }
    (void)n;
    return result;
}

/* ---- sequence/doc tail (#691) ---- */

/* First node of args[i], or the context node when the argument is
 * absent. Nodes are document-owned; the nodeset container holding
 * them may be freed after the pointer is taken. */
static void* node_arg_or_ctx(XPathContext* ctx, XPathASTNode** args,
                             size_t n, size_t i) {
    if (n > i) {
        struct leptris_xpath_result* r = xpath_evaluate(ctx, args[i]);
        void* nd = NULL;
        if (r && r->type == XPATH_RESULT_NODESET &&
            r->value.nodeset_value && r->value.nodeset_value->count)
            nd = r->value.nodeset_value->nodes[0];
        leptris_xpath_result_free(r);
        if (nd) return nd;
    }
    return ctx->context_node;
}

static struct leptris_xpath_result* fn_innermost(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    struct leptris_xpath_result* r = xpath_evaluate(ctx, args[0]);
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_NODESET);
    if (!out) { leptris_xpath_result_free(r); return NULL; }
    out->value.nodeset_value = xpath_nodeset_new();
    if (!out->value.nodeset_value) {
        xpath_result_free(out);
        leptris_xpath_result_free(r);
        return NULL;
    }
    if (r && r->type == XPATH_RESULT_NODESET && r->value.nodeset_value) {
        XPathNodeSet* src = r->value.nodeset_value;
        for (size_t i = 0; i < src->count; i++) {
            int covered = 0;
            for (LeptrisElement p = leptris_node_parent(src->nodes[i]);
                 p && !covered;
                 p = leptris_node_parent((LeptrisNodeRef)p))
                for (size_t j = 0; j < src->count; j++)
                    if (src->nodes[j] == (void*)p) { covered = 1; break; }
            if (!covered)
                xpath_nodeset_add(out->value.nodeset_value, src->nodes[i]);
        }
    }
    leptris_xpath_result_free(r);
    (void)n;
    return out;
}

static struct leptris_xpath_result* fn_outermost(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    struct leptris_xpath_result* r = xpath_evaluate(ctx, args[0]);
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_NODESET);
    if (!out) { leptris_xpath_result_free(r); return NULL; }
    out->value.nodeset_value = xpath_nodeset_new();
    if (!out->value.nodeset_value) {
        xpath_result_free(out);
        leptris_xpath_result_free(r);
        return NULL;
    }
    if (r && r->type == XPATH_RESULT_NODESET && r->value.nodeset_value) {
        XPathNodeSet* src = r->value.nodeset_value;
        char* covered = (char*)calloc(src->count ? src->count : 1, 1);
        if (!covered) {
            leptris_xpath_result_free(r);
            return out;
        }
        /* A node is dropped when some set member sits below it:
         * walk every member's ancestor chain and mark matches. */
        for (size_t j = 0; j < src->count; j++)
            for (LeptrisElement p = leptris_node_parent(src->nodes[j]); p;
                 p = leptris_node_parent((LeptrisNodeRef)p))
                for (size_t i = 0; i < src->count; i++)
                    if (src->nodes[i] == (void*)p) covered[i] = 1;
        for (size_t i = 0; i < src->count; i++)
            if (!covered[i])
                xpath_nodeset_add(out->value.nodeset_value, src->nodes[i]);
        free(covered);
    }
    leptris_xpath_result_free(r);
    (void)n;
    return out;
}

static struct leptris_xpath_result* fn_has_children(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    void* nd = node_arg_or_ctx(ctx, args, n, 0);
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_BOOLEAN);
    if (!out) return NULL;
    out->value.boolean_value = nd && leptris_node_first_child(nd) != NULL;
    return out;
}

static struct leptris_xpath_result* fn_nilled(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    void* nd = node_arg_or_ctx(ctx, args, n, 0);
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_BOOLEAN);
    if (!out) return NULL;
    out->value.boolean_value = 0;
    if (nd && leptris_node_get_type(nd) == LEPTRIS_NODE_TYPE_ELEMENT) {
        const char* v = leptris_element_attribute((LeptrisElement)nd,
                                                  "xsi:nil");
        out->value.boolean_value = v && strcmp(v, "true") == 0;
    }
    return out;
}

static int path_append(char** b, size_t* len, size_t* cap,
                       const char* s) {
    size_t sl = strlen(s);
    if (*len + sl + 1 > *cap) {
        size_t nc = *cap ? *cap : 64;
        while (nc < *len + sl + 1) nc *= 2;
        char* g = (char*)realloc(*b, nc);
        if (!g) return 0;
        *b = g;
        *cap = nc;
    }
    memcpy(*b + *len, s, sl);
    *len += sl;
    return 1;
}

static struct leptris_xpath_result* fn_path(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    void* nd = node_arg_or_ctx(ctx, args, n, 0);
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_STRING);
    if (!out) return NULL;
    out->value.string_value = leptris_strdup("");
    if (!nd || leptris_node_get_type(nd) != LEPTRIS_NODE_TYPE_ELEMENT)
        return out;
    /* Climb to the root, then emit downward with same-name
     * position predicates where siblings repeat the name. */
    LeptrisElement chain[256];
    size_t depth = 0;
    for (LeptrisElement e = (LeptrisElement)nd; e && depth < 256;
         e = leptris_node_parent((LeptrisNodeRef)e))
        chain[depth++] = e;
    char* b = NULL;
    size_t bl = 0, bc = 0;
    for (size_t i = depth; i-- > 0;) {
        const char* nm = leptris_element_get_name(chain[i]);
        path_append(&b, &bl, &bc, "/");
        path_append(&b, &bl, &bc, nm ? nm : "*");
        size_t same = 0, pos = 0;
        for (LeptrisNodeRef s = leptris_node_first_child(
                 (LeptrisNodeRef)leptris_node_parent((LeptrisNodeRef)chain[i]));
             s; s = leptris_node_next_sibling(s)) {
            if (leptris_node_get_type(s) != LEPTRIS_NODE_TYPE_ELEMENT)
                continue;
            const char* snm = leptris_element_get_name((LeptrisElement)s);
            if (!nm || (snm && strcmp(snm, nm) == 0)) {
                same++;
                if (s == (LeptrisNodeRef)chain[i]) pos = same;
            }
        }
        if (same > 1) {
            char idx[32];
            snprintf(idx, sizeof(idx), "[%zu]", pos);
            path_append(&b, &bl, &bc, idx);
        }
    }
    if (b) {
        free(out->value.string_value);
        b[bl] = 0;
        out->value.string_value = b;
    }
    return out;
}

/* fn:root (F&O 3.1 §14.5, XPath 2.0+ — leptris#2277): the root of the
 * tree the argument — or the context item — belongs to. On an attached
 * tree that is the engine's '/' — the document node (dom/
 * document_node.h: the XPath root node, the "/" pattern target). In
 * the CONTEXT-IS-ROOT eval mode (XSD 1.1 §3.12.4's data model, where
 * "the root node of the instance is necessarily constructed from E"
 * and E's [parent] has no value) it is the first ancestor-or-self
 * without a parent — the context element itself, so `(. is root())`
 * holds there; the same climb serves an orphan node no document owns.
 * An attribute climbs from its owner element (attributes have no
 * parent edge); an empty argument yields the empty sequence; an
 * atomic argument is a type error (XPTY0004). */
/* Attribute nodes have no parent edge: start at the owner element.
 * Synthetic attribute nodes are owned by the nodeset that carries
 * them — callers resolve the owner BEFORE releasing that nodeset. */
static void* fn_root_node_or_owner(void* nd) {
    if (nd && leptris_node_get_type(nd) == LEPTRIS_NODE_TYPE_ATTRIBUTE)
        nd = (void*)((LeptrisAttributeNode*)nd)->owner;
    return nd;
}

static struct leptris_xpath_result* fn_root(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    void* nd = fn_root_node_or_owner(ctx->context_node);
    struct leptris_xpath_result* out =
        xpath_result_new(XPATH_RESULT_NODESET);
    if (!out) return NULL;
    out->value.nodeset_value = xpath_nodeset_new();
    if (!out->value.nodeset_value) {
        xpath_result_free(out);
        return NULL;
    }
    if (n > 0) {
        struct leptris_xpath_result* r = xpath_evaluate(ctx, args[0]);
        if (!r) {
            xpath_result_free(out);
            return NULL;
        }
        XPathNodeSet* ns = NULL;
        if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value &&
            !r->value.nodeset_value->owns_synthetic_text)
            ns = r->value.nodeset_value;
        if (!ns) {
            xpath_result_free(r);
            xpath_result_free(out);
            snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                     "root(): the argument must be a node");
            snprintf(ctx->error_code, sizeof(ctx->error_code), "XPTY0004");
            return NULL;
        }
        /* The owner is read while the argument's nodeset — which owns
         * synthetic attribute nodes — is still alive. */
        nd = fn_root_node_or_owner(ns->count ? ns->nodes[0] : NULL);
        if (ns->count == 0) nd = NULL; /* root(()) = () */
        xpath_result_free(r);
        if (!nd) return out;
    }
    /* Climbing to the first ancestor-or-self without a parent — the
     * copy itself in CONTEXT-IS_ROOT mode (and an orphan's topmost
     * node), the document element of an attached tree otherwise. */
    while (nd) {
        LeptrisElement up = leptris_node_parent((LeptrisNodeRef)nd);
        if (!up) break;
        nd = (void*)up;
    }
    /* An attached tree's root is its document node (the DOM links no
     * parent above the document element). */
    if (nd && !ctx->xquery_context_is_root &&
        leptris_node_get_type(nd) == LEPTRIS_NODE_TYPE_ELEMENT) {
        struct leptris_document* d =
            leptris_element_get_document((LeptrisElement)nd);
        if (d) {
            LeptrisNode* dn = leptris_document_get_node(d);
            if (dn) nd = (void*)dn;
        }
    }
    if (nd) xpath_nodeset_add(out->value.nodeset_value, nd);
    return out;
}

/* ---- #2278: the URI functions (F&O §2.5 base-uri, §2.6 document-uri,
 * §15.9 static-base-uri) -------------------------------------------
 * These used to answer "" for every document. The document URI is
 * the root of every answer: leptris_parse_file stamps the resolved
 * path, leptris_document_set_uri supplies one for an in-memory
 * parse (the xmlReadMemory url / Nokogiri Document.parse(string,
 * url) shape), and a bare string parse carries none — "" there is
 * the spec answer, not a stub. */

/* The first node of an explicit argument, or the context node when
 * no argument was given; *empty = 1 when an explicit argument is the
 * empty sequence (node_arg_or_ctx folds that into the context node,
 * which the URI functions must not do — base-uri(()) is ()). */
static void* uri_node_arg(XPathContext* ctx, XPathASTNode** args,
                          size_t n, int* empty) {
    *empty = 0;
    if (n == 0) return ctx->context_node;
    struct leptris_xpath_result* r = xpath_evaluate(ctx, args[0]);
    void* nd = NULL;
    if (r && r->type == XPATH_RESULT_NODESET &&
        r->value.nodeset_value && r->value.nodeset_value->count)
        nd = r->value.nodeset_value->nodes[0];
    else
        *empty = 1;
    leptris_xpath_result_free(r);
    return nd;
}

/* The context document — the evaluation's document, else the
 * document of the context node (a node from another document, e.g.
 * a fn:doc()-loaded one, answers from ITS document). */
static struct leptris_document* uri_ctx_document(XPathContext* ctx) {
    if (ctx->document) return ctx->document;
    if (ctx->context_node)
        return leptris_element_get_document(
            (LeptrisElement)ctx->context_node);
    return NULL;
}

static struct leptris_xpath_result* uri_string_result(const char* s) {
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_STRING);
    if (!out) return NULL;
    out->value.string_value = leptris_strdup(s ? s : "");
    return out;
}

/* fn:base-uri([$arg]): the node's base URI — the document URI
 * resolved through every xml:base on the root-to-node chain (XML
 * Base, dom/leptris_node_base_uri). Zero-argument form rides the
 * context item; an empty argument is the empty sequence. */
static struct leptris_xpath_result* fn_base_uri(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    int empty = 0;
    void* nd = uri_node_arg(ctx, args, n, &empty);
    if (empty) return xpath_result_new(XPATH_RESULT_NODESET);
    char* b = nd ? leptris_node_base_uri((LeptrisNodeRef)nd) : NULL;
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_STRING);
    if (!out) { free(b); return NULL; }
    out->value.string_value = b ? b : leptris_strdup("");
    return out;
}

/* fn:document-uri([$arg]): the document URI of the argument's (else
 * the context's) document — "" when it has none (a string parse).
 * Lenient on the node kind: the spec wants a document node, every
 * consumer asks for the owning document's URI. */
static struct leptris_xpath_result* fn_document_uri(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    int empty = 0;
    void* nd = uri_node_arg(ctx, args, n, &empty);
    if (empty) return xpath_result_new(XPATH_RESULT_NODESET);
    struct leptris_document* d = NULL;
    if (n > 0 && nd)
        d = leptris_element_get_document((LeptrisElement)nd);
    else
        d = uri_ctx_document(ctx);
    return uri_string_result(d ? leptris_document_uri(d) : NULL);
}

/* fn:static-base-uri(): the STATIC context's base URI. The XQuery
 * prolog's `declare base-uri` when the query carries one — the XSD
 * lane compiles each {test} with the HOST schema document's URI
 * (XSD 1.1 §3.13.4.1 "the [base URI] of the host element": cta0024's
 * ends-with(static-base-uri(), 'cta0024.xsd')) — else, in the
 * standalone XPath engine, the context document's URI (the static
 * context's base URI defaults to the document's). */
static struct leptris_xpath_result* fn_static_base_uri(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    (void)args; (void)n;
    const char* b = ctx->xquery_base_uri;
    if (!b || !*b) {
        struct leptris_document* d = uri_ctx_document(ctx);
        b = d ? leptris_document_uri(d) : NULL;
    }
    return uri_string_result(b);
}

static struct leptris_xpath_result* fn_doc_available(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    char* path = re_str_arg(ctx, args, 0);
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_BOOLEAN);
    if (!out) { free(path); return NULL; }
    out->value.boolean_value = 0;
    if (path) {
        LeptrisDocument d = leptris_parse_file(path, NULL);
        if (d) {
            out->value.boolean_value = 1;
            leptris_document_free(d);
        }
        free(path);
    }
    (void)n;
    return out;
}

static struct leptris_xpath_result* fn_json_doc(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    (void)n;
    char* path = re_str_arg(ctx, args, 0);
    if (!path) return NULL;
    FILE* f = fopen(path, "rb");
    free(path);
    struct leptris_xpath_result* out = NULL;
    if (f) {
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        fseek(f, 0, SEEK_SET);
        char* buf = (char*)malloc(sz > 0 ? (size_t)sz + 1 : 1);
        if (buf) {
            size_t got = fread(buf, 1, (size_t)sz, f);
            buf[got] = 0;
            JsonScan s = { buf, 1 };
            out = json_root(&s);
            free(buf);
        }
        fclose(f);
    }
    if (!out) {
        snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                 "json-doc(): cannot load JSON");
        snprintf(ctx->error_code, sizeof(ctx->error_code), "FODC0002");
        return NULL;
    }
    return out;
}

/* ---- scalar tail (#691 slice 2) ---- */

/* Like re_str_arg, but an EMPTY SEQUENCE argument yields NULL
 * (fn:compare's empty-operand rule; re_str_arg stringifies empty
 * nodesets to ""). */
static char* re_str_arg_opt(XPathContext* ctx, XPathASTNode** args,
                            size_t i) {
    struct leptris_xpath_result* r = xpath_evaluate(ctx, args[i]);
    if (!r) return NULL;
    if (r->type == XPATH_RESULT_NODESET &&
        (!r->value.nodeset_value || r->value.nodeset_value->count == 0)) {
        leptris_xpath_result_free(r);
        return NULL;
    }
    char* s = (r->type == XPATH_RESULT_NODESET)
                  ? leptris_xpath_result_string(r)
                  : scalar_str(r);
    leptris_xpath_result_free(r);
    return s;
}

static struct leptris_xpath_result* fn_compare(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    char* a = re_str_arg_opt(ctx, args, 0);
    char* b = re_str_arg_opt(ctx, args, 1);
    struct leptris_xpath_result* out = NULL;
    (void)n;  /* consulted only in DUCET builds */
    if (a && b) {  /* an empty operand yields the empty sequence */
        int cmp;
#if LEPTRIS_HAS_DUCET
        if (n > 2) {
            leptris_collation coll;
            char* uri = re_str_arg(ctx, args, 2);
            if (!uri || leptris_collation_from_uri(uri, &coll) != 0) {
                snprintf(ctx->error_code, sizeof(ctx->error_code),
                         "FOCH0002");
                free(uri);
                free(a);
                free(b);
                return NULL;
            }
            free(uri);
            cmp = leptris_collation_compare(a, strlen(a), b, strlen(b),
                                            &coll);
        } else
#endif
            cmp = strcmp(a, b) < 0 ? -1 : strcmp(a, b) > 0 ? 1 : 0;
        out = xpath_result_new(XPATH_RESULT_NUMBER);
        if (out) out->value.number_value = cmp;
    } else {
        out = xpath_result_new(XPATH_RESULT_NODESET);
        if (out) out->value.nodeset_value = xpath_nodeset_new();
    }
    free(a);
    free(b);
    return out;
}

#if LEPTRIS_HAS_DUCET
/* fn:collation-key($key[, $collation]) — F&O 3.1: the string's
 * sort key under the collation, as xs:base64Binary. The result type
 * system has no binary kind (the public enum is ABI-frozen), so the
 * key travels as its lowercase-hex LEXICAL form: hex is injective
 * (eq = byte equality of the keys) AND order-preserving (lt/gt =
 * byte-wise key order). The 1-arg form rides the static default
 * collation (codepoint here: the key is the UTF-8 bytes). An empty
 * first operand yields the empty sequence. */
static struct leptris_xpath_result* fn_collation_key(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    char* key = re_str_arg_opt(ctx, args, 0);
    if (!key) return xpath_result_new(XPATH_RESULT_NODESET);
    leptris_collation coll;
    if (n >= 2) {
        char* uri = re_str_arg(ctx, args, 1);
        if (!uri || leptris_collation_from_uri(uri, &coll) != 0) {
            snprintf(ctx->error_code, sizeof(ctx->error_code), "FOCH0002");
            free(uri);
            free(key);
            return NULL;
        }
        free(uri);
    } else {
        /* collation-key#1 rides the static default collation, which
         * this engine defines as the Unicode codepoint collation —
         * its sort key is the string's own UTF-8 bytes (codepoint
         * order is memcmp order over UTF-8). */
        leptris_collation_from_uri(
            "http://www.w3.org/2005/xpath-functions/collation/"
            "codepoint",
            &coll);
    }
    unsigned char* sk = NULL;
    size_t sklen = 0;
    if (coll.kind == LEPTRIS_COLL_CODEPOINT) {
        sklen = strlen(key);
        sk = (unsigned char*)leptris_strdup(key);
        if (!sk && sklen) {
            free(key);
            return NULL;
        }
    } else if (leptris_collation_sortkey(key, strlen(key), &coll, &sk,
                                         &sklen) != 0) {
        free(key);
        return NULL;
    }
    free(key);
    /* Lowercase hex: injective like base64, but ALSO order-
     * preserving — '0'..'9' < 'a'..'f' keeps lexical lt equal to
     * byte-wise key lt, so collation-key lt collation-key compares
     * the underlying sort keys (base64's alphabet is not ordered). */
    static const char hex[] = "0123456789abcdef";
    char* b64 = (char*)malloc(sklen * 2 + 1);
    if (!b64) {
        free(sk);
        return NULL;
    }
    size_t o = 0;
    for (size_t i = 0; i < sklen; i++) {
        b64[o++] = hex[sk[i] >> 4];
        b64[o++] = hex[sk[i] & 0x0F];
    }
    b64[o] = '\0';
    free(sk);
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_STRING);
    if (out) out->value.string_value = b64;
    else free(b64);
    return out;
}

/* Slice 3: parse args[idx] as a collation URI for the sequence
 * functions. Sets *routed when comparisons must route through the
 * module (UCA or ascii-ci); codepoint stays the default fast path.
 * Unknown URIs set FODC0004. Returns 0 on success. */
#if LEPTRIS_HAS_DUCET
static int collation_arg_maybe(XPathContext* ctx, XPathASTNode** args,
                               size_t idx, leptris_collation* out,
                               int* routed) {
    *routed = 0;
    char* uri = re_str_arg(ctx, args, idx);
    if (!uri) return 0; /* absent/empty: default codepoint */
    if (leptris_collation_from_uri(uri, out) != 0) {
        free(uri);
        /* QT3 K-SeqDistinctValuesFunc-2 / cbcl-016: an unknown but
         * UNNEEDED collation may be ignored (any-of true|error) —
         * defer: the caller errors only when a string comparison
         * actually needs it. */
        *routed = -1;
        return 0;
    }
    free(uri);
    *routed = (out->kind == LEPTRIS_COLL_UCA ||
               out->kind == LEPTRIS_COLL_ASCII_CI);
    return 0;
}

static void collation_needed_error(XPathContext* ctx) {
    snprintf(ctx->error_code, sizeof(ctx->error_code), "FOCH0002");
}

/* Collation routing applies to plain string items only — -
 * marked carriers (B/N/F/D/d) keep their value-space equality. */
static int plain_str(const char* it) { return it[0] != '\x03'; }

static int str_eq_coll(const char* a, const char* b,
                       const leptris_collation* c) {
    return leptris_collation_compare(a, strlen(a), b, strlen(b), c) == 0;
}
#endif
#endif

static struct leptris_xpath_result* fn_codepoint_equal(XPathContext* ctx,
XPathASTNode** args, size_t n) {
if (ctx->xpath40 &&
    (!fn40_string_arg_ok(ctx, args[0], "codepoint-equal") ||
     !fn40_string_arg_ok(ctx, args[1], "codepoint-equal")))
return NULL;
char* a = re_str_arg_opt(ctx, args, 0);
char* b = re_str_arg_opt(ctx, args, 1);
struct leptris_xpath_result* out = NULL;
if (a && b) {
out = xpath_result_new(XPATH_RESULT_BOOLEAN);
if (out) out->value.boolean_value = strcmp(a, b) == 0;
} else {
/* an empty operand yields the empty sequence (F&O 7.6.2;
* fn-codepoint-equal-2/2a/2b — the fn:compare precedent) */
out = xpath_result_new(XPATH_RESULT_NODESET);
if (out) out->value.nodeset_value = xpath_nodeset_new();
}
free(a);
free(b);
(void)n;
return out;
}

#ifdef LEPTRIS_HAS_UTF8PROC
static int form_eq(const char* a, const char* b) {
    while (*a && *b) {
        char ca = *a, cb = *b;
        if (ca >= 'a' && ca <= 'z') ca -= 'a' - 'A';
        if (cb >= 'a' && cb <= 'z') cb -= 'a' - 'A';
        if (ca != cb) return 0;
        a++; b++;
    }
    return *a == '\0' && *b == '\0';
}

static struct leptris_xpath_result* fn_normalize_unicode(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    char* in = re_str_arg(ctx, args, 0);
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_STRING);
    if (!out) { free(in); return NULL; }
    /* F&O 7.4.4.1: the single-argument form normalizes with NFC
     * (the old code only normalized in the two-argument branch,
     * so normalize-unicode('A'+U+030A+U+0301') returned the
     * decomposed sequence instead of composing to Ǻ). The form's
     * leading/trailing whitespace is stripped; a zero-length form
     * means NO normalization — the value returns unchanged
     * (fn-normalize-unicode2args-4: U+00C5 and U+212B stay
     * distinct under ''). Any other form is unsupported:
     * FOCH0003 (K-NormalizeUnicodeFunc-3, cbcl-006a — the
     * XQuery 1.0-era FULLY-NORMALIZED form is gone from F&O 3.x). */
    char* form = (n >= 2) ? re_str_arg(ctx, args, 1) : NULL;
    leptris_unicode_normalization_t f = LEPTRIS_UNICODE_NFC;
    int identity = 0;
    if (form) {
        char* p = form;
        while (*p == ' ' || (*p >= '\t' && *p <= '\r')) p++;
        char* e = p + strlen(p);
        while (e > p && (e[-1] == ' ' || (e[-1] >= '\t' && e[-1] <= '\r')))
            e--;
        *e = '\0';
        if (p[0] == '\0') identity = 1;
        else if (form_eq(p, "NFD")) f = LEPTRIS_UNICODE_NFD;
        else if (form_eq(p, "NFKC")) f = LEPTRIS_UNICODE_NFKC;
        else if (form_eq(p, "NFKD")) f = LEPTRIS_UNICODE_NFKD;
        else if (!form_eq(p, "NFC")) {
            snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                     "Unsupported normalization form '%s'", p);
            snprintf(ctx->error_code, sizeof(ctx->error_code), "FOCH0003");
            free(form);
            free(in);
            xpath_result_free(out);
            return NULL;
        }
        free(form);
    }
    size_t ol = 0;
    char* norm = identity ? NULL : leptris_unicode_normalize(
        in ? in : "", in ? strlen(in) : 0, f, &ol);
    if (norm) {
        free(in);
        out->value.string_value = norm;
    } else {
        /* utf8proc rejected the input (or is disabled): the
         * identity string is the F&O-conformant fallback. */
        out->value.string_value = in ? in : leptris_strdup("");
    }
    return out;
}
#endif

/* ---- F&O §15.3.2: fn:in-scope-prefixes -----------------------------
 * The prefixes of $element's IN-SCOPE namespaces: its own
 * declarations plus every ancestor's, the nearest binding deciding
 * (the leptris_element_lookup_namespace resolution law — a shadowed
 * ancestor prefix never resurfaces; xmlns="" un-declares the
 * default namespace), the prebound xml prefix, and a zero-length
 * string when a default namespace is in scope. The order is
 * implementation-dependent. (#2184 ns4's assert:
 * in-scope-prefixes(.) = 'a' is existential over this sequence.) */
static struct leptris_xpath_result* fn_in_scope_prefixes(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    LeptrisElement e = NULL;
    if (n >= 1) {
        struct leptris_xpath_result* r = xpath_evaluate(ctx, args[0]);
        if (r) {
            if (r->type == XPATH_RESULT_NODESET &&
                r->value.nodeset_value && r->value.nodeset_value->count) {
                void* nd = r->value.nodeset_value->nodes[0];
                if (leptris_node_get_type(nd) == LEPTRIS_NODE_TYPE_ELEMENT)
                    e = (LeptrisElement)nd;
            }
            leptris_xpath_result_free(r);
        }
    }
    if (!e) {
        snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                 "in-scope-prefixes(): the argument must be an "
                 "element node");
        snprintf(ctx->error_code, sizeof(ctx->error_code), "XPTY0004");
        return NULL;
    }
    /* first-decided-wins tables, nearest element to the root */
    size_t cap = 16, np = 0;
    char** seen = (char**)malloc(cap * sizeof(*seen));
    char* live = (char*)malloc(cap);
    if (!seen || !live) {
        free(seen);
        free(live);
        return seq_new();
    }
    int default_ns = -1; /* -1 undecided, 1 in scope, 0 un-declared */
    for (LeptrisElement up = e; up;
         up = leptris_element_get_parent(up)) {
        size_t count = leptris_element_namespace_count(up);
        for (size_t i = 0; i < count; i++) {
            const char* p =
                leptris_element_namespace_decl_prefix(up, i);
            const char* u =
                leptris_element_namespace_decl_uri(up, i);
            int is_default = (!p || !p[0]);
            int decided = 0;
            if (is_default) {
                decided = (default_ns >= 0);
            } else {
                for (size_t k = 0; k < np && !decided; k++)
                    if (strcmp(seen[k], p) == 0) decided = 1;
            }
            if (decided) continue;
            int is_live = (u && u[0]);
            if (is_default) {
                default_ns = is_live;
                continue;
            }
            if (np == cap) {
                size_t nc = cap * 2;
                char** ns2 = (char**)realloc(seen,
                                             nc * sizeof(*ns2));
                char* nl2 = (char*)realloc(live, nc);
                if (!ns2 || !nl2) continue;
                seen = ns2;
                live = nl2;
                cap = nc;
            }
            char* d = strdup(p);
            if (!d) continue;
            seen[np] = d;
            live[np] = (char)is_live;
            np++;
        }
    }
    struct leptris_xpath_result* out = seq_new();
    if (out) {
        seq_push_str(out, "xml");
        for (size_t k = 0; k < np; k++)
            if (live[k]) seq_push_str(out, seen[k]);
        if (default_ns == 1) seq_push_str(out, "");
    }
    for (size_t k = 0; k < np; k++) free(seen[k]);
    free(seen);
    free(live);
    return out;
}

static struct leptris_xpath_result* fn_resolve_qname(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    struct leptris_xpath_result* qr = xpath_evaluate(ctx, args[0]);
    if (!qr) return NULL;
    /* F&O: an empty $qname yields the empty sequence. */
    if (qr->type == XPATH_RESULT_NODESET &&
        (!qr->value.nodeset_value ||
         xpath_nodeset_count(qr->value.nodeset_value) == 0)) {
        leptris_xpath_result_free(qr);
        return seq_new();
    }
    char* qn = xpath_to_string(qr);
    leptris_xpath_result_free(qr);
    if (!qn) return NULL;
    int prefixed = 0;
    size_t plen = 0;
    if (!fn40_qname_lexical_ok(qn, &prefixed, &plen)) {
        free(qn);
        return fn40_err(ctx, "FOCA0002",
                        "resolve-QName: invalid lexical QName");
    }
    LeptrisElement e = NULL;
    if (n >= 2) {
        struct leptris_xpath_result* r = xpath_evaluate(ctx, args[1]);
        if (!r) { free(qn); return NULL; }
        if (r->type == XPATH_RESULT_NODESET &&
            r->value.nodeset_value &&
            xpath_nodeset_count(r->value.nodeset_value)) {
            void* nd = r->value.nodeset_value->nodes[0];
            if (nd && leptris_node_get_type(nd) == LEPTRIS_NODE_TYPE_ELEMENT)
                e = (LeptrisElement)nd;
        }
        leptris_xpath_result_free(r);
    }
    const char* uri = NULL;
    const char* colon = prefixed ? strchr(qn, ':') : NULL;
    if (prefixed) {
        char prefix[128];
        if (plen >= sizeof(prefix)) {
            free(qn);
            return fn40_err(ctx, "FOCA0002",
                            "resolve-QName: prefix too long");
        }
        memcpy(prefix, qn, plen);
        prefix[plen] = 0;
        uri = e ? leptris_element_namespace_for_prefix(e, prefix) : NULL;
        if (!e || !uri || !uri[0]) {
            free(qn);
            return fn40_err(ctx, "FONS0004",
                            "resolve-QName: prefix has not been declared");
        }
    } else {
        uri = e ? leptris_element_namespace_for_prefix(e, NULL) : NULL;
    }
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_STRING);
    if (!out) { free(qn); return NULL; }
    out->value.string_value = leptris_strdup(qn);
    snprintf(last_qname_uri, sizeof(last_qname_uri), "%s",
             uri ? uri : "");
    /* string_value stays the lexical QName (the F&O string value);
     * the resolved expanded name rides decimal_lex for eq. */
    out->decimal_lex = xq_qname_canonical(qn, uri ? uri : "");
    out->atomic_type = "xs:QName";
    (void)colon;
    free(qn);
    return out;
}

static struct leptris_xpath_result* fn_environment_variable(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    struct leptris_xpath_result* r = xpath_evaluate(ctx, args[0]);
    if (!r) return NULL;
    int bad = 0;
    if (r->type == XPATH_RESULT_NODESET) {
        XPathNodeSet* ns = r->value.nodeset_value;
        if (!ns || xpath_nodeset_count(ns) != 1) bad = 1;
    } else if (r->type == XPATH_RESULT_BOOLEAN ||
               r->type == XPATH_RESULT_NUMBER) {
        bad = 1;
    } else if (r->type == XPATH_RESULT_STRING && r->atomic_type) {
        const char* at = r->atomic_type;
        if (strcmp(at, "xs:string") != 0 &&
            strcmp(at, "xs:untypedAtomic") != 0 &&
            strcmp(at, "xs:anyURI") != 0 &&
            strcmp(at, "xs:NCName") != 0 && strcmp(at, "xs:Name") != 0 &&
            strcmp(at, "xs:token") != 0 &&
            strcmp(at, "xs:normalizedString") != 0)
            bad = 1;
    }
    if (bad) {
        leptris_xpath_result_free(r);
        snprintf(ctx->error_code, sizeof(ctx->error_code), "XPTY0004");
        snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                 "environment-variable expects an xs:string");
        return NULL;
    }
    char* name = (r->type == XPATH_RESULT_NODESET)
                     ? leptris_xpath_result_string(r)
                     : scalar_str(r);
    leptris_xpath_result_free(r);
    if (!name) return NULL;
    const char* v = getenv(name);
    free(name);
    (void)n;
    if (!v) return seq_new();
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_STRING);
    if (!out) return NULL;
    out->value.string_value = leptris_strdup(v);
    return out;
}

#ifdef _WIN32
extern char** _environ;   /* MSVC CRT (MBCS build) */
#define LEPTRIS_ENVIRON _environ
#else
extern char** environ;
#define LEPTRIS_ENVIRON environ
#endif

static struct leptris_xpath_result* fn_available_env_vars(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    struct leptris_xpath_result* out = seq_new();
    if (!out) return NULL;
    for (char** e = LEPTRIS_ENVIRON; e && *e; e++) {
        const char* eq = strchr(*e, '=');
        if (!eq) continue;
        size_t nl = (size_t)(eq - *e);
        char* name = (char*)malloc(nl + 1);
        if (!name) continue;
        memcpy(name, *e, nl);
        name[nl] = 0;
        seq_push_str(out, name);
        free(name);
    }
    (void)ctx; (void)args; (void)n;
    return out;
}

/* #691 stragglers: the unparsed-text family over a raw file read
 * (same loader json-doc uses) and the empty catalog uri-collection. */
static char* read_file_text(const char* path, size_t* out_len) {
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* buf = (char*)malloc(sz > 0 ? (size_t)sz + 1 : 1);
    if (!buf) { fclose(f); return NULL; }
    size_t got = fread(buf, 1, (size_t)sz, f);
    buf[got] = 0;
    fclose(f);
    if (out_len) *out_len = got;
    return buf;
}

static struct leptris_xpath_result* fn_unparsed_text(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    char* path = re_str_arg(ctx, args, 0);
    if (path && path[0] && path[0] != '/' && path[0] != '\\' &&
        !leptris_uri_is_absolute(path) && ctx->xquery_base_uri &&
        ctx->xquery_base_uri[0]) {
        char merged[8192];
        if (leptris_uri_merge(ctx->xquery_base_uri, path, merged,
                              sizeof(merged)) == 0) {
            char* resolved = leptris_strdup(merged);
            if (resolved) {
                free(path);
                path = resolved;
            }
        }
    }
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_STRING);
    if (!out) { free(path); return NULL; }
    out->value.string_value = leptris_strdup("");
    if (path) {
        size_t len = 0;
        char* buf = read_file_text(path, &len);
        free(path);
        if (!buf) {
            xpath_result_free(out);
            snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                     "unparsed-text(): cannot load text");
            snprintf(ctx->error_code, sizeof(ctx->error_code), "FODC0002");
            return NULL;
        }
        free(out->value.string_value);
        out->value.string_value = buf;
    }
    (void)n;
    return out;
}

static struct leptris_xpath_result* fn_unparsed_text_lines(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    char* path = re_str_arg(ctx, args, 0);
    if (!path) return NULL;
    size_t len = 0;
    char* buf = read_file_text(path, &len);
    free(path);
    if (!buf) {
        snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                 "unparsed-text-lines(): cannot load text");
        snprintf(ctx->error_code, sizeof(ctx->error_code), "FODC0002");
        return NULL;
    }
    struct leptris_xpath_result* out = seq_new();
    if (!out) { free(buf); return NULL; }
    char* p = buf;
    while (p < buf + len) {
        char* nl = (char*)memchr(p, '\n', (size_t)(buf + len - p));
        char* end = nl ? nl : buf + len;
        char saved = *end;
        *end = 0;
        seq_push_str(out, p);
        *end = saved;
        p = nl ? nl + 1 : buf + len;
    }
    if (len > 0 && buf[len - 1] == '\n' && out->value.nodeset_value &&
        out->value.nodeset_value->count)
        out->value.nodeset_value->count--;  /* no trailing empty line */
    free(buf);
    (void)n;
    return out;
}

static struct leptris_xpath_result* fn_unparsed_text_available(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    char* path = re_str_arg(ctx, args, 0);
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_BOOLEAN);
    if (!out) { free(path); return NULL; }
    out->value.boolean_value = 0;
    if (path) {
        size_t len = 0;
        char* buf = read_file_text(path, &len);
        if (buf) {
            out->value.boolean_value = 1;
            free(buf);
        }
        free(path);
    }
    (void)n;
    return out;
}

static struct leptris_xpath_result* fn_uri_collection(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    struct leptris_xpath_result* out = seq_new();
    (void)ctx; (void)args; (void)n;
    return out;
}

/* #691: fn:random-number-generator. The map carries 'number'
 * only — 'next' and 'permute' are function-item closures (the
 * value-level model has no per-call callable state; tracked in
 * TODO.xslt-full/04). Seeded calls are deterministic (xorshift64*
 * over an FNV-1a of the seed); unseeded calls mix the clock. */
static struct leptris_xpath_result* fn_random_number_generator(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    char* seed = (n >= 1) ? re_str_arg(ctx, args, 0) : NULL;
    unsigned long long st;
    if (seed) {
        st = 1469598103934665603ULL;
        for (const char* p = seed; *p; p++) {
            st ^= (unsigned char)*p;
            st *= 1099511628211ULL;
        }
    } else {
        st = (unsigned long long)time(NULL) * 6364136223846793005ULL
             ^ (unsigned long long)(uintptr_t)ctx;
    }
    st ^= st >> 12; st ^= st << 25; st ^= st >> 27;
    st *= 2685821657736338717ULL;
    double v = (double)(st >> 11) / 9007199254740992.0;

    char numbuf[64];
    snprintf(numbuf, sizeof(numbuf), "%.17g", v);
    char* content = (char*)malloc(12 + strlen(numbuf) + 1);
    struct leptris_xpath_result* out =
        xpath_result_new(XPATH_RESULT_NODESET);
    if (!content || !out) {
        free(content);
        xpath_result_free(out);
        free(seed);
        return NULL;
    }
    sprintf(content, "\x03MAP\x02number\x01%s", numbuf);
    XPathTextNode* tn = xpath_synth_text(content, strlen(content));
    free(content);
    free(seed);
    out->value.nodeset_value = xpath_nodeset_new();
    if (!out->value.nodeset_value || !tn) {
        xpath_result_free(out);
        return NULL;
    }
    out->value.nodeset_value->owns_synthetic_text = 1;
    out->value.nodeset_value->is_sequence = 1;
    xpath_nodeset_add(out->value.nodeset_value, tn);
    return out;
}

/* #691: fn:format-number outside XSLT — the shared JDK pattern
 * core. #2612: the 2-argument form uses the query's `declare default
 * decimal-format` (else the built-in default); the 3-argument form
 * resolves its QName against the query's `declare decimal-format`
 * declarations (FODF1280 when unknown) and enforces the strict
 * picture grammar (FODF1310 on an invalid picture). */
static struct leptris_xpath_result* fn_format_number_plain(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    struct leptris_xpath_result* v = xpath_evaluate(ctx, args[0]);
    if (!v) return NULL;
    double num = leptris_xpath_result_number(v);
    leptris_xpath_result_free(v);
    char* pat = re_str_arg(ctx, args, 1);
    if (!pat) return NULL;
    char* key = (n >= 3) ? re_str_arg(ctx, args, 2) : NULL;
    if (n >= 3 && !key) { free(pat); return NULL; }
    const LeptrisXpDecimalFormat* list =
        (const LeptrisXpDecimalFormat*)ctx->xquery_decimal_formats;
    const LeptrisXpDecimalFormat* df = NULL;
    if (n >= 3) {
        const char* colon = strchr(key, ':');
        const char* uri = "";
        const char* local = key;
        if (colon) {
            size_t pl = (size_t)(colon - key);
            const char* r = xpath_expr_prefix_uri(ctx, key, pl);
            if (!r) r = leptris_xquery_prebound_ns(key, pl);
            if (!r) { free(pat); free(key); return NULL; }
            uri = r;
            local = colon + 1;
        }
        for (const LeptrisXpDecimalFormat* d = list; d; d = d->next) {
            if (!d->name || !d->uri || !d->local) continue;
            if (strcmp(d->uri, uri) == 0 && strcmp(d->local, local) == 0) {
                df = d;
                break;
            }
        }
        if (!df) { free(pat); free(key); return NULL; } /* FODF1280 */
    } else {
        for (const LeptrisXpDecimalFormat* d = list; d; d = d->next)
            if (!d->name) { df = d; break; }
    }
    static const char PM_UTF8[] = "\xE2\x80\xB0";
    LeptrisNumFormatSpec spec;
    memset(&spec, 0, sizeof(spec));
    spec.strict = 1;
    spec.decimal_sep = df ? df->decimal_sep : ".";
    spec.grouping_sep = df ? df->grouping_sep : ",";
    spec.nan = df ? df->nan : "NaN";
    spec.infinity = df ? df->infinity : "Infinity";
    spec.zero_digit = df ? df->zero_digit : '0';
    spec.minus_sign = df ? df->minus_sign : '-';
    spec.percent = df ? df->percent : "%";
    spec.per_mille = df ? df->per_mille : PM_UTF8;
    spec.exponent_sep = df ? df->exponent_sep : "e";
    spec.decimal_marker = df ? df->decimal_marker : ".";
    spec.grouping_marker = df ? df->grouping_marker : ",";
    spec.percent_marker = df ? df->percent_marker : "%";
    spec.per_mille_marker = df ? df->per_mille_marker : PM_UTF8;
    spec.exponent_marker = df ? df->exponent_marker : "e";
    spec.digit = df ? df->digit : '#';
    spec.pattern_sep = df ? df->pattern_sep : ';';
    char* out_s = leptris_format_number_core(num, pat, &spec);
    free(pat);
    free(key);
    if (!out_s) return NULL; /* FODF1310: invalid picture */
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_STRING);
    if (!out) { free(out_s); return NULL; }
    out->value.string_value = out_s;
    return out;
}

/* Anchor a constructed-node document on the SOURCE document
 * (#691): plain leptris_xpath_eval frees the context before the
 * result is consumed, so the ctx owned_docs chain cannot carry
 * constructed nodes; the source doc's lifetime is the only owner
 * that outlives the result. */
int xq_anchor_on_source(XPathContext* ctx,
                        struct leptris_document* anchored) {
    struct leptris_document* src = ctx->document;
    if (!src) {
        leptris_document_free(anchored);
        return -1;
    }
    if (src->n_anchored_docs == src->cap_anchored_docs) {
        size_t nc = src->cap_anchored_docs
                        ? src->cap_anchored_docs * 2 : 4;
        struct leptris_document** grown = (struct leptris_document**)
            realloc(src->anchored_docs, nc * sizeof(*grown));
        if (!grown) {
            leptris_document_free(anchored);
            return -1;
        }
        src->anchored_docs = grown;
        src->cap_anchored_docs = nc;
    }
    src->anchored_docs[src->n_anchored_docs++] = anchored;
    return 0;
}

/* #691: fn:snapshot — detached deep copies of the input elements
 * on a fresh document anchored on the SOURCE tree. */
static struct leptris_xpath_result* fn_snapshot(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    struct leptris_xpath_result* r = xpath_evaluate(ctx, args[0]);
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_NODESET);
    if (!out) { leptris_xpath_result_free(r); return NULL; }
    out->value.nodeset_value = xpath_nodeset_new();
    if (!out->value.nodeset_value) {
        xpath_result_free(out);
        leptris_xpath_result_free(r);
        return NULL;
    }
    if (r && r->type == XPATH_RESULT_NODESET && r->value.nodeset_value &&
        r->value.nodeset_value->count) {
        LeptrisDocument doc = leptris_document_create();
        LeptrisElement wrap = doc ? leptris_element_create(doc, "snapshot")
                                  : NULL;
        if (wrap) {
            XPathNodeSet* src = r->value.nodeset_value;
            for (size_t i = 0; i < src->count; i++) {
                void* nd = src->nodes[i];
                if (leptris_node_get_type(nd) != LEPTRIS_NODE_TYPE_ELEMENT)
                    continue;
                LeptrisElement c = leptris_element_append_copy(
                    wrap, (LeptrisElement)nd);
                if (c) xpath_nodeset_add(out->value.nodeset_value, c);
            }
            if (xq_anchor_on_source(ctx, doc) != 0) {
                xpath_result_free(out);
                leptris_xpath_result_free(r);
                return NULL;
            }
        } else if (doc) {
            leptris_document_free(doc);
        }
    }
    leptris_xpath_result_free(r);
    (void)n;
    return out;
}

#ifdef LEPTRIS_HAVE_POSIX_RE
/* #691: fn:analyze-string — the fn:match / fn:non-match element
 * model (fn:group children carry @nr) built on a fresh document
 * anchored on the SOURCE tree (the anchor chain snapshot shipped).
 * POSIX regex with the same flag translation fn:matches uses. */
static void analyze_append_text(LeptrisDocument doc, LeptrisElement parent,
                                const char* p, size_t n) {
    if (!n) return;
    char* buf = (char*)malloc(n + 1);
    if (!buf) return;
    memcpy(buf, p, n);
    buf[n] = 0;
    LeptrisNodeRef tn = leptris_text_node_create(doc, buf);
    free(buf);
    if (tn) leptris_element_append_child(parent, (LeptrisElement)tn);
}

static struct leptris_xpath_result* fn_analyze_string(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    char* in = re_str_arg(ctx, args, 0);
    char* pat = re_str_arg(ctx, args, 1);
    char* fl = (n >= 3) ? re_str_arg(ctx, args, 2) : leptris_strdup("");
    if (!in || !pat) { free(in); free(pat); free(fl); return NULL; }
    re_xpat xr;
    re_xpat_init(&xr);
    int aflags = re_flags(fl);
    struct leptris_xpath_result* out = NULL;
    if (aflags >= 0 && re_translate(pat, fl, &xr, NULL, 0) == 0) {
        regex_t rx;
        re_lazy az;
        int have_rx = 0, have_az = 0;
        if (xr.lazy) {
            if (re_lazy_init(&az, &xr, aflags, strlen(in)) == 0)
                have_az = 1;
        } else if (regcomp(&rx, xr.xp, aflags) == 0) {
            have_rx = 1;
        }
        if (have_rx || have_az) {
            LeptrisDocument doc = leptris_document_create();
            LeptrisElement root =
                doc ? leptris_element_create(doc, "fn:analyze-string") : NULL;
            if (root) {
                /* F+O model: the result carries the functions namespace,
                 * resolvable through one root declaration (#846). */
                leptris_element_add_namespace_definition(
                    root, "fn", "http://www.w3.org/2005/xpath-functions");
                regmatch_t pm[12];
                /* #857: ask for exactly re_nsub+1 slots — BSD regexec
                 * leaves the remainder untouched, so stale stack data
                 * (from a previous analyze-string call) read as phantom
                 * groups and corrupted the match/group spans. */
                size_t ngroups = have_rx ? (size_t)rx.re_nsub
                                         : (size_t)xr.ngroups;
                const size_t nmatch =
                    ngroups + 1 <= 12 ? ngroups + 1 : 12;
                const int max_group = (int)nmatch - 1;
                const char* p = in;
                while (*p &&
                       (have_az
                            ? re_lazy_exec(&az, p, 0, nmatch, pm)
                            : regexec(&rx, p, nmatch, pm, 0)) == 0) {
                if (pm[0].rm_so > 0) {
                    LeptrisElement nm =
                        leptris_element_create(doc, "fn:non-match");
                    if (nm) {
                        analyze_append_text(doc, nm, p,
                                            (size_t)pm[0].rm_so);
                        leptris_element_append_child(root, nm);
                    }
                }
                LeptrisElement m = leptris_element_create(doc, "fn:match");
                if (m) {
                    /* POSIX pmatch offsets are SUBJECT-relative (to
                     * p, not the match start) — #857: basing them at
                     * the match start read past the match whenever
                     * the match did not begin at offset 0. */
                    regoff_t prev = pm[0].rm_so;
                    char nrbuf[8];
                    for (int g = 1; g <= max_group; g++) {
                        if (pm[g].rm_so < 0) break;
                        analyze_append_text(doc, m, p + prev,
                                            (size_t)(pm[g].rm_so - prev));
                        LeptrisElement ge =
                            leptris_element_create(doc, "fn:group");
                        snprintf(nrbuf, sizeof(nrbuf), "%d", g);
                        leptris_element_set_attribute(ge, "nr", nrbuf);
                        analyze_append_text(doc, ge, p + pm[g].rm_so,
                                            (size_t)(pm[g].rm_eo -
                                                     pm[g].rm_so));
                        leptris_element_append_child(m, ge);
                        prev = pm[g].rm_eo;
                    }
                    analyze_append_text(doc, m, p + prev,
                                        (size_t)(pm[0].rm_eo - prev));
                    leptris_element_append_child(root, m);
                }
                if (pm[0].rm_eo == pm[0].rm_so) {
                    /* zero-length match: emit the char, advance one
                     * byte (UTF-8 self-synchronizing boundary is
                     * acceptable for the value-level model). */
                    LeptrisElement nm =
                        leptris_element_create(doc, "fn:non-match");
                    if (nm) {
                        analyze_append_text(doc, nm, p, 1);
                        leptris_element_append_child(root, nm);
                    }
                    p++;
                } else {
                    p += pm[0].rm_eo;
                }
            }
            if (*p) {
                LeptrisElement nm =
                    leptris_element_create(doc, "fn:non-match");
                if (nm) {
                    analyze_append_text(doc, nm, p, strlen(p));
                    leptris_element_append_child(root, nm);
                }
            }
            out = xpath_result_new(XPATH_RESULT_NODESET);
            if (out) {
                out->value.nodeset_value = xpath_nodeset_new();
                if (!out->value.nodeset_value) {
                    xpath_result_free(out);
                    out = NULL;
                } else {
                    xpath_nodeset_add(out->value.nodeset_value, root);
                }
            }
            if (!out || xq_anchor_on_source(ctx, doc) != 0) {
                if (out) { xpath_result_free(out); out = NULL; }
            }
            } else if (doc) {
                leptris_document_free(doc);
            }
            if (have_rx) regfree(&rx);
            if (have_az) re_lazy_free(&az);
        }
        re_xpat_free(&xr);
    } else {
        re_xpat_free(&xr);
    }
    if (!out) {
        out = xpath_result_new(XPATH_RESULT_STRING);
        if (out) out->value.string_value = leptris_strdup("");
    }
    free(in);
    free(pat);
    free(fl);
    return out;
}
#endif

/* ============================================================================
 * F&O 4.0 function family (QT4 P2, #2612)
 *
 * Ground truth: QT4CG XPath/XQuery Functions & Operators 4.0 draft and
 * the qt4tests cases vendored under test/qt4/fn/.
 * ============================================================================ */

typedef struct {
    char* p;
    size_t len, cap;
    int oom;
} Fn40Buf;

static void fn40_buf_put(Fn40Buf* b, const char* s, size_t n) {
    if (b->oom) return;
    if (b->len + n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap : 64;
        while (cap < b->len + n + 1) cap *= 2;
        char* g = (char*)realloc(b->p, cap);
        if (!g) { b->oom = 1; return; }
        b->p = g;
        b->cap = cap;
    }
    if (n) memcpy(b->p + b->len, s, n);
    b->len += n;
    b->p[b->len] = 0;
}

static void fn40_buf_put_cp(Fn40Buf* b, unsigned cp) {
    char u[4];
    size_t n = 0;
    if (cp <= 0x7F) {
        u[n++] = (char)cp;
    } else if (cp <= 0x7FF) {
        u[n++] = (char)(0xC0 | (cp >> 6));
        u[n++] = (char)(0x80 | (cp & 0x3F));
    } else if (cp <= 0xFFFF) {
        u[n++] = (char)(0xE0 | (cp >> 12));
        u[n++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        u[n++] = (char)(0x80 | (cp & 0x3F));
    } else {
        u[n++] = (char)(0xF0 | (cp >> 18));
        u[n++] = (char)(0x80 | ((cp >> 12) & 0x3F));
        u[n++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        u[n++] = (char)(0x80 | (cp & 0x3F));
    }
    fn40_buf_put(b, u, n);
}

static struct leptris_xpath_result* fn40_err(XPathContext* ctx,
                                             const char* code,
                                             const char* msg) {
    snprintf(ctx->error_msg, sizeof(ctx->error_msg), "%s", msg);
    snprintf(ctx->error_code, sizeof(ctx->error_code), "%s", code);
    return NULL;
}

/* Push a raw item carrier into a sequence result: pointer carriers
 * decode back to their node (element identity), typed marks and
 * array/map carriers keep their content verbatim. */
static void fn40_push_raw(struct leptris_xpath_result* seq,
                          const char* s) {
    if (!seq || !seq->value.nodeset_value) return;
    if (s && s[0] == '\x03' && s[1] == 'P') {
        void* cn = xpath_carrier_node_of(s);
        if (cn) {
            xpath_nodeset_add(seq->value.nodeset_value, cn);
            return;
        }
    }
    XPathTextNode* tn =
        xpath_synth_text(s ? s : "", s ? strlen(s) : 0);
    if (tn) xpath_nodeset_add(seq->value.nodeset_value, tn);
}

static int fn40_is_fn_carrier(const char* c) {
    if (!c || c[0] != '\x03' || c[1] != 'F') return 0;
    if (c[2] == 'R') return 1;
    if (c[2] == 'N' && c[3] == '\x02') return 1;
    if (c[2] == 'P') return 1;   /* fn:partial-apply carrier */
    if (c[2] == 'B') return 1;   /* builtin closure carrier */
    return 0;
}

/* Evaluate arg as a single string item. strict=1 rejects numeric and
 * boolean atomics (characters/decode-from-uri); strict=0 stringifies
 * them (trim-space). is_empty is set when the argument is (). */
static int fn40_single_string(XPathContext* ctx, XPathASTNode* arg,
                              char** out, int* is_empty, int strict) {
    *out = NULL;
    *is_empty = 0;
    struct leptris_xpath_result* r = xpath_evaluate(ctx, arg);
    if (!r) return 0;
    char* str = NULL;
    if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value) {
        XPathNodeSet* ns = r->value.nodeset_value;
        if (ns->count == 0) {
            *is_empty = 1;
        } else if (ns->count > 1) {
            xpath_result_free(r);
            fn40_err(ctx, "XPTY0004", "expected a single item");
            return 0;
        } else {
            void* nd = ns->nodes[0];
            if ((int)XPATH_NODE_TYPE(nd) == LEPTRIS_NODE_TEXT) {
                const char* c = ((XPathTextNode*)nd)->content;
                if (!c) c = "";
                if (c[0] == '\x03') {
                    char mk = c[1];
                    if (fn40_is_fn_carrier(c)) {
                        xpath_result_free(r);
                        fn40_err(ctx, "FOTY0013",
                                 "function item cannot be atomized");
                        return 0;
                    }
                    if (mk == 'M' || mk == 'L') {
                        if (strict) {
                            xpath_result_free(r);
                            fn40_err(ctx, "XPTY0004", "array/map is not a string");
                            return 0;
                        }
                        char** mem = NULL;
                        size_t mn = 0;
                        if (!xpath_carrier_is_array(c) ||
                            !xpath_array_members_of(c, &mem, &mn) || mn != 1) {
                            free_items(mem, mn);
                            xpath_result_free(r);
                            fn40_err(ctx, mn > 1 ? "XPTY0004" : "FOTY0014",
                                     "map or multi-item array as string argument");
                            return 0;
                        }
                        const char* m0 = mem[0] ? mem[0] : "";
                        if (m0[0] == '\x03') {
                            if (m0[1] == 'M' || m0[1] == 'L' ||
                                fn40_is_fn_carrier(m0)) {
                                free_items(mem, mn);
                                xpath_result_free(r);
                                fn40_err(ctx, "XPTY0004", "nested container as string");
                                return 0;
                            }
                            if (m0[1] == 'P') {
                                void* cn = xpath_carrier_node_of(m0);
                                str = cn ? get_node_text(cn)
                                         : leptris_strdup("");
                            } else if (m0[1] && m0[2]) {
                                str = leptris_strdup(m0 + 2);
                            } else {
                                str = leptris_strdup("");
                            }
                        } else {
                            str = leptris_strdup(m0);
                        }
                        free_items(mem, mn);
                    } else if (mk == 'P') {
                        void* cn = xpath_carrier_node_of(c);
                        str = cn ? get_node_text(cn) : leptris_strdup("");
                    } else if (mk == 'U') {
                        str = leptris_strdup(c + 2);
                    } else if (mk == 'A') {
                        const char* sep = strchr(c, '\x01');
                        str = leptris_strdup(sep ? sep + 1 : "");
                    } else if (mk == 'N' || mk == 'D' || mk == 'O' ||
                               mk == 'F' || mk == 'B') {
                        if (strict) {
                            xpath_result_free(r);
                            fn40_err(ctx, "XPTY0004",
                                     "non-string atomic argument");
                            return 0;
                        }
                        str = get_node_text(nd);
                    } else if (mk == 'E' && c[2] == 0) {
                        *is_empty = 1;
                    } else {
                        if (strict) {
                            xpath_result_free(r);
                            fn40_err(ctx, "XPTY0004",
                                     "non-string atomic argument");
                            return 0;
                        }
                        str = leptris_strdup(c + 2);
                    }
                } else {
                    str = leptris_strdup(c);
                }
            } else {
                str = get_node_text(nd);
            }
        }
    } else if (r->type == XPATH_RESULT_STRING) {
        str = leptris_strdup(r->value.string_value
                                 ? r->value.string_value : "");
    } else if (r->type == XPATH_RESULT_NUMBER ||
               r->type == XPATH_RESULT_BOOLEAN) {
        if (strict) {
            xpath_result_free(r);
            fn40_err(ctx, "XPTY0004", "non-string atomic argument");
            return 0;
        }
        str = scalar_str(r);
        if (!str) str = leptris_strdup("");
    } else {
        xpath_result_free(r);
        fn40_err(ctx, "XPTY0004", "bad argument");
        return 0;
    }
    xpath_result_free(r);
    if (*is_empty) { free(str); return 1; }
    *out = str ? str : leptris_strdup("");
    return 1;
}

/* ---- fn:foot / fn:trunk (F&O 4.0) ---- */

static struct leptris_xpath_result* fn_foot(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    size_t cnt;
    char** items = collect_items_raw(ctx, args, n, 0, &cnt);
    if (!items) return NULL;
    struct leptris_xpath_result* out = seq_new();
    if (out && cnt) fn40_push_raw(out, items[cnt - 1]);
    free_items(items, cnt);
    return out;
}

static struct leptris_xpath_result* fn_trunk(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    size_t cnt;
    char** items = collect_items_raw(ctx, args, n, 0, &cnt);
    if (!items) return NULL;
    struct leptris_xpath_result* out = seq_new();
    if (out)
        for (size_t k = 0; k + 1 < cnt; k++) fn40_push_raw(out, items[k]);
    free_items(items, cnt);
    return out;
}

/* ---- fn:characters (F&O 4.0) ---- */

static struct leptris_xpath_result* fn_characters(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    (void)n;
    char* str = NULL;
    int is_empty = 0;
    if (!fn40_single_string(ctx, args[0], &str, &is_empty, 1)) return NULL;
    struct leptris_xpath_result* out = seq_new();
    if (!out) { free(str); return NULL; }
    if (is_empty || !str || !*str) { free(str); return out; }
    const unsigned char* p = (const unsigned char*)str;
    const unsigned char* end = p + strlen(str);
    while (p < end) {
        size_t len = 1;
        unsigned char c = *p;
        if (c >= 0xF0) len = 4;
        else if (c >= 0xE0) len = 3;
        else if (c >= 0xC0) len = 2;
        if (p + len > end) len = (size_t)(end - p);
        for (size_t k = 1; k < len; k++)
            if ((p[k] & 0xC0) != 0x80) { len = 1; break; }
        char ch[5];
        memcpy(ch, p, len);
        ch[len] = 0;
        seq_push_str(out, ch);
        p += len;
    }
    free(str);
    return out;
}

/* ---- fn:is-NaN (F&O 4.0) ---- */

/* err codes: 0 ok, 1 XPTY0004, 2 FOTY0013, 3 FORG0001 */
static int fn40_nan_of_str(const char* c, int* err) {
    if (!c) return 0;
    if (c[0] == '\x03') {
        char mk = c[1];
        if (mk == 'M') { *err = 2; return 0; }   /* map: FOTY0013 */
        if (mk == 'L') {
            char** mem = NULL;
            size_t mn = 0;
            int res = 0;
            if (xpath_array_members_of(c, &mem, &mn)) {
                if (mn == 1) {
                    /* array members may be stored unmarked: a member
                     * whose lexical is a double spelling (NaN/INF)
                     * atomizes to that numeric value. */
                    if (mem[0] && mem[0][0] != '\x03') {
                        char* e = NULL;
                        double d = strtod(mem[0], &e);
                        if (e != mem[0] && e && *e == 0) res = isnan(d);
                    } else {
                        res = fn40_nan_of_str(mem[0], err);
                    }
                } else if (mn > 1) {
                    *err = 1;
                }
                free_items(mem, mn);
                return res;
            }
            *err = 2;
            return 0;
        }
        if (fn40_is_fn_carrier(c)) { *err = 2; return 0; }
        if (mk == 'N' || mk == 'O' || mk == 'F') {
            const char* lex = c + 2;
            if (lex[0] == '\x02') lex++;
            return isnan(strtod(lex, NULL));
        }
        if (mk == 'D' || mk == 'B' || mk == 'A') return 0;
        if (mk == 'U') {
            char* e = NULL;
            double d = strtod(c + 2, &e);
            if (e == c + 2 || (e && *e)) { *err = 3; return 0; }
            return isnan(d);
        }
        if (mk == 'E' && c[2] == 0) { *err = 1; return 0; }
        if (mk == 'P') {
            void* cn = xpath_carrier_node_of(c);
            if (!cn) return 0;
            char* t = get_node_text(cn);
            char* e = NULL;
            double d = t ? strtod(t, &e) : 0;
            int ok = t && e != t && e && *e == 0;
            int res = ok && isnan(d);
            free(t);
            return res;
        }
        return 0;
    }
    /* plain synthetic text: xs:string -> not NaN */
    return 0;
}

static struct leptris_xpath_result* fn_is_nan(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    (void)n;
    struct leptris_xpath_result* r = xpath_evaluate(ctx, args[0]);
    if (!r) return NULL;
    int res = 0, err = 0;
    if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value) {
        XPathNodeSet* ns = r->value.nodeset_value;
        if (ns->count != 1) {
            err = 1;
        } else {
            void* nd = ns->nodes[0];
            if ((int)XPATH_NODE_TYPE(nd) == LEPTRIS_NODE_TEXT) {
                const char* c = ((XPathTextNode*)nd)->content;
                res = fn40_nan_of_str(c ? c : "", &err);
            } else {
                char* t = get_node_text(nd);
                char* e = NULL;
                double d = t ? strtod(t, &e) : 0;
                res = t && e != t && e && *e == 0 && isnan(d);
                free(t);
            }
        }
    } else if (r->type == XPATH_RESULT_NUMBER) {
        res = isnan(r->value.number_value);
    } else if (r->type == XPATH_RESULT_BOOLEAN) {
        res = 0;
    } else if (r->type == XPATH_RESULT_STRING) {
        res = 0;
    } else {
        err = 1;
    }
    xpath_result_free(r);
    if (err)
        return fn40_err(ctx, err == 2 ? "FOTY0013"
                                      : err == 3 ? "FORG0001" : "XPTY0004",
                        "is-NaN() requires a single atomic argument");
    struct leptris_xpath_result* out =
        xpath_result_new(XPATH_RESULT_BOOLEAN);
    if (out) out->value.boolean_value = res;
    return out;
}

/* ---- fn:decode-from-uri (F&O 4.0) ---- */

/* UTF-8 decode with WHATWG maximal-subpart error handling: each error
 * emits U+FFFD; a decoded NUL also maps to U+FFFD (qt4tests
 * decode-from-uri-18). */
static void fn40_utf8_decode_repair(const unsigned char* in, size_t n,
                                    Fn40Buf* out) {
    unsigned cp = 0;
    int needed = 0, seen = 0;
    unsigned lower = 0x80, upper = 0xBF;
    size_t i = 0;
    while (i < n) {
        unsigned b = in[i];
        if (needed == 0) {
            i++;
            if (b <= 0x7F) {
                if (b == 0) fn40_buf_put_cp(out, 0xFFFD);
                else fn40_buf_put_cp(out, b);
            } else if (b >= 0xC2 && b <= 0xDF) {
                cp = b & 0x1F; needed = 1; lower = 0x80; upper = 0xBF;
            } else if (b >= 0xE0 && b <= 0xEF) {
                cp = b & 0x0F; needed = 2;
                lower = (b == 0xE0) ? 0xA0 : 0x80;
                upper = (b == 0xED) ? 0x9F : 0xBF;
            } else if (b >= 0xF0 && b <= 0xF4) {
                cp = b & 0x07; needed = 3;
                lower = (b == 0xF0) ? 0x90 : 0x80;
                upper = (b == 0xF4) ? 0x8F : 0xBF;
            } else {
                fn40_buf_put_cp(out, 0xFFFD);
            }
        } else {
            if (b < lower || b > upper) {
                cp = 0; needed = seen = 0; lower = 0x80; upper = 0xBF;
                fn40_buf_put_cp(out, 0xFFFD);
                /* reconsume this byte */
                continue;
            }
            lower = 0x80; upper = 0xBF;
            cp = (cp << 6) | (b & 0x3F);
            seen++;
            i++;
            if (seen == needed) {
                fn40_buf_put_cp(out, cp);
                cp = 0; needed = seen = 0; lower = 0x80; upper = 0xBF;
            }
        }
    }
    if (needed != 0) fn40_buf_put_cp(out, 0xFFFD);
}

static int fn40_hexval(unsigned char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static struct leptris_xpath_result* fn_decode_from_uri(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    (void)n;
    char* str = NULL;
    int is_empty = 0;
    if (!fn40_single_string(ctx, args[0], &str, &is_empty, 1)) return NULL;
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_STRING);
    if (!out) { free(str); return NULL; }
    if (is_empty) {
        out->value.string_value = leptris_strdup("");
        free(str);
        return out;
    }
    const unsigned char* s = (const unsigned char*)str;
    size_t len = strlen(str);
    /* step 1: percent-decode into bytes; a malformed escape consumes
     * the '%' plus the next up to two bytes and emits U+FFFD. */
    Fn40Buf raw = {0};
    size_t i = 0;
    int bad = 0;
    while (i < len) {
        if (s[i] == '%') {
            int h1 = i + 1 < len ? fn40_hexval(s[i + 1]) : -1;
            int h2 = i + 2 < len ? fn40_hexval(s[i + 2]) : -1;
            if (h1 >= 0 && h2 >= 0) {
                unsigned char b = (unsigned char)((h1 << 4) | h2);
                fn40_buf_put(&raw, (const char*)&b, 1);
                i += 3;
            } else {
                bad = 1;
                i += 1;
                size_t take = len - i < 2 ? len - i : 2;
                i += take;
            }
        } else {
            fn40_buf_put(&raw, (const char*)&s[i], 1);
            i++;
        }
    }
    /* step 2: UTF-8-decode the byte stream, replacing errors. When a
     * malformed escape occurred we splice the U+FFFD markers in the
     * right positions: rebuild by tracking markers is complex, so
     * malformed escapes are re-walked below with explicit markers. */
    Fn40Buf decoded = {0};
    if (!bad) {
        fn40_utf8_decode_repair(
            (const unsigned char*)(raw.p ? raw.p : ""), raw.len, &decoded);
    } else {
        /* re-walk: valid escapes and literal bytes feed the decoder in
         * order; each malformed escape emits U+FFFD directly (flushing
         * the decoder's pending state first). */
        size_t k = 0;
        Fn40Buf seg = {0};
        while (k < len) {
            if (s[k] == '%') {
                int h1 = k + 1 < len ? fn40_hexval(s[k + 1]) : -1;
                int h2 = k + 2 < len ? fn40_hexval(s[k + 2]) : -1;
                if (h1 >= 0 && h2 >= 0) {
                    unsigned char b = (unsigned char)((h1 << 4) | h2);
                    fn40_buf_put(&seg, (const char*)&b, 1);
                    k += 3;
                    continue;
                }
                fn40_utf8_decode_repair(
                    (const unsigned char*)(seg.p ? seg.p : ""), seg.len,
                    &decoded);
                seg.len = 0;
                if (seg.p) seg.p[0] = 0;
                fn40_buf_put_cp(&decoded, 0xFFFD);
                k += 1;
                size_t take = len - k < 2 ? len - k : 2;
                k += take;
            } else {
                fn40_buf_put(&seg, (const char*)&s[k], 1);
                k++;
            }
        }
        fn40_utf8_decode_repair(
            (const unsigned char*)(seg.p ? seg.p : ""), seg.len, &decoded);
        if (seg.oom) decoded.oom = 1;
        free(seg.p);
    }
    free(raw.p);
    if (raw.oom || decoded.oom) {
        free(decoded.p);
        free(str);
        xpath_result_free(out);
        return NULL;
    }
    out->value.string_value = decoded.p ? decoded.p : leptris_strdup("");
    free(str);
    return out;
}

/* ---- fn:parse-uri / fn:build-uri (F&O 4.0 §7.6, PR215/PR2812) ----
 * parse-uri returns a uri-structure-record map carrier with the
 * fields uri, scheme, absolute, hierarchical, authority, userinfo,
 * host, port (integer), path, query, fragment, path-segments
 * (xs:string*), query-parameters (map(xs:string, xs:string*)?) and
 * filepath.  Absent components are the empty sequence ("\x05"-encoded
 * value).  The record map is key-sorted with the same bytewise order
 * the XPath map constructor's canonical sort produces, so the carrier
 * compares equal (fn:deep-equal) to a map literal with those entries. */

static int uri_is_alpha(unsigned char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}
static int uri_is_digit(unsigned char c) { return c >= '0' && c <= '9'; }
static int uri_is_scheme_rest(unsigned char c) {
    return uri_is_alpha(c) || uri_is_digit(c) || c == '+' || c == '-' ||
           c == '.';
}

/* Percent-decoding with WHATWG UTF-8 error repair (the
 * fn:decode-from-uri algorithm); form=1 first maps '+' to ' '. */
static char* uri_decode_n(const char* str, size_t len, int form) {
    const unsigned char* s = (const unsigned char*)str;
    Fn40Buf raw = {0};
    size_t i = 0;
    int bad = 0;
    while (i < len) {
        unsigned char c = s[i];
        if (form && c == '+') c = ' ';
        if (c == '%') {
            int h1 = i + 1 < len ? fn40_hexval(s[i + 1]) : -1;
            int h2 = i + 2 < len ? fn40_hexval(s[i + 2]) : -1;
            if (h1 >= 0 && h2 >= 0) {
                unsigned char b = (unsigned char)((h1 << 4) | h2);
                fn40_buf_put(&raw, (const char*)&b, 1);
                i += 3;
            } else {
                bad = 1;
                i += 1;
                size_t take = len - i < 2 ? len - i : 2;
                i += take;
            }
        } else {
            fn40_buf_put(&raw, (const char*)&c, 1);
            i++;
        }
    }
    Fn40Buf decoded = {0};
    if (!bad) {
        fn40_utf8_decode_repair(
            (const unsigned char*)(raw.p ? raw.p : ""), raw.len, &decoded);
    } else {
        size_t k = 0;
        Fn40Buf seg = {0};
        while (k < len) {
            unsigned char c = s[k];
            if (form && c == '+') c = ' ';
            if (c == '%') {
                int h1 = k + 1 < len ? fn40_hexval(s[k + 1]) : -1;
                int h2 = k + 2 < len ? fn40_hexval(s[k + 2]) : -1;
                if (h1 >= 0 && h2 >= 0) {
                    unsigned char b = (unsigned char)((h1 << 4) | h2);
                    fn40_buf_put(&seg, (const char*)&b, 1);
                    k += 3;
                    continue;
                }
                fn40_utf8_decode_repair(
                    (const unsigned char*)(seg.p ? seg.p : ""), seg.len,
                    &decoded);
                seg.len = 0;
                if (seg.p) seg.p[0] = 0;
                fn40_buf_put_cp(&decoded, 0xFFFD);
                k += 1;
                size_t take = len - k < 2 ? len - k : 2;
                k += take;
            } else {
                fn40_buf_put(&seg, (const char*)&c, 1);
                k++;
            }
        }
        fn40_utf8_decode_repair(
            (const unsigned char*)(seg.p ? seg.p : ""), seg.len, &decoded);
        if (seg.oom) decoded.oom = 1;
        free(seg.p);
    }
    free(raw.p);
    if (raw.oom || decoded.oom) {
        free(decoded.p);
        return NULL;
    }
    return decoded.p ? decoded.p : leptris_strdup("");
}

static char* uri_decode_str(const char* str, int form) {
    return uri_decode_n(str, str ? strlen(str) : 0, form);
}

/* Bytewise key sort (strncmp then shorter-first) matching the XPath
 * map constructor's canonical entry order. */
static int uri_key_cmp(const char* a, const char* b) {
    size_t la = strlen(a), lb = strlen(b);
    int c = strncmp(a, b, la < lb ? la : lb);
    if (c != 0) return c;
    return la < lb ? -1 : la > lb ? 1 : 0;
}

static void uri_entries_sort(MapEntries* e) {
    for (size_t a = 1; a < e->n; a++) {
        char* ek = e->k[a];
        char* ev = e->v[a];
        size_t b = a;
        while (b > 0 && uri_key_cmp(e->k[b - 1], ek) > 0) {
            e->k[b] = e->k[b - 1];
            e->v[b] = e->v[b - 1];
            b--;
        }
        e->k[b] = ek;
        e->v[b] = ev;
    }
}

/* Encode a list of decoded item strings as a map entry value: empty
 * -> "\x05", single -> the plain string, multi -> the sequence
 * envelope (same bytes the map constructor produces for a sequence
 * literal). */
static char* uri_seq_value(char** items, size_t n) {
    if (n == 0) return map_encode_empty_seq();
    if (n == 1) return leptris_strdup(items[0] ? items[0] : "");
    char* buf = NULL;
    size_t len = 0, cap = 0;
    map_seq_append_raw(&buf, &len, &cap, "\x05", 1);
    for (size_t j = 0; buf && j < n; j++) {
        char idx[32];
        int il = snprintf(idx, sizeof(idx), "\x0B%zu\x0C", j + 1);
        map_seq_append_raw(&buf, &len, &cap, idx, (size_t)il);
        map_seq_append_item(&buf, &len, &cap, items[j] ? items[j] : "",
                            items[j] ? strlen(items[j]) : 0);
    }
    return buf ? buf : map_encode_empty_seq();
}

/* Escape a nested map carrier for storage as a map entry value
 * (byte-stuffing ESC \x0E — see xpath_carrier.h). */
static char* uri_nested_escape(const char* carrier) {
    size_t n = strlen(carrier);
    char* out = (char*)malloc(2 * n + 1);
    if (!out) return NULL;
    size_t w = 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)carrier[i];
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

/* Known scheme hierarchy classes (F&O 4.0 leaves the lists
 * implementation-defined; these cover the RFC 3986 hierarchical
 * schemes plus the non-hierarchical opaque ones). */
static int uri_scheme_hier(const char* scheme, int* is_hier) {
    static const char* const hier[] = {
        "http", "https", "ftp", "ftps", "file", "ldap", "ldaps",
        "telnet", "ssh", "sftp", "git", "ws", "wss", "smb", "nfs",
        "rtsp", "gopher", NULL};
    static const char* const opaque[] = {
        "mailto", "news", "tel", "urn", "tag", "jar", "data",
        "javascript", "about", NULL};
    for (size_t i = 0; hier[i]; i++)
        if (strcasecmp(scheme, hier[i]) == 0) { *is_hier = 1; return 1; }
    for (size_t i = 0; opaque[i]; i++)
        if (strcasecmp(scheme, opaque[i]) == 0) { *is_hier = 0; return 1; }
    return 0;
}

static int uri_default_port(const char* scheme) {
    if (!scheme) return -1;
    if (strcasecmp(scheme, "http") == 0) return 80;
    if (strcasecmp(scheme, "https") == 0) return 443;
    if (strcasecmp(scheme, "ftp") == 0) return 21;
    if (strcasecmp(scheme, "ssh") == 0) return 22;
    return -1;
}

/* Query-parameters accumulator: ordered unique keys with the list of
 * decoded values each key saw. */
typedef struct {
    char** keys;
    char*** vals;
    size_t* nvals;
    size_t n, cap;
} UriParams;

static void uri_params_add(UriParams* p, const char* key, const char* val) {
    size_t i;
    for (i = 0; i < p->n; i++)
        if (strcmp(p->keys[i], key) == 0) break;
    if (i == p->n) {
        if (p->n == p->cap) {
            size_t nc = p->cap ? p->cap * 2 : 8;
            char** nk = (char**)realloc(p->keys, nc * sizeof(char*));
            if (!nk) return;
            p->keys = nk;
            char*** nv = (char***)realloc(p->vals, nc * sizeof(char**));
            if (!nv) return;
            p->vals = nv;
            size_t* nn = (size_t*)realloc(p->nvals, nc * sizeof(size_t));
            if (!nn) return;
            p->nvals = nn;
            p->cap = nc;
        }
        p->keys[p->n] = leptris_strdup(key ? key : "");
        p->vals[p->n] = NULL;
        p->nvals[p->n] = 0;
        p->n++;
    }
    char** nv2 = (char**)realloc(p->vals[i],
                                 (p->nvals[i] + 1) * sizeof(char*));
    if (!nv2) return;
    p->vals[i] = nv2;
    p->vals[i][p->nvals[i]++] = leptris_strdup(val ? val : "");
}

static void uri_params_free(UriParams* p) {
    for (size_t i = 0; i < p->n; i++) {
        free(p->keys[i]);
        for (size_t j = 0; j < p->nvals[i]; j++) free(p->vals[i][j]);
        free(p->vals[i]);
    }
    free(p->keys);
    free(p->vals);
    free(p->nvals);
}

static void uri_push_absent(MapEntries* e, const char* key) {
    map_entries_push(e, key, strlen(key), "\x05", 1);
}

static void uri_push_str(MapEntries* e, const char* key, const char* val) {
    if (val) map_entries_push(e, key, strlen(key), val, strlen(val));
    else uri_push_absent(e, key);
}

static struct leptris_xpath_result* fn_parse_uri(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    if (n < 1) return NULL;
    struct leptris_xpath_result* vr = xpath_evaluate(ctx, args[0]);
    if (!vr) return NULL;
    int value_empty = vr->type == XPATH_RESULT_NODESET &&
                      (!vr->value.nodeset_value ||
                       vr->value.nodeset_value->count == 0);
    char* orig = value_empty ? NULL : xpath_to_string(vr);
    leptris_xpath_result_free(vr);
    if (value_empty) {
        XPathNodeSet* out = xpath_nodeset_new();
        if (!out) return NULL;
        out->owns_synthetic_text = 1;
        out->is_sequence = 1;
        struct leptris_xpath_result* r = xpath_result_new(XPATH_RESULT_NODESET);
        if (!r) { xpath_nodeset_free(out); return NULL; }
        r->value.nodeset_value = out;
        return r;
    }

    /* options */
    int allow_dep = 0, omit_default = 0, unc_path = 0;
    if (n >= 2) {
        struct leptris_xpath_result* orr = xpath_evaluate(ctx, args[1]);
        if (orr) {
            char* v;
            if ((v = xpath_map_lookup_result(orr, "allow-deprecated-features"))) {
                if (strcmp(v, "true") == 0) allow_dep = 1;
                free(v);
            }
            if ((v = xpath_map_lookup_result(orr, "omit-default-ports"))) {
                if (strcmp(v, "true") == 0) omit_default = 1;
                free(v);
            }
            if ((v = xpath_map_lookup_result(orr, "unc-path"))) {
                if (strcmp(v, "true") == 0) unc_path = 1;
                free(v);
            }
            leptris_xpath_result_free(orr);
        }
    }
    (void)ctx;

    /* working string: backslashes become forward slashes */
    size_t slen = strlen(orig);
    char* s = (char*)malloc(slen + 1);
    if (!s) { free(orig); return NULL; }
    for (size_t i = 0; i < slen; i++)
        s[i] = orig[i] == '\\' ? '/' : orig[i];
    s[slen] = '\0';

    char* frag = NULL, *query = NULL, *scheme = NULL;
    /* fragment */
    {
        char* h = strchr(s, '#');
        if (h) {
            char* rawf = leptris_strdup(h + 1);
            *h = '\0';
            slen = (size_t)(h - s);
            if (rawf && rawf[0]) frag = uri_decode_str(rawf, 0);
            free(rawf);
        }
    }
    /* query */
    {
        char* qm = strchr(s, '?');
        if (qm) {
            char* rawq = leptris_strdup(qm + 1);
            *qm = '\0';
            slen = (size_t)(qm - s);
            if (rawq && rawq[0]) query = rawq;
            else free(rawq);
        }
    }
    /* scheme: ^([a-zA-Z][A-Za-z0-9+\-.]+):(.*)$ */
    if (s[0] && uri_is_alpha((unsigned char)s[0])) {
        size_t i = 1;
        while (s[i] && uri_is_scheme_rest((unsigned char)s[i])) i++;
        if (i >= 2 && s[i] == ':') {
            scheme = (char*)malloc(i + 1);
            if (scheme) {
                memcpy(scheme, s, i);
                scheme[i] = '\0';
            }
            memmove(s, s + i + 1, slen - (i + 1) + 1);
            slen -= i + 1;
        }
    }
    /* absolute: scheme present and fragment absent */
    int abs_set = 0, abs_val = 0;
    if (scheme && !frag) { abs_set = 1; abs_val = 1; }

    /* file scheme / windows drive detection */
    if (!scheme || strcasecmp(scheme, "file") == 0) {
        size_t i = 0;
        while (s[i] == '/') i++;
        if (uri_is_alpha((unsigned char)s[i]) && s[i + 1] &&
            (s[i + 1] == ':' || s[i + 1] == '|')) {
            size_t gl = slen - i;
            char* ns = (char*)malloc(gl + 2);
            if (ns) {
                ns[0] = '/';
                memcpy(ns + 1, s + i, gl);
                ns[2] = ':';
                ns[gl + 1] = '\0';
                free(s);
                s = ns;
                slen = gl + 1;
            }
            free(scheme);
            scheme = leptris_strdup("file");
        } else if (unc_path) {
            free(scheme);
            scheme = leptris_strdup("file");
        }
    }

    /* hierarchical */
    int hier_set = 0, hier_val = 0;
    if (scheme) {
        int hv = 0;
        if (uri_scheme_hier(scheme, &hv)) { hier_set = 1; hier_val = hv; }
    }
    if (!hier_set) {
        if (slen > 0) { hier_set = 1; hier_val = s[0] == '/'; }
    }
    if (hier_set && !hier_val) abs_set = 0;

    char* authority = NULL, *userinfo = NULL, *host = NULL, *portstr = NULL;
    char* filepath = NULL;
    int is_file = scheme && strcasecmp(scheme, "file") == 0;

    if (is_file) {
        int done = 0;
        if (unc_path) {
            /* ^ slash* (//[^/].*)$ */
            for (size_t k = 0; s[k]; k++) {
                if (s[k] == '/' && s[k + 1] == '/' && s[k + 2] &&
                    s[k + 2] != '/') {
                    char* ns = leptris_strdup(s + k);
                    if (ns) { free(s); s = ns; slen = strlen(s); }
                    filepath = leptris_strdup(s);
                    done = 1;
                    break;
                }
            }
        }
        if (!done) {
            /* ^ slash+ [A-Za-z]:/ */
            size_t i = 0;
            while (s[i] == '/') i++;
            if (i >= 1 && uri_is_alpha((unsigned char)s[i]) &&
                s[i + 1] == ':' && s[i + 2] == '/') {
                char* ns = (char*)malloc(slen - i + 2);
                if (ns) {
                    ns[0] = '/';
                    memcpy(ns + 1, s + i, slen - i + 1);
                    free(s);
                    s = ns;
                    slen = strlen(s);
                }
                filepath = leptris_strdup(s + 1);
            } else {
                size_t i2 = 0;
                while (s[i2] == '/') i2++;
                if (i2 > 1) {
                    char* ns = (char*)malloc(slen - i2 + 2);
                    if (ns) {
                        ns[0] = '/';
                        memcpy(ns + 1, s + i2, slen - i2 + 1);
                        free(s);
                        s = ns;
                        slen = strlen(s);
                    }
                }
                filepath = leptris_strdup(s);
            }
        }
    } else if (hier_set && hier_val) {
        if (s[0] == '/' && s[1] == '/') {
            const char* after = s + 2;
            const char* slash = strchr(after, '/');
            if (after[0] && !slash) {
                authority = leptris_strdup(after);
                s[0] = '\0';
                slen = 0;
            } else if (slash) {
                authority = (char*)malloc((size_t)(slash - after) + 1);
                if (authority) {
                    memcpy(authority, after, (size_t)(slash - after));
                    authority[slash - after] = '\0';
                    if (!authority[0]) { free(authority); authority = NULL; }
                }
                memmove(s, slash, strlen(slash) + 1);
                slen = strlen(s);
            }
        }
    }

    if (authority) {
        const char* rest = authority;
        const char* at = strchr(authority, '@');
        if (at) {
            char* ui = (char*)malloc((size_t)(at - authority) + 1);
            if (ui) {
                memcpy(ui, authority, (size_t)(at - authority));
                ui[at - authority] = '\0';
                rest = at + 1;
                char* colon = strchr(ui, ':');
                int has_pw = colon && colon[1] != '\0';
                if (!has_pw || allow_dep) userinfo = ui;
                else free(ui);
            } else {
                rest = at + 1;
            }
        }
        if (rest[0] == '[') {
            const char* rb = strchr(rest, ']');
            if (!rb) {
                /* err:FOUR0001 — unterminated IPv6/IPvFuture literal */
                if (ctx) {
                    snprintf(ctx->error_code, sizeof(ctx->error_code),
                             "FOUR0001");
                    snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                             "Invalid authority: unclosed '[' in URI");
                }
                free(authority); free(userinfo); free(host); free(portstr);
                free(scheme); free(query); free(frag); free(s); free(orig);
                return NULL;
            }
            host = (char*)malloc((size_t)(rb - rest) + 2);
            if (host) {
                memcpy(host, rest, (size_t)(rb - rest) + 1);
                host[rb - rest + 1] = '\0';
            }
            if (rb[1] == ':') portstr = leptris_strdup(rb + 2);
        } else if (rest[0]) {
            const char* colon = strchr(rest, ':');
            if (colon) {
                host = (char*)malloc((size_t)(colon - rest) + 1);
                if (host) {
                    memcpy(host, rest, (size_t)(colon - rest));
                    host[colon - rest] = '\0';
                }
                portstr = leptris_strdup(colon + 1);
            } else {
                host = leptris_strdup(rest);
            }
        }
        if (portstr) {
            if (!portstr[0]) { free(portstr); portstr = NULL; }
            else if (omit_default &&
                     uri_default_port(scheme) >= 0 &&
                     atoi(portstr) == uri_default_port(scheme)) {
                free(portstr);
                portstr = NULL;
            }
        }
    }

    /* path: the remaining string (zero-length -> absent) */
    char* path = slen > 0 ? leptris_strdup(s) : NULL;
    if (!filepath && !scheme && path) filepath = leptris_strdup(path);
    char* filepath_dec = NULL;
    if (filepath) {
        filepath_dec = uri_decode_str(filepath, 0);
        free(filepath);
    }
    /* path-segments: tokenize on '/' and URI-decode each token */
    char** segs = NULL;
    size_t nsegs = 0, segcap = 0;
    if (path) {
        const char* p = path;
        for (;;) {
            const char* sl = strchr(p, '/');
            size_t tl = sl ? (size_t)(sl - p) : strlen(p);
            char* dec = uri_decode_n(p, tl, 0);
            if (nsegs == segcap) {
                size_t nc = segcap ? segcap * 2 : 8;
                char** grown = (char**)realloc(segs, nc * sizeof(char*));
                if (!grown) { free(dec); break; }
                segs = grown;
                segcap = nc;
            }
            segs[nsegs++] = dec ? dec : leptris_strdup("");
            if (!sl) break;
            p = sl + 1;
        }
    }
    /* query-parameters */
    char* qp_value = NULL;
    if (query) {
        UriParams qp = {0};
        const char* p = query;
        for (;;) {
            const char* amp = strchr(p, '&');
            size_t tl = amp ? (size_t)(amp - p) : strlen(p);
            const char* eq = NULL;
            for (size_t i = 0; i < tl; i++)
                if (p[i] == '=') { eq = p + i; break; }
            char* key, *val;
            if (eq) {
                key = uri_decode_n(p, (size_t)(eq - p), 1);
                val = uri_decode_n(eq + 1, tl - (size_t)(eq - p) - 1, 1);
            } else {
                key = leptris_strdup("");
                val = uri_decode_n(p, tl, 1);
            }
            uri_params_add(&qp, key, val);
            free(key);
            free(val);
            if (!amp) break;
            p = amp + 1;
        }
        MapEntries inner = {0};
        for (size_t i = 0; i < qp.n; i++) {
            char* v = uri_seq_value(qp.vals[i], qp.nvals[i]);
            map_entries_push(&inner, qp.keys[i], strlen(qp.keys[i]),
                             v ? v : "", v ? strlen(v) : 0);
            free(v);
        }
        uri_entries_sort(&inner);
        char* carrier = xpath_map_encode(&inner);
        map_entries_free(&inner);
        uri_params_free(&qp);
        if (carrier) {
            qp_value = uri_nested_escape(carrier);
            free(carrier);
        }
    }

    /* assemble the record map */
    MapEntries e = {0};
    uri_push_str(&e, "uri", orig);
    uri_push_str(&e, "scheme", scheme);
    if (abs_set)
        map_entries_push(&e, "absolute", 8,
                         abs_val ? "\x03" "Bt" : "\x03" "Bf", 3);
    else uri_push_absent(&e, "absolute");
    if (hier_set)
        map_entries_push(&e, "hierarchical", 12,
                         hier_val ? "\x03" "Bt" : "\x03" "Bf", 3);
    else uri_push_absent(&e, "hierarchical");
    uri_push_str(&e, "authority", authority);
    uri_push_str(&e, "userinfo", userinfo);
    uri_push_str(&e, "host", host);
    if (portstr) map_entries_push(&e, "port", 4, portstr, strlen(portstr));
    else uri_push_absent(&e, "port");
    uri_push_str(&e, "path", path);
    uri_push_str(&e, "query", query);
    uri_push_str(&e, "fragment", frag);
    {
        char* sv = uri_seq_value(segs, nsegs);
        map_entries_push(&e, "path-segments", 13, sv ? sv : "",
                         sv ? strlen(sv) : 0);
        free(sv);
    }
    if (qp_value) {
        map_entries_push(&e, "query-parameters", 16, qp_value,
                         strlen(qp_value));
        free(qp_value);
    } else {
        uri_push_absent(&e, "query-parameters");
    }
    uri_push_str(&e, "filepath", filepath_dec);

    uri_entries_sort(&e);
    struct leptris_xpath_result* out = xpath_map_value(&e);
    map_entries_free(&e);

    for (size_t i = 0; i < nsegs; i++) free(segs[i]);
    free(segs);
    free(filepath_dec);
    free(path);
    free(authority);
    free(userinfo);
    free(host);
    free(portstr);
    free(scheme);
    free(query);
    free(frag);
    free(s);
    free(orig);
    return out;
}

/* ---- fn:build-uri (F&O 4.0 §7.6.3, PR215/PR2812) ---- */

static const char* uri_rec_get(const MapEntries* e, const char* key) {
    for (size_t i = 0; i < e->n; i++) {
        if (strcmp(e->k[i], key) != 0) continue;
        const char* v = e->v[i];
        /* Integer map values ride a "\x03N" type mark ("port": 443);
         * the record reader wants the plain lexical. */
        if (v && v[0] == '\x03' && v[1] &&
            (v[1] == 'N' || v[1] == 'O' || v[1] == 'D' ||
             (v[1] == 'F' && v[2] != 'R' &&
              !(v[2] == 'N' && v[3] == '\x02'))))
            return v + 2;
        return v;
    }
    return NULL;
}

/* A field is present when supplied and non-empty; the "\x05" marker
 * alone is the empty sequence. */
static int uri_val_present(const char* v) {
    return v && v[0] != '\0' && !(v[0] == '\x05' && v[1] == '\0');
}

static int uri_rec_key_known(const char* k) {
    static const char* const keys[] = {
        "uri", "scheme", "absolute", "hierarchical", "authority",
        "userinfo", "host", "port", "path", "query", "fragment",
        "path-segments", "query-parameters", "filepath", NULL};
    for (size_t i = 0; keys[i]; i++)
        if (strcmp(k, keys[i]) == 0) return 1;
    return 0;
}

static int uri_opt_key_known(const char* k) {
    /* unc-path is tolerated (the parser option travels alongside). */
    return strcmp(k, "allow-deprecated-features") == 0 ||
           strcmp(k, "omit-default-ports") == 0 ||
           strcmp(k, "unc-path") == 0;
}

/* Percent-encode control bytes (<0x20) and the characters in `extra`
 * (percent-escapes uppercase hex). */
static void uri_encode_into(Fn40Buf* b, const char* s, const char* extra) {
    static const char hex[] = "0123456789ABCDEF";
    const unsigned char* p = (const unsigned char*)s;
    while (*p) {
        unsigned char c = *p++;
        int enc = c < 0x20 || (c && strchr(extra, (int)c) != NULL);
        if (enc) {
            char e[3];
            e[0] = '%';
            e[1] = hex[c >> 4];
            e[2] = hex[c & 15];
            fn40_buf_put(b, e, 3);
        } else {
            fn40_buf_put(b, (const char*)&c, 1);
        }
    }
}

static char* uri_unescape_nested(const char* raw) {
    size_t n = strlen(raw);
    char* out = (char*)malloc(n + 1);
    if (!out) return NULL;
    memcpy(out, raw, n + 1);
    xpath_agg_unescape_inplace(out);
    return out;
}

/* A list-valued field: absent/empty -> NULL with *n = 0; otherwise
 * the decoded item strings (plain single value or sequence envelope).
 * An empty string is a one-item list holding ""; only the bare "\x05"
 * marker is the empty sequence. */
static char** uri_list_items(const char* raw, size_t* n) {
    *n = 0;
    if (!raw || (raw[0] == '\x05' && raw[1] == '\0')) return NULL;
    if (raw[0] == '\x05') {
        char** items = NULL;
        size_t k = 0;
        if (xpath_map_seq_items(raw, &items, &k)) {
            *n = k;
            return items;
        }
        return NULL;
    }
    char** items = (char**)malloc(sizeof(char*));
    if (!items) return NULL;
    items[0] = leptris_strdup(raw);
    *n = 1;
    return items;
}

static int uri_err(XPathContext* ctx, const char* code, const char* msg) {
    if (ctx) {
        snprintf(ctx->error_code, sizeof(ctx->error_code), "%s", code);
        snprintf(ctx->error_msg, sizeof(ctx->error_msg), "%s", msg);
    }
    return 0;
}

static struct leptris_xpath_result* fn_build_uri(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    if (n < 1) return NULL;
    struct leptris_xpath_result* rr = xpath_evaluate(ctx, args[0]);
    if (!rr) return NULL;
    const char* carrier = NULL;
    if (rr->type == XPATH_RESULT_NODESET && rr->value.nodeset_value &&
        rr->value.nodeset_value->count == 1) {
        void* nd = rr->value.nodeset_value->nodes[0];
        if (nd && (int)XPATH_NODE_TYPE(nd) == (int)LEPTRIS_NODE_TEXT) {
            const char* c = ((XPathTextNode*)nd)->content;
            if (c && strncmp(c, "\x03MAP", 4) == 0) carrier = c;
        }
    }
    if (!carrier) {
        uri_err(ctx, "XPTY0004", "build-uri: $parts must be a map");
        leptris_xpath_result_free(rr);
        return NULL;
    }
    MapEntries rec = {0};
    map_entries_decode(&rec, carrier + 4);
    leptris_xpath_result_free(rr);

    /* validate the record map keys */
    for (size_t i = 0; i < rec.n; i++) {
        if (!uri_rec_key_known(rec.k[i])) {
            uri_err(ctx, "XPTY0004", "build-uri: unknown record field");
            map_entries_free(&rec);
            return NULL;
        }
    }

    /* options */
    int allow_dep = 0, omit_default = 0;
    if (n >= 2) {
        struct leptris_xpath_result* orr = xpath_evaluate(ctx, args[1]);
        if (!orr) { map_entries_free(&rec); return NULL; }
        int empty_opt = orr->type == XPATH_RESULT_NODESET &&
                        (!orr->value.nodeset_value ||
                         orr->value.nodeset_value->count == 0);
        const char* ocar = NULL;
        if (!empty_opt && orr->type == XPATH_RESULT_NODESET &&
            orr->value.nodeset_value &&
            orr->value.nodeset_value->count == 1) {
            void* nd = orr->value.nodeset_value->nodes[0];
            if (nd && (int)XPATH_NODE_TYPE(nd) == (int)LEPTRIS_NODE_TEXT) {
                const char* c = ((XPathTextNode*)nd)->content;
                if (c && strncmp(c, "\x03MAP", 4) == 0) ocar = c;
            }
        }
        if (!empty_opt) {
            if (!ocar) {
                uri_err(ctx, "XPTY0004", "build-uri: $options must be a map");
                leptris_xpath_result_free(orr);
                map_entries_free(&rec);
                return NULL;
            }
            MapEntries opt = {0};
            map_entries_decode(&opt, ocar + 4);
            leptris_xpath_result_free(orr);
            orr = NULL;
            for (size_t i = 0; i < opt.n; i++) {
                int bv = 0;
                if (!uri_opt_key_known(opt.k[i]) ||
                    !map_bool_raw(opt.v[i], &bv)) {
                    uri_err(ctx, "XPTY0004", "build-uri: invalid option");
                    map_entries_free(&opt);
                    map_entries_free(&rec);
                    return NULL;
                }
                if (strcmp(opt.k[i], "allow-deprecated-features") == 0)
                    allow_dep = bv;
                else if (strcmp(opt.k[i], "omit-default-ports") == 0)
                    omit_default = bv;
            }
            map_entries_free(&opt);
        } else if (orr) {
            leptris_xpath_result_free(orr);
        }
    }

    const char* raw_scheme = uri_rec_get(&rec, "scheme");
    const char* scheme = uri_val_present(raw_scheme) ? raw_scheme : NULL;
    const char* raw_hier = uri_rec_get(&rec, "hierarchical");
    int has_hier = 0, hier_true = 0;
    if (uri_val_present(raw_hier)) {
        if (!map_bool_raw(raw_hier, &hier_true)) {
            uri_err(ctx, "XPTY0004", "build-uri: hierarchical is not boolean");
            map_entries_free(&rec);
            return NULL;
        }
        has_hier = 1;
    }
    int non_hier = 0;
    if (has_hier && !hier_true) non_hier = 1;
    if (scheme) {
        int hv = 0;
        if (uri_scheme_hier(scheme, &hv) && !hv) non_hier = 1;
    }

    const char* raw_ui = uri_rec_get(&rec, "userinfo");
    const char* ui = uri_val_present(raw_ui) ? raw_ui : NULL;
    if (ui) {
        const char* colon = strchr(ui, ':');
        if (colon && colon[1] && !allow_dep) ui = NULL;
    }
    const char* raw_host = uri_rec_get(&rec, "host");
    const char* host = uri_val_present(raw_host) ? raw_host : NULL;
    const char* raw_port = uri_rec_get(&rec, "port");
    const char* port = NULL;
    if (uri_val_present(raw_port)) {
        /* integer lexical only */
        const char* p = raw_port;
        if (*p == '+' || *p == '-') p++;
        if (*p) {
            const char* q = p;
            while (*q && uri_is_digit((unsigned char)*q)) q++;
            if (*q) {
                uri_err(ctx, "XPTY0004", "build-uri: port is not an integer");
                map_entries_free(&rec);
                return NULL;
            }
            port = raw_port;
        } else {
            uri_err(ctx, "XPTY0004", "build-uri: port is not an integer");
            map_entries_free(&rec);
            return NULL;
        }
    }
    if (port && omit_default && scheme) {
        int dp = uri_default_port(scheme);
        if (dp >= 0 && atoi(port) == dp) port = NULL;
    }
    const char* raw_auth = uri_rec_get(&rec, "authority");
    const char* authority = uri_val_present(raw_auth) ? raw_auth : NULL;

    Fn40Buf b = {0};
    if (scheme) {
        fn40_buf_put(&b, scheme, strlen(scheme));
        fn40_buf_put(&b, non_hier ? ":" : "://", non_hier ? 1 : 3);
    }
    if (ui || host || port) {
        if (ui) {
            fn40_buf_put(&b, ui, strlen(ui));
            fn40_buf_put(&b, "@", 1);
        }
        if (host) fn40_buf_put(&b, host, strlen(host));
        if (port) {
            fn40_buf_put(&b, ":", 1);
            fn40_buf_put(&b, port, strlen(port));
        }
    } else if (authority) {
        fn40_buf_put(&b, authority, strlen(authority));
    }

    /* path: path-segments win over path */
    char** segs = NULL;
    size_t nsegs = 0;
    {
        const char* raw_ps = uri_rec_get(&rec, "path-segments");
        segs = uri_list_items(raw_ps, &nsegs);
    }
    if (segs && nsegs > 0) {
        for (size_t i = 0; i < nsegs; i++) {
            if (i) fn40_buf_put(&b, "/", 1);
            if (non_hier) fn40_buf_put(&b, segs[i], strlen(segs[i]));
            else uri_encode_into(&b, segs[i], " %/?#[]");
        }
    } else {
        const char* raw_path = uri_rec_get(&rec, "path");
        if (uri_val_present(raw_path))
            fn40_buf_put(&b, raw_path, strlen(raw_path));
    }
    for (size_t i = 0; i < nsegs; i++) free(segs[i]);
    free(segs);

    /* query: query-parameters win over query */
    {
        const char* raw_qp = uri_rec_get(&rec, "query-parameters");
        int built = 0;
        if (uri_val_present(raw_qp)) {
            if (strncmp(raw_qp, "\x03MAP", 4) != 0) {
                uri_err(ctx, "XPTY0004",
                        "build-uri: query-parameters must be a map");
                map_entries_free(&rec);
                free(b.p ? b.p : NULL);
                return NULL;
            }
            char* inner_car = uri_unescape_nested(raw_qp);
            if (inner_car) {
                MapEntries qp = {0};
                map_entries_decode(&qp, inner_car + 4);
                free(inner_car);
                fn40_buf_put(&b, "?", 1);
                int first = 1;
                for (size_t i = 0; i < qp.n; i++) {
                    size_t nv = 0;
                    char** vals = uri_list_items(qp.v[i], &nv);
                    if (!vals) {
                        /* empty sequence value: contributes nothing */
                        continue;
                    }
                    for (size_t j = 0; j < nv; j++) {
                        if (!first) fn40_buf_put(&b, "&", 1);
                        first = 0;
                        if (qp.k[i][0]) {
                            uri_encode_into(&b, qp.k[i], " %=&#+[]");
                            fn40_buf_put(&b, "=", 1);
                        }
                        uri_encode_into(&b, vals[j], " %=&#+[]");
                    }
                    for (size_t j = 0; j < nv; j++) free(vals[j]);
                    free(vals);
                }
                map_entries_free(&qp);
                built = 1;
            }
        }
        if (!built) {
            const char* raw_query = uri_rec_get(&rec, "query");
            if (uri_val_present(raw_query)) {
                fn40_buf_put(&b, "?", 1);
                fn40_buf_put(&b, raw_query, strlen(raw_query));
            }
        }
    }

    /* fragment */
    {
        const char* raw_frag = uri_rec_get(&rec, "fragment");
        if (uri_val_present(raw_frag)) {
            fn40_buf_put(&b, "#", 1);
            uri_encode_into(&b, raw_frag, " %#[]");
        }
    }
    map_entries_free(&rec);
    if (b.oom) { free(b.p); return NULL; }
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_STRING);
    if (!out) { free(b.p); return NULL; }
    out->value.string_value = b.p ? b.p : leptris_strdup("");
    return out;
}

/* ---- fn:element-to-map (F&O 4.0 §14.6) ----
 * Converts an element node into a single-entry map suitable for JSON
 * serialization. Untyped input: the layout is explicit (plan) or
 * inferred from the instance per 14.6.2; schema-based conversion
 * (14.6.6) needs schema-validated trees. Layouts: empty, empty-plus,
 * simple, simple-plus, list, list-plus, record, sequence, mixed, xml,
 * plus the plan-only error / deep-skip. */

#define ETM_NS_XSI "http://www.w3.org/2001/XMLSchema-instance"
#define ETM_NS_XML "http://www.w3.org/XML/1998/namespace"

enum { ETM_FMT_DEFAULT = 0, ETM_FMT_LEXICAL, ETM_FMT_LOCAL, ETM_FMT_EQNAME };
enum {
    ETM_T_NONE = -1, ETM_T_STRING = 0, ETM_T_INTEGER, ETM_T_DECIMAL,
    ETM_T_DOUBLE, ETM_T_BOOLEAN, ETM_T_SKIP
};
enum {
    ETM_L_EMPTY = 0, ETM_L_EMPTY_PLUS, ETM_L_SIMPLE, ETM_L_SIMPLE_PLUS,
    ETM_L_LIST, ETM_L_LIST_PLUS, ETM_L_RECORD, ETM_L_SEQUENCE, ETM_L_MIXED,
    ETM_L_XML, ETM_L_ERROR, ETM_L_DEEPSKIP
};

typedef struct {
    char* key;      /* plan key as written (local / Q{uri}local / @… / *) */
    int is_attr;
    int layout;     /* ETM_L_* (element records; unused for attributes) */
    char* child;    /* list / list-plus child name or NULL */
    int type;       /* ETM_T_* or ETM_T_NONE; attributes: may be SKIP */
} EtmPlanEntry;

typedef struct {
    int liberal;
    int escape_names;
    int name_format;
    char* attr_marker;
    char* content_key;
    EtmPlanEntry* plan;
    size_t plan_n, plan_cap;
    int has_fallback;
    int reject_unknown;   /* map-to-element: unknown option keys error */
} EtmOpts;

static int etm_fail(XPathContext* ctx, const char* code, const char* msg) {
    if (ctx) {
        snprintf(ctx->error_code, sizeof(ctx->error_code), "%s", code);
        snprintf(ctx->error_msg, sizeof(ctx->error_msg), "%s", msg);
    }
    return 0;
}

static int etm_is_ws(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

/* True when s is empty or only XML whitespace. */
static int etm_blank(const char* s) {
    if (!s) return 1;
    for (; *s; s++)
        if (!etm_is_ws((unsigned char)*s)) return 0;
    return 1;
}

/* Trimmed copy of s (malloc'd). */
static char* etm_trim_copy(const char* s) {
    if (!s) return leptris_strdup("");
    while (*s && etm_is_ws((unsigned char)*s)) s++;
    size_t n = strlen(s);
    while (n > 0 && etm_is_ws((unsigned char)s[n - 1])) n--;
    char* out = (char*)malloc(n + 1);
    if (!out) return NULL;
    if (n) memcpy(out, s, n);
    out[n] = '\0';
    return out;
}

/* ---- XML NCName classification (XML 1.0 5th ed., ':' excluded) ---- */
static int etm_ncname_start_cp(unsigned cp) {
    return cp == '_' || (cp >= 'A' && cp <= 'Z') ||
           (cp >= 'a' && cp <= 'z') || (cp >= 0xC0 && cp <= 0xD6) ||
           (cp >= 0xD8 && cp <= 0xF6) || (cp >= 0xF8 && cp <= 0x2FF) ||
           (cp >= 0x370 && cp <= 0x37D) || (cp >= 0x37F && cp <= 0x1FFF) ||
           (cp >= 0x200C && cp <= 0x200D) || (cp >= 0x2070 && cp <= 0x218F) ||
           (cp >= 0x2C00 && cp <= 0x2FEF) || (cp >= 0x3001 && cp <= 0xD7FF) ||
           (cp >= 0xF900 && cp <= 0xFDCF) || (cp >= 0xFDF0 && cp <= 0xFFFD) ||
           (cp >= 0x10000 && cp <= 0xEFFFF);
}
static int etm_ncname_char_cp(unsigned cp) {
    return etm_ncname_start_cp(cp) || cp == '-' || cp == '.' ||
           (cp >= '0' && cp <= '9') || cp == 0xB7 ||
           (cp >= 0x300 && cp <= 0x36F) || (cp >= 0x203F && cp <= 0x2040);
}
static int etm_xml_char_valid(unsigned cp) {
    return cp == 0x9 || cp == 0xA || cp == 0xD ||
           (cp >= 0x20 && cp <= 0xD7FF) ||
           (cp >= 0xE000 && cp <= 0xFFFD) ||
           (cp >= 0x10000 && cp <= 0x10FFFF);
}

static int etm_hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

static void etm_utf8_put(Fn40Buf* b, unsigned cp) {
    char t[4];
    size_t n;
    if (cp < 0x80) {
        t[0] = (char)cp; n = 1;
    } else if (cp < 0x800) {
        t[0] = (char)(0xC0 | (cp >> 6));
        t[1] = (char)(0x80 | (cp & 0x3F)); n = 2;
    } else if (cp < 0x10000) {
        t[0] = (char)(0xE0 | (cp >> 12));
        t[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        t[2] = (char)(0x80 | (cp & 0x3F)); n = 3;
    } else {
        t[0] = (char)(0xF0 | (cp >> 18));
        t[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
        t[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
        t[3] = (char)(0x80 | (cp & 0x3F)); n = 4;
    }
    fn40_buf_put(b, t, n);
}

/* Decode the UTF-8 codepoint at s[i]; returns adv bytes, *cp set. */
static size_t etm_utf8_at(const char* s, size_t n, size_t i, unsigned* cp) {
    unsigned char c = (unsigned char)s[i];
    if (c < 0x80) { *cp = c; return 1; }
    if ((c & 0xE0) == 0xC0 && i + 1 < n) {
        *cp = ((unsigned)(c & 0x1F) << 6) | ((unsigned char)s[i + 1] & 0x3F);
        return 2;
    }
    if ((c & 0xF0) == 0xE0 && i + 2 < n) {
        *cp = ((unsigned)(c & 0x0F) << 12) |
              (((unsigned char)s[i + 1] & 0x3F) << 6) |
              ((unsigned char)s[i + 2] & 0x3F);
        return 3;
    }
    if ((c & 0xF8) == 0xF0 && i + 3 < n) {
        *cp = ((unsigned)(c & 0x07) << 18) |
              (((unsigned char)s[i + 1] & 0x3F) << 12) |
              (((unsigned char)s[i + 2] & 0x3F) << 6) |
              ((unsigned char)s[i + 3] & 0x3F);
        return 4;
    }
    *cp = c;
    return 1;
}

/* 14.6.8 SQL/XML name escaping: encode one local part. */
static char* etm_encode_local(const char* s) {
    if (!s || !*s) return leptris_strdup("_x_");
    Fn40Buf b = {0};
    size_t i = 0, idx = 0, n = strlen(s);
    while (i < n) {
        unsigned cp = 0;
        size_t adv = etm_utf8_at(s, n, i, &cp);
        char esc[16];
        if (cp == '_' && i + adv < n && s[i + adv] == 'x') {
            fn40_buf_put(&b, "_x005F_", 7);
        } else if (!(idx == 0 ? etm_ncname_start_cp(cp)
                              : etm_ncname_char_cp(cp))) {
            if (cp <= 0xFFFF)
                snprintf(esc, sizeof(esc), "_x%04X_", cp);
            else
                snprintf(esc, sizeof(esc), "_x%06X_", cp);
            fn40_buf_put(&b, esc, strlen(esc));
        } else {
            fn40_buf_put(&b, s + i, adv);
        }
        i += adv;
        idx++;
    }
    if (b.oom) { free(b.p); return NULL; }
    return b.p ? b.p : leptris_strdup("");
}

/* 14.6.8 escaping decode: decode the _xHHHH_/_xHHHHHH_ sequences only
 * when the decoded name re-encodes byte-identically to the input. */
static char* etm_decode_local(const char* name) {
    if (!name) return leptris_strdup("");
    if (strcmp(name, "_x_") == 0) return leptris_strdup("");
    Fn40Buf b = {0};
    size_t i = 0, n = strlen(name);
    int changed = 0;
    while (i < n) {
        if (name[i] == '_' && i + 1 < n && name[i + 1] == 'x') {
            size_t j = i + 2;
            unsigned cp = 0;
            size_t h = 0;
            while (j < n && h < 6) {
                int hv = etm_hexval(name[j]);
                if (hv < 0) break;
                cp = (cp << 4) | (unsigned)hv;
                j++;
                h++;
            }
            if ((h == 4 || h == 6) && j < n && name[j] == '_') {
                if (!etm_xml_char_valid(cp)) {
                    free(b.p);
                    return leptris_strdup(name);
                }
                etm_utf8_put(&b, cp);
                i = j + 1;
                changed = 1;
                continue;
            }
        }
        fn40_buf_put(&b, name + i, 1);
        i++;
    }
    if (b.oom) { free(b.p); return leptris_strdup(name); }
    if (!changed) { free(b.p); return leptris_strdup(name); }
    char* cand = b.p ? b.p : leptris_strdup("");
    char* enc = etm_encode_local(cand);
    if (enc && strcmp(enc, name) == 0) {
        free(enc);
        return cand;
    }
    free(enc);
    free(cand);
    return leptris_strdup(name);
}

/* Plan-name / plan-key name validation: NCName or Q{uri}local. */
static int etm_valid_plan_name(const char* s) {
    if (!s || !*s) return 0;
    if (s[0] == 'Q' && s[1] == '{') {
        const char* close = strchr(s + 2, '}');
        if (!close) return 0;
        s = close + 1;
        if (!*s) return 0;
    }
    size_t n = strlen(s), i = 0, idx = 0;
    while (i < n) {
        unsigned cp = 0;
        size_t adv = etm_utf8_at(s, n, i, &cp);
        if (adv == 1 && cp == ':') return 0;   /* no colons in a plan name */
        if (!(idx == 0 ? etm_ncname_start_cp(cp) : etm_ncname_char_cp(cp)))
            return 0;
        i += adv;
        idx++;
    }
    return 1;
}

/* ---- attribute / child collection ---- */

typedef struct {
    LeptrisAttribute handle;
    char* raw_name;   /* local or Q{uri}local (plan-key form, undecoded) */
    char* base;       /* formatted output name (decoded local, no marker) */
    const char* value;
} EtmAttr;

typedef struct {
    int kind;         /* public LEPTRIS_NODE_TYPE_* */
    LeptrisElement node;   /* element child (kind ELEMENT) */
    const char* text;      /* TEXT/CDATA/COMMENT content */
    const char* pi_target;
    const char* pi_data;
} EtmChild;

static char* etm_raw_name(const char* local, const char* uri) {
    local = local ? local : "";
    if (uri && uri[0]) {
        size_t ul = strlen(uri), ll = strlen(local);
        char* out = (char*)malloc(ul + ll + 4);
        if (!out) return NULL;
        out[0] = 'Q'; out[1] = '{';
        memcpy(out + 2, uri, ul);
        out[2 + ul] = '}';
        memcpy(out + 3 + ul, local, ll);
        out[3 + ul + ll] = '\0';
        return out;
    }
    return leptris_strdup(local);
}

static char* etm_format_elem_name(EtmOpts* o, LeptrisElement el,
                                  LeptrisElement parent) {
    const char *local = NULL, *prefix = NULL, *uri = NULL;
    leptris_element_expanded_name(el, &local, &prefix, &uri);
    if (!local) local = "";
    char* dec = o->escape_names ? etm_decode_local(local)
                                : leptris_strdup(local);
    if (!dec) return NULL;
    const char* puri = NULL;
    if (parent) {
        const char *pl = NULL, *pp = NULL, *pu = NULL;
        leptris_element_expanded_name(parent, &pl, &pp, &pu);
        puri = pu;
    }
    int in_ns = uri && uri[0];
    int pin_ns = puri && puri[0];
    Fn40Buf b = {0};
    switch (o->name_format) {
        case ETM_FMT_LEXICAL:
            if (prefix && prefix[0]) {
                fn40_buf_put(&b, prefix, strlen(prefix));
                fn40_buf_put(&b, ":", 1);
            }
            fn40_buf_put(&b, dec, strlen(dec));
            break;
        case ETM_FMT_LOCAL:
            fn40_buf_put(&b, dec, strlen(dec));
            break;
        case ETM_FMT_EQNAME:
            if (in_ns) {
                fn40_buf_put(&b, "Q{", 2);
                fn40_buf_put(&b, uri, strlen(uri));
                fn40_buf_put(&b, "}", 1);
            }
            fn40_buf_put(&b, dec, strlen(dec));
            break;
        default:
            if (in_ns) {
                if (parent && pin_ns && strcmp(uri, puri) == 0) {
                    fn40_buf_put(&b, dec, strlen(dec));
                } else {
                    fn40_buf_put(&b, "Q{", 2);
                    fn40_buf_put(&b, uri, strlen(uri));
                    fn40_buf_put(&b, "}", 1);
                    fn40_buf_put(&b, dec, strlen(dec));
                }
            } else {
                if (parent && pin_ns) {
                    fn40_buf_put(&b, "Q{}", 3);
                    fn40_buf_put(&b, dec, strlen(dec));
                } else {
                    fn40_buf_put(&b, dec, strlen(dec));
                }
            }
            break;
    }
    free(dec);
    if (b.oom) { free(b.p); return NULL; }
    return b.p ? b.p : leptris_strdup("");
}

static char* etm_format_attr_base(EtmOpts* o, const char* qname,
                                  const char* uri) {
    const char* colon = qname ? strchr(qname, ':') : NULL;
    const char* local = colon ? colon + 1 : (qname ? qname : "");
    size_t plen = colon ? (size_t)(colon - qname) : 0;
    char* dec = o->escape_names ? etm_decode_local(local)
                                : leptris_strdup(local);
    if (!dec) return NULL;
    int is_xml_ns = uri && strcmp(uri, ETM_NS_XML) == 0;
    Fn40Buf b = {0};
    if (is_xml_ns) {
        fn40_buf_put(&b, "xml:", 4);
        fn40_buf_put(&b, dec, strlen(dec));
    } else {
        switch (o->name_format) {
            case ETM_FMT_LEXICAL:
                if (plen) {
                    fn40_buf_put(&b, qname, plen);
                    fn40_buf_put(&b, ":", 1);
                }
                fn40_buf_put(&b, dec, strlen(dec));
                break;
            case ETM_FMT_LOCAL:
                fn40_buf_put(&b, dec, strlen(dec));
                break;
            case ETM_FMT_EQNAME:
            default:
                if (uri && uri[0]) {
                    fn40_buf_put(&b, "Q{", 2);
                    fn40_buf_put(&b, uri, strlen(uri));
                    fn40_buf_put(&b, "}", 1);
                }
                fn40_buf_put(&b, dec, strlen(dec));
                break;
        }
    }
    free(dec);
    if (b.oom) { free(b.p); return NULL; }
    return b.p ? b.p : leptris_strdup("");
}

static void etm_attrs_free(EtmAttr* a, size_t n) {
    for (size_t i = 0; i < n; i++) {
        free(a[i].raw_name);
        free(a[i].base);
    }
    free(a);
}

/* Collect the element's non-xsi attributes (xsi namespace ignored per
 * 14.6.4), each with its raw plan-key name, formatted output base name
 * and lexical value. */
static int etm_collect_attrs(EtmOpts* o, LeptrisElement el, EtmAttr** out,
                             size_t* n_out) {
    *out = NULL;
    *n_out = 0;
    size_t cap = 0;
    EtmAttr* arr = NULL;
    for (LeptrisAttribute a = leptris_element_first_attribute(el); a;
         a = leptris_attribute_next(a)) {
        const char* qn = leptris_attribute_get_name(a);
        if (!qn) qn = "";
        const char* uri = leptris_attribute_namespace_uri(a);
        if (uri && strcmp(uri, ETM_NS_XSI) == 0) continue;
        const char* colon = strchr(qn, ':');
        const char* local = colon ? colon + 1 : qn;
        char* raw = etm_raw_name(local, uri);
        char* base = etm_format_attr_base(o, qn, uri);
        if (!raw || !base) {
            free(raw);
            free(base);
            etm_attrs_free(arr, *n_out);
            return 0;
        }
        if (*n_out == cap) {
            size_t nc = cap ? cap * 2 : 8;
            EtmAttr* grown = (EtmAttr*)realloc(arr, nc * sizeof(*arr));
            if (!grown) {
                free(raw);
                free(base);
                etm_attrs_free(arr, *n_out);
                return 0;
            }
            arr = grown;
            cap = nc;
        }
        arr[*n_out].handle = a;
        arr[*n_out].raw_name = raw;
        arr[*n_out].base = base;
        arr[*n_out].value = leptris_attribute_get_value(el, a);
        if (!arr[*n_out].value) arr[*n_out].value = "";
        (*n_out)++;
    }
    *out = arr;
    return 1;
}

static EtmChild* etm_collect_children(LeptrisElement el, size_t* n_out) {
    *n_out = 0;
    size_t cap = 0;
    EtmChild* arr = NULL;
    for (LeptrisNodeRef cn = leptris_node_first_child((LeptrisNodeRef)el);
         cn; cn = leptris_node_next_sibling(cn)) {
        int k = leptris_node_get_type(cn);
        LeptrisElement c = (LeptrisElement)cn;
        const char* txt = NULL, *pt = NULL, *pd = NULL;
        switch (k) {
            case LEPTRIS_NODE_TYPE_TEXT:
                txt = leptris_text_node_get_content((LeptrisNodeRef)c);
                break;
            case LEPTRIS_NODE_TYPE_CDATA:
                txt = leptris_cdata_node_get_content((LeptrisNodeRef)c);
                break;
            case LEPTRIS_NODE_TYPE_COMMENT:
                txt = leptris_comment_node_get_content((LeptrisNodeRef)c);
                break;
            case LEPTRIS_NODE_TYPE_PI:
                pt = leptris_pi_node_get_target((LeptrisNodeRef)c);
                pd = leptris_pi_node_get_data((LeptrisNodeRef)c);
                break;
            case LEPTRIS_NODE_TYPE_ELEMENT:
                break;
            default:
                continue;
        }
        if (*n_out == cap) {
            size_t nc = cap ? cap * 2 : 8;
            EtmChild* grown = (EtmChild*)realloc(arr, nc * sizeof(*arr));
            if (!grown) { free(arr); *n_out = 0; return NULL; }
            arr = grown;
            cap = nc;
        }
        arr[*n_out].kind = k;
        arr[*n_out].node = c;
        arr[*n_out].text = txt ? txt : "";
        arr[*n_out].pi_target = pt ? pt : "";
        arr[*n_out].pi_data = pd ? pd : "";
        (*n_out)++;
    }
    return arr;
}

static int etm_is_text_kind(int kind) {
    return kind == LEPTRIS_NODE_TYPE_TEXT || kind == LEPTRIS_NODE_TYPE_CDATA;
}

/* Element string value: concatenation of direct text/CDATA children
 * (used where no child elements are allowed). */
static char* etm_elem_text(LeptrisElement el) {
    Fn40Buf b = {0};
    for (LeptrisNodeRef cn = leptris_node_first_child((LeptrisNodeRef)el);
         cn; cn = leptris_node_next_sibling(cn)) {
        int k = leptris_node_get_type(cn);
        const char* t = NULL;
        if (k == LEPTRIS_NODE_TYPE_TEXT)
            t = leptris_text_node_get_content(cn);
        else if (k == LEPTRIS_NODE_TYPE_CDATA)
            t = leptris_cdata_node_get_content(cn);
        else
            continue;
        if (t) fn40_buf_put(&b, t, strlen(t));
    }
    if (b.oom) { free(b.p); return NULL; }
    return b.p ? b.p : leptris_strdup("");
}

/* ---- numeric/boolean lexical classification (14.6.3 / cast rules) ---- */

static int etm_lex_integer(const char* t) {
    if (!t || !*t) return 0;
    if (*t == '+' || *t == '-') t++;
    if (*t < '0' || *t > '9') return 0;
    for (; *t; t++)
        if (*t < '0' || *t > '9') return 0;
    return 1;
}

static int etm_lex_decimal(const char* t) {
    if (!t || !*t) return 0;
    if (*t == '+' || *t == '-') t++;
    int digits = 0, dot = 0;
    for (; *t; t++) {
        if (*t >= '0' && *t <= '9') { digits++; continue; }
        if (*t == '.' && !dot) { dot = 1; continue; }
        return 0;
    }
    return digits > 0;
}

static int etm_lex_double(const char* t) {
    if (!t || !*t) return 0;
    const char* p = t;
    if (*p == '+' || *p == '-') p++;
    if (strcmp(p, "INF") == 0 || strcmp(p, "NaN") == 0) return 1;
    int digits = 0;
    while (*p >= '0' && *p <= '9') { digits++; p++; }
    if (*p == '.') {
        p++;
        while (*p >= '0' && *p <= '9') { digits++; p++; }
    }
    if (digits == 0) return 0;
    if (*p == 'e' || *p == 'E') {
        p++;
        if (*p == '+' || *p == '-') p++;
        int ed = 0;
        while (*p >= '0' && *p <= '9') { ed++; p++; }
        if (ed == 0) return 0;
    }
    return *p == '\0';
}

static int etm_lex_double_special(const char* t) {
    if (!t) return 0;
    const char* p = t;
    if (*p == '+' || *p == '-') p++;
    return strcmp(p, "INF") == 0 || strcmp(p, "NaN") == 0;
}

static int etm_lex_boolean(const char* t) {
    return t && (strcmp(t, "0") == 0 || strcmp(t, "1") == 0 ||
                 strcmp(t, "true") == 0 || strcmp(t, "false") == 0);
}

/* 14.6.3 type inference for one string value. */
static int etm_infer_one(const char* s) {
    char* t = etm_trim_copy(s);
    if (!t) return ETM_T_STRING;
    int ty = ETM_T_STRING;
    if (etm_lex_double(t) && !etm_lex_double_special(t)) {
        if (etm_lex_integer(t)) {
            const char* q = t;
            if (*q == '+' || *q == '-') q++;
            if (q[0] == '0' && q[1] >= '0' && q[1] <= '9')
                ty = ETM_T_STRING;   /* leading zero: keep as string */
            else
                ty = ETM_T_INTEGER;
        } else if (etm_lex_decimal(t)) {
            ty = ETM_T_DECIMAL;
        } else {
            ty = ETM_T_DOUBLE;
        }
    } else if (etm_lex_boolean(t)) {
        ty = ETM_T_BOOLEAN;
    }
    free(t);
    return ty;
}

/* Canonical xs:integer lexical from a validated integer lexical. */
static char* etm_canon_integer(const char* t) {
    const char* p = t;
    int neg = 0;
    if (*p == '+' || *p == '-') { neg = (*p == '-'); p++; }
    while (p[0] == '0' && p[1] >= '0' && p[1] <= '9') p++;
    int zero = (strcmp(p, "0") == 0);
    size_t n = strlen(p);
    char* out = (char*)malloc(n + 2);
    if (!out) return NULL;
    if (neg && !zero) {
        out[0] = '-';
        memcpy(out + 1, p, n + 1);
        return out;
    }
    memcpy(out, p, n + 1);
    return out;
}

/* Canonical xs:decimal lexical (trailing fraction zeros dropped, no
 * leading integer zeros, no '+' sign). */
static char* etm_canon_decimal(const char* t) {
    const char* p = t;
    int neg = 0;
    if (*p == '+' || *p == '-') { neg = (*p == '-'); p++; }
    const char* dot = strchr(p, '.');
    size_t ilen = dot ? (size_t)(dot - p) : strlen(p);
    while (ilen > 1 && *p == '0') { p++; ilen--; }
    const char* fl = dot ? dot + 1 : NULL;
    size_t flen = fl ? strlen(fl) : 0;
    while (flen > 0 && fl[flen - 1] == '0') flen--;
    int zero = (ilen == 1 && *p == '0' && flen == 0);
    Fn40Buf b = {0};
    if (neg && !zero) fn40_buf_put(&b, "-", 1);
    fn40_buf_put(&b, p, ilen);
    if (flen) {
        fn40_buf_put(&b, ".", 1);
        fn40_buf_put(&b, fl, flen);
    }
    if (b.oom) { free(b.p); return NULL; }
    return b.p;
}

/* Prepend a 2-byte atomic type mark to an owned lexical; the stored
 * map value then decodes with the F&O atomic type (14.6: cast values
 * are xs:integer/xs:decimal/xs:double/xs:boolean, untyped content is
 * xs:untypedAtomic). */
static char* etm_mark_lexical(char mark, char* lex) {
    if (!lex) return NULL;
    size_t n = strlen(lex);
    char* out = (char*)malloc(n + 3);
    if (!out) { free(lex); return NULL; }
    out[0] = '\x03';
    out[1] = mark;
    memcpy(out + 2, lex, n + 1);
    free(lex);
    return out;
}

/* Convert an element/attribute string value to its encoded entry value
 * under the selected content type (14.6.9). Empty/whitespace-only is
 * never cast. On cast failure: liberal keeps the lexical, else
 * FOJS0010 (hard error). */
static char* etm_cast_content(EtmOpts* o, XPathContext* ctx, const char* text,
                              int type, int* hard_err) {
    *hard_err = 0;
    if (!text) text = "";
    if (etm_blank(text)) return etm_mark_lexical('U', leptris_strdup(text));
    if (type <= ETM_T_NONE || type == ETM_T_STRING)
        return etm_mark_lexical('U', leptris_strdup(text));
    char* t = etm_trim_copy(text);
    if (!t) return etm_mark_lexical('U', leptris_strdup(text));
    char* out = NULL;
    char mark = 'U';
    int ok = 0;
    switch (type) {
        case ETM_T_INTEGER:
            if (etm_lex_integer(t)) {
                out = etm_canon_integer(t);
                ok = out != NULL;
                mark = 'N';
            }
            break;
        case ETM_T_DECIMAL:
            if (etm_lex_decimal(t)) {
                out = etm_canon_decimal(t);
                ok = out != NULL;
                mark = 'D';
            }
            break;
        case ETM_T_DOUBLE:
            if (etm_lex_double(t)) {
                if (etm_lex_double_special(t)) {
                    const char* q = t;
                    if (*q == '+') q++;
                    out = leptris_strdup(q);
                } else {
                    out = xpath_number_to_string(strtod(t, NULL));
                }
                ok = out != NULL;
                mark = 'O';
            }
            break;
        case ETM_T_BOOLEAN:
            if (etm_lex_boolean(t)) {
                int tv = (strcmp(t, "1") == 0 || strcmp(t, "true") == 0);
                out = leptris_strdup(tv ? "t" : "f");
                ok = out != NULL;
                mark = 'B';
            }
            break;
        default:
            break;
    }
    free(t);
    if (ok) return etm_mark_lexical(mark, out);
    free(out);
    if (o->liberal) return etm_mark_lexical('U', leptris_strdup(text));
    etm_fail(ctx, "FOJS0010",
             "element-to-map: content cannot be cast to the prescribed type");
    *hard_err = 1;
    return NULL;
}

/* ---- plan ---- */

static void etm_plan_clear(EtmOpts* o) {
    for (size_t i = 0; i < o->plan_n; i++) {
        free(o->plan[i].key);
        free(o->plan[i].child);
    }
    free(o->plan);
    o->plan = NULL;
    o->plan_n = o->plan_cap = 0;
    o->has_fallback = 0;
}

static const EtmPlanEntry* etm_plan_find(const EtmOpts* o, const char* key) {
    const EtmPlanEntry* found = NULL;
    for (size_t i = 0; i < o->plan_n; i++)
        if (strcmp(o->plan[i].key, key) == 0) found = &o->plan[i];
    return found;   /* last entry wins */
}

static int etm_layout_from_name(const char* s) {
    static const char* const names[] = {
        "empty", "empty-plus", "simple", "simple-plus", "list",
        "list-plus", "record", "sequence", "mixed", "xml", "error",
        "deep-skip"};
    for (size_t i = 0; i < sizeof(names) / sizeof(*names); i++)
        if (strcmp(s, names[i]) == 0) return (int)i;
    return -1;
}

static int etm_type_from_name(const char* s, int for_attr) {
    if (strcmp(s, "string") == 0) return ETM_T_STRING;
    if (strcmp(s, "integer") == 0) return ETM_T_INTEGER;
    if (strcmp(s, "decimal") == 0) return ETM_T_DECIMAL;
    if (strcmp(s, "double") == 0) return ETM_T_DOUBLE;
    if (strcmp(s, "boolean") == 0) return ETM_T_BOOLEAN;
    if (for_attr && strcmp(s, "skip") == 0) return ETM_T_SKIP;
    return ETM_T_NONE;
}

/* 0 invalid (ignored), 1 element name, 2 fallback "*", 3 attribute name */
static int etm_plan_key_kind(const char* k) {
    if (!k || !*k) return 0;
    if (strcmp(k, "*") == 0) return 2;
    if (k[0] == '@') {
        return etm_valid_plan_name(k + 1) ? 3 : 0;
    }
    return etm_valid_plan_name(k) ? 1 : 0;
}

static int etm_plan_add(EtmOpts* o, const char* key, EtmPlanEntry* ent) {
    for (size_t i = 0; i < o->plan_n; i++) {
        if (strcmp(o->plan[i].key, key) == 0) {
            free(o->plan[i].key);
            free(o->plan[i].child);
            o->plan[i] = *ent;
            return 1;
        }
    }
    if (o->plan_n == o->plan_cap) {
        size_t nc = o->plan_cap ? o->plan_cap * 2 : 8;
        EtmPlanEntry* grown =
            (EtmPlanEntry*)realloc(o->plan, nc * sizeof(*grown));
        if (!grown) return 0;
        o->plan = grown;
        o->plan_cap = nc;
    }
    o->plan[o->plan_n++] = *ent;
    return 1;
}

/* Record-field names of the two plan record types (14.6.5.1/2). */
static int etm_rec_field_name(const char* k) {
    return strcmp(k, "layout") == 0 || strcmp(k, "child") == 0 ||
           strcmp(k, "type") == 0;
}

/* Validate + load the conversion plan (14.6.5). The options entry
 * holds the plan map carrier in nested-aggregate escaped form (one
 * escape level — see xpath_carrier.h). Unescape once to obtain the
 * plan's raw carrier, then parse its raw entries (\x02 key \x01 value);
 * a record value is itself an escaped map carrier — unescape one more
 * level to get the record's raw carrier, whose fields are scalars.
 * Every defect is a type error XPTY0004, whether or not the entry is
 * used. */
static int etm_read_plan(EtmOpts* o, XPathContext* ctx, const char* raw) {
    if (!raw) return 1;
    if (raw[0] == '\x05') return 1;   /* () = empty plan */
    if (strncmp(raw, "\x03MAP", 4) != 0)
        return etm_fail(ctx, "XPTY0004",
                        "element-to-map: $options plan must be a map");
    size_t rl = strlen(raw);
    char* plan = (char*)malloc(rl + 1);
    if (!plan) return 0;
    memcpy(plan, raw, rl + 1);
    xpath_agg_unescape_inplace(plan);
    const char* p = plan + 4;
    int rc = 1;
    while (rc && *p) {
        if (*p != '\x02') {
            rc = etm_fail(ctx, "XPTY0004",
                          "element-to-map: invalid conversion plan");
            break;
        }
        p++;
        const char* ke = strchr(p, '\x01');
        if (!ke) {
            rc = etm_fail(ctx, "XPTY0004",
                          "element-to-map: invalid conversion plan");
            break;
        }
        char* key = (char*)malloc((size_t)(ke - p) + 1);
        if (!key) { rc = 0; break; }
        memcpy(key, p, (size_t)(ke - p));
        key[ke - p] = '\0';
        p = ke + 1;
        const char* ve = p;
        while (*ve && *ve != '\x02') ve++;
        size_t vlen = (size_t)(ve - p);
        int kind = etm_plan_key_kind(key);

        if (vlen >= 4 && memcmp(p, "\x03MAP", 4) == 0) {
            char* rec = (char*)malloc(vlen + 1);
            char* layout_s = NULL, *child_s = NULL, *type_s = NULL;
            int bad = 0;
            if (!rec) { free(key); rc = 0; break; }
            memcpy(rec, p, vlen);
            rec[vlen] = '\0';
            xpath_agg_unescape_inplace(rec);
            const char* rp = rec + 4;
            while (*rp == '\x02') {
                const char* fk0 = rp + 1;
                const char* fke = strchr(fk0, '\x01');
                if (!fke) { bad = 1; break; }
                char* fk = (char*)malloc((size_t)(fke - fk0) + 1);
                if (!fk) { bad = 1; break; }
                memcpy(fk, fk0, (size_t)(fke - fk0));
                fk[fke - fk0] = '\0';
                if (!etm_rec_field_name(fk)) { free(fk); bad = 1; break; }
                const char* vp = fke + 1;
                const char* fve = vp;
                while (*fve && *fve != '\x02') fve++;
                if ((size_t)(fve - vp) >= 4 &&
                    (memcmp(vp, "\x03MAP", 4) == 0 ||
                     memcmp(vp, "\x03LST", 4) == 0)) {
                    free(fk);
                    bad = 1;
                    break;
                }
                char* fv = (char*)malloc((size_t)(fve - vp) + 1);
                if (!fv) { free(fk); bad = 1; break; }
                memcpy(fv, vp, (size_t)(fve - vp));
                fv[fve - vp] = '\0';
                rp = fve;
                size_t fvl = strlen(fv);
                int empty = (fvl == 1 && fv[0] == '\x05');
                if (empty) fv[0] = '\0';
                if (kind != 0) {
                    char** slot = strcmp(fk, "layout") == 0 ? &layout_s
                                : strcmp(fk, "child") == 0 ? &child_s
                                : &type_s;
                    free(*slot);
                    *slot = fv;
                    fv = NULL;
                    if (strcmp(fk, "layout") == 0 && empty) bad = 1;
                }
                free(fk);
                free(fv);
                if (bad) break;
            }
            if (*rp) bad = 1;
            free(rec);
            if (kind != 0) {
                EtmPlanEntry ent;
                memset(&ent, 0, sizeof(ent));
                ent.key = key;
                ent.is_attr = (kind == 3);
                ent.layout = -1;
                ent.type = ETM_T_NONE;
                key = NULL;
                if (!bad) {
                    if (ent.is_attr) {
                        if (layout_s && layout_s[0]) bad = 1;
                        if (child_s && child_s[0]) bad = 1;
                        if (!bad && type_s && type_s[0]) {
                            int tt = etm_type_from_name(type_s, 1);
                            if (tt == ETM_T_NONE) bad = 1;
                            else ent.type = tt;
                        }
                    } else {
                        if (!layout_s || !layout_s[0]) {
                            bad = 1;
                        } else {
                            int ln = etm_layout_from_name(layout_s);
                            if (ln < 0) bad = 1;
                            else ent.layout = ln;
                        }
                        int list = ent.layout == ETM_L_LIST ||
                                   ent.layout == ETM_L_LIST_PLUS;
                        int simple = ent.layout == ETM_L_SIMPLE ||
                                     ent.layout == ETM_L_SIMPLE_PLUS;
                        int has_child = child_s && child_s[0];
                        if (!bad && list) {
                            if (!has_child || !etm_valid_plan_name(child_s))
                                bad = 1;
                            else ent.child = leptris_strdup(child_s);
                        } else if (!bad && has_child) {
                            bad = 1;
                        }
                        int has_type = type_s && type_s[0];
                        if (!bad && has_type) {
                            if (!simple) bad = 1;
                            else {
                                int tt = etm_type_from_name(type_s, 0);
                                if (tt == ETM_T_NONE) bad = 1;
                                else ent.type = tt;
                            }
                        }
                    }
                }
                if (bad) {
                    free(ent.key);
                    free(ent.child);
                    ent.key = NULL;
                    rc = etm_fail(ctx, "XPTY0004",
                                  "element-to-map: invalid conversion plan entry");
                } else {
                    if (kind == 2) o->has_fallback = 1;
                    if (!etm_plan_add(o, ent.key, &ent)) {
                        free(ent.key);
                        free(ent.child);
                        rc = etm_fail(ctx, "XPTY0004",
                                      "element-to-map: out of memory");
                    }
                }
            }
            free(layout_s);
            free(child_s);
            free(type_s);
        } else {
            /* non-map value: scalar run or array carrier; a plan record
             * must be a map */
            if (kind != 0) {
                rc = etm_fail(ctx, "XPTY0004",
                              "element-to-map: a plan entry must be a map");
            }
        }
        p = ve;
        free(key);
    }
    free(plan);
    return rc;
}

/* ---- aggregate builders ---- */

typedef struct {
    char* key;
    char** vals;
    size_t n, cap;
} EtmEntry;

typedef struct {
    EtmEntry* e;
    size_t n, cap;
} EtmMap;

static int etm_entry_add_val(EtmEntry* en, const char* val) {
    if (en->n == en->cap) {
        size_t nc = en->cap ? en->cap * 2 : 2;
        char** grown = (char**)realloc(en->vals, nc * sizeof(char*));
        if (!grown) return 0;
        en->vals = grown;
        en->cap = nc;
    }
    en->vals[en->n] = leptris_strdup(val ? val : "");
    if (!en->vals[en->n]) return 0;
    en->n++;
    return 1;
}

/* Add one entry value; a repeated key combines its values into an
 * array (14.6.8 conflict resolution). */
static int etm_map_add(EtmMap* m, const char* key, const char* val) {
    for (size_t i = 0; i < m->n; i++)
        if (strcmp(m->e[i].key, key) == 0)
            return etm_entry_add_val(&m->e[i], val);
    if (m->n == m->cap) {
        size_t nc = m->cap ? m->cap * 2 : 8;
        EtmEntry* grown = (EtmEntry*)realloc(m->e, nc * sizeof(*grown));
        if (!grown) return 0;
        m->e = grown;
        m->cap = nc;
    }
    EtmEntry* en = &m->e[m->n];
    memset(en, 0, sizeof(*en));
    en->key = leptris_strdup(key);
    if (!en->key) return 0;
    m->n++;
    return etm_entry_add_val(en, val);
}

static int etm_map_has(const EtmMap* m, const char* key) {
    for (size_t i = 0; i < m->n; i++)
        if (strcmp(m->e[i].key, key) == 0) return 1;
    return 0;
}

static void etm_map_free(EtmMap* m) {
    for (size_t i = 0; i < m->n; i++) {
        free(m->e[i].key);
        for (size_t j = 0; j < m->e[i].n; j++) free(m->e[i].vals[j]);
        free(m->e[i].vals);
    }
    free(m->e);
    m->e = NULL;
    m->n = m->cap = 0;
}

/* Encode the listed encoded-entry values as an array value (escaped
 * "\x03LST" carrier ready to embed as a map/array entry value). */
static char* etm_array_encode(char** vals, size_t n) {
    MapEntries me = {0};
    for (size_t i = 0; i < n; i++) {
        char kb[24];
        int kl = snprintf(kb, sizeof(kb), "%zu", i + 1);
        const char* v = vals[i] ? vals[i] : "";
        map_entries_push(&me, kb, (size_t)kl, v, strlen(v));
    }
    char* carrier = xpath_agg_encode(&me, 1);
    map_entries_free(&me);
    if (!carrier) return NULL;
    char* esc = uri_nested_escape(carrier);
    free(carrier);
    return esc;
}

/* Encode the map; escape_result=1 yields the escaped carrier for
 * embedding as a map entry value, 0 the normal "\x03MAP" carrier. */
static char* etm_map_encode(EtmMap* m, int escape_result) {
    MapEntries me = {0};
    for (size_t i = 0; i < m->n; i++) {
        char* vb;
        if (m->e[i].n == 1) {
            vb = leptris_strdup(m->e[i].vals[0] ? m->e[i].vals[0] : "");
        } else {
            vb = etm_array_encode(m->e[i].vals, m->e[i].n);
        }
        if (!vb) {
            map_entries_free(&me);
            return NULL;
        }
        map_entries_push(&me, m->e[i].key, strlen(m->e[i].key),
                         vb, strlen(vb));
        free(vb);
    }
    uri_entries_sort(&me);
    char* carrier = xpath_agg_encode(&me, 0);
    map_entries_free(&me);
    if (!carrier) return NULL;
    if (!escape_result) return carrier;
    char* esc = uri_nested_escape(carrier);
    free(carrier);
    return esc;
}

/* Single-entry map value: escaped carrier of {key: value_bytes}. */
static char* etm_single_entry_map(const char* key, const char* value_bytes) {
    EtmMap m = {0};
    if (!etm_map_add(&m, key, value_bytes)) {
        etm_map_free(&m);
        return NULL;
    }
    char* out = etm_map_encode(&m, 1);
    etm_map_free(&m);
    return out;
}

static struct leptris_xpath_result* etm_result_from_carrier(char* carrier) {
    if (!carrier) return NULL;
    XPathNodeSet* out = xpath_nodeset_new();
    if (!out) { free(carrier); return NULL; }
    out->owns_synthetic_text = 1;
    out->is_sequence = 1;
    XPathTextNode* tn = xpath_synth_text(carrier, strlen(carrier));
    free(carrier);
    if (!tn) { xpath_nodeset_free(out); return NULL; }
    xpath_nodeset_add(out, tn);
    struct leptris_xpath_result* r = xpath_result_new(XPATH_RESULT_NODESET);
    if (!r) { xpath_nodeset_free(out); return NULL; }
    r->value.nodeset_value = out;
    return r;
}

/* ---- attribute value conversion ---- */

/* Resolve one attribute's encoded entry value under its plan type (or
 * inferred type). *skip=1 when the plan marks the attribute skip. */
static char* etm_attr_value(EtmOpts* o, XPathContext* ctx,
                            const EtmAttr* a, int* skip, int* hard_err) {
    *skip = 0;
    *hard_err = 0;
    size_t rl = strlen(a->raw_name);
    char* pkey = (char*)malloc(rl + 2);
    if (!pkey) { *hard_err = 1; return NULL; }
    pkey[0] = '@';
    memcpy(pkey + 1, a->raw_name, rl + 1);
    const EtmPlanEntry* pe = etm_plan_find(o, pkey);
    free(pkey);
    int type = ETM_T_NONE;
    if (pe && pe->is_attr) {
        if (pe->type == ETM_T_SKIP) { *skip = 1; return NULL; }
        if (pe->type != ETM_T_NONE) type = pe->type;
    }
    if (type == ETM_T_NONE) type = etm_infer_one(a->value);
    return etm_cast_content(o, ctx, a->value, type, hard_err);
}

/* Push attributes into a map (record / empty-plus / simple-plus /
 * list-plus), with the attribute-marker conflict rule: when the
 * requested marker (other than "@") collides with one of the given
 * child keys, the default "@" marker is used for the whole element. */
static int etm_add_attrs_to_map(EtmOpts* o, XPathContext* ctx,
                                const EtmAttr* attrs, size_t n_attr,
                                char** child_keys, size_t n_child_keys,
                                EtmMap* m, int* hard_err) {
    const char* marker = o->attr_marker ? o->attr_marker : "@";
    size_t ml = strlen(marker);
    int collide = 0;
    if (strcmp(marker, "@") != 0) {
        for (size_t i = 0; i < n_attr && !collide; i++) {
            size_t bl = strlen(attrs[i].base);
            char* k = (char*)malloc(ml + bl + 1);
            if (!k) continue;
            memcpy(k, marker, ml);
            memcpy(k + ml, attrs[i].base, bl + 1);
            for (size_t j = 0; j < n_child_keys; j++)
                if (strcmp(k, child_keys[j]) == 0) { collide = 1; break; }
            free(k);
        }
        if (collide) {
            free(o->attr_marker);
            o->attr_marker = leptris_strdup("@");
            marker = o->attr_marker ? o->attr_marker : "@";
        }
    }
    size_t eff_ml = strlen(marker);
    for (size_t i = 0; i < n_attr; i++) {
        int skip = 0;
        char* vb = etm_attr_value(o, ctx, &attrs[i], &skip, hard_err);
        if (*hard_err) { free(vb); return 0; }
        if (skip) continue;
        size_t bl = strlen(attrs[i].base);
        char* k = (char*)malloc(eff_ml + bl + 1);
        if (!k) { free(vb); *hard_err = 1; return 0; }
        memcpy(k, marker, eff_ml);
        memcpy(k + eff_ml, attrs[i].base, bl + 1);
        int ok = etm_map_add(m, k, vb ? vb : "");
        free(k);
        free(vb);
        if (!ok) { *hard_err = 1; return 0; }
    }
    return 1;
}

/* ---- layout selection ---- */

static int etm_has_child_elem(const EtmChild* ch, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (ch[i].kind == LEPTRIS_NODE_TYPE_ELEMENT) return 1;
    return 0;
}

static int etm_has_nonws_text(const EtmChild* ch, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (etm_is_text_kind(ch[i].kind) && !etm_blank(ch[i].text))
            return 1;
    return 0;
}

/* 14.6.2 inference for a single element; child_out receives the raw
 * plan-name of the list child when the inferred layout is a list. */
static int etm_infer_layout(EtmOpts* o, LeptrisElement el,
                            char** child_out) {
    *child_out = NULL;
    (void)o;
    EtmAttr* attrs = NULL;
    size_t n_attr = 0;
    if (!etm_collect_attrs(o, el, &attrs, &n_attr)) return ETM_L_RECORD;
    etm_attrs_free(attrs, n_attr);
    int has_attrs = n_attr > 0;
    size_t nch = 0;
    EtmChild* ch = etm_collect_children(el, &nch);
    if (!ch) nch = 0;
    size_t n_elem = 0, n_text = 0;
    int nonws = 0;
    for (size_t i = 0; i < nch; i++) {
        if (ch[i].kind == LEPTRIS_NODE_TYPE_ELEMENT) n_elem++;
        if (etm_is_text_kind(ch[i].kind)) {
            n_text++;
            if (!etm_blank(ch[i].text)) nonws = 1;
        }
    }
    int layout;
    if (n_elem == 0 && n_text == 0)
        layout = has_attrs ? ETM_L_EMPTY_PLUS : ETM_L_EMPTY;
    else if (n_elem == 0)
        layout = has_attrs ? ETM_L_SIMPLE_PLUS : ETM_L_SIMPLE;
    else if (!nonws) {
        /* all-equal child names + a repeated sibling → list */
        int all_same = 1;
        char* first_raw = NULL;
        int distinct = 1;
        char** seen = (char**)calloc(n_elem ? n_elem : 1, sizeof(char*));
        size_t n_seen = 0;
        for (size_t i = 0; i < nch; i++) {
            if (ch[i].kind != LEPTRIS_NODE_TYPE_ELEMENT) continue;
            const char *local = NULL, *prefix = NULL, *uri = NULL;
            leptris_element_expanded_name(ch[i].node, &local, &prefix, &uri);
            char* raw = etm_raw_name(local ? local : "", uri);
            if (!raw) { all_same = 0; distinct = 0; break; }
            if (!first_raw) first_raw = leptris_strdup(raw);
            else if (strcmp(raw, first_raw) != 0) all_same = 0;
            for (size_t j = 0; j < n_seen; j++)
                if (strcmp(seen[j], raw) == 0) { distinct = 0; break; }
            if (n_seen < n_elem && seen) seen[n_seen++] = raw;
            else free(raw);
        }
        if (seen) {
            for (size_t j = 0; j < n_seen; j++) free(seen[j]);
            free(seen);
        }
        if (all_same && n_elem >= 2) {
            *child_out = first_raw;
            layout = has_attrs ? ETM_L_LIST_PLUS : ETM_L_LIST;
        } else {
            free(first_raw);
            layout = distinct ? ETM_L_RECORD : ETM_L_SEQUENCE;
        }
    } else {
        layout = ETM_L_MIXED;
    }
    free(ch);
    return layout;
}

/* Format a child element name given in plan-name form (local or
 * Q{uri}local, escaped) under the output naming rules, with parent_el
 * fixing the default-format namespace comparison. */
static char* etm_format_plan_child(EtmOpts* o, const char* plan_child,
                                   LeptrisElement parent_el) {
    const char* local = plan_child;
    const char* uri = NULL;
    char* uri_owned = NULL;
    if (plan_child && plan_child[0] == 'Q' && plan_child[1] == '{') {
        const char* close = strchr(plan_child + 2, '}');
        if (close) {
            uri_owned = (char*)malloc((size_t)(close - (plan_child + 2)) + 1);
            if (uri_owned) {
                memcpy(uri_owned, plan_child + 2,
                       (size_t)(close - (plan_child + 2)));
                uri_owned[close - (plan_child + 2)] = '\0';
                uri = uri_owned;
            }
            local = close + 1;
        }
    }
    char* dec = o->escape_names ? etm_decode_local(local)
                                : leptris_strdup(local);
    const char* puri = NULL;
    if (parent_el) {
        const char *pl = NULL, *pp = NULL, *pu = NULL;
        leptris_element_expanded_name(parent_el, &pl, &pp, &pu);
        puri = pu;
    }
    int in_ns = uri && uri[0];
    int pin_ns = puri && puri[0];
    Fn40Buf b = {0};
    if (dec) {
        switch (o->name_format) {
            case ETM_FMT_LEXICAL:
            case ETM_FMT_LOCAL:
                fn40_buf_put(&b, dec, strlen(dec));
                break;
            case ETM_FMT_EQNAME:
                if (in_ns) {
                    fn40_buf_put(&b, "Q{", 2);
                    fn40_buf_put(&b, uri, strlen(uri));
                    fn40_buf_put(&b, "}", 1);
                }
                fn40_buf_put(&b, dec, strlen(dec));
                break;
            default:
                if (in_ns) {
                    if (parent_el && pin_ns && strcmp(uri, puri) == 0) {
                        fn40_buf_put(&b, dec, strlen(dec));
                    } else {
                        fn40_buf_put(&b, "Q{", 2);
                        fn40_buf_put(&b, uri, strlen(uri));
                        fn40_buf_put(&b, "}", 1);
                        fn40_buf_put(&b, dec, strlen(dec));
                    }
                } else {
                    if (parent_el && pin_ns) {
                        fn40_buf_put(&b, "Q{}", 3);
                        fn40_buf_put(&b, dec, strlen(dec));
                    } else {
                        fn40_buf_put(&b, dec, strlen(dec));
                    }
                }
                break;
        }
    }
    free(dec);
    free(uri_owned);
    if (b.oom) { free(b.p); return NULL; }
    return b.p ? b.p : leptris_strdup("");
}

/* Child raw plan-name (local or Q{uri}local). */
static char* etm_elem_raw_name(LeptrisElement el) {
    const char *local = NULL, *prefix = NULL, *uri = NULL;
    leptris_element_expanded_name(el, &local, &prefix, &uri);
    return etm_raw_name(local ? local : "", uri);
}

/* Forward declaration for the recursion. */
static int etm_convert(EtmOpts* o, XPathContext* ctx, LeptrisElement el,
                       LeptrisElement parent, char** key_out, char** val_out,
                       int* skip_out);

/* Adjust the #content key when it collides with a generated key: as
 * many leading '#' characters as needed are prepended (14.6.1.4). */
static char* etm_content_key_for(const char* content_key, const EtmMap* m) {
    char* ck = leptris_strdup(content_key ? content_key : "#content");
    if (!ck) return NULL;
    while (ck && etm_map_has(m, ck)) {
        size_t l = strlen(ck);
        char* grown = (char*)malloc(l + 2);
        if (!grown) { free(ck); return NULL; }
        grown[0] = '#';
        memcpy(grown + 1, ck, l + 1);
        free(ck);
        ck = grown;
    }
    return ck;
}

/* Push one converted child (element) as a single-entry map array
 * member for the mixed/sequence layouts. *hard_err=1 on error. */
static int etm_push_child_map(EtmOpts* o, XPathContext* ctx,
                              LeptrisElement child, LeptrisElement parent,
                              char*** vals, size_t* n, size_t* cap,
                              int* hard_err) {
    char* ck = NULL, *cv = NULL;
    int skip = 0;
    if (!etm_convert(o, ctx, child, parent, &ck, &cv, &skip)) {
        free(ck); free(cv);
        *hard_err = 1;
        return 0;
    }
    if (skip) { free(ck); free(cv); return 1; }
    char* m = etm_single_entry_map(ck, cv ? cv : "");
    free(ck);
    free(cv);
    if (!m) { *hard_err = 1; return 0; }
    if (*n == *cap) {
        size_t nc = *cap ? *cap * 2 : 8;
        char** grown = (char**)realloc(*vals, nc * sizeof(char*));
        if (!grown) { free(m); *hard_err = 1; return 0; }
        *vals = grown;
        *cap = nc;
    }
    (*vals)[(*n)++] = m;
    return 1;
}

/* Apply one layout to an element, producing the encoded entry value
 * (scalar plain text, escaped aggregate carrier, or "" for empty).
 * Returns 1 ok, 0 layout-instance-failure (fallback eligible), -1 hard
 * error (error code set). */
static int etm_apply_layout(EtmOpts* o, XPathContext* ctx, LeptrisElement el,
                            LeptrisElement parent, int layout,
                            const char* plan_child, int plan_type,
                            char** val_out) {
    *val_out = NULL;
    (void)parent;
    if (layout == ETM_L_XML) {
        char* s = leptris_element_serialize(el, NULL);
        if (!s) { etm_fail(ctx, "FOJS0008", "element-to-map: serialize failed"); return -1; }
        *val_out = leptris_strdup(s);
        leptris_free_string(s);
        return *val_out ? 1 : -1;
    }
    if (layout == ETM_L_ERROR) {
        etm_fail(ctx, "FOJS0008", "element-to-map: error layout requested");
        return -1;
    }
    if (layout == ETM_L_DEEPSKIP) {
        etm_fail(ctx, "FOJS0008", "element-to-map: deep-skip as layout");
        return -1;
    }

    size_t nch = 0;
    EtmChild* ch = etm_collect_children(el, &nch);
    if (!ch && nch) return -1;

    /* ---- layouts without child elements ---- */
    if (layout == ETM_L_EMPTY || layout == ETM_L_EMPTY_PLUS ||
        layout == ETM_L_SIMPLE || layout == ETM_L_SIMPLE_PLUS) {
        int has_elem = etm_has_child_elem(ch, nch);
        if (has_elem) { free(ch); return 0; }   /* layout fails */
        if (layout == ETM_L_EMPTY || layout == ETM_L_EMPTY_PLUS) {
            /* non-whitespace text fails; whitespace/comment/PI discarded */
            if (etm_has_nonws_text(ch, nch)) { free(ch); return 0; }
            free(ch);
            if (layout == ETM_L_EMPTY) {
                *val_out = leptris_strdup("");
                return *val_out ? 1 : -1;
            }
            /* empty-plus: attribute map (no child keys to collide) */
            EtmAttr* attrs = NULL;
            size_t na = 0;
            if (!etm_collect_attrs(o, el, &attrs, &na)) return -1;
            EtmMap m = {0};
            int hard = 0;
            int ok = etm_add_attrs_to_map(o, ctx, attrs, na, NULL, 0, &m,
                                          &hard);
            etm_attrs_free(attrs, na);
            if (!ok) { etm_map_free(&m); return -1; }
            char* out = etm_map_encode(&m, 1);
            etm_map_free(&m);
            if (!out) return -1;
            *val_out = out;
            return 1;
        }
        free(ch);
        /* simple / simple-plus: text content (comments/PIs dropped) */
        char* text = etm_elem_text(el);
        if (!text) return -1;
        int type = plan_type;
        if (type == ETM_T_NONE) type = etm_infer_one(text);
        int hard = 0;
        char* cv = etm_cast_content(o, ctx, text, type, &hard);
        if (hard || !cv) { free(text); free(cv); return -1; }
        free(text);
        if (layout == ETM_L_SIMPLE) {
            *val_out = cv;
            return 1;
        }
        EtmAttr* attrs = NULL;
        size_t na = 0;
        if (!etm_collect_attrs(o, el, &attrs, &na)) { free(cv); return -1; }
        EtmMap m = {0};
        int ok = etm_add_attrs_to_map(o, ctx, attrs, na, NULL, 0, &m, &hard);
        etm_attrs_free(attrs, na);
        if (!ok) { free(cv); etm_map_free(&m); return -1; }
        char* ck = etm_content_key_for(o->content_key, &m);
        if (!ck) { free(cv); etm_map_free(&m); return -1; }
        ok = etm_map_add(&m, ck, cv);
        free(ck);
        free(cv);
        if (!ok) { etm_map_free(&m); return -1; }
        char* out = etm_map_encode(&m, 1);
        etm_map_free(&m);
        if (!out) return -1;
        *val_out = out;
        return 1;
    }

    /* ---- list / list-plus ---- */
    if (layout == ETM_L_LIST || layout == ETM_L_LIST_PLUS) {
        const char* expected = plan_child;
        char* exp_owned = NULL;
        char** vals = NULL;
        size_t nv = 0, capv = 0;
        int hard = 0;
        /* locate first element child for implicit child naming */
        LeptrisElement first_el = NULL;
        for (size_t i = 0; i < nch; i++)
            if (ch[i].kind == LEPTRIS_NODE_TYPE_ELEMENT) { first_el = ch[i].node; break; }
        if (!expected && first_el) {
            exp_owned = etm_elem_raw_name(first_el);
            expected = exp_owned;
        }
        if (!expected) {
            /* explicit list layout always has a plan child; nothing to do */
            free(exp_owned);
            free(ch);
            return 0;
        }
        int fail = 0;
        for (size_t i = 0; i < nch && !fail; i++) {
            if (etm_is_text_kind(ch[i].kind)) {
                if (!etm_blank(ch[i].text)) fail = 1;
                continue;
            }
            if (ch[i].kind != LEPTRIS_NODE_TYPE_ELEMENT) continue;
            char* raw = etm_elem_raw_name(ch[i].node);
            if (!raw || strcmp(raw, expected) != 0) { free(raw); fail = 1; break; }
            free(raw);
            char* ck = NULL, *cv = NULL;
            int skip = 0;
            if (!etm_convert(o, ctx, ch[i].node, NULL, &ck, &cv, &skip)) {
                free(ck); free(cv);
                for (size_t j = 0; j < nv; j++) free(vals[j]);
                free(vals);
                free(exp_owned);
                free(ch);
                return -1;
            }
            free(ck);
            if (skip) { free(cv); continue; }
            if (nv == capv) {
                size_t nc = capv ? capv * 2 : 8;
                char** grown = (char**)realloc(vals, nc * sizeof(char*));
                if (!grown) {
                    free(cv);
                    for (size_t j = 0; j < nv; j++) free(vals[j]);
                    free(vals);
                    free(exp_owned);
                    free(ch);
                    return -1;
                }
                vals = grown;
                capv = nc;
            }
            vals[nv++] = cv;
        }
        if (fail) {
            for (size_t j = 0; j < nv; j++) free(vals[j]);
            free(vals);
            free(exp_owned);
            free(ch);
            return 0;
        }
        free(ch);
        char* arr = etm_array_encode(vals, nv);
        for (size_t j = 0; j < nv; j++) free(vals[j]);
        free(vals);
        if (!arr) { free(exp_owned); return -1; }
        if (layout == ETM_L_LIST) {
            free(exp_owned);
            *val_out = arr;
            return 1;
        }
        /* list-plus: attributes map + content property named after the
         * child element */
        char* content_name;
        if (plan_child) {
            content_name = etm_format_plan_child(o, plan_child, el);
        } else if (first_el) {
            content_name = etm_format_elem_name(o, first_el, el);
        } else {
            content_name = NULL;
        }
        free(exp_owned);
        if (!content_name) { free(arr); return -1; }
        EtmAttr* attrs = NULL;
        size_t na = 0;
        if (!etm_collect_attrs(o, el, &attrs, &na)) { free(arr); free(content_name); return -1; }
        EtmMap m = {0};
        char* ckeys[1];
        ckeys[0] = content_name;
        int ok = etm_add_attrs_to_map(o, ctx, attrs, na, ckeys, 1, &m, &hard);
        etm_attrs_free(attrs, na);
        if (!ok) { free(arr); free(content_name); etm_map_free(&m); return -1; }
        ok = etm_map_add(&m, content_name, arr);
        free(content_name);
        free(arr);
        if (!ok) { etm_map_free(&m); return -1; }
        char* out = etm_map_encode(&m, 1);
        etm_map_free(&m);
        if (!out) return -1;
        *val_out = out;
        return 1;
    }

    /* ---- record ---- */
    if (layout == ETM_L_RECORD) {
        if (etm_has_nonws_text(ch, nch)) { free(ch); return 0; }
        /* convert element children first (keys needed for the marker
         * conflict rule) */
        char** ckeys = NULL;
        char** cvals = NULL;
        size_t nc = 0, capc = 0;
        for (size_t i = 0; i < nch; i++) {
            if (ch[i].kind != LEPTRIS_NODE_TYPE_ELEMENT) continue;
            char* ck = NULL, *cv = NULL;
            int skip = 0;
            if (!etm_convert(o, ctx, ch[i].node, el, &ck, &cv, &skip)) {
                free(ck); free(cv);
                for (size_t j = 0; j < nc; j++) { free(ckeys[j]); free(cvals[j]); }
                free(ckeys); free(cvals); free(ch);
                return -1;
            }
            if (skip) { free(ck); free(cv); continue; }
            if (nc == capc) {
                size_t cap2 = capc ? capc * 2 : 8;
                char** g1 = (char**)realloc(ckeys, cap2 * sizeof(char*));
                char** g2 = (char**)realloc(cvals, cap2 * sizeof(char*));
                if (!g1 || !g2) {
                    free(g1 ? g1 : ckeys);
                    free(g2 ? g2 : cvals);
                    free(ck); free(cv);
                    for (size_t j = 0; j < nc; j++) { free(ckeys[j]); free(cvals[j]); }
                    free(ch);
                    return -1;
                }
                ckeys = g1;
                cvals = g2;
                capc = cap2;
            }
            ckeys[nc] = ck;
            cvals[nc] = cv;
            nc++;
        }
        free(ch);
        EtmAttr* attrs = NULL;
        size_t na = 0;
        if (!etm_collect_attrs(o, el, &attrs, &na)) {
            for (size_t j = 0; j < nc; j++) { free(ckeys[j]); free(cvals[j]); }
            free(ckeys); free(cvals);
            return -1;
        }
        EtmMap m = {0};
        int hard = 0;
        int ok = etm_add_attrs_to_map(o, ctx, attrs, na, ckeys, nc, &m, &hard);
        etm_attrs_free(attrs, na);
        for (size_t j = 0; j < nc && ok; j++)
            ok = etm_map_add(&m, ckeys[j], cvals[j]);
        for (size_t j = 0; j < nc; j++) { free(ckeys[j]); free(cvals[j]); }
        free(ckeys);
        free(cvals);
        if (!ok) { etm_map_free(&m); return -1; }
        char* out = etm_map_encode(&m, 1);
        etm_map_free(&m);
        if (!out) return -1;
        *val_out = out;
        return 1;
    }

    /* ---- sequence / mixed ---- */
    if (layout == ETM_L_SEQUENCE || layout == ETM_L_MIXED) {
        int whitespace_dropped = (layout == ETM_L_SEQUENCE);
        if (whitespace_dropped && etm_has_nonws_text(ch, nch)) {
            free(ch);
            return 0;
        }
        char** vals = NULL;
        size_t nv = 0, capv = 0;
        int hard = 0;
        /* attributes first: one single-entry map each (in attribute order) */
        EtmAttr* attrs = NULL;
        size_t na = 0;
        if (!etm_collect_attrs(o, el, &attrs, &na)) { free(ch); return -1; }
        const char* marker = o->attr_marker ? o->attr_marker : "@";
        size_t ml = strlen(marker);
        for (size_t i = 0; i < na; i++) {
            int skip = 0;
            char* vb = etm_attr_value(o, ctx, &attrs[i], &skip, &hard);
            if (hard) {
                free(vb);
                etm_attrs_free(attrs, na);
                for (size_t j = 0; j < nv; j++) free(vals[j]);
                free(vals);
                free(ch);
                return -1;
            }
            if (skip) { free(vb); continue; }
            size_t bl = strlen(attrs[i].base);
            char* k = (char*)malloc(ml + bl + 1);
            if (!k) { free(vb); hard = 1; break; }
            memcpy(k, marker, ml);
            memcpy(k + ml, attrs[i].base, bl + 1);
            char* m = etm_single_entry_map(k, vb ? vb : "");
            free(k);
            free(vb);
            if (!m) { hard = 1; break; }
            if (nv == capv) {
                size_t nc = capv ? capv * 2 : 8;
                char** grown = (char**)realloc(vals, nc * sizeof(char*));
                if (!grown) { free(m); hard = 1; break; }
                vals = grown;
                capv = nc;
            }
            vals[nv++] = m;
        }
        etm_attrs_free(attrs, na);
        if (hard) {
            for (size_t j = 0; j < nv; j++) free(vals[j]);
            free(vals);
            free(ch);
            return -1;
        }
        for (size_t i = 0; i < nch; i++) {
            if (ch[i].kind == LEPTRIS_NODE_TYPE_ELEMENT) {
                if (!etm_push_child_map(o, ctx, ch[i].node, el, &vals, &nv,
                                        &capv, &hard)) {
                    for (size_t j = 0; j < nv; j++) free(vals[j]);
                    free(vals);
                    free(ch);
                    return -1;
                }
                continue;
            }
            if (etm_is_text_kind(ch[i].kind)) {
                if (whitespace_dropped && etm_blank(ch[i].text)) continue;
                if (nv == capv) {
                    size_t nc = capv ? capv * 2 : 8;
                    char** grown = (char**)realloc(vals, nc * sizeof(char*));
                    if (!grown) { hard = 1; break; }
                    vals = grown;
                    capv = nc;
                }
                /* Mixed/sequence text members are xs:untypedAtomic
                 * (14.6.10; element-to-map-742). */
                vals[nv++] =
                    etm_mark_lexical('U', leptris_strdup(ch[i].text));
                continue;
            }
            if (ch[i].kind == LEPTRIS_NODE_TYPE_COMMENT) {
                char* m = etm_single_entry_map("#comment", ch[i].text);
                if (!m) { hard = 1; break; }
                if (nv == capv) {
                    size_t nc = capv ? capv * 2 : 8;
                    char** grown = (char**)realloc(vals, nc * sizeof(char*));
                    if (!grown) { free(m); hard = 1; break; }
                    vals = grown;
                    capv = nc;
                }
                vals[nv++] = m;
                continue;
            }
            if (ch[i].kind == LEPTRIS_NODE_TYPE_PI) {
                EtmMap inner = {0};
                char* m = NULL;
                if (!etm_map_add(&inner, "#data", ch[i].pi_data) ||
                    !etm_map_add(&inner, "#target", ch[i].pi_target)) {
                    etm_map_free(&inner);
                    hard = 1;
                    break;
                }
                char* iv = etm_map_encode(&inner, 1);
                etm_map_free(&inner);
                if (!iv) { hard = 1; break; }
                m = etm_single_entry_map("#processing-instruction", iv);
                free(iv);
                if (!m) { hard = 1; break; }
                if (nv == capv) {
                    size_t nc = capv ? capv * 2 : 8;
                    char** grown = (char**)realloc(vals, nc * sizeof(char*));
                    if (!grown) { free(m); hard = 1; break; }
                    vals = grown;
                    capv = nc;
                }
                vals[nv++] = m;
                continue;
            }
        }
        free(ch);
        if (hard) {
            for (size_t j = 0; j < nv; j++) free(vals[j]);
            free(vals);
            return -1;
        }
        char* arr = etm_array_encode(vals, nv);
        for (size_t j = 0; j < nv; j++) free(vals[j]);
        free(vals);
        if (!arr) return -1;
        *val_out = arr;
        return 1;
    }

    free(ch);
    etm_fail(ctx, "FOJS0008", "element-to-map: unknown layout");
    return -1;
}

static int etm_fallback(EtmOpts* o, XPathContext* ctx, LeptrisElement el,
                        LeptrisElement parent, const EtmPlanEntry* fb,
                        char** val_out, int* skip_out) {
    if (fb->layout == ETM_L_DEEPSKIP) {
        *skip_out = 1;
        return 1;
    }
    if (fb->layout == ETM_L_ERROR) {
        etm_fail(ctx, "FOJS0008", "element-to-map: error layout requested");
        return 0;
    }
    int r = etm_apply_layout(o, ctx, el, parent, fb->layout, fb->child,
                             fb->type, val_out);
    if (r == 1) return 1;
    if (r >= 0)
        etm_fail(ctx, "FOJS0008",
                 "element-to-map: selected layout and fallback failed");
    return 0;
}

static int etm_convert(EtmOpts* o, XPathContext* ctx, LeptrisElement el,
                       LeptrisElement parent, char** key_out, char** val_out,
                       int* skip_out) {
    *skip_out = 0;
    *val_out = NULL;
    *key_out = etm_format_elem_name(o, el, parent);
    if (!*key_out) return 0;
    char* raw = etm_elem_raw_name(el);
    if (!raw) { free(*key_out); *key_out = NULL; return 0; }
    const EtmPlanEntry* pe = etm_plan_find(o, raw);
    const EtmPlanEntry* fb = o->has_fallback ? etm_plan_find(o, "*") : NULL;
    free(raw);
    if (pe) {
        if (pe->layout == ETM_L_DEEPSKIP) { *skip_out = 1; return 1; }
        if (pe->layout == ETM_L_ERROR) {
            etm_fail(ctx, "FOJS0008", "element-to-map: error layout requested");
            return 0;
        }
        int r = etm_apply_layout(o, ctx, el, parent, pe->layout, pe->child,
                                 pe->type, val_out);
        if (r == 1) return 1;
        if (r < 0) return 0;
        if (fb) {
            if (!etm_fallback(o, ctx, el, parent, fb, val_out, skip_out)) {
                return 0;
            }
            if (*skip_out) { free(*key_out); *key_out = NULL; }
            return 1;
        }
        etm_fail(ctx, "FOJS0008",
                 "element-to-map: selected layout failed for the element");
        return 0;
    }
    if (fb) {
        if (!etm_fallback(o, ctx, el, parent, fb, val_out, skip_out))
            return 0;
        if (*skip_out) { free(*key_out); *key_out = NULL; }
        return 1;
    }
    /* infer the layout from the single element instance (14.6.7) */
    char* ichild = NULL;
    int ln = etm_infer_layout(o, el, &ichild);
    int r = etm_apply_layout(o, ctx, el, parent, ln, ichild, ETM_T_NONE,
                             val_out);
    free(ichild);
    if (r == 1) return 1;
    if (r == 0)
        etm_fail(ctx, "FOJS0008",
                 "element-to-map: inferred layout failed for the element");
    return 0;
}

/* ---- options ---- */

static void etm_opts_free(EtmOpts* o) {
    free(o->attr_marker);
    free(o->content_key);
    etm_plan_clear(o);
    o->attr_marker = NULL;
    o->content_key = NULL;
}

/* Boolean option value: map values are lexical (the map carrier keeps
 * the lexical only) — accept true()/false() spellings. */
static int etm_bool_opt(EtmOpts* o, XPathContext* ctx, const char* k,
                        const char* v, int* out) {
    (void)o;
    if (strcmp(v, "true") == 0) { *out = 1; return 1; }
    if (strcmp(v, "false") == 0) { *out = 0; return 1; }
    etm_fail(ctx, "XPTY0004", "element-to-map: invalid options value");
    if (k) { /* keep the key in the error message */ }
    return 0;
}

static int etm_read_options(EtmOpts* o, XPathContext* ctx, XPathASTNode* arg) {
    struct leptris_xpath_result* rr = xpath_evaluate(ctx, arg);
    if (!rr) return 0;
    if (rr->type != XPATH_RESULT_NODESET || !rr->value.nodeset_value) {
        leptris_xpath_result_free(rr);
        return etm_fail(ctx, "XPTY0004",
                        "element-to-map: $options must be a map");
    }
    XPathNodeSet* ns = rr->value.nodeset_value;
    if (ns->count == 0) {   /* () behaves as the default options map */
        leptris_xpath_result_free(rr);
        return 1;
    }
    const char* carrier = NULL;
    if (ns->count == 1) {
        void* nd = ns->nodes[0];
        if (nd && XPATH_NODE_TYPE(nd) == LEPTRIS_NODE_TEXT) {
            const char* c = ((XPathTextNode*)nd)->content;
            if (c && xpath_carrier_is_map(c)) carrier = c;
        }
    }
    if (!carrier) {
        leptris_xpath_result_free(rr);
        return etm_fail(ctx, "XPTY0004",
                        "element-to-map: $options must be a map");
    }
    int rc = 1;
    const char* p = carrier + 4;
    while (rc && *p == '\x02') {
        const char* ke = strchr(p + 1, '\x01');
        if (!ke) break;
        char* k = (char*)malloc((size_t)(ke - (p + 1)) + 1);
        if (!k) { rc = 0; break; }
        memcpy(k, p + 1, (size_t)(ke - (p + 1)));
        k[ke - (p + 1)] = '\0';
        const char* ve = ke + 1;
        const char* en = ve;
        while (*en && *en != '\x02') en++;
        char* v = (char*)malloc((size_t)(en - ve) + 1);
        if (!v) { free(k); rc = 0; break; }
        memcpy(v, ve, (size_t)(en - ve));
        v[en - ve] = '\0';
        p = en;
        {
            const char* at = NULL;
            char* clean = xpath_map_value_decode_atom(v, &at);
            if (clean) { free(v); v = clean; }
        }

        if (strcmp(k, "liberal") == 0) {
            rc = etm_bool_opt(o, ctx, k, v, &o->liberal);
        } else if (strcmp(k, "escape-names") == 0) {
            rc = etm_bool_opt(o, ctx, k, v, &o->escape_names);
        } else if (strcmp(k, "name-format") == 0) {
            if (strcmp(v, "default") == 0) o->name_format = ETM_FMT_DEFAULT;
            else if (strcmp(v, "lexical") == 0) o->name_format = ETM_FMT_LEXICAL;
            else if (strcmp(v, "local") == 0) o->name_format = ETM_FMT_LOCAL;
            else if (strcmp(v, "eqname") == 0) o->name_format = ETM_FMT_EQNAME;
            else rc = etm_fail(ctx, "XPTY0004",
                               "element-to-map: invalid name-format option");
        } else if (strcmp(k, "attribute-marker") == 0) {
            /* the map carrier keeps only the lexical, so a numeric
             * lexical (a number in XPath) is the non-string marker the
             * suite exercises: reject it as a type error. */
            char* tt = etm_trim_copy(v);
            int numeric = tt && etm_lex_double(tt) != 0;
            free(tt);
            if (numeric) {
                rc = etm_fail(ctx, "XPTY0004",
                              "element-to-map: attribute-marker must be a string");
            } else {
                free(o->attr_marker);
                o->attr_marker = leptris_strdup(v);
            }
        } else if (strcmp(k, "content-key") == 0) {
            free(o->content_key);
            o->content_key = leptris_strdup(v);
        } else if (strcmp(k, "plan") == 0) {
            rc = etm_read_plan(o, ctx, v);
        } else if (o->reject_unknown) {
            rc = etm_fail(ctx, "XPTY0004",
                          "map-to-element: unknown option");
        }
        free(k);
        free(v);
    }
    leptris_xpath_result_free(rr);
    return rc;
}

/* ---- fn:element-to-map-plan (F&O 4.0 §14.6.13) ----
 * Analyses the input trees and produces the conversion plan (14.6.2):
 * one record per distinct element name (layout + list child + simple
 * type inferred per 14.6.3 across the group's string values) and one
 * record per distinct attribute name (inferred type). */

typedef struct {
    char* name;
    LeptrisElement* els;
    size_t n, cap;
} EtmGroup;

typedef struct {
    char* name;
    char** vals;
    size_t n, cap;
} EtmAttrVals;

static int etm_group_add(EtmGroup** g, size_t* ng, size_t* capg,
                         const char* name, LeptrisElement el) {
    for (size_t i = 0; i < *ng; i++) {
        if (strcmp((*g)[i].name, name) == 0) {
            EtmGroup* gr = &(*g)[i];
            if (gr->n == gr->cap) {
                size_t nc = gr->cap ? gr->cap * 2 : 8;
                LeptrisElement* grown =
                    (LeptrisElement*)realloc(gr->els, nc * sizeof(*grown));
                if (!grown) return 0;
                gr->els = grown;
                gr->cap = nc;
            }
            gr->els[gr->n++] = el;
            return 1;
        }
    }
    if (*ng == *capg) {
        size_t nc = *capg ? *capg * 2 : 8;
        EtmGroup* grown = (EtmGroup*)realloc(*g, nc * sizeof(*grown));
        if (!grown) return 0;
        *g = grown;
        *capg = nc;
    }
    EtmGroup* gr = &(*g)[(*ng)++];
    memset(gr, 0, sizeof(*gr));
    gr->name = leptris_strdup(name);
    gr->els = (LeptrisElement*)malloc(sizeof(LeptrisElement));
    if (!gr->name || !gr->els) return 0;
    gr->els[0] = el;
    gr->n = 1;
    gr->cap = 1;
    return 1;
}

static int etm_attrval_add(EtmAttrVals** g, size_t* ng, size_t* capg,
                           const char* name, const char* val) {
    for (size_t i = 0; i < *ng; i++) {
        if (strcmp((*g)[i].name, name) == 0) {
            EtmAttrVals* av = &(*g)[i];
            if (av->n == av->cap) {
                size_t nc = av->cap ? av->cap * 2 : 8;
                char** grown = (char**)realloc(av->vals, nc * sizeof(*grown));
                if (!grown) return 0;
                av->vals = grown;
                av->cap = nc;
            }
            av->vals[av->n++] = leptris_strdup(val ? val : "");
            return 1;
        }
    }
    if (*ng == *capg) {
        size_t nc = *capg ? *capg * 2 : 8;
        EtmAttrVals* grown =
            (EtmAttrVals*)realloc(*g, nc * sizeof(*grown));
        if (!grown) return 0;
        *g = grown;
        *capg = nc;
    }
    EtmAttrVals* av = &(*g)[(*ng)++];
    memset(av, 0, sizeof(*av));
    av->name = leptris_strdup(name);
    av->vals = (char**)malloc(sizeof(char*));
    if (!av->name || !av->vals) return 0;
    av->vals[0] = leptris_strdup(val ? val : "");
    av->n = 1;
    av->cap = 1;
    return 1;
}

static int etm_leading_zero_int(const char* t) {
    const char* q = t;
    if (*q == '+' || *q == '-') q++;
    return q[0] == '0' && q[1] >= '0' && q[1] <= '9';
}

/* 14.6.3 set inference across one or more string values. */
static int etm_infer_set(char** strs, size_t n) {
    if (n == 0) return ETM_T_STRING;
    int all_dbl = 1, any_special = 0, all_int = 1, all_dec = 1;
    int any_lz = 0, all_bool = 1;
    for (size_t i = 0; i < n; i++) {
        char* t = etm_trim_copy(strs[i] ? strs[i] : "");
        if (!t) { all_dbl = 0; all_int = all_dec = all_bool = 0; continue; }
        if (etm_lex_double(t)) {
            if (etm_lex_double_special(t)) any_special = 1;
        } else {
            all_dbl = 0;
        }
        if (etm_lex_integer(t)) {
            if (etm_leading_zero_int(t)) any_lz = 1;
        } else {
            all_int = 0;
        }
        if (!etm_lex_decimal(t)) all_dec = 0;
        if (!etm_lex_boolean(t)) all_bool = 0;
        free(t);
    }
    if (all_dbl && !any_special) {
        if (all_int) return any_lz ? ETM_T_STRING : ETM_T_INTEGER;
        if (all_dec) return ETM_T_DECIMAL;
        return ETM_T_DOUBLE;
    }
    if (all_bool) return ETM_T_BOOLEAN;
    return ETM_T_STRING;
}

static const char* etm_type_name(int t) {
    switch (t) {
        case ETM_T_INTEGER: return "integer";
        case ETM_T_DECIMAL: return "decimal";
        case ETM_T_DOUBLE: return "double";
        case ETM_T_BOOLEAN: return "boolean";
        default: return "string";
    }
}

static const char* etm_layout_name(int l) {
    static const char* const names[] = {
        "empty", "empty-plus", "simple", "simple-plus", "list",
        "list-plus", "record", "sequence", "mixed", "xml", "error",
        "deep-skip"};
    if (l < 0 || l > ETM_L_DEEPSKIP) return "empty";
    return names[l];
}

/* Collect one element into the corpus groups (and its attributes into
 * the attribute-value groups). */
static int etm_plan_walk(LeptrisElement el, EtmGroup** groups, size_t* ng,
                         size_t* capg, EtmAttrVals** av, size_t* nav,
                         size_t* capav) {
    char* raw = etm_elem_raw_name(el);
    if (!raw) return 0;
    int ok = etm_group_add(groups, ng, capg, raw, el);
    free(raw);
    if (!ok) return 0;
    for (LeptrisAttribute a = leptris_element_first_attribute(el); a;
         a = leptris_attribute_next(a)) {
        const char* qn = leptris_attribute_get_name(a);
        if (!qn) qn = "";
        const char* uri = leptris_attribute_namespace_uri(a);
        if (uri && strcmp(uri, ETM_NS_XSI) == 0) continue;
        const char* colon = strchr(qn, ':');
        const char* local = colon ? colon + 1 : qn;
        char* araw = etm_raw_name(local, uri);
        if (!araw) return 0;
        const char* v = leptris_attribute_get_value(el, a);
        ok = etm_attrval_add(av, nav, capav, araw, v ? v : "");
        free(araw);
        if (!ok) return 0;
    }
    for (LeptrisNodeRef cn = leptris_node_first_child((LeptrisNodeRef)el);
         cn; cn = leptris_node_next_sibling(cn)) {
        if (leptris_node_get_type(cn) == LEPTRIS_NODE_TYPE_ELEMENT) {
            if (!etm_plan_walk((LeptrisElement)cn, groups, ng, capg, av, nav,
                               capav))
                return 0;
        }
    }
    return 1;
}

static struct leptris_xpath_result* fn_element_to_map_plan(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    if (n < 1) return NULL;
    struct leptris_xpath_result* r = xpath_evaluate(ctx, args[0]);
    if (!r) return NULL;
    EtmGroup* groups = NULL;
    size_t ng = 0, capg = 0;
    EtmAttrVals* av = NULL;
    size_t nav = 0, capav = 0;
    int ok = 1;
    if (r->type != XPATH_RESULT_NODESET) {
        ok = 0;
        etm_fail(ctx, "XPTY0004",
                 "element-to-map-plan: $input must be document or element nodes");
    } else if (r->value.nodeset_value) {
        XPathNodeSet* ns = r->value.nodeset_value;
        for (size_t i = 0; i < ns->count && ok; i++) {
            void* nd = ns->nodes[i];
            int ty = nd ? (int)XPATH_NODE_TYPE(nd) : -1;
            if (ty == LEPTRIS_NODE_TYPE_ELEMENT) {
                ok = etm_plan_walk((LeptrisElement)nd, &groups, &ng, &capg,
                                   &av, &nav, &capav);
            } else if (ty == LEPTRIS_NODE_TYPE_DOCUMENT) {
                for (LeptrisNodeRef c =
                         leptris_node_first_child((LeptrisNodeRef)nd);
                     c && ok; c = leptris_node_next_sibling(c)) {
                    if (leptris_node_get_type(c) == LEPTRIS_NODE_TYPE_ELEMENT)
                        ok = etm_plan_walk((LeptrisElement)c, &groups, &ng,
                                           &capg, &av, &nav, &capav);
                }
            } else {
                leptris_xpath_result_free(r);
                for (size_t k = 0; k < ng; k++) {
                    free(groups[k].name);
                    free(groups[k].els);
                }
                free(groups);
                for (size_t k = 0; k < nav; k++) {
                    free(av[k].name);
                    for (size_t j = 0; j < av[k].n; j++) free(av[k].vals[j]);
                    free(av[k].vals);
                }
                free(av);
                etm_fail(ctx, "XPTY0004",
                         "element-to-map-plan: $input must be document or element nodes");
                return NULL;
            }
        }
    }
    leptris_xpath_result_free(r);
    if (!ok) {
        for (size_t k = 0; k < ng; k++) {
            free(groups[k].name);
            free(groups[k].els);
        }
        free(groups);
        for (size_t k = 0; k < nav; k++) {
            free(av[k].name);
            for (size_t j = 0; j < av[k].n; j++) free(av[k].vals[j]);
            free(av[k].vals);
        }
        free(av);
        return NULL;
    }

    EtmMap plan = {0};
    /* element records */
    for (size_t gi = 0; gi < ng && ok; gi++) {
        EtmGroup* gr = &groups[gi];
        int has_elem = 0, has_text = 0, has_nonws = 0, has_attrs = 0;
        int some_ge2 = 0, distinct_per = 1, all_same = 1;
        char* child_name = NULL;
        char** allnames = NULL;
        size_t n_all = 0, cap_all = 0;
        for (size_t ei = 0; ei < gr->n && ok; ei++) {
            LeptrisElement el = gr->els[ei];
            for (LeptrisAttribute a = leptris_element_first_attribute(el); a;
                 a = leptris_attribute_next(a)) {
                const char* uri = leptris_attribute_namespace_uri(a);
                if (uri && strcmp(uri, ETM_NS_XSI) == 0) continue;
                has_attrs = 1;
            }
            char** here = NULL;
            size_t nhere = 0, caphere = 0;
            for (LeptrisNodeRef cn =
                     leptris_node_first_child((LeptrisNodeRef)el);
                 cn; cn = leptris_node_next_sibling(cn)) {
                int k = leptris_node_get_type(cn);
                if (k == LEPTRIS_NODE_TYPE_ELEMENT) {
                    has_elem = 1;
                    char* raw = etm_elem_raw_name((LeptrisElement)cn);
                    if (!raw) { ok = 0; break; }
                    if (!child_name) child_name = leptris_strdup(raw);
                    if (n_all == cap_all) {
                        size_t nc = cap_all ? cap_all * 2 : 8;
                        char** grown =
                            (char**)realloc(allnames, nc * sizeof(char*));
                        if (!grown) { free(raw); ok = 0; break; }
                        allnames = grown;
                        cap_all = nc;
                    }
                    allnames[n_all++] = raw;
                    for (size_t j = 0; j < nhere; j++)
                        if (strcmp(here[j], raw) == 0) distinct_per = 0;
                    if (nhere == caphere) {
                        size_t nc = caphere ? caphere * 2 : 4;
                        char** grown =
                            (char**)realloc(here, nc * sizeof(char*));
                        if (!grown) { ok = 0; break; }
                        here = grown;
                        caphere = nc;
                    }
                    here[nhere++] = raw;
                } else if (etm_is_text_kind(k)) {
                    const char* t = k == LEPTRIS_NODE_TYPE_TEXT
                        ? leptris_text_node_get_content(cn)
                        : leptris_cdata_node_get_content(cn);
                    has_text = 1;
                    if (t && !etm_blank(t)) has_nonws = 1;
                }
            }
            free(here);
            if (nhere >= 2) some_ge2 = 1;
        }
        for (size_t j = 1; j < n_all; j++)
            if (strcmp(allnames[j], allnames[0]) != 0) all_same = 0;
        free(allnames);
        if (!ok) { free(child_name); break; }
        int layout;
        int type = ETM_T_NONE;
        char* list_child = NULL;
        if (!has_elem && !has_text) {
            layout = has_attrs ? ETM_L_EMPTY_PLUS : ETM_L_EMPTY;
        } else if (!has_elem) {
            layout = has_attrs ? ETM_L_SIMPLE_PLUS : ETM_L_SIMPLE;
            char** vals = (char**)malloc((gr->n ? gr->n : 1) * sizeof(char*));
            size_t nv = 0;
            if (vals) {
                for (size_t ei = 0; ei < gr->n; ei++) {
                    char* t = etm_elem_text(gr->els[ei]);
                    if (t) vals[nv++] = t;
                }
                type = etm_infer_set(vals, nv);
                for (size_t j = 0; j < nv; j++) free(vals[j]);
                free(vals);
            }
        } else if (!has_nonws) {
            if (all_same && some_ge2) {
                layout = has_attrs ? ETM_L_LIST_PLUS : ETM_L_LIST;
                list_child = child_name;
                child_name = NULL;
            } else if (distinct_per) {
                layout = ETM_L_RECORD;
            } else {
                layout = ETM_L_SEQUENCE;
            }
        } else {
            layout = ETM_L_MIXED;
        }
        free(child_name);
        EtmMap rec = {0};
        ok = etm_map_add(&rec, "layout", etm_layout_name(layout));
        /* The plan record always carries the child and type keys; an
         * absent value is the empty sequence ("\x05" carrier). */
        if (ok) ok = etm_map_add(&rec, "child", list_child ? list_child : "\x05");
        if (ok)
            ok = etm_map_add(&rec, "type",
                             type != ETM_T_NONE ? etm_type_name(type)
                                                : "\x05");
        free(list_child);
        char* rv = ok ? etm_map_encode(&rec, 1) : NULL;
        etm_map_free(&rec);
        if (!rv || !etm_map_add(&plan, gr->name, rv)) ok = 0;
        free(rv);
    }
    /* attribute records */
    for (size_t ai = 0; ai < nav && ok; ai++) {
        EtmAttrVals* avv = &av[ai];
        int type = etm_infer_set(avv->vals, avv->n);
        EtmMap rec = {0};
        ok = etm_map_add(&rec, "type", etm_type_name(type));
        char* rv = ok ? etm_map_encode(&rec, 1) : NULL;
        etm_map_free(&rec);
        size_t nl = strlen(avv->name);
        char* key = (char*)malloc(nl + 2);
        if (!key) ok = 0;
        if (ok) {
            key[0] = '@';
            memcpy(key + 1, avv->name, nl + 1);
            if (!rv || !etm_map_add(&plan, key, rv)) ok = 0;
        }
        free(key);
        free(rv);
    }
    for (size_t k = 0; k < ng; k++) {
        free(groups[k].name);
        free(groups[k].els);
    }
    free(groups);
    for (size_t k = 0; k < nav; k++) {
        free(av[k].name);
        for (size_t j = 0; j < av[k].n; j++) free(av[k].vals[j]);
        free(av[k].vals);
    }
    free(av);
    if (!ok) { etm_map_free(&plan); return NULL; }
    char* carrier = etm_map_encode(&plan, 0);
    etm_map_free(&plan);
    if (!carrier) return NULL;
    return etm_result_from_carrier(carrier);
}

static struct leptris_xpath_result* fn_element_to_map(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    if (n < 1) return NULL;
    struct leptris_xpath_result* r = xpath_evaluate(ctx, args[0]);
    if (!r) return NULL;
    if (r->type != XPATH_RESULT_NODESET || !r->value.nodeset_value) {
        leptris_xpath_result_free(r);
        etm_fail(ctx, "XPTY0004",
                 "element-to-map: $element must be an element or document node");
        return NULL;
    }
    XPathNodeSet* ns = r->value.nodeset_value;
    if (ns->count == 0) {
        leptris_xpath_result_free(r);
        return seq_new();
    }
    if (ns->count != 1) {
        leptris_xpath_result_free(r);
        etm_fail(ctx, "XPTY0004",
                 "element-to-map: $element must be a single element node");
        return NULL;
    }
    void* nd = ns->nodes[0];
    int ty = nd ? (int)XPATH_NODE_TYPE(nd) : -1;
    LeptrisElement el = NULL;
    if (ty == LEPTRIS_NODE_TYPE_ELEMENT) {
        el = (LeptrisElement)nd;
    } else if (ty == LEPTRIS_NODE_TYPE_DOCUMENT) {
        int elems = 0;
        for (LeptrisNodeRef c = leptris_node_first_child((LeptrisNodeRef)nd);
             c; c = leptris_node_next_sibling(c)) {
            if (leptris_node_get_type(c) == LEPTRIS_NODE_TYPE_ELEMENT) {
                el = (LeptrisElement)c;
                elems++;
            }
        }
        if (elems != 1) {
            leptris_xpath_result_free(r);
            etm_fail(ctx, "XPTY0004",
                     "element-to-map: document node must have one element child");
            return NULL;
        }
    } else {
        leptris_xpath_result_free(r);
        etm_fail(ctx, "XPTY0004",
                 "element-to-map: $element must be an element or document node");
        return NULL;
    }

    EtmOpts o;
    memset(&o, 0, sizeof(o));
    o.name_format = ETM_FMT_DEFAULT;
    o.attr_marker = leptris_strdup("@");
    o.content_key = leptris_strdup("#content");
    if (n >= 2) {
        if (!etm_read_options(&o, ctx, args[1])) {
            etm_opts_free(&o);
            leptris_xpath_result_free(r);
            return NULL;
        }
    }
    char* key = NULL, *val = NULL;
    int skip = 0;
    int ok = etm_convert(&o, ctx, el, NULL, &key, &val, &skip);
    leptris_xpath_result_free(r);
    if (!ok) {
        free(key);
        free(val);
        etm_opts_free(&o);
        return NULL;
    }
    if (skip) {
        free(key);
        free(val);
        etm_opts_free(&o);
        return seq_new();
    }
    EtmMap top = {0};
    ok = etm_map_add(&top, key, val);
    free(key);
    free(val);
    etm_opts_free(&o);
    if (!ok) { etm_map_free(&top); return NULL; }
    char* carrier = etm_map_encode(&top, 0);
    etm_map_free(&top);
    if (!carrier) return NULL;
    return etm_result_from_carrier(carrier);
}

/* ---- fn:array:build (F&O 4.0 §15.2.2) ----
 * One array member per item of the input sequence (default action:
 * the item itself; optional action function applied per item). */
static struct leptris_xpath_result* fn_array_build(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    size_t cnt = 0;
    char** items = collect_items_raw(ctx, args, n, 0, &cnt);
    if (!items) return NULL;
    char* cc = NULL;
    int is_default = 1;
    if (n >= 2) {
        if (!map_cb_arg(ctx, args[1], &cc, &is_default)) {
            free_items(items, cnt);
            return NULL;
        }
    }
    int arity = 0;
    if (!is_default && cc) {
        arity = map_cb_arity(cc);
        if (arity < 0 || arity > 2) {
            free(cc);
            free_items(items, cnt);
            return fn40_err(ctx, "XPTY0004",
                            "array:build action arity not supported");
        }
    }
    MapEntries out = {0};
    int ok = 1;
    for (size_t k = 0; k < cnt && ok; k++) {
        char* val = NULL;
        if (!is_default && cc) {
            char posbuf[32];
            snprintf(posbuf, sizeof(posbuf), "\x03N%zu", k + 1);
            char* argv[2] = { items[k], posbuf };
            struct leptris_xpath_result* r = xpath_call_function_item(
                ctx, cc, argv, (size_t)arity);
            if (!r) {
                ok = 0;
                break;
            }
            val = xpath_array_encode_value(r);
            xpath_result_free(r);
        } else {
            const char* raw = items[k] ? items[k] : "";
            if (xpath_agg_needs_escape(raw)) {
                size_t rl = strlen(raw);
                val = (char*)malloc(2 * rl + 1);
                if (val) {
                    size_t w = 0;
                    for (size_t i = 0; i < rl; i++) {
                        unsigned char c = (unsigned char)raw[i];
                        if (xpath_agg_is_special(c)) {
                            val[w++] = XPATH_AGG_ESC;
                            val[w++] = xpath_agg_esc_code(c);
                        } else {
                            val[w++] = (char)c;
                        }
                    }
                    val[w] = '\0';
                }
            } else {
                val = leptris_strdup(raw);
            }
        }
        if (!val) {
            ok = 0;
            break;
        }
        array_entries_push_raw(&out, val);
        free(val);
    }
    free(cc);
    free_items(items, cnt);
    if (!ok) {
        map_entries_free(&out);
        return NULL;
    }
    struct leptris_xpath_result* res = xpath_array_value(&out);
    map_entries_free(&out);
    return res;
}

/* ---- fn:map-to-element (F&O 4.0 §14.6.15) ----
 * The inverse of element-to-map (14.6.12): reconstructs a standalone
 * element node from a single-entry map. Layout selection follows
 * 14.6.12.1 (plan entry for the name, then the "*" fallback, or the
 * default simple / simple-plus / record / mixed candidates); each
 * layout match rule and reconstruction rule follows 14.6.12.2. */
#define ETM_NS_XMLNS "http://www.w3.org/2000/xmlns/"

enum { M2E_R_CONTENT = 0, M2E_R_ATTR, M2E_R_ELEMENT };

typedef enum {
    M2V_ATOMIC = 0, M2V_MAP, M2V_ARRAY, M2V_EMPTY, M2V_SEQ, M2V_FUNC, M2V_OTHER
} M2eValKind;

typedef struct {
    M2eValKind kind;
    char* lexical;      /* ATOMIC: decoded lexical (owned) */
    const char* atype;  /* ATOMIC: static type name or NULL */
    int is_nil;         /* ATOMIC: the #fn:null QName marker */
    char* carrier;      /* MAP/ARRAY: raw unescaped carrier (owned) */
    char** seq_items;   /* SEQ: items (owned) */
    size_t n_seq;
} M2eVal;

typedef struct {
    char* local;    /* owned */
    char* uri;      /* owned; "" when no namespace */
    char* prefix;   /* owned; NULL when none retained */
} M2eName;

typedef struct {
    XPathContext* ctx;
    EtmOpts* o;
    LeptrisDocument doc;
} M2eState;

typedef struct {
    char** uris;
    char** locals;
    size_t n, cap;
} M2eAttrSeen;

static void m2e_val_clear(M2eVal* v) {
    if (!v) return;
    free(v->lexical);
    free(v->carrier);
    if (v->seq_items) {
        for (size_t i = 0; i < v->n_seq; i++) free(v->seq_items[i]);
        free(v->seq_items);
    }
    memset(v, 0, sizeof(*v));
}

static void m2e_name_clear(M2eName* nm) {
    if (!nm) return;
    free(nm->local);
    free(nm->uri);
    free(nm->prefix);
    memset(nm, 0, sizeof(*nm));
}

static void m2e_free_entries(char** keys, char** vals, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (keys) free(keys[i]);
        if (vals) free(vals[i]);
    }
    free(keys);
    free(vals);
}

static int m2e_qname_is_nil(const char* lexical, const char* canon) {
    static const char* const k_fn_null =
        "{http://www.w3.org/2005/xpath-functions}null";
    if (canon && strcmp(canon, k_fn_null) == 0) return 1;
    if (!canon && lexical && strcmp(lexical, "fn:null") == 0) return 1;
    return 0;
}

static void m2e_normalize(const char* raw, M2eVal* out) {
    memset(out, 0, sizeof(*out));
    if (!raw) raw = "";
    if (raw[0] == '\x05') {
        char** items = NULL;
        size_t n = 0;
        if (xpath_map_seq_items(raw, &items, &n)) {
            if (n == 0) {
                out->kind = M2V_EMPTY;
                out->atype = "xs:string";
                out->lexical = leptris_strdup("");
                return;
            }
            if (n == 1) {
                m2e_normalize(items[0], out);
                free(items[0]);
                free(items);
                return;
            }
            out->kind = M2V_SEQ;
            out->seq_items = items;
            out->n_seq = n;
            return;
        }
    }
    if (raw[0] == '\x03' && raw[1]) {
        if (raw[1] == 'E' && (raw[2] == '\0' || raw[2] == '\x01' ||
                              raw[2] == '\x02')) {
            out->kind = M2V_EMPTY;
            out->atype = "xs:string";
            out->lexical = leptris_strdup("");
            return;
        }
        if (xpath_carrier_is_agg(raw) || xpath_carrier_is_fn(raw) ||
            strncmp(raw, "\x03MAP", 4) == 0 ||
            strncmp(raw, "\x03LST", 4) == 0) {
            char* buf = leptris_strdup(raw);
            if (buf) {
                xpath_agg_unescape_inplace(buf);
                if (xpath_carrier_is_map(buf)) {
                    out->kind = M2V_MAP;
                    out->carrier = buf;
                    return;
                }
                if (xpath_carrier_is_array(buf)) {
                    out->kind = M2V_ARRAY;
                    out->carrier = buf;
                    return;
                }
                if (xpath_carrier_is_fn(buf)) {
                    out->kind = M2V_FUNC;
                    free(buf);
                    return;
                }
                free(buf);
            }
        }
        if (raw[1] == 'Z') {
            const char* sep = strchr(raw + 2, '\x1A');
            out->kind = M2V_ATOMIC;
            out->atype = "xs:QName";
            if (sep) {
                size_t ll = (size_t)(sep - (raw + 2));
                char* lex = (char*)malloc(ll + 1);
                if (lex) {
                    memcpy(lex, raw + 2, ll);
                    lex[ll] = '\0';
                }
                out->lexical = lex ? lex : leptris_strdup("");
                out->is_nil = m2e_qname_is_nil(out->lexical, sep + 1);
            } else {
                out->lexical = leptris_strdup(raw + 2);
                out->is_nil = m2e_qname_is_nil(out->lexical, NULL);
            }
            return;
        }
        if (raw[1] == 'B') {
            out->kind = M2V_ATOMIC;
            out->atype = "xs:boolean";
            out->lexical = leptris_strdup(
                (raw[2] == 't' || raw[2] == 'T' || raw[2] == '1') ? "true"
                                                                  : "false");
            return;
        }
        const char* at = map_atom_type_for_mark(raw[1]);
        if (at) {
            out->kind = M2V_ATOMIC;
            out->atype = at;
            out->lexical = leptris_strdup(raw + 2);
            return;
        }
        if (raw[1] == 'A') {
            const char* sep = strchr(raw, '\x01');
            out->kind = M2V_ATOMIC;
            out->atype = "xs:string";
            out->lexical = leptris_strdup(sep ? sep + 1 : "");
            return;
        }
        out->kind = M2V_OTHER;
        return;
    }
    out->kind = M2V_ATOMIC;
    out->atype = "xs:string";
    out->lexical = leptris_strdup(raw);
}

static int m2e_valid_ncname(const char* s) {
    if (!s || !*s) return 0;
    size_t n = strlen(s), i = 0, idx = 0;
    while (i < n) {
        unsigned cp = 0;
        size_t adv = etm_utf8_at(s, n, i, &cp);
        if (adv == 1 && cp == ':') return 0;
        if (!(idx == 0 ? etm_ncname_start_cp(cp) : etm_ncname_char_cp(cp)))
            return 0;
        i += adv;
        idx++;
    }
    return 1;
}

static int m2e_stringish(const char* at) {
    if (!at) return 1;
    return strcmp(at, "xs:string") == 0 ||
           strcmp(at, "xs:untypedAtomic") == 0 ||
           strcmp(at, "xs:anyURI") == 0;
}

/* Decode one key into a name (14.6.12 rules, before prefix synthesis).
 * parent_uri NULL means top-level (no ancestor element). */
static int m2e_decode_name(XPathContext* ctx, EtmOpts* o, const char* key,
                           int is_attr, const char* parent_uri,
                           M2eName* out) {
    memset(out, 0, sizeof(*out));
    const char* k = key ? key : "";
    const char* uri_in = NULL;
    size_t uri_len = 0;
    int explicit_ns = 0;
    char* pfx = NULL;
    char* local = NULL;

    if (o->escape_names) {
        if (k[0] == 'Q' && k[1] == '{') {
            const char* close = strchr(k + 2, '}');
            if (!close) goto bad;
            uri_in = k + 2;
            uri_len = (size_t)(close - (k + 2));
            explicit_ns = 1;
            local = etm_encode_local(close + 1);
        } else if (strncmp(k, "xml:", 4) == 0) {
            pfx = leptris_strdup("xml");
            uri_in = ETM_NS_XML;
            uri_len = strlen(uri_in);
            explicit_ns = 1;
            local = etm_encode_local(k + 4);
        } else if (o->name_format == ETM_FMT_LEXICAL) {
            const char* colon = strchr(k, ':');
            if (colon && colon != k) {
                size_t pl = (size_t)(colon - k);
                char* pfx0 = (char*)malloc(pl + 1);
                if (!pfx0) goto oom;
                memcpy(pfx0, k, pl);
                pfx0[pl] = '\0';
                if (m2e_valid_ncname(pfx0)) {
                    const char* u = xq_qname_prefix_uri(ctx, pfx0, pl);
                    if (!u) {
                        free(pfx0);
                        goto bad;
                    }
                    pfx = pfx0;
                    uri_in = u;
                    uri_len = strlen(u);
                    explicit_ns = 1;
                    local = etm_encode_local(colon + 1);
                } else {
                    free(pfx0);
                    local = etm_encode_local(k);
                }
            } else {
                local = etm_encode_local(k);
            }
        } else {
            local = etm_encode_local(k);
        }
        if (!local) goto oom;
        if (!is_attr && !explicit_ns && !pfx &&
            o->name_format == ETM_FMT_DEFAULT && parent_uri &&
            parent_uri[0]) {
            uri_in = parent_uri;
            uri_len = strlen(parent_uri);
            explicit_ns = 1;
        }
    } else {
        if (k[0] == 'Q' && k[1] == '{') {
            const char* close = strchr(k + 2, '}');
            if (!close) goto bad;
            uri_in = k + 2;
            uri_len = (size_t)(close - (k + 2));
            explicit_ns = 1;
            const char* l = close + 1;
            if (!m2e_valid_ncname(l)) goto bad;
            local = leptris_strdup(l);
        } else {
            const char* colon = strchr(k, ':');
            if (colon) {
                size_t pl = (size_t)(colon - k);
                if (pl == 0) goto bad;
                const char* l = colon + 1;
                if (strchr(l, ':')) goto bad;
                if (!m2e_valid_ncname(l)) goto bad;
                char* pfx0 = (char*)malloc(pl + 1);
                if (!pfx0) goto oom;
                memcpy(pfx0, k, pl);
                pfx0[pl] = '\0';
                if (!m2e_valid_ncname(pfx0)) {
                    free(pfx0);
                    goto bad;
                }
                if (strcmp(pfx0, "xml") == 0) {
                    pfx = pfx0;
                    uri_in = ETM_NS_XML;
                    uri_len = strlen(uri_in);
                } else {
                    const char* u = xq_qname_prefix_uri(ctx, pfx0, pl);
                    if (!u) {
                        free(pfx0);
                        goto bad;
                    }
                    pfx = pfx0;
                    uri_in = u;
                    uri_len = strlen(u);
                }
                explicit_ns = 1;
                local = leptris_strdup(l);
            } else {
                if (!m2e_valid_ncname(k)) goto bad;
                local = leptris_strdup(k);
                if (!is_attr && o->name_format == ETM_FMT_DEFAULT &&
                    parent_uri && parent_uri[0]) {
                    uri_in = parent_uri;
                    uri_len = strlen(parent_uri);
                    explicit_ns = 1;
                }
            }
        }
        if (!local) goto oom;
    }
    if (explicit_ns && uri_len && uri_in &&
        uri_len == strlen(ETM_NS_XMLNS) &&
        strncmp(uri_in, ETM_NS_XMLNS, uri_len) == 0)
        goto bad;
    if (is_attr) {
        if (!pfx && strcmp(local, "xmlns") == 0) goto bad;
        if (pfx && strcmp(pfx, "xmlns") == 0) goto bad;
    }
    out->local = local;
    local = NULL;
    out->prefix = pfx;
    pfx = NULL;
    if (explicit_ns && uri_len) {
        out->uri = (char*)malloc(uri_len + 1);
        if (!out->uri) goto oom2;
        memcpy(out->uri, uri_in, uri_len);
        out->uri[uri_len] = '\0';
    } else {
        out->uri = leptris_strdup("");
        if (!out->uri) goto oom2;
    }
    return 1;
oom2:
    m2e_name_clear(out);
    etm_fail(ctx, "FOJS0009", "map-to-element: out of memory");
    return 0;
bad:
    free(local);
    free(pfx);
    etm_fail(ctx, "FOJS0009", "map-to-element: invalid name");
    return 0;
oom:
    free(local);
    free(pfx);
    etm_fail(ctx, "FOJS0009", "map-to-element: out of memory");
    return 0;
}

/* Decode a plan child name: literal NCName or Q{uri}local (plan names
 * are already in escaped form and are not escaped again). */
static int m2e_decode_plan_name(XPathContext* ctx, const char* plan,
                                M2eName* out) {
    memset(out, 0, sizeof(*out));
    if (!plan) {
        etm_fail(ctx, "FOJS0009",
                 "map-to-element: missing list child name");
        return 0;
    }
    const char* local = plan;
    const char* uri = NULL;
    size_t ul = 0;
    if (plan[0] == 'Q' && plan[1] == '{') {
        const char* close = strchr(plan + 2, '}');
        if (!close) {
            etm_fail(ctx, "FOJS0009",
                     "map-to-element: invalid plan child name");
            return 0;
        }
        uri = plan + 2;
        ul = (size_t)(close - (plan + 2));
        local = close + 1;
    }
    if (!*local) {
        etm_fail(ctx, "FOJS0009",
                 "map-to-element: invalid plan child name");
        return 0;
    }
    out->local = leptris_strdup(local);
    if (!out->local) return 0;
    if (ul) {
        out->uri = (char*)malloc(ul + 1);
        if (!out->uri) {
            free(out->local);
            out->local = NULL;
            return 0;
        }
        memcpy(out->uri, uri, ul);
        out->uri[ul] = '\0';
    } else {
        out->uri = leptris_strdup("");
    }
    return 1;
}

static int m2e_names_equal(const M2eName* a, const M2eName* b) {
    return strcmp(a->local ? a->local : "", b->local ? b->local : "") == 0 &&
           strcmp(a->uri ? a->uri : "", b->uri ? b->uri : "") == 0;
}

typedef struct {
    int layout;
    const char* child;   /* plan child name (borrowed from EtmOpts) */
} M2eCand;

static int m2e_candidates(const EtmOpts* o, const M2eName* nm,
                          M2eCand out[4]) {
    char* raw;
    if (nm->uri && nm->uri[0]) {
        size_t ul = strlen(nm->uri), ll = strlen(nm->local);
        raw = (char*)malloc(ul + ll + 4);
        if (!raw) return 0;
        raw[0] = 'Q';
        raw[1] = '{';
        memcpy(raw + 2, nm->uri, ul);
        raw[2 + ul] = '}';
        memcpy(raw + 3 + ul, nm->local, ll + 1);
    } else {
        raw = leptris_strdup(nm->local ? nm->local : "");
    }
    if (!raw) return 0;
    const EtmPlanEntry* pe = etm_plan_find(o, raw);
    free(raw);
    const EtmPlanEntry* fb =
        o->has_fallback ? etm_plan_find(o, "*") : NULL;
    if (pe && (pe->layout == ETM_L_ERROR || pe->layout == ETM_L_DEEPSKIP))
        pe = NULL;
    if (fb && (fb->layout == ETM_L_ERROR || fb->layout == ETM_L_DEEPSKIP))
        fb = NULL;
    int n = 0;
    if (pe) {
        out[n].layout = pe->layout;
        out[n].child = pe->child;
        n++;
    }
    if (fb) {
        out[n].layout = fb->layout;
        out[n].child = fb->child;
        n++;
    }
    if (n == 0) {
        out[0].layout = ETM_L_SIMPLE;
        out[0].child = NULL;
        out[1].layout = ETM_L_SIMPLE_PLUS;
        out[1].child = NULL;
        out[2].layout = ETM_L_RECORD;
        out[2].child = NULL;
        out[3].layout = ETM_L_MIXED;
        out[3].child = NULL;
        n = 4;
    }
    return n;
}

static int m2e_content_index(const EtmOpts* o, char** keys, size_t n,
                             int is_array) {
    const char* ck = o->content_key ? o->content_key : "#content";
    size_t cl = strlen(ck);
    int best = -1;
    size_t best_len = 0;
    for (size_t i = 0; i < n; i++) {
        const char* k = keys[i] ? keys[i] : "";
        size_t kl = strlen(k);
        if (kl < cl) continue;
        if (strcmp(k + kl - cl, ck) != 0) continue;
        if (is_array) {
            if (kl == cl) return (int)i;
            continue;
        }
        int ok = 1;
        for (size_t j = 0; j < kl - cl; j++)
            if (k[j] != '#') { ok = 0; break; }
        if (ok && kl > best_len) {
            best = (int)i;
            best_len = kl;
        }
    }
    return best;
}

static const char* m2e_eff_marker(const EtmOpts* o, char** keys, size_t n,
                                  int cidx) {
    const char* base = o->attr_marker ? o->attr_marker : "@";
    if (base[0] != '@') {
        for (size_t i = 0; i < n; i++) {
            if ((int)i == cidx) continue;
            const char* k = keys[i] ? keys[i] : "";
            if (k[0] == '@') return "@";
        }
    }
    return base;
}

static int m2e_array_members(const M2eVal* v, M2eVal** out, size_t* n_out) {
    *out = NULL;
    *n_out = 0;
    char** keys = NULL;
    char** vals = NULL;
    size_t n = 0;
    if (!xpath_agg_entries_raw(v->carrier, &keys, &vals, &n)) return 0;
    M2eVal* arr = NULL;
    if (n) {
        arr = (M2eVal*)calloc(n, sizeof(*arr));
        if (!arr) {
            m2e_free_entries(keys, vals, n);
            return 0;
        }
    }
    for (size_t i = 0; i < n; i++)
        m2e_normalize(vals[i] ? vals[i] : "", &arr[i]);
    m2e_free_entries(keys, vals, n);
    *out = arr;
    *n_out = n;
    return 1;
}

static void m2e_members_free(M2eVal* arr, size_t n) {
    if (!arr) return;
    for (size_t i = 0; i < n; i++) m2e_val_clear(&arr[i]);
    free(arr);
}

static int m2e_value_matches_name(XPathContext* ctx, EtmOpts* o,
                                  const M2eName* nm, const M2eVal* v);

static int m2e_layout_matches(XPathContext* ctx, EtmOpts* o,
                              const M2eName* nm, int layout,
                              const char* child_plan, const M2eVal* v) {
    if (v->is_nil) return 1;
    switch (layout) {
        case ETM_L_EMPTY:
            if (v->kind == M2V_EMPTY) return 1;
            return v->kind == M2V_ATOMIC && v->lexical &&
                   v->lexical[0] == '\0';
        case ETM_L_SIMPLE:
        case ETM_L_XML:
            return v->kind == M2V_ATOMIC || v->kind == M2V_EMPTY;
        case ETM_L_RECORD:
        case ETM_L_EMPTY_PLUS:
        case ETM_L_SIMPLE_PLUS:
        case ETM_L_LIST_PLUS: {
            if (v->kind != M2V_MAP) return 0;
            char** keys = NULL;
            char** vals = NULL;
            size_t n = 0;
            if (!xpath_agg_entries_raw(v->carrier, &keys, &vals, &n))
                return 0;
            int cidx = m2e_content_index(o, keys, n, 0);
            const char* marker = m2e_eff_marker(o, keys, n, cidx);
            size_t ml = strlen(marker);
            int has_elem = 0, n_elem = 0, elem_idx = -1;
            for (size_t i = 0; i < n; i++) {
                const char* k = keys[i] ? keys[i] : "";
                if ((int)i == cidx) continue;
                if (strncmp(k, marker, ml) == 0) continue;
                has_elem = 1;
                n_elem++;
                elem_idx = (int)i;
            }
            int res = 0;
            if (layout == ETM_L_RECORD) {
                res = 1;
            } else if (layout == ETM_L_EMPTY_PLUS) {
                res = !has_elem;
            } else if (layout == ETM_L_SIMPLE_PLUS) {
                res = (cidx >= 0) && !has_elem;
            } else if (!has_elem) {
                res = 1;
            } else if (n_elem == 1) {
                M2eName pnm;
                if (!m2e_decode_plan_name(ctx, child_plan, &pnm)) {
                    res = -1;
                } else {
                    M2eName enm;
                    if (!m2e_decode_name(ctx, o, keys[elem_idx], 0,
                                         nm->uri, &enm)) {
                        res = -1;
                    } else {
                        M2eVal ev;
                        m2e_normalize(vals[elem_idx] ? vals[elem_idx] : "",
                                      &ev);
                        res = (ev.kind == M2V_ARRAY &&
                               m2e_names_equal(&enm, &pnm))
                                  ? 1 : 0;
                        m2e_val_clear(&ev);
                        m2e_name_clear(&enm);
                    }
                    m2e_name_clear(&pnm);
                }
            }
            m2e_free_entries(keys, vals, n);
            return res;
        }
        case ETM_L_LIST: {
            if (v->kind != M2V_ARRAY) return 0;
            M2eName pnm;
            if (!m2e_decode_plan_name(ctx, child_plan, &pnm)) return -1;
            M2eVal* members = NULL;
            size_t nmem = 0;
            if (!m2e_array_members(v, &members, &nmem)) {
                m2e_name_clear(&pnm);
                return 0;
            }
            int res = 1;
            for (size_t i = 0; i < nmem && res == 1; i++) {
                int m = m2e_value_matches_name(ctx, o, &pnm, &members[i]);
                if (m <= 0) res = m;
            }
            m2e_members_free(members, nmem);
            m2e_name_clear(&pnm);
            return res;
        }
        case ETM_L_MIXED:
        case ETM_L_SEQUENCE: {
            if (v->kind != M2V_ARRAY) return 0;
            M2eVal* members = NULL;
            size_t nmem = 0;
            if (!m2e_array_members(v, &members, &nmem)) return 0;
            int ok = 1;
            for (size_t i = 0; i < nmem && ok; i++) {
                M2eVal* mv = &members[i];
                if (mv->kind == M2V_EMPTY) continue;
                if (layout == ETM_L_MIXED && mv->kind == M2V_ATOMIC &&
                    m2e_stringish(mv->atype))
                    continue;
                if (mv->kind == M2V_MAP) {
                    char** ks = NULL;
                    char** vs = NULL;
                    size_t kn = 0;
                    if (xpath_agg_entries_raw(mv->carrier, &ks, &vs, &kn)) {
                        int single = (kn == 1);
                        m2e_free_entries(ks, vs, kn);
                        if (single) continue;
                    }
                }
                ok = 0;
            }
            m2e_members_free(members, nmem);
            return ok;
        }
        default:
            return 0;
    }
}

static int m2e_value_matches_name(XPathContext* ctx, EtmOpts* o,
                                  const M2eName* nm, const M2eVal* v) {
    if (v->is_nil) return 1;
    M2eCand cand[4];
    int nc = m2e_candidates(o, nm, cand);
    for (int i = 0; i < nc; i++) {
        int m = m2e_layout_matches(ctx, o, nm, cand[i].layout,
                                   cand[i].child, v);
        if (m) return m;
    }
    return 0;
}

static int m2e_select_layout(XPathContext* ctx, EtmOpts* o,
                             const M2eName* nm, const M2eVal* v,
                             int* layout_out, char** child_out) {
    *layout_out = 0;
    *child_out = NULL;
    M2eCand cand[4];
    int nc = m2e_candidates(o, nm, cand);
    for (int i = 0; i < nc; i++) {
        int m = m2e_layout_matches(ctx, o, nm, cand[i].layout,
                                   cand[i].child, v);
        if (m < 0) return 0;
        if (m) {
            *layout_out = cand[i].layout;
            *child_out = cand[i].child ? leptris_strdup(cand[i].child)
                                       : NULL;
            if (cand[i].child && !*child_out) return 0;
            return 1;
        }
    }
    etm_fail(ctx, "FOJS0009",
             "map-to-element: value matches no layout");
    return 0;
}

static void m2e_attrs_free(M2eAttrSeen* s) {
    if (!s) return;
    for (size_t i = 0; i < s->n; i++) {
        free(s->uris[i]);
        free(s->locals[i]);
    }
    free(s->uris);
    free(s->locals);
    memset(s, 0, sizeof(*s));
}

static int m2e_attr_seen_add(M2eState* st, M2eAttrSeen* s, const char* uri,
                             const char* local) {
    const char* u = uri ? uri : "";
    for (size_t i = 0; i < s->n; i++) {
        if (strcmp(s->uris[i], u) == 0 &&
            strcmp(s->locals[i], local) == 0) {
            etm_fail(st->ctx, "FOJS0009",
                     "map-to-element: duplicate attribute name");
            return 0;
        }
    }
    if (s->n == s->cap) {
        size_t nc = s->cap ? s->cap * 2 : 4;
        char** nu = (char**)realloc(s->uris, nc * sizeof(char*));
        if (!nu) return 0;
        s->uris = nu;
        char** nl = (char**)realloc(s->locals, nc * sizeof(char*));
        if (!nl) return 0;
        s->locals = nl;
        s->cap = nc;
    }
    s->uris[s->n] = leptris_strdup(u);
    s->locals[s->n] = leptris_strdup(local);
    if (!s->uris[s->n] || !s->locals[s->n]) return 0;
    s->n++;
    return 1;
}

static int m2e_elem_decls(M2eState* st, LeptrisElement elem,
                          const M2eName* nm, LeptrisElement parent) {
    const char* uri = nm->uri ? nm->uri : "";
    if (nm->prefix && nm->prefix[0]) {
        if (strcmp(nm->prefix, "xml") == 0) return 1;
        const char* cur =
            parent ? leptris_element_lookup_namespace(parent, nm->prefix)
                   : NULL;
        if (!(cur && strcmp(cur, uri) == 0)) {
            if (leptris_element_add_namespace_definition(
                    elem, nm->prefix, uri) != LEPTRIS_OK) {
                etm_fail(st->ctx, "FOJS0009",
                         "map-to-element: namespace declaration failed");
                return 0;
            }
        }
        return 1;
    }
    if (uri[0]) {
        const char* cur =
            parent ? leptris_element_lookup_namespace(parent, NULL) : NULL;
        if (!(cur && strcmp(cur, uri) == 0)) {
            if (leptris_element_add_namespace_definition(elem, NULL, uri) !=
                LEPTRIS_OK) {
                etm_fail(st->ctx, "FOJS0009",
                         "map-to-element: namespace declaration failed");
                return 0;
            }
        }
    } else {
        const char* cur =
            parent ? leptris_element_lookup_namespace(parent, NULL) : NULL;
        if (cur && cur[0]) {
            if (leptris_element_add_namespace_definition(elem, NULL, "") !=
                LEPTRIS_OK) {
                etm_fail(st->ctx, "FOJS0009",
                         "map-to-element: namespace declaration failed");
                return 0;
            }
        }
    }
    return 1;
}

static LeptrisElement m2e_create_elem(M2eState* st, const M2eName* nm,
                                      LeptrisElement parent) {
    char* qname;
    if (nm->prefix && nm->prefix[0]) {
        size_t pl = strlen(nm->prefix), ll = strlen(nm->local);
        qname = (char*)malloc(pl + ll + 2);
        if (!qname) return NULL;
        memcpy(qname, nm->prefix, pl);
        qname[pl] = ':';
        memcpy(qname + pl + 1, nm->local, ll + 1);
    } else {
        qname = leptris_strdup(nm->local ? nm->local : "");
        if (!qname) return NULL;
    }
    LeptrisElement elem = leptris_element_create(st->doc, qname);
    free(qname);
    if (!elem) return NULL;
    if (nm->uri && nm->uri[0])
        leptris_element_set_namespace_uri(elem, nm->uri);
    if (!m2e_elem_decls(st, elem, nm, parent)) return NULL;
    if (parent) {
        if (leptris_element_append_child(parent, elem) != LEPTRIS_OK) {
            etm_fail(st->ctx, "FOJS0009",
                     "map-to-element: append child failed");
            return NULL;
        }
    }
    return elem;
}

static int m2e_add_attr(M2eState* st, LeptrisElement elem,
                        M2eAttrSeen* seen, const M2eName* nm,
                        const char* lexical) {
    if (!m2e_attr_seen_add(st, seen, nm->uri, nm->local)) return 0;
    const char* uri = nm->uri ? nm->uri : "";
    char* qname = NULL;
    char synth[32];
    const char* pfx = nm->prefix;
    if (uri[0]) {
        if (!pfx || !pfx[0]) {
            if (strcmp(uri, ETM_NS_XML) == 0) {
                pfx = "xml";
            } else {
                pfx = NULL;
                for (int i = 0; i < 1000; i++) {
                    snprintf(synth, sizeof(synth), "ns%d", i);
                    const char* cur =
                        leptris_element_lookup_namespace(elem, synth);
                    if (!cur || strcmp(cur, uri) == 0) {
                        pfx = synth;
                        break;
                    }
                }
                if (!pfx) {
                    etm_fail(st->ctx, "FOJS0009",
                             "map-to-element: cannot bind attribute prefix");
                    return 0;
                }
            }
        }
        if (strcmp(pfx, "xml") != 0) {
            const char* cur = leptris_element_lookup_namespace(elem, pfx);
            if (!(cur && strcmp(cur, uri) == 0)) {
                if (leptris_element_add_namespace_definition(elem, pfx,
                                                             uri) !=
                    LEPTRIS_OK) {
                    etm_fail(st->ctx, "FOJS0009",
                             "map-to-element: namespace declaration failed");
                    return 0;
                }
            }
        }
        size_t pl = strlen(pfx), ll = strlen(nm->local);
        qname = (char*)malloc(pl + ll + 2);
        if (!qname) return 0;
        memcpy(qname, pfx, pl);
        qname[pl] = ':';
        memcpy(qname + pl + 1, nm->local, ll + 1);
    } else {
        qname = leptris_strdup(nm->local);
        if (!qname) return 0;
    }
    LeptrisStatus rc = leptris_element_set_attribute(
        elem, qname, lexical ? lexical : "");
    free(qname);
    if (rc != LEPTRIS_OK) {
        etm_fail(st->ctx, "FOJS0009",
                 "map-to-element: attribute set failed");
        return 0;
    }
    return 1;
}

static int m2e_add_nil(M2eState* st, LeptrisElement elem,
                       M2eAttrSeen* seen) {
    if (!m2e_attr_seen_add(st, seen, ETM_NS_XSI, "nil")) return 0;
    const char* cur = leptris_element_lookup_namespace(elem, "xsi");
    if (!(cur && strcmp(cur, ETM_NS_XSI) == 0)) {
        if (leptris_element_add_namespace_definition(elem, "xsi",
                                                     ETM_NS_XSI) !=
            LEPTRIS_OK) {
            etm_fail(st->ctx, "FOJS0009",
                     "map-to-element: namespace declaration failed");
            return 0;
        }
    }
    if (leptris_element_set_attribute(elem, "xsi:nil", "true") !=
        LEPTRIS_OK) {
        etm_fail(st->ctx, "FOJS0009",
                 "map-to-element: attribute set failed");
        return 0;
    }
    return 1;
}

static int m2e_append_text(M2eState* st, LeptrisElement parent,
                           const char* s) {
    if (!s || !*s) return 1;
    LeptrisNodeRef tn = leptris_text_node_create(st->doc, s);
    if (!tn) return 0;
    return leptris_element_append_child(parent, (LeptrisElement)tn) ==
           LEPTRIS_OK;
}

static int m2e_parse_xml_element(M2eState* st, const char* text,
                                 LeptrisDocument* doc_out,
                                 LeptrisElement* root_out) {
    *doc_out = NULL;
    *root_out = NULL;
    LeptrisDocument pdoc = leptris_parse_string(text, strlen(text), NULL);
    if (!pdoc) {
        etm_fail(st->ctx, "FOJS0009",
                 "map-to-element: xml layout parse failed");
        return 0;
    }
    LeptrisNodeRef dn = leptris_document_node(pdoc);
    int n_el = 0, n_other = 0;
    LeptrisElement root = NULL;
    for (LeptrisNodeRef c = dn ? leptris_node_first_child(dn) : NULL; c;
         c = leptris_node_next_sibling(c)) {
        int ty = (int)leptris_node_get_type(c);
        if (ty == (int)LEPTRIS_NODE_TYPE_ELEMENT) {
            root = (LeptrisElement)c;
            n_el++;
        } else {
            n_other++;
        }
    }
    if (n_el != 1 || n_other != 0) {
        leptris_document_free(pdoc);
        etm_fail(st->ctx, "FOJS0009",
                 "map-to-element: xml layout requires a single element");
        return 0;
    }
    *doc_out = pdoc;
    *root_out = root;
    return 1;
}

static int m2e_build_element(M2eState* st, const M2eName* nm,
                             const M2eVal* v, LeptrisElement parent,
                             int top_level, LeptrisElement* out_elem);

static int m2e_fill_mixed_layout(M2eState* st, LeptrisElement elem,
                                 const M2eName* nm, const M2eVal* v,
                                 M2eAttrSeen* seen) {
    XPathContext* ctx = st->ctx;
    EtmOpts* o = st->o;
    M2eVal* members = NULL;
    size_t nmem = 0;
    if (!m2e_array_members(v, &members, &nmem)) {
        etm_fail(ctx, "FOJS0009", "map-to-element: invalid array");
        return 0;
    }
    int ok = 1;
    int has_prev = 0, prev_attr = 0, prev_string = 0;
    const char* base_marker = o->attr_marker ? o->attr_marker : "@";
    const char* ckey = o->content_key ? o->content_key : "#content";
    for (size_t i = 0; i < nmem && ok; i++) {
        M2eVal* mv = &members[i];
        if (mv->kind == M2V_EMPTY ||
            (mv->kind == M2V_ATOMIC && m2e_stringish(mv->atype))) {
            if (prev_string) {
                etm_fail(ctx, "FOJS0009",
                         "map-to-element: adjacent strings in mixed content");
                ok = 0;
                break;
            }
            if (!m2e_append_text(st, elem,
                                 mv->lexical ? mv->lexical : "")) {
                ok = 0;
                break;
            }
            prev_string = 1;
            prev_attr = 0;
            has_prev = 1;
            continue;
        }
        if (mv->kind != M2V_MAP) {
            etm_fail(ctx, "FOJS0009",
                     "map-to-element: invalid mixed content member");
            ok = 0;
            break;
        }
        char** keys = NULL;
        char** vals = NULL;
        size_t n = 0;
        if (!xpath_agg_entries_raw(mv->carrier, &keys, &vals, &n)) {
            ok = 0;
            break;
        }
        if (n != 1) {
            m2e_free_entries(keys, vals, n);
            etm_fail(ctx, "FOJS0009",
                     "map-to-element: array member map must be "
                     "single-entry");
            ok = 0;
            break;
        }
        const char* key = keys[0] ? keys[0] : "";
        const char* rawval = vals[0] ? vals[0] : "";
        int is_content = (strcmp(key, ckey) == 0);
        int is_comment = !is_content && strcmp(key, "#comment") == 0;
        int is_pi = !is_content && !is_comment &&
                    strcmp(key, "#processing-instruction") == 0;
        const char* marker = base_marker;
        if (!is_content && !is_comment && !is_pi && marker[0] != '@' &&
            key[0] == '@')
            marker = "@";
        size_t ml = strlen(marker);
        int is_attr = !is_content && !is_comment && !is_pi &&
                      strncmp(key, marker, ml) == 0;
        if (is_content) {
            M2eVal cv;
            m2e_normalize(rawval, &cv);
            if (!(cv.kind == M2V_ATOMIC && cv.is_nil)) {
                etm_fail(ctx, "FOJS0009",
                         "map-to-element: content key in array must be "
                         "#fn:null");
                ok = 0;
            } else if (has_prev && !prev_attr) {
                etm_fail(ctx, "FOJS0009",
                         "map-to-element: nilled marker after "
                         "non-attribute");
                ok = 0;
            } else if (!m2e_add_nil(st, elem, seen)) {
                ok = 0;
            }
            m2e_val_clear(&cv);
            if (ok) {
                prev_attr = 0;
                prev_string = 0;
                has_prev = 1;
            }
        } else if (is_comment) {
            M2eVal cv;
            m2e_normalize(rawval, &cv);
            if (!(cv.kind == M2V_ATOMIC && !cv.is_nil)) {
                etm_fail(ctx, "FOJS0009",
                         "map-to-element: comment value must be a string");
                ok = 0;
            } else {
                const char* data = cv.lexical ? cv.lexical : "";
                size_t dl = strlen(data);
                if (strstr(data, "--") || (dl && data[dl - 1] == '-')) {
                    etm_fail(ctx, "FOJS0009",
                             "map-to-element: invalid comment content");
                    ok = 0;
                } else {
                    LeptrisNodeRef cn =
                        leptris_comment_node_create(st->doc, data);
                    if (!cn ||
                        leptris_element_append_child(
                            elem, (LeptrisElement)cn) != LEPTRIS_OK) {
                        etm_fail(ctx, "FOJS0009",
                                 "map-to-element: comment creation failed");
                        ok = 0;
                    }
                }
            }
            m2e_val_clear(&cv);
            if (ok) {
                prev_attr = 0;
                prev_string = 0;
                has_prev = 1;
            }
        } else if (is_pi) {
            M2eVal pv;
            m2e_normalize(rawval, &pv);
            int bad = 1;
            if (pv.kind == M2V_MAP) {
                char** pks = NULL;
                char** pvs = NULL;
                size_t pn = 0;
                if (xpath_agg_entries_raw(pv.carrier, &pks, &pvs, &pn)) {
                    char* tgt = NULL;
                    char* dat = NULL;
                    int tseen = 0, dseen = 0;
                    int okv = (pn == 2);
                    for (size_t j = 0; j < pn && okv; j++) {
                        const char* pk = pks[j] ? pks[j] : "";
                        M2eVal fv;
                        m2e_normalize(pvs[j] ? pvs[j] : "", &fv);
                        if (fv.kind != M2V_ATOMIC || fv.is_nil ||
                            !m2e_stringish(fv.atype)) {
                            okv = 0;
                        } else if (strcmp(pk, "#target") == 0 && !tseen) {
                            tgt = fv.lexical;
                            fv.lexical = NULL;
                            tseen = 1;
                        } else if (strcmp(pk, "#data") == 0 && !dseen) {
                            dat = fv.lexical;
                            fv.lexical = NULL;
                            dseen = 1;
                        } else {
                            okv = 0;
                        }
                        m2e_val_clear(&fv);
                    }
                    if (okv && tseen && dseen && tgt && dat &&
                        m2e_valid_ncname(tgt) &&
                        strcasecmp(tgt, "xml") != 0 &&
                        !strstr(dat, "?>")) {
                        LeptrisNodeRef pin =
                            leptris_pi_node_create(st->doc, tgt, dat);
                        if (pin &&
                            leptris_element_append_child(
                                elem, (LeptrisElement)pin) == LEPTRIS_OK)
                            bad = 0;
                    }
                    free(tgt);
                    free(dat);
                    m2e_free_entries(pks, pvs, pn);
                }
            }
            m2e_val_clear(&pv);
            if (bad) {
                etm_fail(ctx, "FOJS0009",
                         "map-to-element: invalid processing instruction");
                ok = 0;
            } else {
                prev_attr = 0;
                prev_string = 0;
                has_prev = 1;
            }
        } else if (is_attr) {
            if (has_prev && !prev_attr) {
                etm_fail(ctx, "FOJS0009",
                         "map-to-element: attribute after non-attribute");
                ok = 0;
            } else {
                M2eName anm;
                if (!m2e_decode_name(ctx, o, key + ml, 1, NULL, &anm)) {
                    ok = 0;
                } else {
                    M2eVal av;
                    m2e_normalize(rawval, &av);
                    const char* lex = NULL;
                    if (av.kind == M2V_EMPTY) lex = "";
                    else if (av.kind == M2V_ATOMIC && !av.is_nil)
                        lex = av.lexical ? av.lexical : "";
                    if (!lex) {
                        etm_fail(ctx, "FOJS0009",
                                 "map-to-element: attribute value must be "
                                 "atomic");
                        ok = 0;
                    } else if (!m2e_add_attr(st, elem, seen, &anm, lex)) {
                        ok = 0;
                    }
                    m2e_val_clear(&av);
                    m2e_name_clear(&anm);
                }
            }
            if (ok) {
                prev_attr = 1;
                prev_string = 0;
                has_prev = 1;
            }
        } else {
            M2eName cnm;
            if (!m2e_decode_name(ctx, o, key, 0, nm->uri, &cnm)) {
                ok = 0;
            } else {
                M2eVal ev;
                m2e_normalize(rawval, &ev);
                LeptrisElement ch = NULL;
                if (!m2e_build_element(st, &cnm, &ev, elem, 0, &ch))
                    ok = 0;
                m2e_val_clear(&ev);
                m2e_name_clear(&cnm);
            }
            if (ok) {
                prev_attr = 0;
                prev_string = 0;
                has_prev = 1;
            }
        }
        m2e_free_entries(keys, vals, n);
    }
    m2e_members_free(members, nmem);
    return ok;
}

static int m2e_fill_list_layout(M2eState* st, LeptrisElement elem,
                                const char* child_plan, const M2eVal* v) {
    XPathContext* ctx = st->ctx;
    M2eName pnm;
    if (!m2e_decode_plan_name(ctx, child_plan, &pnm)) return 0;
    M2eVal* members = NULL;
    size_t nmem = 0;
    if (!m2e_array_members(v, &members, &nmem)) {
        m2e_name_clear(&pnm);
        etm_fail(ctx, "FOJS0009", "map-to-element: invalid list array");
        return 0;
    }
    int ok = 1;
    for (size_t i = 0; i < nmem && ok; i++) {
        LeptrisElement ch = NULL;
        ok = m2e_build_element(st, &pnm, &members[i], elem, 0, &ch);
    }
    m2e_members_free(members, nmem);
    m2e_name_clear(&pnm);
    return ok;
}

static int m2e_fill_map_layout(M2eState* st, LeptrisElement elem,
                               const M2eName* nm, int layout,
                               const char* child_plan, const M2eVal* v,
                               M2eAttrSeen* seen) {
    XPathContext* ctx = st->ctx;
    EtmOpts* o = st->o;
    char** keys = NULL;
    char** vals = NULL;
    size_t n = 0;
    if (!xpath_agg_entries_raw(v->carrier, &keys, &vals, &n)) {
        etm_fail(ctx, "FOJS0009", "map-to-element: invalid map");
        return 0;
    }
    int cidx = m2e_content_index(o, keys, n, 0);
    const char* marker = m2e_eff_marker(o, keys, n, cidx);
    size_t ml = strlen(marker);
    int ok = 1;
    for (size_t i = 0; i < n && ok; i++) {
        const char* key = keys[i] ? keys[i] : "";
        const char* rawval = vals[i] ? vals[i] : "";
        int role;
        if ((int)i == cidx) role = M2E_R_CONTENT;
        else if (strncmp(key, marker, ml) == 0) role = M2E_R_ATTR;
        else role = M2E_R_ELEMENT;
        if (role == M2E_R_CONTENT) {
            M2eVal cv;
            m2e_normalize(rawval, &cv);
            if (layout == ETM_L_SIMPLE_PLUS) {
                if (cv.kind == M2V_EMPTY) {
                    /* zero-length string content */
                } else if (cv.kind == M2V_ATOMIC && !cv.is_nil) {
                    if (!m2e_append_text(st, elem,
                                         cv.lexical ? cv.lexical : ""))
                        ok = 0;
                } else if (cv.kind == M2V_ATOMIC && cv.is_nil) {
                    ok = m2e_add_nil(st, elem, seen);
                } else {
                    etm_fail(ctx, "FOJS0009",
                             "map-to-element: content value must be atomic");
                    ok = 0;
                }
            } else {
                if (cv.kind == M2V_ATOMIC && cv.is_nil) {
                    ok = m2e_add_nil(st, elem, seen);
                } else {
                    etm_fail(ctx, "FOJS0009",
                             "map-to-element: content key requires "
                             "#fn:null");
                    ok = 0;
                }
            }
            m2e_val_clear(&cv);
        } else if (role == M2E_R_ATTR) {
            M2eName anm;
            if (!m2e_decode_name(ctx, o, key + ml, 1, NULL, &anm)) {
                ok = 0;
                break;
            }
            M2eVal av;
            m2e_normalize(rawval, &av);
            const char* lex = NULL;
            if (av.kind == M2V_EMPTY) lex = "";
            else if (av.kind == M2V_ATOMIC && !av.is_nil)
                lex = av.lexical ? av.lexical : "";
            if (!lex) {
                etm_fail(ctx, "FOJS0009",
                         "map-to-element: attribute value must be atomic");
                ok = 0;
            } else {
                ok = m2e_add_attr(st, elem, seen, &anm, lex);
            }
            m2e_val_clear(&av);
            m2e_name_clear(&anm);
        } else if (layout == ETM_L_LIST_PLUS) {
            M2eName pnm;
            if (!m2e_decode_plan_name(ctx, child_plan, &pnm)) {
                ok = 0;
                break;
            }
            M2eVal ev;
            m2e_normalize(rawval, &ev);
            if (ev.kind != M2V_ARRAY) {
                etm_fail(ctx, "FOJS0009",
                         "map-to-element: list-plus child must be an array");
                ok = 0;
            } else {
                M2eVal* members = NULL;
                size_t nmem = 0;
                if (!m2e_array_members(&ev, &members, &nmem)) {
                    ok = 0;
                } else {
                    for (size_t j = 0; j < nmem && ok; j++) {
                        LeptrisElement ch = NULL;
                        ok = m2e_build_element(st, &pnm, &members[j], elem,
                                               0, &ch);
                    }
                    m2e_members_free(members, nmem);
                }
            }
            m2e_val_clear(&ev);
            m2e_name_clear(&pnm);
        } else {
            M2eName cnm;
            if (!m2e_decode_name(ctx, o, key, 0, nm->uri, &cnm)) {
                ok = 0;
                break;
            }
            M2eVal ev;
            m2e_normalize(rawval, &ev);
            if (ev.kind == M2V_ATOMIC && ev.is_nil) {
                LeptrisElement ch = NULL;
                ok = m2e_build_element(st, &cnm, &ev, elem, 0, &ch);
            } else if (ev.kind == M2V_ARRAY) {
                M2eVal* members = NULL;
                size_t nmem = 0;
                if (!m2e_array_members(&ev, &members, &nmem)) {
                    etm_fail(ctx, "FOJS0009",
                             "map-to-element: invalid child array");
                    ok = 0;
                } else {
                    int all_match = nmem > 0;
                    for (size_t j = 0; j < nmem && all_match; j++) {
                        int mm = m2e_value_matches_name(ctx, o, &cnm,
                                                        &members[j]);
                        if (mm <= 0) {
                            all_match = 0;
                            if (mm < 0) ok = 0;
                        }
                    }
                    if (ok && all_match) {
                        for (size_t j = 0; j < nmem && ok; j++) {
                            LeptrisElement ch = NULL;
                            ok = m2e_build_element(st, &cnm, &members[j],
                                                   elem, 0, &ch);
                        }
                    } else if (ok) {
                        LeptrisElement ch = NULL;
                        ok = m2e_build_element(st, &cnm, &ev, elem, 0, &ch);
                    }
                    m2e_members_free(members, nmem);
                }
            } else {
                LeptrisElement ch = NULL;
                ok = m2e_build_element(st, &cnm, &ev, elem, 0, &ch);
            }
            m2e_val_clear(&ev);
            m2e_name_clear(&cnm);
        }
    }
    m2e_free_entries(keys, vals, n);
    return ok;
}

static int m2e_fill_layout(M2eState* st, LeptrisElement elem,
                           const M2eName* nm, int layout,
                           const char* child_plan, const M2eVal* v,
                           M2eAttrSeen* seen) {
    switch (layout) {
        case ETM_L_EMPTY:
            return 1;
        case ETM_L_SIMPLE:
            if (!m2e_append_text(st, elem, v->lexical ? v->lexical : "")) {
                etm_fail(st->ctx, "FOJS0009",
                         "map-to-element: text creation failed");
                return 0;
            }
            return 1;
        case ETM_L_RECORD:
        case ETM_L_EMPTY_PLUS:
        case ETM_L_SIMPLE_PLUS:
        case ETM_L_LIST_PLUS:
            return m2e_fill_map_layout(st, elem, nm, layout, child_plan, v,
                                       seen);
        case ETM_L_LIST:
            return m2e_fill_list_layout(st, elem, child_plan, v);
        case ETM_L_MIXED:
        case ETM_L_SEQUENCE:
            return m2e_fill_mixed_layout(st, elem, nm, v, seen);
        default:
            etm_fail(st->ctx, "FOJS0009",
                     "map-to-element: unsupported layout");
            return 0;
    }
}

static int m2e_build_element(M2eState* st, const M2eName* nm,
                             const M2eVal* v, LeptrisElement parent,
                             int top_level, LeptrisElement* out_elem) {
    XPathContext* ctx = st->ctx;
    *out_elem = NULL;
    if (v->is_nil) {
        LeptrisElement e = m2e_create_elem(st, nm, parent);
        if (!e) return 0;
        M2eAttrSeen seen = {0};
        int ok = m2e_add_nil(st, e, &seen);
        m2e_attrs_free(&seen);
        if (!ok) return 0;
        *out_elem = e;
        return 1;
    }
    int layout = 0;
    char* child_plan = NULL;
    if (!m2e_select_layout(ctx, st->o, nm, v, &layout, &child_plan))
        return 0;
    if (layout == ETM_L_XML) {
        const char* text = v->lexical ? v->lexical : "";
        LeptrisDocument pdoc = NULL;
        LeptrisElement root = NULL;
        if (!m2e_parse_xml_element(st, text, &pdoc, &root)) {
            free(child_plan);
            return 0;
        }
        free(child_plan);
        if (top_level) {
            if (st->doc) {
                leptris_document_free(st->doc);
                st->doc = NULL;
            }
            if (xq_anchor_on_source(ctx, pdoc) != 0) {
                leptris_document_free(pdoc);
                etm_fail(ctx, "FOJS0009",
                         "map-to-element: cannot anchor result");
                return 0;
            }
            *out_elem = root;
            return 1;
        }
        LeptrisElement copy =
            parent ? leptris_element_append_copy(parent, root) : NULL;
        leptris_document_free(pdoc);
        if (!copy) {
            etm_fail(ctx, "FOJS0009",
                     "map-to-element: xml element append failed");
            return 0;
        }
        *out_elem = copy;
        return 1;
    }
    LeptrisElement e = m2e_create_elem(st, nm, parent);
    if (!e) {
        free(child_plan);
        etm_fail(ctx, "FOJS0009",
                 "map-to-element: element creation failed");
        return 0;
    }
    M2eAttrSeen seen = {0};
    int ok = m2e_fill_layout(st, e, nm, layout, child_plan, v, &seen);
    m2e_attrs_free(&seen);
    free(child_plan);
    if (!ok) return 0;
    *out_elem = e;
    return 1;
}

static struct leptris_xpath_result* fn_map_to_element(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    if (n < 1) return NULL;
    struct leptris_xpath_result* r = xpath_evaluate(ctx, args[0]);
    if (!r) return NULL;
    if (r->type != XPATH_RESULT_NODESET || !r->value.nodeset_value) {
        leptris_xpath_result_free(r);
        etm_fail(ctx, "XPTY0004",
                 "map-to-element: $map must be a map");
        return NULL;
    }
    XPathNodeSet* ns = r->value.nodeset_value;
    char* carrier = NULL;
    int empty_input = 0;
    if (ns->count == 0) {
        empty_input = 1;
    } else if (ns->count == 1) {
        void* nd = ns->nodes[0];
        if (nd && (int)XPATH_NODE_TYPE(nd) == (int)LEPTRIS_NODE_TEXT) {
            const char* c = ((XPathTextNode*)nd)->content;
            if (c && xpath_carrier_is_map(c))
                carrier = leptris_strdup(c);
        }
        if (!carrier) {
            leptris_xpath_result_free(r);
            etm_fail(ctx, "XPTY0004",
                     "map-to-element: $map must be a map");
            return NULL;
        }
    } else {
        leptris_xpath_result_free(r);
        etm_fail(ctx, "XPTY0004",
                 "map-to-element: $map must be a single map");
        return NULL;
    }
    leptris_xpath_result_free(r);

    EtmOpts o;
    memset(&o, 0, sizeof(o));
    o.name_format = ETM_FMT_DEFAULT;
    o.attr_marker = leptris_strdup("@");
    o.content_key = leptris_strdup("#content");
    o.reject_unknown = 1;
    if (n >= 2) {
        if (!etm_read_options(&o, ctx, args[1])) {
            free(carrier);
            etm_opts_free(&o);
            return NULL;
        }
    }
    if (empty_input) {
        free(carrier);
        etm_opts_free(&o);
        return seq_new();
    }
    char** keys = NULL;
    char** vals = NULL;
    size_t nent = 0;
    if (!carrier ||
        !xpath_agg_entries_raw(carrier, &keys, &vals, &nent)) {
        free(carrier);
        etm_opts_free(&o);
        etm_fail(ctx, "FOJS0009", "map-to-element: out of memory");
        return NULL;
    }
    free(carrier);
    if (nent != 1) {
        m2e_free_entries(keys, vals, nent);
        etm_opts_free(&o);
        etm_fail(ctx, "FOJS0009",
                 "map-to-element: $map must be a single-entry map");
        return NULL;
    }
    const char* key = keys[0] ? keys[0] : "";
    const char* rawval = vals[0] ? vals[0] : "";
    if (key[0] == '\x03') {
        m2e_free_entries(keys, vals, nent);
        etm_opts_free(&o);
        etm_fail(ctx, "FOJS0009",
                 "map-to-element: the map key must be a string");
        return NULL;
    }
    M2eName root_name;
    if (!m2e_decode_name(ctx, &o, key, 0, NULL, &root_name)) {
        m2e_free_entries(keys, vals, nent);
        etm_opts_free(&o);
        return NULL;
    }
    M2eVal root_val;
    m2e_normalize(rawval, &root_val);
    m2e_free_entries(keys, vals, nent);
    M2eState st;
    memset(&st, 0, sizeof(st));
    st.ctx = ctx;
    st.o = &o;
    st.doc = leptris_document_create();
    if (!st.doc) {
        m2e_name_clear(&root_name);
        m2e_val_clear(&root_val);
        etm_opts_free(&o);
        return NULL;
    }
    LeptrisElement root = NULL;
    int ok = m2e_build_element(&st, &root_name, &root_val, NULL, 1, &root);
    m2e_name_clear(&root_name);
    m2e_val_clear(&root_val);
    etm_opts_free(&o);
    if (!ok) {
        if (st.doc) leptris_document_free(st.doc);
        return NULL;
    }
    if (st.doc) {
        if (xq_anchor_on_source(ctx, st.doc) != 0) {
            leptris_document_free(st.doc);
            etm_fail(ctx, "FOJS0009",
                     "map-to-element: cannot anchor result");
            return NULL;
        }
    }
    XPathNodeSet* out = xpath_nodeset_new();
    if (!out) return NULL;
    xpath_nodeset_add(out, root);
    struct leptris_xpath_result* res =
        xpath_result_new(XPATH_RESULT_NODESET);
    if (!res) {
        xpath_nodeset_free(out);
        return NULL;
    }
    res->value.nodeset_value = out;
    return res;
}

/* ---- integer lexing helpers ---- */

static int fn40_lex_ll(const char* p, long long* out) {
    if (!p) return 0;
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    int neg = 0;
    if (*p == '+' || *p == '-') { neg = (*p == '-'); p++; }
    if (!isdigit((unsigned char)*p)) return 0;
    unsigned long long v = 0;
    while (isdigit((unsigned char)*p)) {
        unsigned d = (unsigned)(*p - '0');
        if (v > (0x7FFFFFFFFFFFFFFFull - d) / 10) return 0;
        v = v * 10 + d;
        p++;
    }
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    if (*p) return 0;
    if (neg) *out = -(long long)v;
    else if (v > 0x7FFFFFFFFFFFFFFFull) return 0;
    else *out = (long long)v;
    return 1;
}

/* Integer value of a raw item: strips typed marks, atomizes pointer
 * carriers, parses an xs:integer lexical. */
static int fn40_item_ll(const char* s, long long* out) {
    if (!s) return 0;
    if (s[0] == '\x03') {
        if (s[1] == 'P') {
            void* cn = xpath_carrier_node_of(s);
            if (!cn) return 0;
            char* t = get_node_text(cn);
            int ok = fn40_lex_ll(t, out);
            free(t);
            return ok;
        }
        if (s[1] == 'M' || s[1] == 'L' || fn40_is_fn_carrier(s)) return 0;
        if (s[1] == 'U' || s[1] == 'A') {
            if (s[1] == 'A') {
                const char* sep = strchr(s, '\x01');
                return fn40_lex_ll(sep ? sep + 1 : "", out);
            }
            return fn40_lex_ll(s + 2, out);
        }
        if (s[1] == 'E' && s[2] == 0) return 0;
        if (s[1] && s[2]) return fn40_lex_ll(s + 2, out);
        return 0;
    }
    return fn40_lex_ll(s, out);
}

/* ---- fn:parse-integer (F&O 4.0) ---- */

static int fn40_parse_radix(const char* s, int radix, long long* out) {
    if (!s) return 0;
    const char* p = s;
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    int neg = 0;
    if (*p == '+' || *p == '-') { neg = (*p == '-'); p++; }
    /* separators: XML whitespace and '_' runs allowed only between
     * digits */
    unsigned long long limit =
        neg ? 0x8000000000000000ull : 0x7FFFFFFFFFFFFFFFull;
    unsigned long long v = 0;
    int ndig = 0;
    for (;;) {
        if (isdigit((unsigned char)*p)) {
            int d = *p - '0';
            if (d >= radix) return 0;
            if (v > (limit - (unsigned long long)d) / (unsigned)radix)
                return 0;
            v = v * (unsigned)radix + (unsigned long long)d;
            ndig++;
            p++;
            continue;
        }
        if (isalpha((unsigned char)*p)) {
            int d = tolower((unsigned char)*p) - 'a' + 10;
            if (d < 10 || d >= radix) return 0;
            if (v > (limit - (unsigned long long)d) / (unsigned)radix)
                return 0;
            v = v * (unsigned)radix + (unsigned long long)d;
            ndig++;
            p++;
            continue;
        }
        if (*p == '_' || *p == ' ' || *p == '\t' || *p == '\n' ||
            *p == '\r') {
            if (!ndig) return 0;
            /* separator run must be followed by another digit */
            const char* q = p;
            while (*q == '_' || *q == ' ' || *q == '\t' || *q == '\n' ||
                   *q == '\r')
                q++;
            if (!*q) {
                /* trailing whitespace only (no trailing underscore) */
                for (const char* r = p; r < q; r++)
                    if (*r == '_') return 0;
                p = q;
                break;
            }
            if (!isalnum((unsigned char)*q)) return 0;
            p = q;
            continue;
        }
        break;
    }
    if (!ndig || *p) return 0;
    if (neg) *out = (long long)(0 - v);
    else *out = (long long)v;
    return 1;
}

static struct leptris_xpath_result* fn_parse_integer(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    char* str = NULL;
    int is_empty = 0;
    if (!fn40_single_string(ctx, args[0], &str, &is_empty, 0)) return NULL;
    long long radix = 10;
    if (n > 1) {
        size_t rc = 0;
        char** ri = collect_items_raw(ctx, &args[1], 1, 0, &rc);
        if (!ri) { free(str); return NULL; }
        if (rc >= 1) {
            if (!fn40_item_ll(ri[0], &radix)) {
                free_items(ri, rc);
                free(str);
                return fn40_err(ctx, "XPTY0004",
                                "parse-integer() radix must be an integer");
            }
        }
        free_items(ri, rc);
        if (radix < 2 || radix > 36) {
            free(str);
            return fn40_err(ctx, "FORG0001",
                            "parse-integer() radix out of range");
        }
    }
    if (is_empty) {
        free(str);
        return seq_new();
    }
    long long val = 0;
    if (!fn40_parse_radix(str, (int)radix, &val)) {
        free(str);
        return fn40_err(ctx, "FORG0001",
                        "parse-integer() invalid integer lexical");
    }
    free(str);
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_NUMBER);
    if (out) {
        out->value.number_value = (double)val;
        out->is_int = 1;
        out->int_value = val;
    }
    return out;
}

/* ---- fn:insert-separator (F&O 4.0) ---- */

static struct leptris_xpath_result* fn_insert_separator(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    size_t cnt = 0, scnt = 0;
    char** items = collect_items_raw(ctx, args, n, 0, &cnt);
    if (!items) return NULL;
    char** sep = collect_items_raw(ctx, args, n, 1, &scnt);
    if (!sep) { free_items(items, cnt); return NULL; }
    struct leptris_xpath_result* out = seq_new();
    if (out) {
        for (size_t k = 0; k < cnt; k++) {
            if (k) for (size_t j = 0; j < scnt; j++) fn40_push_raw(out, sep[j]);
            fn40_push_raw(out, items[k]);
        }
    }
    free_items(items, cnt);
    free_items(sep, scnt);
    return out;
}

/* ---- fn:replicate (F&O 4.0) ---- */

static struct leptris_xpath_result* fn_replicate(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    size_t cnt = 0, ccnt = 0;
    char** items = collect_items_raw(ctx, args, n, 0, &cnt);
    if (!items) return NULL;
    char** carg = collect_items_raw(ctx, args, n, 1, &ccnt);
    if (!carg) { free_items(items, cnt); return NULL; }
    long long count = 0;
    int ok = ccnt == 1 && fn40_item_ll(carg[0], &count);
    free_items(carg, ccnt);
    if (!ok || count < 0) {
        free_items(items, cnt);
        return fn40_err(ctx, "FORG0001",
                        "replicate() count must be a non-negative integer");
    }
    struct leptris_xpath_result* out = seq_new();
    if (out && cnt && count) {
        for (long long r = 0; r < count; r++)
            for (size_t k = 0; k < cnt; k++) fn40_push_raw(out, items[k]);
    }
    free_items(items, cnt);
    return out;
}

/* ---- fn:items-at (F&O 4.0) ---- */

static struct leptris_xpath_result* fn_items_at(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    size_t cnt = 0, pcnt = 0;
    char** items = collect_items_raw(ctx, args, n, 0, &cnt);
    if (!items) return NULL;
    char** pos = collect_items_raw(ctx, args, n, 1, &pcnt);
    if (!pos) { free_items(items, cnt); return NULL; }
    long long* idx = pcnt ? (long long*)malloc(pcnt * sizeof(long long))
                          : NULL;
    int ok = 1;
    if (pcnt && !idx) ok = 0;
    for (size_t k = 0; ok && k < pcnt; k++)
        if (!fn40_item_ll(pos[k], &idx[k])) ok = 0;
    free_items(pos, pcnt);
    if (!ok) {
        free(idx);
        free_items(items, cnt);
        return fn40_err(ctx, "XPTY0004",
                        "items-at() positions must be integers");
    }
    struct leptris_xpath_result* out = seq_new();
    if (out) {
        for (size_t k = 0; k < pcnt; k++) {
            long long p = idx[k];
            if (p >= 1 && (unsigned long long)p <= (unsigned long long)cnt)
                fn40_push_raw(out, items[(size_t)p - 1]);
        }
    }
    free(idx);
    free_items(items, cnt);
    return out;
}

/* ---- higher-order predicate plumbing ---- */

static int fn40_item_arity(const char* cc) {
    if (!cc) return -1;
    if (strncmp(cc, "\x03" "FR", 3) == 0) {
        const char* hash = strchr(cc + 3, '#');
        return hash ? atoi(hash + 1) : 0;
    }
    if (strncmp(cc, "\x03" "FN", 3) == 0) {
        const char* p = cc + 4;
        const char* pe = strchr(p, '\x02');
        if (!pe) return -1;
        if (pe == p) return 0;
        int ar = 1;
        for (const char* q = p; q < pe; q++)
            if (*q == '\x01') ar++;
        return ar;
    }
    return -1;
}

/* 1 = true, 0 = false, -1 = empty sequence, -2 = not a boolean */
static int fn40_bool_class(const struct leptris_xpath_result* r) {
    if (!r) return -2;
    if (r->type == XPATH_RESULT_BOOLEAN)
        return r->value.boolean_value ? 1 : 0;
    if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value) {
        XPathNodeSet* ns = r->value.nodeset_value;
        if (ns->count == 0) return -1;
        if (ns->count == 1) {
            void* nd = ns->nodes[0];
            if ((int)XPATH_NODE_TYPE(nd) == LEPTRIS_NODE_TEXT) {
                const char* c = ((XPathTextNode*)nd)->content;
                if (c && c[0] == '\x03' && c[1] == 'B')
                    return c[2] == 't' ? 1 : 0;
                if (c && c[0] == '\x03' && c[1] == 'E' && c[2] == 0)
                    return -1;
            }
        }
        return -2;
    }
    return -2;
}

/* ---- fn:take-while (F&O 4.0) ---- */

static struct leptris_xpath_result* fn_take_while(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    (void)n;
    size_t cnt = 0;
    char** items = collect_items_raw(ctx, args, n, 0, &cnt);
    if (!items) return NULL;
    char* cc = fn_item_content(ctx, args, 1);
    if (!cc) { free_items(items, cnt); return NULL; }
    int arity = fn40_item_arity(cc);
    if (arity < 0 || arity > 2) {
        free(cc);
        free_items(items, cnt);
        return fn40_err(ctx, "XPTY0004",
                        "take-while() predicate must take one or two arguments");
    }
    struct leptris_xpath_result* out = seq_new();
    if (out) {
        for (size_t k = 0; k < cnt; k++) {
            char posbuf[32];
            snprintf(posbuf, sizeof(posbuf), "\x03N%zu", k + 1);
            char* argv2[2];
            int pushed = 0;
            struct leptris_xpath_result* r = NULL;
            if (arity == 0) {
                r = xpath_call_function_item(ctx, cc, NULL, 0);
            } else if (arity == 1) {
                argv2[0] = items[k];
                r = xpath_call_function_item(ctx, cc, argv2, 1);
            } else {
                argv2[0] = items[k];
                argv2[1] = posbuf;
                r = xpath_call_function_item(ctx, cc, argv2, 2);
            }
            if (!r) {
                xpath_result_free(out);
                free(cc);
                free_items(items, cnt);
                return NULL;
            }
            int bc = fn40_bool_class(r);
            xpath_result_free(r);
            if (bc == -2) {
                xpath_result_free(out);
                free(cc);
                free_items(items, cnt);
                return fn40_err(ctx, "XPTY0004",
                                "take-while() predicate must return a boolean");
            }
            if (bc == 1) {
                fn40_push_raw(out, items[k]);
                pushed = 1;
            }
            if (!pushed) break;
        }
    }
    free(cc);
    free_items(items, cnt);
    return out;
}

/* ---- fn:drop-while (F&O 4.0) ---- */

static struct leptris_xpath_result* fn_drop_while(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    (void)n;
    size_t cnt = 0;
    char** items = collect_items_raw(ctx, args, n, 0, &cnt);
    if (!items) return NULL;
    char* cc = fn_item_content(ctx, args, 1);
    if (!cc) {
        free_items(items, cnt);
        return fn40_err(ctx, "XPTY0004",
                        "drop-while() requires a function item predicate");
    }
    int arity = fn40_item_arity(cc);
    if (arity < 0 || arity > 2) {
        free(cc);
        free_items(items, cnt);
        return fn40_err(ctx, "XPTY0004",
                        "drop-while() predicate must take one or two arguments");
    }
    struct leptris_xpath_result* out = seq_new();
    if (out) {
        int dropping = 1;
        for (size_t k = 0; k < cnt; k++) {
            if (!dropping) {
                fn40_push_raw(out, items[k]);
                continue;
            }
            char posbuf[32];
            snprintf(posbuf, sizeof(posbuf), "\x03N%zu", k + 1);
            char* argv2[2];
            struct leptris_xpath_result* r = NULL;
            if (arity == 0) {
                r = xpath_call_function_item(ctx, cc, NULL, 0);
            } else if (arity == 1) {
                argv2[0] = items[k];
                r = xpath_call_function_item(ctx, cc, argv2, 1);
            } else {
                argv2[0] = items[k];
                argv2[1] = posbuf;
                r = xpath_call_function_item(ctx, cc, argv2, 2);
            }
            if (!r) {
                xpath_result_free(out);
                free(cc);
                free_items(items, cnt);
                return NULL;
            }
            int bc = fn40_bool_class(r);
            xpath_result_free(r);
            if (bc == -2) {
                xpath_result_free(out);
                free(cc);
                free_items(items, cnt);
                return fn40_err(ctx, "XPTY0004",
                                "drop-while() predicate must return a boolean");
            }
            if (bc == 1) continue;   /* true: keep dropping */
            dropping = 0;            /* false or empty: keep from here on */
            fn40_push_raw(out, items[k]);
        }
    }
    free(cc);
    free_items(items, cnt);
    return out;
}

/* ---- fn:while-do / fn:do-until (F&O 4.0) ----
 *
 * Iterate a value through $action while ($while-do) or until
 * ($do-until) $predicate holds. The callbacks take one argument (the
 * current value as a sequence) or two (value, iteration position
 * starting at 1); the predicate result is boolean or empty (empty
 * stops), anything else is XPTY0004. */

static struct leptris_xpath_result* fn40_loop_call(XPathContext* ctx,
        const char* cc, int arity, const char* value, size_t pos) {
    char posbuf[32];
    snprintf(posbuf, sizeof(posbuf), "\x03N%zu", pos);
    char* argv[2];
    if (arity == 0) return xpath_call_function_item(ctx, cc, NULL, 0);
    argv[0] = (char*)value;
    if (arity == 1) return xpath_call_function_item(ctx, cc, argv, 1);
    argv[1] = posbuf;
    return xpath_call_function_item(ctx, cc, argv, 2);
}

static int fn40_loop_setup(XPathContext* ctx, XPathASTNode** args,
                           char** state_out, char** pred_out,
                           char** act_out, int* pred_arity, int* act_arity) {
    struct leptris_xpath_result* init = xpath_evaluate(ctx, args[0]);
    if (!init) return 0;
    char* state = fn_item_arg_string(init);
    xpath_result_free(init);
    char* pred = fn_item_content(ctx, args, 1);
    char* act = fn_item_content(ctx, args, 2);
    if (!state || !pred || !act) {
        free(state);
        free(pred);
        free(act);
        fn40_err(ctx, "XPTY0004", "loop requires function items");
        return 0;
    }
    int par = fn40_item_arity(pred);
    int aar = fn40_item_arity(act);
    if (par < 0 || par > 2 || aar < 0 || aar > 2) {
        free(state);
        free(pred);
        free(act);
        fn40_err(ctx, "XPTY0004",
                 "loop callbacks must take at most two arguments");
        return 0;
    }
    *state_out = state;
    *pred_out = pred;
    *act_out = act;
    *pred_arity = par;
    *act_arity = aar;
    return 1;
}

static struct leptris_xpath_result* fn_while_do(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    (void)n;
    char* state = NULL;
    char* pred = NULL;
    char* act = NULL;
    int par = 0, aar = 0;
    if (!fn40_loop_setup(ctx, args, &state, &pred, &act, &par, &aar))
        return NULL;
    size_t pos = 1;
    for (;;) {
        struct leptris_xpath_result* pr =
            fn40_loop_call(ctx, pred, par, state, pos);
        if (!pr) {
            free(state); free(pred); free(act);
            return NULL;
        }
        int bc = fn40_bool_class(pr);
        xpath_result_free(pr);
        if (bc == -2) {
            free(state); free(pred); free(act);
            return fn40_err(ctx, "XPTY0004",
                            "while-do() predicate must return a boolean");
        }
        if (bc != 1) break;
        struct leptris_xpath_result* ar =
            fn40_loop_call(ctx, act, aar, state, pos);
        if (!ar) {
            free(state); free(pred); free(act);
            return NULL;
        }
        char* ns = fn_item_arg_string(ar);
        xpath_result_free(ar);
        free(state);
        state = ns ? ns : leptris_strdup("");
        if (!state) {
            free(pred); free(act);
            return NULL;
        }
        pos++;
        if (pos > 1000000) {
            free(state); free(pred); free(act);
            return fn40_err(ctx, "XPDY0130",
                            "while-do(): iteration limit exceeded");
        }
    }
    struct leptris_xpath_result* out = fold_result_of(state);
    free(pred);
    free(act);
    return out;
}

static struct leptris_xpath_result* fn_do_until(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    (void)n;
    char* state = NULL;
    char* pred = NULL;
    char* act = NULL;
    int par = 0, aar = 0;
    if (!fn40_loop_setup(ctx, args, &state, &pred, &act, &par, &aar))
        return NULL;
    /* do-until takes (value, action, predicate): swap the setup's
     * while-do (predicate, action) assignment. */
    {
        char* tmp = pred;
        pred = act;
        act = tmp;
        int ti = par;
        par = aar;
        aar = ti;
    }
    size_t pos = 1;
    for (;;) {
        struct leptris_xpath_result* ar =
            fn40_loop_call(ctx, act, aar, state, pos);
        if (!ar) {
            free(state); free(pred); free(act);
            return NULL;
        }
        char* ns = fn_item_arg_string(ar);
        xpath_result_free(ar);
        free(state);
        state = ns ? ns : leptris_strdup("");
        if (!state) {
            free(pred); free(act);
            return NULL;
        }
        struct leptris_xpath_result* pr =
            fn40_loop_call(ctx, pred, par, state, pos);
        if (!pr) {
            free(state); free(pred); free(act);
            return NULL;
        }
        int bc = fn40_bool_class(pr);
        xpath_result_free(pr);
        if (bc == -2) {
            free(state); free(pred); free(act);
            return fn40_err(ctx, "XPTY0004",
                            "do-until() predicate must return a boolean");
        }
        if (bc == 1) break;
        pos++;
        if (pos > 1000000) {
            free(state); free(pred); free(act);
            return fn40_err(ctx, "XPDY0130",
                            "do-until(): iteration limit exceeded");
        }
    }
    struct leptris_xpath_result* out = fold_result_of(state);
    free(pred);
    free(act);
    return out;
}

/* ---- fn:void (F&O 4.0): discard the argument, return () ---- */

static struct leptris_xpath_result* fn_void(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    if (n == 1) {
        struct leptris_xpath_result* r = xpath_evaluate(ctx, args[0]);
        if (!r) return NULL;
        xpath_result_free(r);
    }
    return seq_new();
}

/* ---- fn:collation($options as map(*)) (F&O 4.0) ----
 * Build the UCA collation URI from an options map: known UCA
 * parameters become `key=value` pairs joined with ';'; the assembled
 * URI is validated by the collation module (unsupported option or
 * value is FOCH0002). */
static struct leptris_xpath_result* fn_collation(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    (void)n;
    struct leptris_xpath_result* rr = xpath_evaluate(ctx, args[0]);
    if (!rr) return NULL;
    const char* carrier = NULL;
    if (rr->type == XPATH_RESULT_NODESET && rr->value.nodeset_value &&
        rr->value.nodeset_value->count == 1) {
        void* nd = rr->value.nodeset_value->nodes[0];
        if (nd && (int)XPATH_NODE_TYPE(nd) == (int)LEPTRIS_NODE_TEXT) {
            const char* c = ((XPathTextNode*)nd)->content;
            if (c && strncmp(c, "\x03MAP", 4) == 0) carrier = c;
        }
    }
    if (!carrier) {
        xpath_result_free(rr);
        return fn40_err(ctx, "XPTY0004", "collation() requires a map");
    }
    MapEntries e = {0};
    map_entries_decode(&e, carrier + 4);
    xpath_result_free(rr);
    static const char* kBase = "http://www.w3.org/2013/collation/UCA";
    size_t cap = strlen(kBase) + 64;
    for (size_t i = 0; i < e.n; i++)
        cap += strlen(e.k[i] ? e.k[i] : "") + strlen(e.v[i] ? e.v[i] : "") + 4;
    char* uri = (char*)malloc(cap);
    if (!uri) {
        map_entries_free(&e);
        return NULL;
    }
    strcpy(uri, kBase);
    size_t len = strlen(uri);
    for (size_t i = 0; i < e.n; i++) {
        const char* k = e.k[i] ? e.k[i] : "";
        const char* v = e.v[i] ? e.v[i] : "";
        if (v[0] == '\x03' && v[1]) {
            if (v[1] == 'B')
                v = (v[2] == 't') ? "true" : "false";
            else if (v[2])
                v += 2;   /* strip another type mark */
        }
        if (strchr(k, '=') || strchr(k, ';') || strchr(k, '?') ||
            strchr(v, '=') || strchr(v, ';') || strchr(v, '&')) {
            free(uri);
            map_entries_free(&e);
            return fn40_err(ctx, "FOCH0002",
                            "collation() option contains a delimiter");
        }
        uri[len++] = i == 0 ? '?' : ';';
        size_t kl = strlen(k);
        memcpy(uri + len, k, kl);
        len += kl;
        uri[len++] = '=';
        size_t vl = strlen(v);
        memcpy(uri + len, v, vl);
        len += vl;
    }
    uri[len] = '\0';
    map_entries_free(&e);
    leptris_collation probe;
    if (len && leptris_collation_from_uri(uri, &probe) != 0) {
        free(uri);
        return fn40_err(ctx, "FOCH0002", "collation() unsupported options");
    }
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_STRING);
    if (!out) {
        free(uri);
        return NULL;
    }
    out->value.string_value = uri;
    return out;
}

/* ---- fn:index-where (F&O 4.0) ---- */

static struct leptris_xpath_result* fn_index_where(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    (void)n;
    size_t cnt = 0;
    char** items = collect_items_raw(ctx, args, n, 0, &cnt);
    if (!items) return NULL;
    char* cc = fn_item_content(ctx, args, 1);
    if (!cc) { free_items(items, cnt); return NULL; }
    int arity = fn40_item_arity(cc);
    if (arity < 0 || arity > 2) {
        free(cc);
        free_items(items, cnt);
        return fn40_err(ctx, "XPTY0004",
                        "index-where() predicate must take one or two arguments");
    }
    struct leptris_xpath_result* out = seq_new();
    if (out) {
        for (size_t k = 0; k < cnt; k++) {
            char posbuf[32];
            snprintf(posbuf, sizeof(posbuf), "\x03N%zu", k + 1);
            char* argv2[2];
            struct leptris_xpath_result* r = NULL;
            if (arity == 0) {
                r = xpath_call_function_item(ctx, cc, NULL, 0);
            } else if (arity == 1) {
                argv2[0] = items[k];
                r = xpath_call_function_item(ctx, cc, argv2, 1);
            } else {
                argv2[0] = items[k];
                argv2[1] = posbuf;
                r = xpath_call_function_item(ctx, cc, argv2, 2);
            }
            if (!r) {
                xpath_result_free(out);
                free(cc);
                free_items(items, cnt);
                return NULL;
            }
            int bc = fn40_bool_class(r);
            xpath_result_free(r);
            if (bc == -2) {
                xpath_result_free(out);
                free(cc);
                free_items(items, cnt);
                return fn40_err(ctx, "XPTY0004",
                                "index-where() predicate must return a boolean");
            }
            if (bc == 1) seq_push_num(out, (double)(k + 1));
        }
    }
    free(cc);
    free_items(items, cnt);
    return out;
}

/* ---- exact numeric same-value comparison (all-equal/all-different) ---- */

typedef struct {
    int special;   /* 1 NaN, 2 +INF, -2 -INF, -1 finite/zero */
    int sign;      /* 0 zero, 1 positive, -1 negative */
    char* digits;  /* significant digits, no leading/trailing zeros */
    size_t nd;
    long exp10;    /* value = digits * 10^exp10 */
} Fn40Num;

static void fn40_num_clear(Fn40Num* n) {
    free(n->digits);
    memset(n, 0, sizeof(*n));
}

static void fn40_num_normalize(Fn40Num* n) {
    size_t lead = 0;
    while (lead < n->nd && n->digits[lead] == '0') lead++;
    if (lead) {
        memmove(n->digits, n->digits + lead, n->nd - lead);
        n->nd -= lead;
    }
    while (n->nd > 0 && n->digits[n->nd - 1] == '0') {
        n->nd--;
        n->exp10++;
    }
    if (n->digits) n->digits[n->nd] = 0;
    if (n->nd == 0) { n->sign = 0; n->exp10 = 0; }
}

typedef struct {
    unsigned* d;   /* base 1e9 chunks, little-endian */
    size_t n, cap;
} Fn40Big;

static int fn40_big_mul(Fn40Big* b, unsigned m) {
    unsigned long long carry = 0;
    for (size_t i = 0; i < b->n; i++) {
        unsigned long long v = (unsigned long long)b->d[i] * m + carry;
        b->d[i] = (unsigned)(v % 1000000000ull);
        carry = v / 1000000000ull;
    }
    while (carry) {
        if (b->n == b->cap) {
            size_t cap = b->cap ? b->cap * 2 : 8;
            unsigned* g = (unsigned*)realloc(b->d, cap * sizeof(unsigned));
            if (!g) return 0;
            b->d = g;
            b->cap = cap;
        }
        b->d[b->n++] = (unsigned)(carry % 1000000000ull);
        carry /= 1000000000ull;
    }
    return 1;
}

static char* fn40_big_digits(const Fn40Big* b, size_t* out_n) {
    if (!b->n) {
        char* z = (char*)malloc(1);
        if (z) z[0] = 0;
        *out_n = 0;
        return z;
    }
    size_t cap = b->n * 9 + 1;
    char* s = (char*)malloc(cap);
    if (!s) return NULL;
    int w = snprintf(s, cap, "%u", b->d[b->n - 1]);
    for (size_t i = b->n - 1; i > 0; i--)
        w += snprintf(s + w, cap - (size_t)w, "%09u", b->d[i - 1]);
    *out_n = (size_t)w;
    return s;
}

static int fn40_num_from_double(Fn40Num* out, double d) {
    memset(out, 0, sizeof(*out));
    if (isnan(d)) { out->special = 1; return 1; }
    if (isinf(d)) { out->special = d > 0 ? 2 : -2; return 1; }
    if (d == 0) { out->special = -1; out->sign = 0; return 1; }
    out->special = -1;
    out->sign = d < 0 ? -1 : 1;
    d = fabs(d);
    int e2 = 0;
    double frac = frexp(d, &e2);
    unsigned long long m =
        (unsigned long long)(frac * 9007199254740992.0);
    int e = e2 - 53;
    Fn40Big big = {0};
    unsigned long long mm = m;
    while (mm) {
        if (big.n == big.cap) {
            size_t cap = big.cap ? big.cap * 2 : 8;
            unsigned* g =
                (unsigned*)realloc(big.d, cap * sizeof(unsigned));
            if (!g) { free(big.d); return 0; }
            big.d = g;
            big.cap = cap;
        }
        big.d[big.n++] = (unsigned)(mm % 1000000000ull);
        mm /= 1000000000ull;
    }
    if (e >= 0) {
        for (int i = 0; i < e; i++)
            if (!fn40_big_mul(&big, 2)) { free(big.d); return 0; }
        out->exp10 = 0;
    } else {
        int k = -e;
        for (int i = 0; i < k; i++)
            if (!fn40_big_mul(&big, 5)) { free(big.d); return 0; }
        out->exp10 = -k;
    }
    size_t nd = 0;
    char* digits = fn40_big_digits(&big, &nd);
    free(big.d);
    if (!digits) return 0;
    out->digits = digits;
    out->nd = nd;
    fn40_num_normalize(out);
    return 1;
}

/* kind: 'I' integer/decimal exact lexical, 'O' double, 'F' float */
static int fn40_num_from_lex(Fn40Num* out, const char* s, char kind) {
    memset(out, 0, sizeof(*out));
    if (!s) return 0;
    if (kind == 'O' || kind == 'F') {
        char* e = NULL;
        double d = strtod(s, &e);
        if (e == s || (e && *e)) return 0;
        if (kind == 'F') d = (double)(float)d;
        return fn40_num_from_double(out, d);
    }
    const char* p = s;
    int sign = 1;
    if (*p == '+' || *p == '-') { sign = (*p == '-') ? -1 : 1; p++; }
    Fn40Buf digits = {0};
    int any = 0, frac = 0, infrac = 0;
    for (; *p; p++) {
        if (*p == '.') {
            if (infrac) { free(digits.p); return 0; }
            infrac = 1;
            continue;
        }
        if (*p == 'e' || *p == 'E') {
            /* decimal lexical with exponent: treat tail exactly */
            int ex = 0, esign = 1;
            const char* q = p + 1;
            if (*q == '+' || *q == '-') { esign = *q == '-' ? -1 : 1; q++; }
            if (!isdigit((unsigned char)*q)) { free(digits.p); return 0; }
            while (isdigit((unsigned char)*q)) {
                ex = ex * 10 + (*q - '0');
                q++;
            }
            if (*q) { free(digits.p); return 0; }
            frac -= esign * ex;
            p = q - 1;
            break;
        }
        if (!isdigit((unsigned char)*p)) { free(digits.p); return 0; }
        any = 1;
        fn40_buf_put(&digits, p, 1);
        if (infrac) frac++;
    }
    if (!any || digits.oom) { free(digits.p); return 0; }
    out->special = -1;
    out->sign = sign;
    out->digits = digits.p ? digits.p : leptris_strdup("");
    out->nd = digits.len;
    out->exp10 = -frac;
    fn40_num_normalize(out);
    return 1;
}

/* Parse a marked numeric item (N/D/O/F) to its exact decimal value.
 * Returns 1 when the item is numeric. */
static int fn40_num_of_marked(const char* s, Fn40Num* out) {
    memset(out, 0, sizeof(*out));
    if (!s || s[0] != '\x03') return 0;
    char mk = s[1];
    if (mk == 'F' && (s[2] == 'R' || (s[2] == 'N' && s[3] == '\x02')))
        return 0;
    if (mk != 'N' && mk != 'D' && mk != 'O' && mk != 'F') return 0;
    const char* lex = s + 2;
    if (lex[0] == '\x02') lex++;
    if (mk == 'D') return fn40_num_from_lex(out, lex, 'I');
    if (mk == 'O') return fn40_num_from_lex(out, lex, 'O');
    if (mk == 'F') return fn40_num_from_lex(out, lex, 'F');
    /* 'N': integer lexical is exact; anything else is a double carrier */
    const char* q = lex;
    if (*q == '+' || *q == '-') q++;
    int isint = isdigit((unsigned char)*q) ? 1 : 0;
    for (; *q; q++)
        if (!isdigit((unsigned char)*q)) { isint = 0; break; }
    if (isint) return fn40_num_from_lex(out, lex, 'I');
    return fn40_num_from_lex(out, lex, 'O');
}

static int fn40_num_equal(const Fn40Num* a, const Fn40Num* b) {
    if (a->special != -1 || b->special != -1) {
        if (a->special == 1 && b->special == 1) return 1; /* NaN = NaN */
        return a->special == b->special && a->special != -1 &&
               a->special != 1;
    }
    if (a->sign == 0 || b->sign == 0) return a->sign == b->sign;
    if (a->sign != b->sign) return 0;
    if (a->exp10 != b->exp10) return 0;
    return a->nd == b->nd &&
           (a->nd == 0 || memcmp(a->digits, b->digits, a->nd) == 0);
}

/* Numeric map-key same-key comparison across xs:integer/decimal/
 * double/float (#2612 slice 30): exact decimal value-space equality
 * with NaN equal to NaN. Reuses the exact Fn40Num model so
 * xs:decimal("1.0000000000100000000001") differs from the double
 * 1.00000000001 while 3, 3.0e0 and xs:float("3.0") coincide. */
static int map_num_keys_equal(const char* ma, const char* pa, size_t pla,
                              const char* mb, const char* pb, size_t plb) {
    char* ka = (char*)malloc(pla + 3);
    char* kb = (char*)malloc(plb + 3);
    int eq = 0;
    if (ka && kb) {
        ka[0] = '\x03';
        ka[1] = *ma;
        if (pla) memcpy(ka + 2, pa, pla);
        ka[2 + pla] = '\0';
        kb[0] = '\x03';
        kb[1] = *mb;
        if (plb) memcpy(kb + 2, pb, plb);
        kb[2 + plb] = '\0';
        Fn40Num na, nb;
        int oa = fn40_num_of_marked(ka, &na);
        int ob = fn40_num_of_marked(kb, &nb);
        if (oa && ob) eq = fn40_num_equal(&na, &nb);
        if (oa) fn40_num_clear(&na);
        if (ob) fn40_num_clear(&nb);
    }
    free(ka);
    free(kb);
    return eq;
}

/* Atomized string of a non-numeric raw item. */
static char* fn40_atom_string(const char* s) {
    if (!s) return leptris_strdup("");
    if (s[0] == '\x03') {
        char mk = s[1];
        if (mk == 'P') {
            void* cn = xpath_carrier_node_of(s);
            return cn ? get_node_text(cn) : leptris_strdup("");
        }
        if (mk == 'A') {
            const char* sep = strchr(s, '\x01');
            return leptris_strdup(sep ? sep + 1 : "");
        }
        if (mk == 'B') return leptris_strdup(s[2] == 't' ? "true" : "false");
        if (mk == 'E' && s[2] == 0) return leptris_strdup("");
        if (mk == 'M' || mk == 'L' || fn40_is_fn_carrier(s))
            return leptris_strdup(s);
        if (s[2]) return leptris_strdup(s + 2);
        return leptris_strdup("");
    }
    return leptris_strdup(s);
}

static int fn40_str_eq(const char* a, const char* b, int coll) {
    if (coll == 1) {
        while (*a && *b) {
            int ca = (unsigned char)*a, cb = (unsigned char)*b;
            if (ca >= 'A' && ca <= 'Z') ca += 32;
            if (cb >= 'A' && cb <= 'Z') cb += 32;
            if (ca != cb) return 0;
            a++;
            b++;
        }
        return *a == *b;
    }
    return strcmp(a, b) == 0;
}

static int fn40_items_equal(const char* a, const char* b, int coll) {
    /* Map / array items compare structurally (map entry order is
     * insignificant — maps keep insertion order since #2612 slice 30). */
    if (a && b && a[0] == '\x03' && b[0] == '\x03' && a[1] == b[1] &&
        (a[1] == 'M' || a[1] == 'L')) {
        if (xpath_carrier_deep_equal(a, b)) return 1;
        if (a[1] == 'M' || a[1] == 'L') return 0;
    }
    Fn40Num na, nb;
    int qa = fn40_num_of_marked(a, &na);
    int qb = fn40_num_of_marked(b, &nb);
    int eq = 0;
    if (qa && qb) eq = fn40_num_equal(&na, &nb);
    else if (qa || qb) eq = 0;
    else {
        char* sa = fn40_atom_string(a);
        char* sb = fn40_atom_string(b);
        eq = sa && sb && fn40_str_eq(sa, sb, coll);
        free(sa);
        free(sb);
    }
    fn40_num_clear(&na);
    fn40_num_clear(&nb);
    return eq;
}

/* Default collation mode from the static context (#2612): the XQuery
 * `declare default collation` prolog URI when present, else the
 * Unicode codepoint collation. Mode 0 = codepoint, 1 = html ascii
 * case-insensitive. */
static int fn40_default_coll_mode(const char* default_uri) {
    if (default_uri &&
        strcmp(default_uri, "http://www.w3.org/2005/xpath-functions/"
                            "collation/html-ascii-case-insensitive") == 0)
        return 1;
    return 0;
}

/* Collation argument (all-equal/all-different/highest/lowest):
 * absent or () = the static default collation; the two standard
 * URIs; anything else is FOCH0002. */
static int fn40_collation_arg(XPathContext* ctx, XPathASTNode** args,
                              size_t i, int* mode) {
    struct leptris_xpath_result* r = xpath_evaluate(ctx, args[i]);
    if (!r) return 0;
    int ok = 1;
    if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value &&
        r->value.nodeset_value->count == 0) {
        *mode = fn40_default_coll_mode(ctx->xquery_default_collation);
    } else {
        char* s = NULL;
        if (r->type == XPATH_RESULT_STRING) {
            s = leptris_strdup(r->value.string_value
                                   ? r->value.string_value : "");
        } else if (r->type == XPATH_RESULT_NODESET &&
                   r->value.nodeset_value &&
                   r->value.nodeset_value->count == 1) {
            s = get_node_text(r->value.nodeset_value->nodes[0]);
        } else {
            ok = 0;
        }
        if (ok) {
            if (!s || strcmp(s, "http://www.w3.org/2005/xpath-functions/"
                                "collation/codepoint") == 0) {
                *mode = 0;
            } else if (strcmp(s, "http://www.w3.org/2005/xpath-functions/"
                                 "collation/html-ascii-case-insensitive") == 0) {
                *mode = 1;
            } else {
                fn40_err(ctx, "FOCH0002", "unsupported collation");
                ok = 0;
            }
        }
        free(s);
    }
    xpath_result_free(r);
    return ok;
}

/* Flatten dense arrays into a flat raw-item list (F&O 4.0 array
 * flattening for atomic-sequence parameters). */
static int fn40_flatten_push(const char* s, char*** out, size_t* n,
                             size_t* cap) {
    char** mem = NULL;
    size_t mn = 0;
    if (s && xpath_carrier_is_array(s) &&
        xpath_array_members_of(s, &mem, &mn)) {
        int ok = 1;
        for (size_t k = 0; ok && k < mn; k++)
            ok = fn40_flatten_push(mem[k], out, n, cap);
        free_items(mem, mn);
        return ok;
    }
    if (*n == *cap) {
        size_t c = *cap ? *cap * 2 : 8;
        char** g = (char**)realloc(*out, c * sizeof(char*));
        if (!g) return 0;
        *out = g;
        *cap = c;
    }
    (*out)[(*n)++] = leptris_strdup(s ? s : "");
    return 1;
}

static struct leptris_xpath_result* fn_all_equal(XPathContext* ctx,
        XPathASTNode** args, size_t n, int different) {
    size_t cnt = 0;
    char** raw = collect_items_raw(ctx, args, n, 0, &cnt);
    if (!raw) return NULL;
    int coll = fn40_default_coll_mode(ctx->xquery_default_collation);
    if (n > 1 && !fn40_collation_arg(ctx, args, 1, &coll)) {
        free_items(raw, cnt);
        return NULL;
    }
    char** flat = NULL;
    size_t fn = 0, fcap = 0;
    int ok = 1;
    for (size_t k = 0; ok && k < cnt; k++)
        ok = fn40_flatten_push(raw[k], &flat, &fn, &fcap);
    free_items(raw, cnt);
    if (!ok) { free_items(flat, fn); return NULL; }
    int res = 1;
    if (different) {
        for (size_t i = 0; res && i < fn; i++)
            for (size_t j = 0; res && j < i; j++)
                if (fn40_items_equal(flat[i], flat[j], coll)) res = 0;
    } else {
        for (size_t i = 1; res && i < fn; i++)
            if (!fn40_items_equal(flat[0], flat[i], coll)) res = 0;
    }
    free_items(flat, fn);
    struct leptris_xpath_result* out =
        xpath_result_new(XPATH_RESULT_BOOLEAN);
    if (out) out->value.boolean_value = res;
    return out;
}

static struct leptris_xpath_result* fn_all_equal_fn(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    return fn_all_equal(ctx, args, n, 0);
}

static struct leptris_xpath_result* fn_all_different_fn(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    return fn_all_equal(ctx, args, n, 1);
}

/* ---- fn:duplicate-values (F&O 4.0) ----
 * The distinct items of $values that occur more than once (deep-equal
 * comparison: numeric promotion, NaN = NaN, strings under the optional
 * collation argument; each duplicated value is returned once, in
 * first-occurrence order). */
typedef struct {
    char* key;
    size_t idx;
} DvEntry;

static int dv_entry_cmp(const void* a, const void* b) {
    const DvEntry* x = (const DvEntry*)a;
    const DvEntry* y = (const DvEntry*)b;
    int c = strcmp(x->key, y->key);
    if (c) return c;
    return x->idx < y->idx ? -1 : (x->idx > y->idx ? 1 : 0);
}

static int dv_cand_cmp(const void* a, const void* b) {
    size_t x = *(const size_t*)a;
    size_t y = *(const size_t*)b;
    return x < y ? -1 : (x > y ? 1 : 0);
}

/* Canonical equality-bucket key: the exact numeric value from the
 * Fn40Num decimal normal form (so 1 and 1.0e0 share a bucket), else
 * the atomized string (ASCII-folded under the case-insensitive
 * collation). */
static char* fn40_dv_key(const char* item, int coll) {
    Fn40Num n;
    if (fn40_num_of_marked(item, &n)) {
        char* k = NULL;
        if (n.special == 1) k = leptris_strdup("N:nan");
        else if (n.special == 2) k = leptris_strdup("N:inf");
        else if (n.special == -2) k = leptris_strdup("N:-inf");
        else if (n.sign == 0) k = leptris_strdup("N:0");
        else {
            size_t need = n.nd + 48;
            k = (char*)malloc(need);
            if (k)
                snprintf(k, need, "N:%c%.*se%ld",
                         n.sign < 0 ? '-' : '+', (int)n.nd,
                         n.digits ? n.digits : "", n.exp10);
        }
        fn40_num_clear(&n);
        return k;
    }
    char* s = fn40_atom_string(item);
    if (!s) return NULL;
    size_t sl = strlen(s);
    char* k = (char*)malloc(sl + 3);
    if (k) {
        memcpy(k, "S:", 2);
        for (size_t i = 0; i < sl; i++) {
            char c = s[i];
            if (coll == 1 && c >= 'A' && c <= 'Z') c = (char)(c + 32);
            k[2 + i] = c;
        }
        k[2 + sl] = 0;
    }
    free(s);
    return k;
}

static struct leptris_xpath_result* fn_duplicate_values(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    size_t cnt = 0;
    char** items = collect_items_raw(ctx, args, n, 0, &cnt);
    if (!items) return NULL;
    int coll = fn40_default_coll_mode(ctx->xquery_default_collation);
    if (n > 1 && !fn40_collation_arg(ctx, args, 1, &coll)) {
        free_items(items, cnt);
        return NULL;
    }
    for (size_t i = 0; i < cnt; i++)
        if (fn40_is_fn_carrier(items[i])) {
            free_items(items, cnt);
            return fn40_err(ctx, "FOTY0013",
                            "function item cannot be atomized");
        }
    struct leptris_xpath_result* out = seq_new();
    if (!out) { free_items(items, cnt); return NULL; }
    if (cnt <= 256) {
        for (size_t i = 0; i < cnt; i++) {
            int dup = 0;
            for (size_t j = 0; j < cnt && !dup; j++)
                if (i != j && fn40_items_equal(items[i], items[j], coll))
                    dup = 1;
            if (!dup) continue;
            int seen = 0;
            for (size_t k = 0; k < i && !seen; k++)
                if (fn40_items_equal(items[i], items[k], coll)) seen = 1;
            if (!seen) fn40_push_raw(out, items[i]);
        }
        free_items(items, cnt);
        return out;
    }
    /* Large sequence: bucket by exact canonical key (1 to 50000 stays
     * O(n log n); (1 to 50000) ! 1 collapses to one representative),
     * then confirm equality classes inside each bucket. */
    DvEntry* ent = (DvEntry*)malloc(cnt * sizeof(DvEntry));
    size_t* cands = NULL;
    size_t ncand = 0, ccap = 0;
    int oom = !ent;
    for (size_t i = 0; !oom && i < cnt; i++) {
        ent[i].key = fn40_dv_key(items[i], coll);
        ent[i].idx = i;
        if (!ent[i].key) oom = 1;
    }
    if (!oom) qsort(ent, cnt, sizeof(DvEntry), dv_entry_cmp);
    size_t g = 0;
    while (!oom && g < cnt) {
        size_t ge = g + 1;
        while (ge < cnt && strcmp(ent[ge].key, ent[g].key) == 0) ge++;
        size_t span = ge - g;
        size_t* reps = (size_t*)malloc(span * sizeof(size_t));
        int* counted = (int*)calloc(span, sizeof(int));
        if (!reps || !counted) { free(reps); free(counted); oom = 1; break; }
        size_t nreps = 0;
        for (size_t k = g; k < ge; k++) {
            size_t idx = ent[k].idx;
            size_t r = 0;
            for (; r < nreps; r++)
                if (fn40_items_equal(items[reps[r]], items[idx], coll))
                    break;
            if (r < nreps) {
                if (counted[r] == 1) {
                    if (ncand == ccap) {
                        size_t nc = ccap ? ccap * 2 : 16;
                        size_t* gn = (size_t*)realloc(cands,
                                                      nc * sizeof(size_t));
                        if (!gn) { oom = 1; break; }
                        cands = gn;
                        ccap = nc;
                    }
                    cands[ncand++] = reps[r];
                }
                counted[r]++;
            } else {
                reps[nreps] = idx;
                counted[nreps] = 1;
                nreps++;
            }
        }
        free(reps);
        free(counted);
        g = ge;
    }
    if (!oom && ncand) {
        /* Output in first-occurrence order of the test sequence. */
        qsort(cands, ncand, sizeof(size_t), dv_cand_cmp);
        for (size_t k = 0; k < ncand; k++)
            fn40_push_raw(out, items[cands[k]]);
    }
    if (ent) for (size_t i = 0; i < cnt; i++) free(ent[i].key);
    free(ent);
    free(cands);
    free_items(items, cnt);
    if (oom) { xpath_result_free(out); return NULL; }
    return out;
}

/* ---- fn:char (F&O 4.0) ----
 * char($value): an xs:integer code point -> its character; an
 * xs:string HTML5 named character reference (name without the
 * leading & and trailing ;, case-sensitive) -> the replacement
 * characters. Invalid code points (0, surrogates, > #x10FFFF) and
 * unknown names raise FOCH0001; an empty/multi-item argument raises
 * XPTY0004. */
typedef struct {
    const char* name;
    const char* chars;
} Fn40Entity;

#include "fn40_html_entities.inc"

static int fn40_entity_cmp(const void* key, const void* ent) {
    return strcmp((const char*)key, ((const Fn40Entity*)ent)->name);
}

static struct leptris_xpath_result* fn_char(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    (void)n;
    size_t cnt = 0;
    char** items = collect_items_raw(ctx, args, n, 0, &cnt);
    if (!items) return NULL;
    if (cnt != 1) {
        free_items(items, cnt);
        return fn40_err(ctx, "XPTY0004",
                        "char() requires a single string or integer value");
    }
    const char* it = items[0];
    Fn40Num num;
    if (fn40_num_of_marked(it, &num)) {
        double v = NAN;
        if (num.special == -1) {
            if (num.sign == 0) {
                v = 0.0;
            } else {
                const char* lex = it + 2;
                if (lex[0] == '\x02') lex++;
                v = strtod(lex, NULL);
            }
        }
        fn40_num_clear(&num);
        int valid = isfinite(v) && v >= 1.0 && v <= 1114111.0 &&
                    v == (double)(long long)v &&
                    !(v >= 55296.0 && v <= 57343.0);
        free_items(items, cnt);
        if (!valid)
            return fn40_err(ctx, "FOCH0001",
                            "invalid code point for char()");
        Fn40Buf b = {0};
        fn40_buf_put_cp(&b, (unsigned)(long long)v);
        if (b.oom) { free(b.p); return NULL; }
        struct leptris_xpath_result* out =
            xpath_result_new(XPATH_RESULT_STRING);
        if (out) out->value.string_value = b.p ? b.p : leptris_strdup("");
        else free(b.p);
        return out;
    }
    char* name = fn40_atom_string(it);
    free_items(items, cnt);
    if (!name) return NULL;
    /* F&O 4.0 fn:char backslash escapes (PR2622/PR546): the two-byte
     * sequences \n \r \t \b \f denote the control character itself
     * (U+000A, U+000D, U+0009, U+0008, U+000C). Every other
     * backslash spelling falls through to the HTML5 entity-name
     * lookup, so "\\" and a lone "\" raise FOCH0001 (no such
     * character name). */
    if (name[0] == '\\' && name[1] && name[2] == '\0') {
        char esc = 0;
        switch (name[1]) {
        case 'n': esc = '\n'; break;
        case 'r': esc = '\r'; break;
        case 't': esc = '\t'; break;
        case 'b': esc = '\b'; break;
        case 'f': esc = '\f'; break;
        default: break;
        }
        if (esc) {
            char s[2] = { esc, 0 };
            free(name);
            struct leptris_xpath_result* out =
                xpath_result_new(XPATH_RESULT_STRING);
            if (out) out->value.string_value = leptris_strdup(s);
            return out;
        }
    }
    const Fn40Entity* ent = (const Fn40Entity*)bsearch(
        name, fn40_html_entities,
        sizeof(fn40_html_entities) / sizeof(fn40_html_entities[0]),
        sizeof(fn40_html_entities[0]), fn40_entity_cmp);
    if (!ent) {
        free(name);
        return fn40_err(ctx, "FOCH0001",
                        "unknown HTML character reference name in char()");
    }
    struct leptris_xpath_result* out =
        xpath_result_new(XPATH_RESULT_STRING);
    if (out) out->value.string_value = leptris_strdup(ent->chars);
    free(name);
    return out;
}

/* ---- subsequence family (F&O 4.0): contains-subsequence /
 * starts-with-subsequence / ends-with-subsequence ----
 * Anchored (starts/ends) or unanchored (contains) subsequence match
 * over two sequences. Each aligned pair is compared with fn:deep-equal
 * semantics when the optional comparator is absent or the empty
 * sequence, or by invoking the 2-argument comparator function item
 * (its result must be xs:boolean, else XPTY0004; a comparator error
 * propagates). */

/* Days since 1970-01-01 for a proleptic Gregorian date. */
static long fn40_days_from_civil(int y, unsigned m, unsigned d) {
    y -= m <= 2;
    int era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy =
        (153u * (unsigned)((int)m + ((int)m > 2 ? -3 : 9)) + 2u) / 5u + d - 1u;
    unsigned doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    return (long)era * 146097L + (long)doe - 719468L;
}

/* xs:dateTime lexical -> UTC seconds. 0 when the string is not a
 * dateTime lexical (the plain item compare is the only route then). */
static int fn40_datetime_utc(const char* s, double* out) {
    if (!s || !s[0]) return 0;
    const char* p = s;
    int neg = 0;
    if (*p == '-') { neg = 1; p++; }
    int Y = 0, M = 0, D = 0, h = 0, mi = 0, si = 0, used = 0;
    if (sscanf(p, "%d-%d-%dT%d:%d:%d%n", &Y, &M, &D, &h, &mi, &si, &used) != 6)
        return 0;
    if (Y < 0 || M < 1 || M > 12 || D < 1 || D > 31 || h < 0 || h > 24 ||
        mi < 0 || mi > 59 || si < 0 || si > 60)
        return 0;
    if (h == 24 && (mi || si)) return 0;
    if (neg) Y = -Y;
    const char* q = p + used;
    double frac = 0.0;
    if (*q == '.') {
        q++;
        if (!isdigit((unsigned char)*q)) return 0;
        double scale = 0.1;
        while (isdigit((unsigned char)*q)) {
            frac += (*q - '0') * scale;
            scale *= 0.1;
            q++;
        }
    }
    long tz = 0;
    if (*q == 'Z') {
        q++;
    } else if (*q == '+' || *q == '-') {
        int tzh = 0, tzm = 0;
        int sgn = *q == '+' ? 1 : -1;
        q++;
        if (sscanf(q, "%2d:%2d", &tzh, &tzm) != 2) return 0;
        if (tzh < 0 || tzh > 14 || tzm < 0 || tzm > 59) return 0;
        tz = (long)sgn * (long)(tzh * 3600 + tzm * 60);
        q += 5;
    }
    if (*q) return 0;
    long days = fn40_days_from_civil(Y, (unsigned)M, (unsigned)D);
    *out = (double)(days * 86400L + (long)h * 3600L + (long)mi * 60L + si) +
           frac - (double)tz;
    return 1;
}

static int fn40_datetime_equal(const char* a, const char* b) {
    double da = 0, db = 0;
    if (!fn40_datetime_utc(a, &da) || !fn40_datetime_utc(b, &db)) return 0;
    double diff = da - db;
    if (diff < 0) diff = -diff;
    return diff < 1e-6;
}

/* One aligned pair: comparator present -> call it and require a
 * boolean; absent -> deep-equal (exact numeric compare, NaN = NaN,
 * dateTime instants across timezones). */
static int fn40_subseq_pair_eq(XPathContext* ctx, const char* cc,
                               const char* a, const char* b, int coll,
                               int* failed) {
    if (!cc) {
        if (fn40_items_equal(a, b, coll)) return 1;
        /* Typed xs:dateTime carriers compare by timezone-normalized
         * instant (the marker lives on the raw sequence member). */
        char* sa = fn40_atom_string(a);
        char* sb = fn40_atom_string(b);
        int eq = sa && sb && fn40_datetime_equal(sa, sb);
        free(sa);
        free(sb);
        return eq;
    }
    char* argv[2];
    argv[0] = (char*)a;
    argv[1] = (char*)b;
    struct leptris_xpath_result* r =
        xpath_call_function_item(ctx, cc, argv, 2);
    if (!r) { *failed = 1; return 0; }
    int bc = fn40_bool_class(r);
    xpath_result_free(r);
    if (bc == -2 || bc == -1) {
        fn40_err(ctx, "XPTY0004",
                 "subsequence comparator must return xs:boolean");
        *failed = 1;
        return 0;
    }
    return bc == 1;
}

static int fn40_subseq_equal_at(XPathContext* ctx, const char* cc,
                                char** a, char** b, size_t off, size_t m,
                                int coll, int* failed) {
    for (size_t k = 0; k < m; k++) {
        if (!fn40_subseq_pair_eq(ctx, cc, a[off + k], b[k], coll, failed))
            return 0;
        if (*failed) return 0;
    }
    return 1;
}

/* Optional comparator argument: absent, empty sequence (default
 * deep-equal), or a single 2-argument function item (else XPTY0004). */
static int fn40_subseq_comparator(XPathContext* ctx, XPathASTNode** args,
                                  size_t i, char** cc_out) {
    *cc_out = NULL;
    struct leptris_xpath_result* r = xpath_evaluate(ctx, args[i]);
    if (!r) return 0;
    if (r->type != XPATH_RESULT_NODESET || !r->value.nodeset_value ||
        r->value.nodeset_value->count > 1) {
        xpath_result_free(r);
        fn40_err(ctx, "XPTY0004",
                 "subsequence comparator must be a function item");
        return 0;
    }
    if (r->value.nodeset_value->count == 1) {
        char* cc = get_node_text(r->value.nodeset_value->nodes[0]);
        int arity = fn40_item_arity(cc);
        if (arity != 2) {
            free(cc);
            xpath_result_free(r);
            fn40_err(ctx, "XPTY0004",
                     "subsequence comparator must take two arguments");
            return 0;
        }
        *cc_out = cc;
    }
    xpath_result_free(r);
    return 1;
}

/* mode: 0 = contains-subsequence, 1 = starts-with-subsequence,
 * 2 = ends-with-subsequence. */
static struct leptris_xpath_result* fn40_subseq(XPathContext* ctx,
        XPathASTNode** args, size_t n, int mode) {
    size_t na = 0, nb = 0;
    char** a = collect_items_raw(ctx, args, n, 0, &na);
    if (!a) return NULL;
    char** b = collect_items_raw(ctx, args, n, 1, &nb);
    if (!b) { free_items(a, na); return NULL; }
    char* cc = NULL;
    int ok = 1;
    if (n > 2) ok = fn40_subseq_comparator(ctx, args, 2, &cc);
    int coll = fn40_default_coll_mode(ctx->xquery_default_collation);
    int res = 0, failed = 0;
    if (ok) {
        if (nb == 0) {
            res = 1;
        } else if (na < nb) {
            res = 0;
        } else if (mode == 1) {
            res = fn40_subseq_equal_at(ctx, cc, a, b, 0, nb, coll, &failed);
        } else if (mode == 2) {
            res = fn40_subseq_equal_at(ctx, cc, a, b, na - nb, nb, coll,
                                       &failed);
        } else {
            for (size_t off = 0; off + nb <= na; off++) {
                if (fn40_subseq_equal_at(ctx, cc, a, b, off, nb, coll,
                                         &failed)) {
                    res = 1;
                    break;
                }
                if (failed) break;
            }
        }
    }
    free(cc);
    free_items(a, na);
    free_items(b, nb);
    if (!ok || failed) return NULL;
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_BOOLEAN);
    if (out) out->value.boolean_value = res;
    return out;
}

static struct leptris_xpath_result* fn_contains_subsequence(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    return fn40_subseq(ctx, args, n, 0);
}

static struct leptris_xpath_result* fn_starts_with_subsequence(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    return fn40_subseq(ctx, args, n, 1);
}

static struct leptris_xpath_result* fn_ends_with_subsequence(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    return fn40_subseq(ctx, args, n, 2);
}

/* ---- fn:highest / fn:lowest (F&O 4.0) ----
 * Return every item whose key equals the maximum (highest) or minimum
 * (lowest) key, in input order. The optional $key function item (one
 * argument) computes each key; the optional $collation selects the
 * string comparison (codepoint / html-ascii-case-insensitive).
 * Numeric keys compare by exact value, untypedAtomic keys are cast to
 * double (invalid -> FORG0001), mixed numeric/string keys raise
 * XPTY0004; function items raise FOTY0013. */

static int fn40_str_order(const char* a, const char* b, int coll) {
    if (coll == 1) {
        for (;; a++, b++) {
            unsigned char ca = (unsigned char)*a, cb = (unsigned char)*b;
            if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca + 32);
            if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb + 32);
            if (ca != cb) return ca < cb ? -1 : 1;
            if (!ca) return 0;
        }
    }
    int c = strcmp(a ? a : "", b ? b : "");
    return c < 0 ? -1 : (c > 0 ? 1 : 0);
}

static int fn40_num_order(const Fn40Num* a, const Fn40Num* b) {
    if (a->special != -1 || b->special != -1) {
        if (a->special == 1 || b->special == 1) {
            if (a->special == 1 && b->special == 1) return 0;
            return a->special == 1 ? -1 : 1; /* NaN orders lowest */
        }
        if (a->special == b->special) return 0;
        if (a->special == -1) return b->special > 0 ? -1 : 1;
        if (b->special == -1) return a->special > 0 ? 1 : -1;
        return a->special < b->special ? -1 : 1;
    }
    if (a->sign == 0 || b->sign == 0) {
        if (a->sign == 0 && b->sign == 0) return 0;
        return a->sign == 0 ? (b->sign > 0 ? -1 : 1)
                            : (a->sign > 0 ? 1 : -1);
    }
    /* Both non-zero: opposite signs order by sign, ignoring magnitude
     * (the magnitude compare below then flips only when BOTH are
     * negative — a negative a versus a positive b is always smaller,
     * however large its magnitude). */
    if (a->sign != b->sign) return a->sign < b->sign ? -1 : 1;
    int c = 0;
    long oa = a->exp10 + (long)a->nd;
    long ob = b->exp10 + (long)b->nd;
    if (oa != ob) {
        c = oa < ob ? -1 : 1;
    } else {
        size_t m = a->nd < b->nd ? a->nd : b->nd;
        int r = m ? memcmp(a->digits, b->digits, m) : 0;
        if (r) c = r < 0 ? -1 : 1;
        else if (a->nd != b->nd) c = a->nd < b->nd ? -1 : 1;
    }
    return a->sign < 0 ? -c : c;
}

/* Exact XPath 4.0 numeric comparison across decimal/integer ('D') and
 * double ('O') / float ('F') operands: the floating operand is
 * converted to a decimal without loss of precision (§3.4 coercion
 * rules / §4.11.1 value comparisons). Exported for the evaluator's
 * numeric comparison path (declared in evaluator_internal.h).
 * Returns -2 when either operand is NaN (unordered), else -1/0/1. */
int xpath_num40_cmp(double a, const char* alex, char akind,
                    double b, const char* blex, char bkind) {
    Fn40Num na, nb;
    memset(&na, 0, sizeof na);
    memset(&nb, 0, sizeof nb);
    int oa, ob;
    if (akind == 'D' && alex) oa = fn40_num_from_lex(&na, alex, 'I');
    else if (akind == 'F') oa = fn40_num_from_double(&na, (double)(float)a);
    else oa = fn40_num_from_double(&na, a);
    if (bkind == 'D' && blex) ob = fn40_num_from_lex(&nb, blex, 'I');
    else if (bkind == 'F') ob = fn40_num_from_double(&nb, (double)(float)b);
    else ob = fn40_num_from_double(&nb, b);
    int r;
    if (!oa || !ob || na.special == 1 || nb.special == 1) r = -2;
    else r = fn40_num_order(&na, &nb);
    fn40_num_clear(&na);
    fn40_num_clear(&nb);
    return r;
}

/* Compare two key items; *errcode names the error code on failure. */
static int fn40_key_order(const char* ka, const char* kb, int coll,
                          const char** errcode) {
    *errcode = NULL;
    char ma = (ka && ka[0] == '\x03') ? ka[1] : 0;
    char mb = (kb && kb[0] == '\x03') ? kb[1] : 0;
    /* Untyped keys: xs:untypedAtomic values ('U') and atomized nodes
     * ('P' pointer carriers — node atomization yields xs:untypedAtomic)
     * cast to xs:double; an invalid cast raises FORG0001. */
    if (ma == 'U' || mb == 'U' || ma == 'P' || mb == 'P') {
        char* sa = fn40_atom_string(ka);
        char* sb = fn40_atom_string(kb);
        char* ea = NULL;
        char* eb = NULL;
        double da = (sa && sa[0]) ? strtod(sa, &ea) : 0.0;
        double db = (sb && sb[0]) ? strtod(sb, &eb) : 0.0;
        int va = sa && sa[0] && ea && *ea == 0;
        int vb = sb && sb[0] && eb && *eb == 0;
        int res = 0;
        if (!va || !vb) {
            *errcode = "FORG0001";
        } else if (isnan(da) || isnan(db)) {
            res = (isnan(da) && isnan(db)) ? 0 : (isnan(da) ? -1 : 1);
        } else {
            res = da < db ? -1 : (da > db ? 1 : 0);
        }
        free(sa);
        free(sb);
        return res;
    }
    Fn40Num na, nb;
    int qa = fn40_num_of_marked(ka, &na);
    int qb = fn40_num_of_marked(kb, &nb);
    int res = 0;
    if (qa && qb) {
        res = fn40_num_order(&na, &nb);
    } else if (qa || qb) {
        *errcode = "XPTY0004";
    } else {
        char* sa = fn40_atom_string(ka);
        char* sb = fn40_atom_string(kb);
        res = fn40_str_order(sa ? sa : "", sb ? sb : "", coll);
        free(sa);
        free(sb);
    }
    fn40_num_clear(&na);
    fn40_num_clear(&nb);
    return res;
}

/* Key item produced by a $key function result (typed marks kept). */
static char* fn40_result_key(struct leptris_xpath_result* r) {
    if (!r) return NULL;
    if (r->type == XPATH_RESULT_NUMBER) {
        char* s = r->is_int ? xpath_int_to_string(r->int_value)
                            : xpath_number_to_string_xq(r->value.number_value);
        if (!s) s = leptris_strdup("0");
        size_t sl = strlen(s);
        char* m = (char*)malloc(sl + 3);
        if (!m) { free(s); return NULL; }
        m[0] = '\x03';
        m[1] = (r->atomic_type && strcmp(r->atomic_type, "xs:float") == 0)
                   ? 'F'
               : (r->atomic_type && strcmp(r->atomic_type, "xs:decimal") == 0)
                   ? 'D'
               : (r->atomic_type && strcmp(r->atomic_type, "xs:double") == 0)
                   ? 'O' : 'N';
        memcpy(m + 2, s, sl + 1);
        free(s);
        return m;
    }
    if (r->type == XPATH_RESULT_BOOLEAN) {
        char* m = (char*)malloc(8);
        if (!m) return NULL;
        m[0] = '\x03';
        m[1] = 'B';
        /* shared short boolean payload ("t"/"f") */
        m[2] = r->value.boolean_value ? 't' : 'f';
        m[3] = '\0';
        return m;
    }
    if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value &&
        r->value.nodeset_value->count > 0) {
        void* nd = r->value.nodeset_value->nodes[0];
        char* atom = NULL;
        if ((int)XPATH_NODE_TYPE(nd) == LEPTRIS_NODE_TEXT) {
            const char* c = ((XPathTextNode*)nd)->content;
            if (c && c[0] == '\x03') {
                /* already a marked carrier: keep its type */
                return leptris_strdup(c);
            }
            atom = leptris_strdup(c ? c : "");
        } else {
            atom = get_node_text(nd);
        }
        if (!atom) return NULL;
        /* node atomization yields xs:untypedAtomic: highest/lowest
         * compare untypedAtomic keys as xs:double (F&O 4.0). */
        size_t al = strlen(atom);
        char* m = (char*)malloc(al + 3);
        if (!m) { free(atom); return NULL; }
        m[0] = '\x03';
        m[1] = 'U';
        memcpy(m + 2, atom, al + 1);
        free(atom);
        return m;
    }
    return xpath_to_string(r);
}

static struct leptris_xpath_result* fn40_highest_lowest(XPathContext* ctx,
        XPathASTNode** args, size_t n, int lowest) {
    size_t cnt = 0;
    char** raw = collect_items_raw(ctx, args, n, 0, &cnt);
    if (!raw) return NULL;
    int coll = fn40_default_coll_mode(ctx->xquery_default_collation);
    if (n > 1 && !fn40_collation_arg(ctx, args, 1, &coll)) {
        free_items(raw, cnt);
        return NULL;
    }
    for (size_t i = 0; i < cnt; i++) {
        if (fn40_is_fn_carrier(raw[i])) {
            free_items(raw, cnt);
            return fn40_err(ctx, "FOTY0013",
                            "function item cannot be atomized");
        }
    }
    char* cc = NULL;
    int failed = 0;
    if (n > 2) {
        struct leptris_xpath_result* cr = xpath_evaluate(ctx, args[2]);
        if (!cr) {
            failed = 1;
        } else {
            if (cr->type == XPATH_RESULT_NODESET && cr->value.nodeset_value &&
                cr->value.nodeset_value->count == 0) {
                /* empty key function: default key */
            } else if (cr->type == XPATH_RESULT_NODESET &&
                       cr->value.nodeset_value &&
                       cr->value.nodeset_value->count == 1) {
                cc = get_node_text(cr->value.nodeset_value->nodes[0]);
                if (fn40_item_arity(cc) != 1) {
                    fn40_err(ctx, "XPTY0004",
                             "highest()/lowest() key function must take one "
                             "argument");
                    failed = 1;
                }
            } else {
                fn40_err(ctx, "XPTY0004",
                         "highest()/lowest() key function must be a single "
                         "function item");
                failed = 1;
            }
            xpath_result_free(cr);
        }
    }
    char** keys = (char**)calloc(cnt ? cnt : 1, sizeof(char*));
    int* owned = (int*)calloc(cnt ? cnt : 1, sizeof(int));
    size_t* best = (size_t*)calloc(cnt ? cnt : 1, sizeof(size_t));
    size_t nb = 0;
    if (!keys || !owned || !best) failed = 1;
    for (size_t i = 0; !failed && i < cnt; i++) {
        if (cc) {
            char* argv[1] = { raw[i] };
            struct leptris_xpath_result* r =
                xpath_call_function_item(ctx, cc, argv, 1);
            if (!r) { failed = 1; break; }
            keys[i] = fn40_result_key(r);
            xpath_result_free(r);
            if (!keys[i]) { failed = 1; break; }
            owned[i] = 1;
        } else {
            keys[i] = raw[i];
        }
    }
    if (!failed) {
        for (size_t i = 0; i < cnt; i++) {
            if (nb == 0) { best[nb++] = i; continue; }
            const char* errcode = NULL;
            int c = fn40_key_order(keys[i], keys[best[0]], coll, &errcode);
            if (errcode) {
                fn40_err(ctx, errcode,
                         "incomparable keys for highest()/lowest()");
                failed = 1;
                break;
            }
            if (c == 0) {
                best[nb++] = i;
            } else if (lowest ? (c < 0) : (c > 0)) {
                nb = 0;
                best[nb++] = i;
            }
        }
    }
    struct leptris_xpath_result* out = NULL;
    if (!failed) {
        out = seq_new();
        if (out)
            for (size_t k = 0; k < nb; k++)
                fn40_push_raw(out, raw[best[k]]);
    }
    for (size_t i = 0; i < cnt; i++)
        if (owned[i]) free(keys[i]);
    free(keys);
    free(owned);
    free(best);
    free(cc);
    free_items(raw, cnt);
    return out;
}

static struct leptris_xpath_result* fn_highest(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    return fn40_highest_lowest(ctx, args, n, 0);
}

static struct leptris_xpath_result* fn_lowest(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    return fn40_highest_lowest(ctx, args, n, 1);
}

/* ---- fn:partition (F&O 4.0) ---- */

/* Dense-array carrier content ("\x03LST" + "\x02"key"\x01"value). */
static char* fn40_array_carrier(char** items, size_t n) {
    Fn40Buf b = {0};
    fn40_buf_put(&b, "\x03LST", 4);
    for (size_t i = 0; i < n; i++) {
        char kb[32];
        int kl = snprintf(kb, sizeof(kb), "%zu", i + 1);
        fn40_buf_put(&b, "\x02", 1);
        fn40_buf_put(&b, kb, (size_t)kl);
        fn40_buf_put(&b, "\x01", 1);
        const char* v = items[i] ? items[i] : "";
        fn40_buf_put(&b, v, strlen(v));
    }
    if (b.oom) { free(b.p); return NULL; }
    return b.p ? b.p : leptris_strdup("\x03LST");
}

static struct leptris_xpath_result* fn_partition(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    (void)n;
    size_t cnt = 0;
    char** items = collect_items_raw(ctx, args, n, 0, &cnt);
    if (!items) return NULL;
    char* cc = fn_item_content(ctx, args, 1);
    if (!cc) { free_items(items, cnt); return NULL; }
    int arity = fn40_item_arity(cc);
    if (arity < 1 || arity > 3) {
        free(cc);
        free_items(items, cnt);
        return fn40_err(ctx, "XPTY0004",
                        "partition() predicate must take one to three arguments");
    }
    struct leptris_xpath_result* out = seq_new();
    if (!out) { free(cc); free_items(items, cnt); return NULL; }
    size_t part_start = 0;
    for (size_t k = 1; k < cnt; k++) {
        char* carrier = fn40_array_carrier(items + part_start,
                                           k - part_start);
        /* The predicate's $partition/$seq parameter is the SEQUENCE of
         * the partition's items (not an array item): hand it over on
         * the sequence-carrier tag so the callback binding expands
         * its members (#2612). */
        if (carrier && xpath_carrier_is_array(carrier)) {
            carrier[1] = 'S';
            carrier[2] = 'E';
            carrier[3] = 'Q';
        }
        char posbuf[32];
        snprintf(posbuf, sizeof(posbuf), "\x03N%zu", k + 1);
        char* argv[3];
        argv[0] = carrier ? carrier : "\x03SEQ";
        argv[1] = items[k];
        argv[2] = posbuf;
        struct leptris_xpath_result* r =
            xpath_call_function_item(ctx, cc, argv, (size_t)arity);
        free(carrier);
        if (!r) {
            xpath_result_free(out);
            free(cc);
            free_items(items, cnt);
            return NULL;
        }
        int bc = fn40_bool_class(r);
        xpath_result_free(r);
        if (bc == -2) {
            xpath_result_free(out);
            free(cc);
            free_items(items, cnt);
            return fn40_err(ctx, "XPTY0004",
                            "partition() predicate must return a boolean");
        }
        if (bc == 1) {
            char* pc = fn40_array_carrier(items + part_start,
                                          k - part_start);
            if (pc) fn40_push_raw(out, pc);
            free(pc);
            part_start = k;
        }
    }
    if (cnt) {
        char* pc = fn40_array_carrier(items + part_start,
                                      cnt - part_start);
        if (pc) fn40_push_raw(out, pc);
        free(pc);
    }
    free(cc);
    free_items(items, cnt);
    return out;
}

/* ---- fn:generate (F&O 4.0) ----
 * generate($start, $action) — the infinite sequence $start,
 * $action($start, 1), $action(prev, 2), … terminated when the action
 * returns the empty sequence. The engine materialises sequences, so
 * generation is bounded to XP40_GENERATE_CAP items (random access
 * `[100]`, subsequence(1, 10), slice(end := 20) all fit). */
enum { XP40_GENERATE_CAP = 256 };

static int xp40_gen_item_count(struct leptris_xpath_result* r) {
    if (!r) return -1;
    if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value) {
        XPathNodeSet* ns = r->value.nodeset_value;
        if (ns->count == 0) return 0;
        if (ns->count == 1 && ns->nodes[0] &&
            (int)XPATH_NODE_TYPE(ns->nodes[0]) == (int)LEPTRIS_NODE_TEXT) {
            const char* mc = ((XPathTextNode*)ns->nodes[0])->content;
            if (mc && mc[0] == '\x03' && mc[1] == 'E' && mc[2] == 0)
                return 0;
        }
        return (int)ns->count;
    }
    return 1;
}

/* Raw carrier string of a single generated item (numeric mark kept). */
static char* xp40_gen_item_raw(struct leptris_xpath_result* r) {
    if (!r) return NULL;
    if (r->type == XPATH_RESULT_NUMBER) {
        char* s = xpath_to_string(r);
        if (!s) return NULL;
        size_t l = strlen(s);
        char* m = (char*)malloc(l + 3);
        if (!m) { free(s); return NULL; }
        m[0] = '\x03';
        m[1] = 'N';
        memcpy(m + 2, s, l + 1);
        free(s);
        return m;
    }
    /* Any non-text node member rides its pointer so node identity
     * (parent axis `..`, name()) survives into the next action call —
     * fn_item_arg_string only pointer-encodes elements, which dropped
     * the document node in generate-04. */
    if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value &&
        r->value.nodeset_value->count == 1) {
        void* nd = r->value.nodeset_value->nodes[0];
        if (nd && (int)XPATH_NODE_TYPE(nd) != (int)LEPTRIS_NODE_TEXT &&
            (int)XPATH_NODE_TYPE(nd) != (int)LEPTRIS_NODE_ELEMENT) {
            char pc[24];
            snprintf(pc, sizeof(pc), "\x03P%016llx",
                     (unsigned long long)(uintptr_t)nd);
            return leptris_strdup(pc);
        }
    }
    return fn_item_arg_string(r);
}

static void xp40_gen_push(struct leptris_xpath_result* out,
                          struct leptris_xpath_result* r) {
    if (!out || !r) return;
    if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value) {
        XPathNodeSet* ns = r->value.nodeset_value;
        for (size_t j = 0; j < ns->count; j++) {
            void* nd = ns->nodes[j];
            int ty = nd ? (int)XPATH_NODE_TYPE(nd) : -1;
            if (ty == (int)LEPTRIS_NODE_ELEMENT ||
                ty == (int)LEPTRIS_NODE_TYPE_DOCUMENT ||
                ty == (int)LEPTRIS_NODE_TYPE_COMMENT)
                xpath_nodeset_add(out->value.nodeset_value, nd);
            else if (ty == (int)LEPTRIS_NODE_TEXT)
                seq_push_str(out,
                             ((XPathTextNode*)nd)->content
                                 ? ((XPathTextNode*)nd)->content
                                 : "");
            else {
                char* t = get_node_text(nd);
                seq_push_str(out, t ? t : "");
                free(t);
            }
        }
        return;
    }
    if (r->type == XPATH_RESULT_NUMBER) {
        seq_push_num(out, r->value.number_value);
        return;
    }
    char* s = fn_item_arg_string(r);
    seq_push_str(out, s ? s : "");
    free(s);
}

static struct leptris_xpath_result* fn_generate(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    (void)n;
    char* cc = fn_item_content(ctx, args, 1);
    if (!cc) return NULL;
    int arity = fn40_item_arity(cc);
    if (arity < 0 || arity > 2) {
        free(cc);
        return fn40_err(ctx, "XPTY0004",
                        "generate() action must take at most two arguments");
    }
    struct leptris_xpath_result* sres = xpath_evaluate(ctx, args[0]);
    if (!sres) { free(cc); return NULL; }
    if (xp40_gen_item_count(sres) != 1) {
        xpath_result_free(sres);
        free(cc);
        return fn40_err(ctx, "XPTY0004",
                        "generate() start must be a single item");
    }
    char* prev = xp40_gen_item_raw(sres);
    struct leptris_xpath_result* out = seq_new();
    if (!out || !prev) {
        free(prev);
        xpath_result_free(sres);
        if (out) xpath_result_free(out);
        free(cc);
        return NULL;
    }
    xp40_gen_push(out, sres);
    xpath_result_free(sres);
    for (size_t pos = 1; pos < (size_t)XP40_GENERATE_CAP && prev; pos++) {
        char posbuf[32];
        snprintf(posbuf, sizeof(posbuf), "\x03N%zu", pos);
        struct leptris_xpath_result* r;
        if (arity == 0) {
            r = xpath_call_function_item(ctx, cc, NULL, 0);
        } else if (arity == 1) {
            char* argv[1] = { prev };
            r = xpath_call_function_item(ctx, cc, argv, 1);
        } else {
            char* argv[2] = { prev, posbuf };
            r = xpath_call_function_item(ctx, cc, argv, 2);
        }
        if (!r) {
            free(prev);
            xpath_result_free(out);
            free(cc);
            return NULL;
        }
        /* A predicate-filtered empty function result reaches here as
         * a NUMBER NaN (xpath_call_function_item numeric fallback) —
         * that is the empty sequence: terminate the generation
         * (generate-05: `$i*2[$p lt 10]` empties at position 10). */
        if (r->type == XPATH_RESULT_NUMBER &&
            isnan(r->value.number_value)) {
            xpath_result_free(r);
            break;
        }
        int cnt = xp40_gen_item_count(r);
        if (cnt == 0) {
            xpath_result_free(r);
            break;
        }
        xp40_gen_push(out, r);
        char* nr = xp40_gen_item_raw(r);
        xpath_result_free(r);
        free(prev);
        prev = nr;
    }
    free(prev);
    free(cc);
    return out;
}

/* ---- fn:slice (F&O 4.0) ---- */

/* Evaluate one fn:slice / array:slice optional integer argument.
 * present=0 for the empty sequence (default); a single integer atom or
 * a single-member array wrapping one (XPath 4.0 argument coercion,
 * array-slice-168..170) is accepted; anything else is XPTY0004. */
static int fn40_slice_arg_value(XPathContext* ctx, XPathASTNode** args,
                                size_t n, size_t a, long long* v,
                                int* present) {
    *present = 0;
    *v = 0;
    size_t ic = 0;
    char** iv = collect_items_raw(ctx, args, n, a, &ic);
    if (!iv) return 0;
    int ok = 1;
    if (ic == 1) {
        const char* raw = iv[0] ? iv[0] : "";
        if (raw[0] == '\x03' && strncmp(raw, "\x03LST", 4) == 0) {
            char** mem = NULL;
            size_t mn = 0;
            if (xpath_array_members_of(raw, &mem, &mn) && mn == 1) {
                ok = fn40_item_ll(mem[0], v);
                if (ok) *present = 1;
            } else {
                ok = 0;
            }
            if (mem) {
                for (size_t j = 0; j < mn; j++) free(mem[j]);
                free(mem);
            }
        } else if (fn40_item_ll(raw, v)) {
            *present = 1;
        } else {
            ok = 0;
        }
    } else if (ic > 1) {
        ok = 0;
    }
    free_items(iv, ic);
    return ok;
}

/* Resolve the fn:slice bounds against a sequence/array length.
 * Returns 1 with resolved inclusive positions and step, 0 on error. */
static int fn40_slice_resolve(XPathContext* ctx, XPathASTNode** args,
                              size_t n, long long cnt,
                              long long* out_s, long long* out_e,
                              long long* out_st) {
    int has_start = 0, has_end = 0, has_step = 0;
    long long start = 0, end = 0, step = 0;
    int ok = 1;
    for (size_t a = 1; ok && a < n && a <= 3; a++) {
        long long v = 0;
        int present = 0;
        if (!fn40_slice_arg_value(ctx, args, n, a, &v, &present)) {
            ok = 0;
            break;
        }
        if (a == 1) {
            if (present && v != 0) { start = v; has_start = 1; }
        } else if (a == 2) {
            if (present && v != 0) { end = v; has_end = 1; }
        } else {
            if (present && v != 0) { step = v; has_step = 1; }
        }
    }
    if (!ok) {
        fn40_err(ctx, "XPTY0004", "slice() parameters must be integers");
        return 0;
    }
    if (cnt <= 0) {
        *out_s = 1;
        *out_e = 0;
        *out_st = 1;
        return 1;
    }
    long long N = cnt;
    long long s, e, st;
    if (!has_start) s = 0;
    else if (start < 0) s = N + start + 1;
    else {
        s = start;
        /* a positive start beyond the sequence clamps to the last
         * item (qt4tests slice-167/188/200) */
        if (s > N) s = N;
    }
    if (!has_end) e = 0;
    else if (end < 0) e = N + end + 1;
    else e = end;
    if (has_step) {
        st = step;
    } else {
        /* default direction: descending only when both resolved
         * bounds are explicit and end < start */
        long long s_cmp = !has_start ? 1 : s;
        long long e_cmp = !has_end ? N : e;
        st = (has_end && e_cmp < s_cmp) ? -1 : 1;
    }
    if (!has_start) s = st < 0 ? N : 1;
    if (!has_end) e = st < 0 ? 1 : N;
    *out_s = s;
    *out_e = e;
    *out_st = st;
    return 1;
}

static struct leptris_xpath_result* fn_slice(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    size_t cnt = 0;
    char** items = collect_items_raw(ctx, args, n, 0, &cnt);
    if (!items) return NULL;
    long long s = 1, e = 0, st = 1;
    if (!fn40_slice_resolve(ctx, args, n, (long long)cnt, &s, &e, &st)) {
        free_items(items, cnt);
        return NULL;
    }
    struct leptris_xpath_result* out = seq_new();
    if (!out) { free_items(items, cnt); return NULL; }
    if (cnt > 0) {
        long long N = (long long)cnt;
        if (st > 0) {
            long long lo = s > 1 ? s : 1;
            long long hi = e < N ? e : N;
            if (lo <= hi) {
                /* first index >= lo congruent to s (mod st): keeps the
                 * stepping phase when s is far out of range */
                long long first = s;
                if (first < lo) {
                    long long d = lo - first;
                    first += ((d + st - 1) / st) * st;
                }
                for (long long idx = first; idx <= hi; ) {
                    if (idx >= 1 && idx <= N)
                        fn40_push_raw(out, items[idx - 1]);
                    if (hi - idx < st) break;
                    idx += st;
                }
            }
        } else {
            long long span = -st;
            long long lo = e > 1 ? e : 1;
            long long hi = s < N ? s : N;
            if (hi >= lo) {
                long long first = s;
                if (first > hi) {
                    long long d = first - hi;
                    long long k = (d + span - 1) / span;
                    first -= k * span;
                }
                for (long long idx = first; idx >= lo; ) {
                    if (idx >= 1 && idx <= N)
                        fn40_push_raw(out, items[idx - 1]);
                    if (idx - lo < span) break;
                    idx -= span;
                }
            }
        }
    }
    free_items(items, cnt);
    return out;
}

/* ---- array:slice (F&O 4.0 §15.2.24) ----
 * Same bounds/step semantics as fn:slice, over array members; returns
 * a new array. No out-of-bounds errors. */
static struct leptris_xpath_result* fn_array_slice(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    if (n < 1)
        return fn40_err(ctx, "XPTY0004", "array:slice requires an array");
    MapEntries e = {0};
    if (!array_single_array_arg(ctx, args[0], &e)) return NULL;
    long long s = 1, epos = 0, st = 1;
    if (!fn40_slice_resolve(ctx, args, n, (long long)e.n, &s, &epos,
                            &st)) {
        map_entries_free(&e);
        return NULL;
    }
    MapEntries out = {0};
    if (e.n > 0) {
        long long N = (long long)e.n;
        if (st > 0) {
            long long lo = s > 1 ? s : 1;
            long long hi = epos < N ? epos : N;
            if (lo <= hi) {
                long long first = s;
                if (first < lo) {
                    long long d = lo - first;
                    first += ((d + st - 1) / st) * st;
                }
                for (long long idx = first; idx <= hi; ) {
                    if (idx >= 1 && idx <= N)
                        array_entries_push_raw(&out, e.v[idx - 1]);
                    if (hi - idx < st) break;
                    idx += st;
                }
            }
        } else {
            long long span = -st;
            long long lo = epos > 1 ? epos : 1;
            long long hi = s < N ? s : N;
            if (hi >= lo) {
                long long first = s;
                if (first > hi) {
                    long long d = first - hi;
                    long long k = (d + span - 1) / span;
                    first -= k * span;
                }
                for (long long idx = first; idx >= lo; ) {
                    if (idx >= 1 && idx <= N)
                        array_entries_push_raw(&out, e.v[idx - 1]);
                    if (idx - lo < span) break;
                    idx -= span;
                }
            }
        }
    }
    struct leptris_xpath_result* r = xpath_array_value(&out);
    map_entries_free(&out);
    map_entries_free(&e);
    return r;
}

/* ---- fn:trim-space (F&O 4.0) ---- */

static int fn40_is_xml_ws(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

static struct leptris_xpath_result* fn_trim_space(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    char* str = NULL;
    int is_empty = 0;
    if (n >= 1) {
        if (!fn40_single_string(ctx, args[0], &str, &is_empty, 0))
            return NULL;
    } else {
        void* nd = NULL;
        if (ctx->context_value) {
            XPathNodeSet* cv = (XPathNodeSet*)ctx->context_value;
            if (!cv || cv->count != 1)
                return fn40_err(ctx, "XPTY0004",
                                "trim-space() context value must be a single item");
            nd = cv->nodes[0];
        } else if (ctx->context_node) {
            nd = ctx->context_node;
        } else {
            return fn40_err(ctx, "XPDY0002",
                            "trim-space() has no context item");
        }
        if ((int)XPATH_NODE_TYPE(nd) == LEPTRIS_NODE_TEXT) {
            const char* c = ((XPathTextNode*)nd)->content;
            if (!c) c = "";
            if (c[0] == '\x03') {
                /* arrays, maps and function items are not string-
                 * convertible as the context item (FOTY0014 family) */
                if (c[1] == 'M' || c[1] == 'L' || fn40_is_fn_carrier(c) ||
                    (c[1] == 'E' && c[2] == 0))
                    return fn40_err(ctx, "XPTY0004",
                                    "trim-space() context item is not a string");
                if (c[1] == 'P') {
                    void* cn = xpath_carrier_node_of(c);
                    str = cn ? get_node_text(cn) : leptris_strdup("");
                } else if (c[1] == 'A') {
                    const char* sep = strchr(c, '\x01');
                    str = leptris_strdup(sep ? sep + 1 : "");
                } else {
                    str = get_node_text(nd);
                }
            } else {
                str = leptris_strdup(c);
            }
        } else {
            str = get_node_text(nd);
        }
        if (!str) str = leptris_strdup("");
    }
    int side = 2; /* 0 start, 1 end, 2 both */
    int ok = 1;
    if (n >= 2) {
        struct leptris_xpath_result* r = xpath_evaluate(ctx, args[1]);
        if (!r) { free(str); return NULL; }
        if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value &&
            r->value.nodeset_value->count == 1) {
            void* nd = r->value.nodeset_value->nodes[0];
            const char* c = NULL;
            if ((int)XPATH_NODE_TYPE(nd) == LEPTRIS_NODE_TEXT &&
                (c = ((XPathTextNode*)nd)->content) && c[0] == '\x03') {
                if (c[1] == 'M' && c[2] == 'A' && c[3] == 'P') {
                    MapEntries me = {0};
                    map_entries_decode(&me, c + 4);
                    for (size_t i = 0; i < me.n; i++) {
                        if (strcmp(me.k[i], "side") == 0) {
                            const char* v = me.v[i] ? me.v[i] : "";
                            if (v[0] == '\x03' && v[2]) v += 2;
                            if (strcmp(v, "start") == 0) side = 0;
                            else if (strcmp(v, "end") == 0) side = 1;
                            else if (strcmp(v, "both") == 0) side = 2;
                            else ok = 0;
                        }
                    }
                    map_entries_free(&me);
                } else if (c[1] == 'E' && c[2] == 0) {
                    /* () options: defaults */
                } else {
                    ok = 0;
                }
            } else if ((int)XPATH_NODE_TYPE(nd) == LEPTRIS_NODE_TEXT) {
                ok = 0;
            } else {
                ok = 0;
            }
        } else if (!(r->type == XPATH_RESULT_NODESET && r->value.nodeset_value &&
                     r->value.nodeset_value->count == 0)) {
            ok = 0;
        }
        xpath_result_free(r);
    }
    if (!ok) {
        free(str);
        return fn40_err(ctx, "FORG0001", "trim-space() invalid options");
    }
    char* s = str ? str : leptris_strdup("");
    size_t len = strlen(s);
    size_t lo = 0, hi = len;
    if (side == 0 || side == 2)
        while (lo < hi && fn40_is_xml_ws(s[lo])) lo++;
    if (side == 1 || side == 2)
        while (hi > lo && fn40_is_xml_ws(s[hi - 1])) hi--;
    char* res = (char*)malloc(hi - lo + 1);
    if (!res) { free(str); return NULL; }
    memcpy(res, s + lo, hi - lo);
    res[hi - lo] = 0;
    free(str);
    struct leptris_xpath_result* out = xpath_result_new(XPATH_RESULT_STRING);
    if (!out) { free(res); return NULL; }
    out->value.string_value = res;
    return out;
}

/* ---- fn:distinct-ordered-nodes (F&O 4.0) ---- */

static struct leptris_xpath_result* fn_distinct_ordered_nodes(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    (void)n;
    struct leptris_xpath_result* r = xpath_evaluate(ctx, args[0]);
    if (!r) return NULL;
    if (r->type != XPATH_RESULT_NODESET || !r->value.nodeset_value) {
        xpath_result_free(r);
        return fn40_err(ctx, "XPTY0004",
                        "distinct-ordered-nodes() requires a sequence of nodes");
    }
    XPathNodeSet* src = r->value.nodeset_value;
    struct leptris_xpath_result* out =
        xpath_result_new(XPATH_RESULT_NODESET);
    if (!out) { xpath_result_free(r); return NULL; }
    out->value.nodeset_value = xpath_nodeset_new();
    if (!out->value.nodeset_value) {
        xpath_result_free(out);
        xpath_result_free(r);
        return NULL;
    }
    XPathNodeSet* dst = out->value.nodeset_value;
    for (size_t i = 0; i < src->count; i++) {
        void* nd = src->nodes[i];
        if ((int)XPATH_NODE_TYPE(nd) == LEPTRIS_NODE_TEXT) {
            const char* c = ((XPathTextNode*)nd)->content;
            void* cn = xpath_carrier_node_of(c ? c : "");
            if (!cn) {
                xpath_result_free(out);
                xpath_result_free(r);
                return fn40_err(ctx, "XPTY0004",
                                "distinct-ordered-nodes() requires nodes");
            }
            nd = cn;
        }
        int seen = 0;
        for (size_t j = 0; j < dst->count; j++)
            if (dst->nodes[j] == nd) { seen = 1; break; }
        if (!seen) xpath_nodeset_add(dst, nd);
    }
    xpath_result_free(r);
    xpath_nodeset_sort_doc_order(ctx, dst, 0);
    return out;
}

/* ---- fn:siblings (F&O 4.0 §12.2.11) ----
 * siblings($node := .): the supplied GNode together with its siblings,
 * in document order. A node that is a child of some parent returns
 * all the children of that parent (itself included); a parentless node
 * (the document node, a detached tree), an attribute or namespace node
 * returns itself. Empty argument -> empty sequence; absent context ->
 * XPDY0002; an atomic value or a sequence of more than one node ->
 * XPTY0004. */

/* Head of the document-level sibling chain a parentless element sits
 * on (the document's prolog/root/epilog children) — NULL when the node
 * is not on it. */
static LeptrisNodeRef fn40_top_level_head(LeptrisNodeRef node) {
    if (leptris_node_get_type(node) != LEPTRIS_NODE_TYPE_ELEMENT)
        return NULL;
    struct leptris_document* d =
        (struct leptris_document*)leptris_element_get_document(
            (LeptrisElement)node);
    if (!d) return NULL;
    LeptrisNodeRef head = (LeptrisNodeRef)d->doc_children_head;
    if (!head) head = (LeptrisNodeRef)d->new_dom_root;
    if (!head) head = (LeptrisNodeRef)d->root;
    if (!head) return NULL;
    for (LeptrisNodeRef c = head; c; c = leptris_node_get_next_sibling(c))
        if (c == node) return head;
    return NULL;
}

/* Resolve one nodeset member to its node: a pointer carrier text node
 * decodes to the node; an owned synthetic-text member (atomic value)
 * yields NULL; real nodes pass through. */
static void* fn40_node_member(void* nd, const XPathNodeSet* ns) {
    if (!nd) return NULL;
    if ((int)XPATH_NODE_TYPE(nd) == LEPTRIS_NODE_TEXT) {
        const char* c = ((XPathTextNode*)nd)->content;
        void* cn = c ? xpath_carrier_node_of(c) : NULL;
        if (cn) return cn;
        if (ns && ns->owns_synthetic_text) return NULL;
    }
    return nd;
}

static struct leptris_xpath_result* fn_siblings(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    struct leptris_xpath_result* out =
        xpath_result_new(XPATH_RESULT_NODESET);
    if (!out) return NULL;
    out->value.nodeset_value = xpath_nodeset_new();
    if (!out->value.nodeset_value) {
        xpath_result_free(out);
        return NULL;
    }
    XPathNodeSet* dst = out->value.nodeset_value;
    void* nd = NULL;
    struct leptris_xpath_result* r = NULL;
    if (n >= 1) {
        r = xpath_evaluate(ctx, args[0]);
        if (!r) { xpath_result_free(out); return NULL; }
        if (r->type != XPATH_RESULT_NODESET || !r->value.nodeset_value) {
            xpath_result_free(r);
            xpath_result_free(out);
            return fn40_err(ctx, "XPTY0004",
                            "siblings() requires a node()? argument");
        }
        XPathNodeSet* src = r->value.nodeset_value;
        if (src->count > 1) {
            xpath_result_free(r);
            xpath_result_free(out);
            return fn40_err(ctx, "XPTY0004",
                            "siblings() requires at most one node");
        }
        if (src->count == 1) {
            nd = fn40_node_member(src->nodes[0], src);
            if (!nd) {
                xpath_result_free(r);
                xpath_result_free(out);
                return fn40_err(ctx, "XPTY0004",
                                "siblings() requires a node");
            }
        }
    } else if (ctx->context_value) {
        XPathNodeSet* cv = (XPathNodeSet*)ctx->context_value;
        if (!cv || cv->count == 0) return out;
        if (cv->count > 1) {
            xpath_result_free(out);
            return fn40_err(ctx, "XPTY0004",
                            "siblings(): the context value must be a single node");
        }
        nd = fn40_node_member(cv->nodes[0], cv);
        if (!nd) {
            xpath_result_free(out);
            return fn40_err(ctx, "XPTY0004",
                            "siblings(): the context value is not a node");
        }
    } else if (ctx->context_node) {
        nd = ctx->context_node;
    } else {
        xpath_result_free(out);
        return fn40_err(ctx, "XPDY0002", "siblings() has no context item");
    }
    if (!nd) {
        if (r) xpath_result_free(r);
        return out;
    }
    int kind = (int)XPATH_NODE_TYPE(nd);
    if (kind == LEPTRIS_NODE_ATTRIBUTE || kind == LEPTRIS_NODE_NAMESPACE) {
        /* attribute / namespace node: returns itself; ownership of the
         * synthetic node passes from the input nodeset to the result. */
        if (r && r->value.nodeset_value) {
            if (kind == LEPTRIS_NODE_ATTRIBUTE)
                r->value.nodeset_value->owns_attributes = 0;
            else
                r->value.nodeset_value->owns_namespaces = 0;
        }
        if (kind == LEPTRIS_NODE_ATTRIBUTE)
            dst->owns_attributes = 1;
        else
            dst->owns_namespaces = 1;
        xpath_nodeset_add(dst, nd);
        if (r) xpath_result_free(r);
        return out;
    }
    if (kind == LEPTRIS_NODE_TEXT) {
        if (r) xpath_result_free(r);
        xpath_result_free(out);
        return fn40_err(ctx, "XPTY0004", "siblings() requires a node");
    }
    if (kind == LEPTRIS_NODE_TYPE_DOCUMENT) {
        xpath_nodeset_add(dst, nd);
        if (r) xpath_result_free(r);
        return out;
    }
    LeptrisNodeRef head = NULL;
    LeptrisElement parent = leptris_node_parent((LeptrisNodeRef)nd);
    if (parent)
        head = leptris_node_first_child(leptris_element_as_node(parent));
    else
        head = fn40_top_level_head((LeptrisNodeRef)nd);
    if (!head) {
        /* parentless (detached) node: returns itself */
        xpath_nodeset_add(dst, nd);
        if (r) xpath_result_free(r);
        return out;
    }
    for (LeptrisNodeRef c = head; c; c = leptris_node_get_next_sibling(c))
        xpath_nodeset_add(dst, c);
    if (r) xpath_result_free(r);
    return out;
}

/* ---- fn:transitive-closure (F&O 4.0 §2.5.23) ----
 * transitive-closure($node as node()?, $step as function(node()) as node()*)
 *   as node()*
 * The set of GNodes reachable from $node by applying $step one or more
 * times (duplicates ignored, document order). Empty $node -> empty
 * sequence. The traversal is a breadth-first fixpoint over node
 * identity, so cycles terminate. */
static struct leptris_xpath_result* fn_transitive_closure(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    (void)n;
    struct leptris_xpath_result* out =
        xpath_result_new(XPATH_RESULT_NODESET);
    if (!out) return NULL;
    out->value.nodeset_value = xpath_nodeset_new();
    if (!out->value.nodeset_value) {
        xpath_result_free(out);
        return NULL;
    }
    XPathNodeSet* dst = out->value.nodeset_value;
    struct leptris_xpath_result* rn = xpath_evaluate(ctx, args[0]);
    if (!rn) { xpath_result_free(out); return NULL; }
    if (rn->type != XPATH_RESULT_NODESET || !rn->value.nodeset_value) {
        xpath_result_free(rn);
        xpath_result_free(out);
        return fn40_err(ctx, "XPTY0004",
                        "transitive-closure() requires a node()? first argument");
    }
    XPathNodeSet* ns = rn->value.nodeset_value;
    if (ns->count > 1) {
        xpath_result_free(rn);
        xpath_result_free(out);
        return fn40_err(ctx, "XPTY0004",
                        "transitive-closure() requires a single start node");
    }
    void* start = ns->count ? fn40_node_member(ns->nodes[0], ns) : NULL;
    if (ns->count && !start) {
        xpath_result_free(rn);
        xpath_result_free(out);
        return fn40_err(ctx, "XPTY0004",
                        "transitive-closure() requires a node");
    }
    if (!start) { xpath_result_free(rn); return out; }
    char* cc = fn_item_content(ctx, args, 1);
    if (!cc) {
        xpath_result_free(rn);
        xpath_result_free(out);
        return NULL;
    }
    /* $step must be a 1-argument function: a wrong arity raises
     * XPTY0004 before any call binds an unbound parameter
     * (trans-closure-911). */
    if (fn40_item_arity(cc) != 1) {
        free(cc);
        xpath_result_free(rn);
        xpath_result_free(out);
        return fn40_err(ctx, "XPTY0004",
                        "transitive-closure(): $step must take one argument");
    }
    void** frontier = (void**)malloc(sizeof(void*));
    void** seen = NULL;
    size_t fcount = 1, scount = 0, scap = 0;
    int oom = !frontier;
    if (frontier) frontier[0] = start;
    while (!oom && fcount) {
        void** next = NULL;
        size_t ncount = 0, ncap = 0;
        for (size_t fi = 0; fi < fcount && !oom; fi++) {
            char pc[24];
            snprintf(pc, sizeof(pc), "\x03P%016llx",
                     (unsigned long long)(uintptr_t)frontier[fi]);
            char* argv[1] = { pc };
            struct leptris_xpath_result* r =
                xpath_call_function_item(ctx, cc, argv, 1);
            if (!r) { oom = 2; break; }  /* callback error: propagate */
            if (r->type != XPATH_RESULT_NODESET || !r->value.nodeset_value) {
                xpath_result_free(r);
                oom = 3;
                break;
            }
            XPathNodeSet* rns = r->value.nodeset_value;
            for (size_t k = 0; k < rns->count; k++) {
                void* nd = fn40_node_member(rns->nodes[k], rns);
                if (!nd) {
                    if (rns->owns_synthetic_text) { oom = 3; break; }
                    continue;
                }
                int already = 0;
                for (size_t j = 0; j < scount; j++)
                    if (seen[j] == nd) { already = 1; break; }
                if (already) continue;
                if (scount == scap) {
                    size_t nc = scap ? scap * 2 : 16;
                    void** gs = (void**)realloc(seen, nc * sizeof(void*));
                    if (!gs) { oom = 1; break; }
                    seen = gs;
                    scap = nc;
                }
                seen[scount++] = nd;
                if (ncount == ncap) {
                    size_t nc = ncap ? ncap * 2 : 16;
                    void** gn = (void**)realloc(next, nc * sizeof(void*));
                    if (!gn) { oom = 1; break; }
                    next = gn;
                    ncap = nc;
                }
                next[ncount++] = nd;
            }
            xpath_result_free(r);
        }
        free(frontier);
        frontier = next;
        fcount = ncount;
    }
    free(frontier);
    free(cc);
    xpath_result_free(rn);
    if (oom == 2 || oom == 1) {
        free(seen);
        xpath_result_free(out);
        return NULL;
    }
    if (oom == 3) {
        free(seen);
        xpath_result_free(out);
        return fn40_err(ctx, "XPTY0004",
                        "transitive-closure(): $step must return nodes");
    }
    for (size_t j = 0; j < scount; j++)
        xpath_nodeset_add(dst, seen[j]);
    free(seen);
    xpath_nodeset_sort_doc_order(ctx, dst, 0);
    return out;
}

/* ---- fn:op (F&O 4.0 §17.3.4): operator function items ---- */

/* Shared with evaluator_operators.c: maps an operator name to the
 * AST operator enum (returns 0 for an unsupported name). */
extern int xpath_op_item_enum(const char* name, XPathOperatorType* out);

/* fn:op($operator as xs:string) as fn(item()*, item()*) as item()*:
 * the result is a 2-argument function item whose carrier name is
 * "op:<operator>"; dynamic calls evaluate the operator through the
 * ordinary AST operator node (xpath_eval_op_item). An unsupported
 * or empty operator name raises XPTY0004. */
static struct leptris_xpath_result* fn_op(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    (void)n;
    char* op = NULL;
    int is_empty = 0;
    if (!fn40_single_string(ctx, args[0], &op, &is_empty, 1)) return NULL;
    if (is_empty || !op || !*op) {
        free(op);
        return fn40_err(ctx, "XPTY0004",
                        "op(): operator argument must be a non-empty string");
    }
    XPathOperatorType e;
    if (!xpath_op_item_enum(op, &e)) {
        char msg[160];
        snprintf(msg, sizeof(msg), "unknown operator: %s", op);
        free(op);
        return fn40_err(ctx, "XPTY0004", msg);
    }
    struct leptris_xpath_result* out = seq_new();
    if (out) {
        char ref[192];
        snprintf(ref, sizeof(ref), "\x03" "FRop:%s#2", op);
        seq_push_str(out, ref);
    }
    free(op);
    return out;
}

/* ---- fn:scan (F&O 4.0) ----
 * scan($input as item()*, $zero as item()*, $action as function(item()*, item(), xs:integer) as item()*) as array(*)*
 * The sequence of partial fold results: array{ $zero }, then one
 * array per input item holding the accumulator after applying
 * $action($acc, $item, $pos) (two- or three-parameter action; the
 * position is the 1-based position of the item being processed).
 * Each array is the dense-array carrier whose members are the
 * accumulator sequence's items. */
static char* fn40_scan_array_carrier(const char* acc) {
    if (!acc) return leptris_strdup("\x03LST");
    if (acc[0] == '\x03' && acc[1] == 'E' && acc[2] == 0)
        return leptris_strdup("\x03LST");
    if (acc[0] == '\x03' && strncmp(acc, "\x03SEQ", 4) == 0) {
        char** mem = NULL;
        size_t mn = 0;
        if (xpath_seq_members_of(acc, &mem, &mn)) {
            char* c = fn40_array_carrier(mem, mn);
            free_items(mem, mn);
            return c;
        }
    }
    if (xpath_carrier_is_array(acc)) {
        char** mem = NULL;
        size_t mn = 0;
        if (xpath_array_members_of(acc, &mem, &mn)) {
            char* c = fn40_array_carrier(mem, mn);
            free_items(mem, mn);
            return c;
        }
    }
    char* one[1];
    one[0] = (char*)acc;
    return fn40_array_carrier(one, 1);
}

static struct leptris_xpath_result* fn_scan(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    (void)n;
    size_t cnt = 0;
    char** items = collect_items_raw(ctx, args, 0, 0, &cnt);
    if (!items) return NULL;
    char* cc = fn_item_content(ctx, args, 2);
    if (!cc) { free_items(items, cnt); return NULL; }
    int arity = fn40_item_arity(cc);
    if (arity < 2 || arity > 3) {
        free(cc);
        free_items(items, cnt);
        return fn40_err(ctx, "XPTY0004",
                        "scan() action must take two or three arguments");
    }
    struct leptris_xpath_result* zr = xpath_evaluate(ctx, args[1]);
    char* acc = fn_item_arg_string(zr);
    if (zr) xpath_result_free(zr);
    if (!acc) acc = leptris_strdup("");
    struct leptris_xpath_result* out = seq_new();
    if (!out) { free(acc); free(cc); free_items(items, cnt); return NULL; }
    {
        char* c0 = fn40_scan_array_carrier(acc);
        if (c0) fn40_push_raw(out, c0);
        free(c0);
    }
    for (size_t k = 0; k < cnt; k++) {
        char posbuf[32];
        snprintf(posbuf, sizeof(posbuf), "\x03N%zu", k + 1);
        char* argv[3];
        argv[0] = acc;
        argv[1] = items[k];
        argv[2] = posbuf;
        struct leptris_xpath_result* r =
            xpath_call_function_item(ctx, cc, argv, (size_t)arity);
        if (!r) {
            xpath_result_free(out);
            free(acc);
            free(cc);
            free_items(items, cnt);
            return NULL;
        }
        char* ns = fn_item_arg_string(r);
        xpath_result_free(r);
        free(acc);
        acc = ns ? ns : leptris_strdup("");
        char* ck = fn40_scan_array_carrier(acc);
        if (ck) fn40_push_raw(out, ck);
        free(ck);
    }
    free(acc);
    free(cc);
    free_items(items, cnt);
    return out;
}

/* ---- fn:pad-string (F&O 4.0) ----
 * pad-string($value as xs:anyAtomicType?, $length as xs:integer, $options as map(*)?) as xs:string
 * Pads the string value of $value to $length codepoints using the
 * options map's padding string (default " ") on the side chosen by
 * side = "start" | "end" (default) | "both" (left = floor(extra/2),
 * right = the remainder). $value already at or over the length is
 * returned unchanged. An empty padding string is FORG0001; an unknown
 * side raises XPTY0004. */
static size_t fn40_cp_len(unsigned char c) {
    if (c < 0x80) return 1;
    if ((c & 0xE0) == 0xC0) return 2;
    if ((c & 0xF0) == 0xE0) return 3;
    if ((c & 0xF8) == 0xF0) return 4;
    return 1;
}

static size_t fn40_cp_count(const char* s) {
    size_t len = strlen(s), i = 0, k = 0;
    while (i < len) {
        i += fn40_cp_len((unsigned char)s[i]);
        k++;
    }
    return k;
}

/* Emit the first ncp codepoints of the repeating padding pattern. */
static void fn40_pad_emit(Fn40Buf* b, const char* pad, size_t ncp) {
    size_t plen = strlen(pad);
    if (!plen || !ncp) return;
    size_t pi = 0, done = 0;
    while (done < ncp) {
        size_t st = fn40_cp_len((unsigned char)pad[pi]);
        if (pi + st > plen) { pi = 0; st = fn40_cp_len((unsigned char)pad[0]); }
        fn40_buf_put(b, pad + pi, st);
        pi += st;
        if (pi >= plen) pi = 0;
        done++;
    }
}

static struct leptris_xpath_result* fn_pad_string(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    char* str = NULL;
    int is_empty = 0;
    if (!fn40_single_string(ctx, args[0], &str, &is_empty, 0)) return NULL;
    if (!str) str = leptris_strdup("");
    size_t lc = 0;
    char** lv = collect_items_raw(ctx, args, n, 1, &lc);
    long long want = 0;
    int lok = lv != NULL && lc == 1 && fn40_item_ll(lv[0], &want);
    free_items(lv, lc);
    if (!lok) {
        free(str);
        return fn40_err(ctx, "XPTY0004",
                        "pad-string() length must be an integer");
    }
    int side = 1; /* 0 start, 1 end, 2 both */
    char* pad = leptris_strdup(" ");
    int bad_side = 0, empty_pad = 0, bad_opt = 0;
    if (n >= 3) {
        struct leptris_xpath_result* mr = xpath_evaluate(ctx, args[2]);
        if (!mr) { free(str); free(pad); return NULL; }
        if (mr->type == XPATH_RESULT_NODESET && mr->value.nodeset_value) {
            XPathNodeSet* ms = mr->value.nodeset_value;
            if (ms->count == 1 &&
                XPATH_NODE_TYPE(ms->nodes[0]) == LEPTRIS_NODE_TEXT) {
                const char* mc =
                    ((XPathTextNode*)ms->nodes[0])->content;
                if (mc && strncmp(mc, "\x03MAP", 4) == 0) {
                    MapEntries me = {0};
                    map_entries_decode(&me, mc + 4);
                    for (size_t i = 0; i < me.n; i++) {
                        const char* k = me.k[i];
                        const char* v = me.v[i] ? me.v[i] : "";
                        if (strcmp(k, "side") == 0) {
                            if (strcmp(v, "start") == 0) side = 0;
                            else if (strcmp(v, "end") == 0) side = 1;
                            else if (strcmp(v, "both") == 0) side = 2;
                            else bad_side = 1;
                        } else if (strcmp(k, "padding") == 0) {
                            free(pad);
                            pad = leptris_strdup(v);
                            if (!*v) empty_pad = 1;
                        }
                    }
                    map_entries_free(&me);
                } else if (!(mc && mc[0] == '\x03' && mc[1] == 'E' &&
                             mc[2] == 0)) {
                    bad_opt = 1;
                }
            } else if (ms->count != 0) {
                bad_opt = 1;
            }
        } else {
            bad_opt = 1;
        }
        xpath_result_free(mr);
        if (bad_opt) {
            free(str);
            free(pad);
            return fn40_err(ctx, "XPTY0004", "pad-string() invalid options");
        }
        if (bad_side) {
            free(str);
            free(pad);
            return fn40_err(ctx, "XPTY0004",
                            "pad-string() invalid side");
        }
        if (empty_pad) {
            free(str);
            free(pad);
            return fn40_err(ctx, "FORG0001",
                            "pad-string() padding must not be empty");
        }
    }
    struct leptris_xpath_result* out = NULL;
    size_t vc = fn40_cp_count(str);
    if (want <= (long long)vc) {
        out = xpath_result_new(XPATH_RESULT_STRING);
        if (out) {
            out->value.string_value = str;
            str = NULL;
        }
    } else {
        size_t need = (size_t)want - vc;
        size_t left = side == 0 ? need : side == 2 ? need / 2 : 0;
        size_t right = need - left;
        Fn40Buf b = {0};
        fn40_pad_emit(&b, pad, left);
        fn40_buf_put(&b, str, strlen(str));
        fn40_pad_emit(&b, pad, right);
        if (!b.oom) {
            out = xpath_result_new(XPATH_RESULT_STRING);
            if (out) {
                out->value.string_value =
                    b.p ? b.p : leptris_strdup("");
                b.p = NULL;
            }
        }
        free(b.p);
    }
    free(str);
    free(pad);
    return out;
}

/* ---- fn:index-of-substring (F&O 4.0) ----
 * index-of-substring($input as xs:string?, $substring as xs:string?) as xs:integer*
 * 1-based codepoint positions at which $substring occurs in $input
 * (overlapping occurrences count). The empty substring matches at
 * every position from 1 to codepoint-length(input) + 1. */
static struct leptris_xpath_result* fn_index_of_substring(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    (void)n;
    char* str = NULL;
    int is_empty = 0;
    if (!fn40_single_string(ctx, args[0], &str, &is_empty, 1)) return NULL;
    if (!str) str = leptris_strdup("");
    char* sub = NULL;
    int sub_empty = 0;
    if (!fn40_single_string(ctx, args[1], &sub, &sub_empty, 1)) {
        free(str);
        return NULL;
    }
    if (!sub) sub = leptris_strdup("");
    (void)is_empty;
    (void)sub_empty;
    struct leptris_xpath_result* out = seq_new();
    if (!out) { free(str); free(sub); return NULL; }
    size_t len = strlen(str), slen = strlen(sub);
    if (slen == 0) {
        size_t i = 0, pos = 1;
        seq_push_num(out, (double)pos);
        while (i < len) {
            size_t st = fn40_cp_len((unsigned char)str[i]);
            i += st;
            if (i > len) i = len;
            pos++;
            seq_push_num(out, (double)pos);
        }
    } else {
        size_t i = 0, pos = 1;
        while (i + slen <= len) {
            if (memcmp(str + i, sub, slen) == 0)
                seq_push_num(out, (double)pos);
            size_t st = fn40_cp_len((unsigned char)str[i]);
            i += st;
            pos++;
        }
    }
    free(str);
    free(sub);
    return out;
}

/* ============================================================================
 * F&O 4.0 fn:dateTime-record family (#2612 slice 25)
 *   fn:parts-of-dateTime (§9.6.17), fn:build-dateTime (§9.4.2),
 *   fn:atomic-equal (§2.2.1), plus the record-field coercion helpers
 *   shared with the XPath 4.0 `but with` operator (§4.15.4).
 * ============================================================================ */

static const char* const k_dt_record_fields[] = {
    "year", "month", "day", "hours", "minutes", "seconds", "timezone"
};

int xp40_dt_field_is_name(const char* name) {
    if (!name) return 0;
    for (size_t i = 0;
         i < sizeof k_dt_record_fields / sizeof *k_dt_record_fields;
         i++)
        if (strcmp(name, k_dt_record_fields[i]) == 0) return 1;
    return 0;
}

static int dt_is_int_field(const char* field) {
    return field && (strcmp(field, "year") == 0 ||
                     strcmp(field, "month") == 0 ||
                     strcmp(field, "day") == 0 ||
                     strcmp(field, "hours") == 0 ||
                     strcmp(field, "minutes") == 0);
}

/* xs:integer lexical (optional sign + digits, whitespace trimmed) to
 * canonical integer string. 0 on a non-integer lexical. */
static int dt_int_lex(const char* s, char** out) {
    if (!s) return 0;
    while (isspace((unsigned char)*s)) s++;
    const char* e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1])) e--;
    const char* p = s;
    int neg = 0;
    if (p < e && (*p == '+' || *p == '-')) {
        neg = (*p == '-');
        p++;
    }
    if (e <= p) return 0;
    for (const char* q = p; q < e; q++)
        if (*q < '0' || *q > '9') return 0;
    while (p + 1 < e && *p == '0') p++;
    int zero = (*p == '0' && (e - p) == 1);
    size_t dl = (size_t)(e - p);
    char* o = (char*)malloc(dl + 2);
    if (!o) return 0;
    size_t w = 0;
    if (neg && !zero) o[w++] = '-';
    memcpy(o + w, p, dl);
    w += dl;
    o[w] = '\0';
    *out = o;
    return 1;
}

/* Canonical xs:decimal lexical (whitespace trimmed). NULL when the
 * lexical is not a valid decimal (no exponent form). */
static char* dt_dec_lex(const char* s) {
    if (!s) return NULL;
    while (isspace((unsigned char)*s)) s++;
    const char* e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1])) e--;
    if (e <= s) return NULL;
    return decimal_canonical(s, (size_t)(e - s));
}

/* canonical decimal -> canonical integer when the value is integral
 * (relabel xs:decimal -> xs:integer); 0 otherwise. */
static int dt_dec_integral_to_int(const char* dec, char** int_out) {
    if (!dec || !*dec) return 0;
    const char* dot = strchr(dec, '.');
    if (dot) {
        for (const char* q = dot + 1; *q; q++)
            if (*q != '0') return 0;
    }
    size_t n = dot ? (size_t)(dot - dec) : strlen(dec);
    if (n == 0 || n >= 64) return 0;
    char buf[64];
    memcpy(buf, dec, n);
    buf[n] = '\0';
    if (strcmp(buf, "-0") == 0) snprintf(buf, sizeof buf, "0");
    *int_out = leptris_strdup(buf);
    return *int_out != NULL;
}

/* Finite double -> canonical decimal (used for the implicit
 * xs:double -> xs:decimal coercion of the seconds field). */
static char* dt_dec_from_double(double d) {
    if (!isfinite(d)) return NULL;
    if (d == 0.0) return leptris_strdup("0");
    char raw[96];
    snprintf(raw, sizeof raw, "%.17g", d);
    if (strchr(raw, 'e') || strchr(raw, 'E')) {
        if (d == (double)(long long)d)
            snprintf(raw, sizeof raw, "%lld", (long long)d);
        else {
            char tmp[96];
            int ok = 0;
            for (int prec = 1; prec <= 15 && !ok; prec++) {
                snprintf(tmp, sizeof tmp, "%.*f", prec, d);
                if (strtod(tmp, NULL) == d) {
                    memcpy(raw, tmp, strlen(tmp) + 1);
                    ok = 1;
                }
            }
            if (!ok) return NULL;
        }
    }
    return decimal_canonical(raw, strlen(raw));
}

/* dayTimeDuration lexical -> offset minutes. Returns 1 on success,
 * 2 when the lexical carries years/months (an xs:duration outside the
 * xs:dayTimeDuration value space), 0 otherwise. Integral minutes
 * only (a timezone is always a whole number of minutes). */
static int dt_dur_to_minutes(const char* s, long* minutes) {
    if (!s) return 0;
    while (isspace((unsigned char)*s)) s++;
    const char* e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1])) e--;
    if (e <= s) return 0;
    char buf[96];
    size_t n = (size_t)(e - s);
    if (n >= sizeof buf) return 0;
    memcpy(buf, s, n);
    buf[n] = '\0';
    const char* p = buf;
    int neg = 0;
    if (*p == '-') { neg = 1; p++; }
    else if (*p == '+') p++;
    if (*p != 'P') return 0;
    p++;
    if (!*p) return 0;
    double total = 0;
    int any = 0, in_time = 0;
    while (*p) {
        if (*p == 'T') {
            if (in_time) return 0;
            in_time = 1;
            p++;
            continue;
        }
        char* end = NULL;
        double v = strtod(p, &end);
        if (end == p) return 0;
        char unit = *end;
        if (!in_time) {
            if (unit == 'Y' || unit == 'M') return 2;
            if (unit == 'W') return 0;
            if (unit != 'D') return 0;
            total += v * 86400.0;
        } else {
            if (unit == 'H') total += v * 3600.0;
            else if (unit == 'M') total += v * 60.0;
            else if (unit == 'S') total += v;
            else return 0;
        }
        any = 1;
        p = end + 1;
    }
    if (!any) return 0;
    if (neg) total = -total;
    double mins = total / 60.0;
    if (mins != floor(mins)) return 0;
    if (fabs(mins) > 1e9) return 0;
    *minutes = (long)mins;
    return 1;
}

/* Canonical xs:dayTimeDuration for an offset in minutes. */
static void dt_tz_dur_str(long mins, char* buf, size_t cap) {
    if (mins == 0) {
        snprintf(buf, cap, "PT0S");
        return;
    }
    long a = labs(mins), h = a / 60, m = a % 60;
    if (h && m)
        snprintf(buf, cap, "%sPT%ldH%ldM", mins < 0 ? "-" : "", h, m);
    else if (h)
        snprintf(buf, cap, "%sPT%ldH", mins < 0 ? "-" : "", h);
    else
        snprintf(buf, cap, "%sPT%ldM", mins < 0 ? "-" : "", m);
}

static char* dt_mark_encode(char mark, const char* body) {
    size_t bl = body ? strlen(body) : 0;
    char* out = (char*)malloc(bl + 3);
    if (!out) return NULL;
    out[0] = '\x03';
    out[1] = mark;
    if (bl) memcpy(out + 2, body, bl);
    out[2 + bl] = '\0';
    return out;
}

/* Coerce one stored map-entry value to a declared fn:dateTime-record
 * field (§9.3). `raw` may be NULL (absent), the "\x05" empty-sequence
 * carrier, a marked atomic value, or a plain lexical (xs:untypedAtomic
 * cast semantics). Returns 1 and the re-encoded canonical field value
 * (marked atom or "\x05"), 0 on a type/coercion error, -1 when a
 * timezone is outside the -PT14H..PT14H range (FODT0003). */
int xp40_dt_field_coerce(const char* field, const char* raw,
                         char** out_encoded) {
    *out_encoded = NULL;
    if (!raw) {
        *out_encoded = leptris_strdup("\x05");
        return 1;
    }
    if (raw[0] == '\x05') {
        char** items = NULL;
        size_t n = 0;
        if (!xpath_map_seq_items(raw, &items, &n)) return 0;
        if (n == 0) {
            free(items);
            *out_encoded = leptris_strdup("\x05");
            return 1;
        }
        if (n > 1) {
            for (size_t i = 0; i < n; i++) free(items[i]);
            free(items);
            return 0;
        }
        char* item = leptris_strdup(items[0] ? items[0] : "");
        free(items[0]);
        free(items);
        if (!item) return 0;
        int r = xp40_dt_field_coerce(field, item, out_encoded);
        free(item);
        return r;
    }
    char mark = 0;
    const char* lex = raw;
    if (raw[0] == '\x03' && raw[1] == 'P') {
        /* A node-valued field rides a pointer carrier: atomize the
         * node's string value (build-dateTime's map:build over nodes,
         * slice 27). */
        void* cn = xpath_carrier_node_of(raw);
        if (!cn) return 0;
        char* t = get_node_text(cn);
        if (!t) return 0;
        int r = xp40_dt_field_coerce(field, t, out_encoded);
        free(t);
        return r;
    }
    if (raw[0] == '\x03') {
        if (xpath_carrier_is_agg(raw) || xpath_carrier_is_fn(raw) ||
            strncmp(raw, "\x03SEQ", 4) == 0 || raw[1] == 'P')
            return 0;
        if (raw[1] == 'E' && (raw[2] == '\0' || raw[2] == '\x01' ||
                              raw[2] == '\x02')) {
            *out_encoded = leptris_strdup("\x05");
            return 1;
        }
        if (!map_atom_type_for_mark(raw[1])) return 0;
        mark = raw[1];
        lex = raw + 2;
    }
    if (dt_is_int_field(field)) {
        char* ic = NULL;
        if (mark == 0 || mark == 'N') {
            if (!dt_int_lex(lex, &ic)) return 0;
        } else if (mark == 'D') {
            char* dec = dt_dec_lex(lex);
            if (!dec) return 0;
            int ok = dt_dec_integral_to_int(dec, &ic);
            free(dec);
            if (!ok) return 0;
        } else {
            /* double/float/boolean/duration/calendar: not coercible to
             * an integer component (no implicit cast from xs:double). */
            return 0;
        }
        *out_encoded = dt_mark_encode('N', ic);
        free(ic);
        return *out_encoded != NULL;
    }
    if (strcmp(field, "seconds") == 0) {
        char* dec = NULL;
        if (mark == 0 || mark == 'N') {
            if (mark == 'N') {
                if (!dt_int_lex(lex, &dec)) return 0;
            } else {
                dec = dt_dec_lex(lex);
                if (!dec) return 0;
            }
        } else if (mark == 'D') {
            dec = dt_dec_lex(lex);
            if (!dec) return 0;
        } else if (mark == 'O' || mark == 'F') {
            char* end = NULL;
            double d = strtod(lex, &end);
            if (end == lex || !end || *end) return 0;
            if (!isfinite(d)) return 0;
            if (d == 0.0) dec = leptris_strdup("0");
            else {
                char* c = dt_dec_lex(lex);
                dec = c ? c : dt_dec_from_double(d);
                if (!dec) return 0;
            }
        } else {
            return 0;
        }
        *out_encoded = dt_mark_encode('D', dec);
        free(dec);
        return *out_encoded != NULL;
    }
    if (strcmp(field, "timezone") == 0) {
        if (mark && mark != 'd') return 0;
        long mins = 0;
        int r = dt_dur_to_minutes(lex, &mins);
        if (r != 1) return 0;   /* malformed or months-bearing */
        if (labs(mins) > 840) return -1;   /* FODT0003 */
        char dur[32];
        dt_tz_dur_str(mins, dur, sizeof dur);
        *out_encoded = dt_mark_encode('d', dur);
        return *out_encoded != NULL;
    }
    return 0;
}

/* ---- parts-of-dateTime component parsing ---- */

enum {
    DTP_DATETIME = 0, DTP_DATE, DTP_TIME, DTP_GYEAR, DTP_GYEARMONTH,
    DTP_GMONTH, DTP_GMONTHDAY, DTP_GDAY
};

typedef struct {
    int has_year, has_month, has_day, has_hours, has_minutes, has_seconds;
    long long year;
    int month, day, hours, minutes;
    char sec[64];   /* canonical decimal lexical */
    int has_tz;
    long tz_min;
} DtParts;

static int dt_is_leap(long long y) {
    return (y % 4 == 0 && (y % 100 != 0 || y % 400 == 0));
}

static int dt_max_day(int month, int has_year, long long year) {
    static const int mlen[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    if (month < 1 || month > 12) return 0;
    if (month == 2)
        return (has_year && dt_is_leap(year)) ? 29 : (has_year ? 28 : 29);
    return mlen[month - 1];
}

static int dt_field2(const char* p, int* out) {
    if (p[0] < '0' || p[0] > '9' || p[1] < '0' || p[1] > '9')
        return 0;
    *out = (p[0] - '0') * 10 + (p[1] - '0');
    return 1;
}

static int dt_parse_year_lex(const char** pp, long long* out) {
    const char* p = *pp;
    int neg = 0;
    if (*p == '-') { neg = 1; p++; }
    const char* d0 = p;
    long long v = 0;
    while (isdigit((unsigned char)*p)) {
        if (v > 10000000000000000LL) return 0;
        v = v * 10 + (*p - '0');
        p++;
    }
    if (p - d0 < 4) return 0;
    *out = neg ? -v : v;
    *pp = p;
    return 1;
}

/* Split the lexical value into its component fields. Returns 1 on a
 * well-formed lexical of the given kind. */
static int dt_parse_components(const char* s, int kind, DtParts* pt) {
    memset(pt, 0, sizeof(*pt));
    if (!s || !*s) return 0;
    size_t n = strlen(s);
    size_t body = n;
    /* timezone tail */
    if (n && s[n - 1] == 'Z') {
        pt->has_tz = 1;
        pt->tz_min = 0;
        body = n - 1;
    } else if (n >= 6) {
        const char* p = s + n - 6;
        if ((p[0] == '+' || p[0] == '-') && isdigit((unsigned char)p[1]) &&
            isdigit((unsigned char)p[2]) && p[3] == ':' &&
            isdigit((unsigned char)p[4]) &&
            isdigit((unsigned char)p[5])) {
            int oh = (p[1] - '0') * 10 + (p[2] - '0');
            int om = (p[4] - '0') * 10 + (p[5] - '0');
            if (oh > 14 || om > 59) return 0;
            long m = oh * 60 + om;
            pt->has_tz = 1;
            pt->tz_min = p[0] == '-' ? -m : m;
            body = n - 6;
        }
    }
    const char* p = s;
    const char* end = s + body;
    if (kind == DTP_DATETIME || kind == DTP_DATE ||
        kind == DTP_GYEAR || kind == DTP_GYEARMONTH) {
        if (!dt_parse_year_lex(&p, &pt->year)) return 0;
        pt->has_year = 1;
    } else if (kind == DTP_GMONTH || kind == DTP_GMONTHDAY) {
        if (end - p < 4 || p[0] != '-' || p[1] != '-') return 0;
        p += 2;
    } else if (kind == DTP_GDAY) {
        if (end - p < 5 || strncmp(p, "---", 3) != 0) return 0;
        p += 3;
    }
    if (kind == DTP_DATETIME || kind == DTP_DATE || kind == DTP_GMONTHDAY) {
        if (kind == DTP_DATETIME || kind == DTP_DATE) {
            if (p >= end || *p != '-') return 0;
            p++;
        }
        if (p + 2 > end || !dt_field2(p, &pt->month)) return 0;
        p += 2;
        pt->has_month = 1;
    } else if (kind == DTP_GYEARMONTH) {
        if (p >= end || *p != '-') return 0;
        p++;
        if (p + 2 > end || !dt_field2(p, &pt->month)) return 0;
        p += 2;
        pt->has_month = 1;
    } else if (kind == DTP_GMONTH) {
        if (p + 2 > end || !dt_field2(p, &pt->month)) return 0;
        p += 2;
        pt->has_month = 1;
    }
    if (kind == DTP_DATETIME || kind == DTP_DATE || kind == DTP_GMONTHDAY ||
        kind == DTP_GDAY) {
        if (kind == DTP_DATETIME || kind == DTP_DATE ||
            kind == DTP_GMONTHDAY) {
            if (p >= end || *p != '-') return 0;
            p++;
        }
        if (p + 2 > end || !dt_field2(p, &pt->day)) return 0;
        p += 2;
        pt->has_day = 1;
    }
    if (kind == DTP_DATETIME) {
        if (p >= end || *p != 'T') return 0;
        p++;
    }
    if (kind == DTP_DATETIME || kind == DTP_TIME) {
        if (end - p < 8) return 0;
        if (!dt_field2(p, &pt->hours) || p[2] != ':' ||
            !dt_field2(p + 3, &pt->minutes) || p[5] != ':')
            return 0;
        const char* sp = p + 6;
        /* seconds: two digits + optional fraction */
        if (sp + 2 > end || !isdigit((unsigned char)sp[0]) ||
            !isdigit((unsigned char)sp[1]))
            return 0;
        const char* se = sp + 2;
        if (se < end) {
            if (*se != '.') return 0;
            se++;
            const char* d0 = se;
            while (se < end && isdigit((unsigned char)*se)) se++;
            if (se == d0) return 0;
        }
        if (se != end) return 0;
        char secbuf[80];
        size_t sl = (size_t)(se - sp);
        if (sl >= sizeof secbuf) return 0;
        memcpy(secbuf, sp, sl);
        secbuf[sl] = '\0';
        char* canon = dt_dec_lex(secbuf);
        if (!canon) return 0;
        if (strlen(canon) >= sizeof pt->sec) {
            free(canon);
            return 0;
        }
        snprintf(pt->sec, sizeof pt->sec, "%s", canon);
        free(canon);
        pt->has_hours = pt->has_minutes = pt->has_seconds = 1;
        p = end;
    }
    if (p != end) return 0;
    /* midnight-as-24 normalization (XSD lexical alternate): xs:time
     * folds to 00:00:00; a dateTime rolls the date forward a day. */
    if (pt->has_hours && pt->hours == 24 && pt->minutes == 0 &&
        strcmp(pt->sec, "0") == 0) {
        if (kind == DTP_TIME) {
            pt->hours = 0;
        } else if (kind == DTP_DATETIME) {
            pt->hours = 0;
            long z = h_days_from_civil((int)pt->year, pt->month, pt->day);
            int ny, nm, nd;
            h_civil_from_days(z + 1, &ny, &nm, &nd);
            pt->year = ny;
            pt->month = nm;
            pt->day = nd;
        }
    }
    return 1;
}

static int dt_arg_empty_result(struct leptris_xpath_result* r) {
    if (!r) return 0;
    if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value) {
        XPathNodeSet* ns = r->value.nodeset_value;
        if (ns->count == 0) return 1;
        if (ns->count == 1) {
            const char* c = xpath_synth_content(ns->nodes[0]);
            if (c && c[0] == '\x03' && c[1] == 'E' &&
                (c[2] == '\0' || c[2] == '\x01' || c[2] == '\x02'))
                return 1;
        }
    }
    return 0;
}

/* Return the calendar-kind of a parts-of-dateTime argument and its
 * lexical value (caller frees *lex). 0 when the argument type is not
 * one of the eight Gregorian types (XPTY0004). */
static int dt_arg_kind(struct leptris_xpath_result* r, char** lex) {
    *lex = NULL;
    const char* at = r ? r->atomic_type : NULL;
    if (r && r->type == XPATH_RESULT_STRING) {
        const char* s = r->value.string_value ? r->value.string_value : "";
        if (!at) return -1;
        int kind = -1;
        if (strcmp(at, "xs:dateTime") == 0 ||
            strcmp(at, "xs:dateTimeStamp") == 0)
            kind = DTP_DATETIME;
        else if (strcmp(at, "xs:date") == 0) kind = DTP_DATE;
        else if (strcmp(at, "xs:time") == 0) kind = DTP_TIME;
        else if (strcmp(at, "xs:gYear") == 0) kind = DTP_GYEAR;
        else if (strcmp(at, "xs:gYearMonth") == 0) kind = DTP_GYEARMONTH;
        else if (strcmp(at, "xs:gMonth") == 0) kind = DTP_GMONTH;
        else if (strcmp(at, "xs:gMonthDay") == 0) kind = DTP_GMONTHDAY;
        else if (strcmp(at, "xs:gDay") == 0) kind = DTP_GDAY;
        if (kind < 0) return -1;
        *lex = leptris_strdup(s);
        return kind;
    }
    if (r && r->type == XPATH_RESULT_NODESET && r->value.nodeset_value &&
        r->value.nodeset_value->count == 1) {
        const char* mc =
            xpath_synth_content(r->value.nodeset_value->nodes[0]);
        if (mc && mc[0] == '\x03' && mc[1]) {
            int kind = -1;
            switch (mc[1]) {
                case 'T': kind = DTP_DATETIME; break;
                case 'E': kind = DTP_DATE; break;
                case 't': kind = DTP_TIME; break;
                case 'Y': kind = DTP_GYEAR; break;
                case 'J': kind = DTP_GYEARMONTH; break;
                case 'H': kind = DTP_GMONTH; break;
                case 'K': kind = DTP_GMONTHDAY; break;
                case 'Q': kind = DTP_GDAY; break;
                default: break;
            }
            if (kind >= 0) {
                *lex = leptris_strdup(mc + 2);
                return kind;
            }
        }
    }
    return -1;
}

/* fn:parts-of-dateTime (F&O 4.0 §9.6.17). */
static struct leptris_xpath_result* fn_parts_of_datetime(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    (void)n;
    struct leptris_xpath_result* arg = xpath_evaluate(ctx, args[0]);
    if (!arg) return NULL;
    if (dt_arg_empty_result(arg)) {
        leptris_xpath_result_free(arg);
        return seq_new();
    }
    char* lex = NULL;
    int kind = dt_arg_kind(arg, &lex);
    leptris_xpath_result_free(arg);
    if (kind < 0 || !lex) {
        free(lex);
        return fn40_err(ctx, "XPTY0004",
                        "parts-of-dateTime: argument is not a Gregorian value");
    }
    DtParts pt;
    if (!dt_parse_components(lex, kind, &pt)) {
        free(lex);
        return fn40_err(ctx, "XPTY0004",
                        "parts-of-dateTime: malformed Gregorian lexical");
    }
    free(lex);
    /* Map entries in canonical key order (map constructors sort keys):
     * day, hours, minutes, month, seconds, timezone, year. */
    MapEntries e = {0};
    char numbuf[32];
#define DT_PUSH_BIND(KEY, BODY)                                        \
    do {                                                               \
        map_entries_push(&e, KEY, strlen(KEY), BODY, strlen(BODY));    \
    } while (0)
    {
        char* v = pt.has_day
            ? (snprintf(numbuf, sizeof numbuf, "\x03N%d", pt.day),
               leptris_strdup(numbuf))
            : leptris_strdup("\x05");
        DT_PUSH_BIND("day", v);
        free(v);
    }
    {
        char* v = pt.has_hours
            ? (snprintf(numbuf, sizeof numbuf, "\x03N%d", pt.hours),
               leptris_strdup(numbuf))
            : leptris_strdup("\x05");
        DT_PUSH_BIND("hours", v);
        free(v);
    }
    {
        char* v = pt.has_minutes
            ? (snprintf(numbuf, sizeof numbuf, "\x03N%d", pt.minutes),
               leptris_strdup(numbuf))
            : leptris_strdup("\x05");
        DT_PUSH_BIND("minutes", v);
        free(v);
    }
    {
        char* v = pt.has_month
            ? (snprintf(numbuf, sizeof numbuf, "\x03N%d", pt.month),
               leptris_strdup(numbuf))
            : leptris_strdup("\x05");
        DT_PUSH_BIND("month", v);
        free(v);
    }
    {
        char* v = pt.has_seconds ? dt_mark_encode('D', pt.sec)
                                 : leptris_strdup("\x05");
        DT_PUSH_BIND("seconds", v);
        free(v);
    }
    {
        char* v;
        if (pt.has_tz) {
            char dur[32];
            dt_tz_dur_str(pt.tz_min, dur, sizeof dur);
            v = dt_mark_encode('d', dur);
        } else {
            v = leptris_strdup("\x05");
        }
        DT_PUSH_BIND("timezone", v);
        free(v);
    }
    {
        char* v;
        if (pt.has_year) {
            snprintf(numbuf, sizeof numbuf, "\x03N%lld", pt.year);
            v = leptris_strdup(numbuf);
        } else {
            v = leptris_strdup("\x05");
        }
        DT_PUSH_BIND("year", v);
        free(v);
    }
#undef DT_PUSH_BIND
    struct leptris_xpath_result* out = xpath_map_value(&e);
    map_entries_free(&e);
    return out;
}

/* ---- fn:build-dateTime (§9.4.2) ---- */

/* Format a canonical integer year with at least 4 digits and a leading
 * '-' for negative values (proleptic Gregorian, year zero allowed). */
static void dt_year_format(const char* canon, char* buf, size_t cap) {
    int neg = canon && canon[0] == '-';
    const char* d = canon ? canon + neg : "0";
    size_t dl = strlen(d);
    size_t pad = dl < 4 ? 4 - dl : 0;
    size_t w = 0;
    if (neg && w + 1 < cap) buf[w++] = '-';
    for (size_t i = 0; i < pad && w + 1 < cap; i++) buf[w++] = '0';
    for (size_t i = 0; i < dl && w + 1 < cap; i++) buf[w++] = d[i];
    buf[w] = '\0';
}

/* Canonical decimal seconds -> "ss[.fff]" with 2 integer digits. */
static void dt_sec_format(const char* canon, char* buf, size_t cap) {
    const char* s = canon ? canon : "0";
    int neg = s[0] == '-';
    if (neg) s++;
    const char* dot = strchr(s, '.');
    char ib[24];
    size_t il = dot ? (size_t)(dot - s) : strlen(s);
    if (il >= sizeof ib) il = sizeof ib - 1;
    memcpy(ib, s, il);
    ib[il] = '\0';
    long iv = strtol(ib, NULL, 10);
    if (neg)
        snprintf(buf, cap, "-%02ld%s", iv, dot ? dot : "");
    else
        snprintf(buf, cap, "%02ld%s", iv, dot ? dot : "");
}

static struct leptris_xpath_result* fn_build_datetime(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    (void)n;
    struct leptris_xpath_result* arg = xpath_evaluate(ctx, args[0]);
    if (!arg) return NULL;
    if (dt_arg_empty_result(arg)) {
        leptris_xpath_result_free(arg);
        return seq_new();
    }
    if (arg->type != XPATH_RESULT_NODESET || !arg->value.nodeset_value ||
        arg->value.nodeset_value->count != 1) {
        leptris_xpath_result_free(arg);
        return fn40_err(ctx, "XPTY0004",
                        "build-dateTime: argument is not a dateTime-record");
    }
    const char* content =
        xpath_synth_content(arg->value.nodeset_value->nodes[0]);
    if (!content || !xpath_carrier_is_map(content)) {
        leptris_xpath_result_free(arg);
        return fn40_err(ctx, "XPTY0004",
                        "build-dateTime: argument is not a dateTime-record");
    }
    char** keys = NULL;
    char** vals = NULL;
    size_t nk = 0;
    if (!xpath_agg_entries_raw(content, &keys, &vals, &nk)) {
        leptris_xpath_result_free(arg);
        return fn40_err(ctx, "XPTY0004",
                        "build-dateTime: undecodable record");
    }
    /* Surplus entries are rejected (coercion to the record type). */
    for (size_t i = 0; i < nk; i++) {
        if (!xp40_dt_field_is_name(keys[i])) {
            for (size_t j = 0; j < nk; j++) {
                free(keys[j]);
                free(vals[j]);
            }
            free(keys);
            free(vals);
            leptris_xpath_result_free(arg);
            return fn40_err(ctx, "XPTY0004",
                            "build-dateTime: undeclared field");
        }
    }
    char* enc[7] = { NULL, NULL, NULL, NULL, NULL, NULL, NULL };
    int rc = 1;
    for (int f = 0; f < 7 && rc > 0; f++) {
        const char* raw = NULL;
        for (size_t i = 0; i < nk; i++) {
            if (strcmp(keys[i], k_dt_record_fields[f]) == 0) {
                raw = vals[i];
                break;
            }
        }
        int r = xp40_dt_field_coerce(k_dt_record_fields[f], raw, &enc[f]);
        if (r <= 0) rc = r;
    }
    for (size_t i = 0; i < nk; i++) {
        free(keys[i]);
        free(vals[i]);
    }
    free(keys);
    free(vals);
    leptris_xpath_result_free(arg);
    if (rc < 0) {
        for (int f = 0; f < 7; f++) free(enc[f]);
        return fn40_err(ctx, "FODT0003",
                        "build-dateTime: timezone out of range");
    }
    if (rc == 0) {
        for (int f = 0; f < 7; f++) free(enc[f]);
        return fn40_err(ctx, "XPTY0004",
                        "build-dateTime: component not coercible to its type");
    }
    /* presence flags: year(0) month(1) day(2) hours(3) minutes(4)
     * seconds(5) timezone(6) */
    int has[7];
    for (int f = 0; f < 7; f++)
        has[f] = enc[f] && enc[f][0] == '\x03';
    int has_y = has[0], has_mo = has[1], has_d = has[2];
    int has_h = has[3], has_mi = has[4], has_s = has[5];
    int has_tz = has[6];
    int is_dt = has_y && has_mo && has_d && has_h && has_mi && has_s;
    int is_date = has_y && has_mo && has_d && !has_h && !has_mi && !has_s;
    int is_time = !has_y && !has_mo && !has_d && has_h && has_mi && has_s;
    int is_gy = has_y && !has_mo && !has_d && !has_h && !has_mi && !has_s;
    int is_gym = has_y && has_mo && !has_d && !has_h && !has_mi && !has_s;
    int is_gm = !has_y && has_mo && !has_d && !has_h && !has_mi && !has_s;
    int is_gmd = !has_y && has_mo && has_d && !has_h && !has_mi && !has_s;
    int is_gd = !has_y && !has_mo && has_d && !has_h && !has_mi && !has_s;
    if (!is_dt && !is_date && !is_time && !is_gy && !is_gym && !is_gm &&
        !is_gmd && !is_gd) {
        for (int f = 0; f < 7; f++) free(enc[f]);
        return fn40_err(ctx, "FODT0005",
                        "build-dateTime: invalid set of non-empty fields");
    }
    /* component range validation (FORG0001) */
    long long year = 0;
    int month = 0, day = 0, hours = 0, minutes = 0;
    if (has_y) year = strtoll(enc[0] + 2, NULL, 10);
    if (has_mo) month = (int)strtol(enc[1] + 2, NULL, 10);
    if (has_d) day = (int)strtol(enc[2] + 2, NULL, 10);
    if (has_h) hours = (int)strtol(enc[3] + 2, NULL, 10);
    if (has_mi) minutes = (int)strtol(enc[4] + 2, NULL, 10);
    int bad_range = 0;
    if (has_mo && (month < 1 || month > 12)) bad_range = 1;
    if (has_h && (hours < 0 || hours > 23)) bad_range = 1;
    if (has_mi && (minutes < 0 || minutes > 59)) bad_range = 1;
    if (has_s) {
        const char* sec = enc[5] + 2;
        if (sec[0] == '-') bad_range = 1;
        else {
            const char* dot = strchr(sec, '.');
            char ib[24];
            size_t il = dot ? (size_t)(dot - sec) : strlen(sec);
            if (il >= sizeof ib) il = sizeof ib - 1;
            memcpy(ib, sec, il);
            ib[il] = '\0';
            long sv = strtol(ib, NULL, 10);
            if (sv < 0 || sv > 59) bad_range = 1;
        }
    }
    if (has_d && !bad_range) {
        int md;
        if (has_mo)
            md = dt_max_day(month, has_y, year);
        else
            md = 31;
        if (day < 1 || day > md) bad_range = 1;
    } else if (has_d && (day < 1 || day > 31)) {
        bad_range = 1;
    }
    if (bad_range) {
        for (int f = 0; f < 7; f++) free(enc[f]);
        return fn40_err(ctx, "FORG0001",
                        "build-dateTime: component value out of range");
    }
    /* compose the canonical lexical */
    char ybuf[48] = "", tzbuf[12] = "";
    if (has_y) dt_year_format(enc[0] + 2, ybuf, sizeof ybuf);
    if (has_tz) {
        long mins = 0;
        if (dt_dur_to_minutes(enc[6] + 2, &mins) != 1) {
            for (int f = 0; f < 7; f++) free(enc[f]);
            return fn40_err(ctx, "XPTY0004",
                            "build-dateTime: bad timezone");
        }
        if (mins == 0)
            snprintf(tzbuf, sizeof tzbuf, "Z");
        else
            snprintf(tzbuf, sizeof tzbuf, "%c%02ld:%02ld",
                     mins < 0 ? '-' : '+', labs(mins) / 60,
                     labs(mins) % 60);
    }
    char secbuf[96] = "";
    if (has_s) dt_sec_format(enc[5] + 2, secbuf, sizeof secbuf);
    char outbuf[256];
    const char* atype = NULL;
    if (is_dt) {
        snprintf(outbuf, sizeof outbuf, "%s-%02d-%02dT%02d:%02d:%s%s",
                 ybuf, month, day, hours, minutes, secbuf, tzbuf);
        atype = has_tz ? "xs:dateTimeStamp" : "xs:dateTime";
    } else if (is_date) {
        snprintf(outbuf, sizeof outbuf, "%s-%02d-%02d%s", ybuf, month,
                 day, tzbuf);
        atype = "xs:date";
    } else if (is_time) {
        snprintf(outbuf, sizeof outbuf, "%02d:%02d:%s%s", hours, minutes,
                 secbuf, tzbuf);
        atype = "xs:time";
    } else if (is_gy) {
        snprintf(outbuf, sizeof outbuf, "%s%s", ybuf, tzbuf);
        atype = "xs:gYear";
    } else if (is_gym) {
        snprintf(outbuf, sizeof outbuf, "%s-%02d%s", ybuf, month, tzbuf);
        atype = "xs:gYearMonth";
    } else if (is_gm) {
        snprintf(outbuf, sizeof outbuf, "--%02d%s", month, tzbuf);
        atype = "xs:gMonth";
    } else if (is_gmd) {
        snprintf(outbuf, sizeof outbuf, "--%02d-%02d%s", month, day, tzbuf);
        atype = "xs:gMonthDay";
    } else {
        snprintf(outbuf, sizeof outbuf, "---%02d%s", day, tzbuf);
        atype = "xs:gDay";
    }
    for (int f = 0; f < 7; f++) free(enc[f]);
    struct leptris_xpath_result* out =
        xpath_result_new(XPATH_RESULT_STRING);
    if (!out) return NULL;
    out->value.string_value = leptris_strdup(outbuf);
    out->atomic_type = atype;
    return out;
}

/* ---- fn:atomic-equal (§2.2.1) ---- */

/* Type class for atomic-equal: 0 string, 1 numeric, 2 boolean,
 * 3 dateTime, 4 date, 5 time, 6 duration, 7 other. */
static int dt_eq_class(const char* ty) {
    if (!ty) return 0;
    if (strcmp(ty, "xs:string") == 0 || strcmp(ty, "xs:anyURI") == 0 ||
        strcmp(ty, "xs:untypedAtomic") == 0)
        return 0;
    if (strcmp(ty, "xs:integer") == 0 || strcmp(ty, "xs:decimal") == 0 ||
        strcmp(ty, "xs:double") == 0 || strcmp(ty, "xs:float") == 0 ||
        strstr(ty, "Integer") != NULL || strcmp(ty, "xs:int") == 0 ||
        strcmp(ty, "xs:long") == 0 || strcmp(ty, "xs:short") == 0 ||
        strcmp(ty, "xs:byte") == 0)
        return 1;
    if (strcmp(ty, "xs:boolean") == 0) return 2;
    if (strcmp(ty, "xs:dateTime") == 0 ||
        strcmp(ty, "xs:dateTimeStamp") == 0)
        return 3;
    if (strcmp(ty, "xs:date") == 0) return 4;
    if (strcmp(ty, "xs:time") == 0) return 5;
    if (strcmp(ty, "xs:duration") == 0 ||
        strcmp(ty, "xs:dayTimeDuration") == 0 ||
        strcmp(ty, "xs:yearMonthDuration") == 0)
        return 6;
    return 7;
}

static void dt_item_lex(struct leptris_xpath_result* r, char** lex_out,
                        const char** ty_out) {
    *lex_out = NULL;
    *ty_out = NULL;
    if (!r) return;
    if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value &&
        r->value.nodeset_value->count > 0) {
        void* nd = r->value.nodeset_value->nodes[0];
        const char* c = xpath_synth_content(nd);
        if (c) {
            const char* mt = NULL;
            char* clean = xpath_map_value_decode_atom(c, &mt);
            *lex_out = clean;
            *ty_out = mt ? mt : (r->atomic_type ? r->atomic_type : "xs:string");
            return;
        }
        *lex_out = get_node_text(nd);
        *ty_out = "xs:untypedAtomic";
        return;
    }
    if (r->type == XPATH_RESULT_NUMBER) {
        *lex_out = xpath_to_string(r);
        *ty_out = r->atomic_type
                      ? r->atomic_type
                      : (r->is_int ? "xs:integer" : "xs:decimal");
    } else if (r->type == XPATH_RESULT_BOOLEAN) {
        *lex_out = leptris_strdup(r->value.boolean_value ? "true" : "false");
        *ty_out = "xs:boolean";
    } else if (r->type == XPATH_RESULT_STRING) {
        *lex_out = leptris_strdup(r->value.string_value
                                      ? r->value.string_value : "");
        *ty_out = r->atomic_type ? r->atomic_type : "xs:string";
    }
}

/* Seconds since the epoch for a dateTime/date lexical (timezone
 * normalized); returns 0 when unparseable. */
static int dt_instant_of(const char* lex, int cls, double* out) {
    if (!lex) return 0;
    if (cls == 5) {
        double cyc = 0;
        if (!leptris_time_norm_seconds(lex, &cyc, NULL)) return 0;
        *out = cyc;
        return 1;
    }
    int y = 0, mo = 0, d = 0, h = 0, mi = 0;
    double se = 0;
    long off = 0;
    int has_off = 0;
    if (!h_dt_parse(lex, &y, &mo, &d, &h, &mi, &se, &off, &has_off))
        return 0;
    if (cls == 4) { h = mi = 0; se = 0; }
    long days = h_days_from_civil(y, mo, d);
    *out = (double)days * 86400.0 + h * 3600.0 + mi * 60.0 + se -
           (has_off ? (double)off * 60.0 : 0.0);
    return 1;
}

static struct leptris_xpath_result* fn_atomic_equal(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    (void)n;
    struct leptris_xpath_result* a = xpath_evaluate(ctx, args[0]);
    if (!a) return NULL;
    struct leptris_xpath_result* b = xpath_evaluate(ctx, args[1]);
    if (!b) { leptris_xpath_result_free(a); return NULL; }
    int ea = dt_arg_empty_result(a), eb = dt_arg_empty_result(b);
    int eq = 0;
    if (ea || eb) {
        eq = (ea && eb);
    } else {
        char *la = NULL, *lb = NULL;
        const char *ta = NULL, *tb = NULL;
        dt_item_lex(a, &la, &ta);
        dt_item_lex(b, &lb, &tb);
        if (la && lb) {
            int ca = dt_eq_class(ta), cb = dt_eq_class(tb);
            if (ca != cb) {
                /* an untyped (no atomic_type) result compares by its
                 * lexical form when the spellings agree; otherwise
                 * values of different type classes are unequal */
                eq = (ca == 0 || cb == 0) && strcmp(la, lb) == 0;
            } else if (ca == 3 || ca == 4 || ca == 5) {
                double ia = 0, ib = 0;
                if (dt_instant_of(la, ca, &ia) &&
                    dt_instant_of(lb, cb, &ib))
                    eq = (ia == ib);
                else
                    eq = strcmp(la, lb) == 0;
            } else if (ca == 1) {
                char *e1 = NULL, *e2 = NULL;
                double da = strtod(la, &e1), db = strtod(lb, &e2);
                if (isnan(da) && isnan(db)) eq = 1;
                else if (isnan(da) || isnan(db)) eq = 0;
                else eq = (da == db);
            } else if (ta && tb &&
                       (strcmp(ta, "xs:hexBinary") == 0 ||
                        strcmp(ta, "xs:base64Binary") == 0) &&
                       (strcmp(tb, "xs:hexBinary") == 0 ||
                        strcmp(tb, "xs:base64Binary") == 0)) {
                /* binary value space: octets across both families */
                eq = xpath_binary_lexical_equal(
                    strcmp(ta, "xs:base64Binary") == 0, la,
                    strcmp(tb, "xs:base64Binary") == 0, lb);
            } else {
                eq = strcmp(la, lb) == 0;
            }
        }
        free(la);
        free(lb);
    }
    leptris_xpath_result_free(a);
    leptris_xpath_result_free(b);
    struct leptris_xpath_result* out =
        xpath_result_new(XPATH_RESULT_BOOLEAN);
    if (out) out->value.boolean_value = eq;
    return out;
}

/* ============================================================================
 * F&O 4.0 CSV functions (#2612 slice 26): fn:parse-csv (§17.5),
 * fn:csv-to-xml (§17.5.2) and fn:csv-doc (§17.5.3).
 * ========================================================================== */

static void csv_err(XPathContext* ctx, const char* code, const char* msg) {
    if (!ctx) return;
    snprintf(ctx->error_code, sizeof(ctx->error_code), "%s",
             code ? code : "");
    snprintf(ctx->error_msg, sizeof(ctx->error_msg), "%s",
             msg ? msg : "");
}

typedef struct {
    char** f;
    size_t n;
} CsvRow;

typedef struct {
    CsvRow* rows;
    size_t n;
} CsvRows;

static void csv_row_clear(CsvRow* row) {
    if (!row) return;
    for (size_t i = 0; i < row->n; i++) free(row->f[i]);
    free(row->f);
    row->f = NULL;
    row->n = 0;
}

static void csv_rows_free(CsvRows* rows) {
    if (!rows) return;
    for (size_t i = 0; i < rows->n; i++) csv_row_clear(&rows->rows[i]);
    free(rows->rows);
    rows->rows = NULL;
    rows->n = 0;
}

static int csv_row_push(CsvRow* row, const char* s, size_t n) {
    char* cp = (char*)malloc(n + 1);
    if (!cp) return 0;
    if (n) memcpy(cp, s, n);
    cp[n] = '\0';
    char** nf = (char**)realloc(row->f, (row->n + 1) * sizeof(char*));
    if (!nf) {
        free(cp);
        return 0;
    }
    row->f = nf;
    row->f[row->n++] = cp;
    return 1;
}

static int csv_rows_push(CsvRows* rows, CsvRow row) {
    CsvRow* nr = (CsvRow*)realloc(rows->rows,
                                  (rows->n + 1) * sizeof(CsvRow));
    if (!nr) return 0;
    rows->rows = nr;
    rows->rows[rows->n++] = row;
    return 1;
}

typedef struct {
    char sep[8];
    size_t sep_len;
    char quote[8];
    size_t quote_len;
    char comment[8];
    size_t comment_len;
    int has_comment;
    int trim_ws;
    int trim_rows;
    int header_mode; /* 0 none, 1 auto, 2 explicit */
    char** header_names;
    size_t n_header_names;
    int has_select;
    long long* sel;
    size_t n_sel;
} CsvOpts;

static void csv_opts_init(CsvOpts* o) {
    memset(o, 0, sizeof(*o));
    o->sep[0] = ',';
    o->sep_len = 1;
    o->quote[0] = '"';
    o->quote_len = 1;
    o->header_mode = 0;
}

static int csv_parse_header_opt(XPathContext* ctx, const char* raw,
                                CsvOpts* o) {
    if (!raw) return 1;
    int hb = 0;
    if (map_bool_raw(raw, &hb)) {
        o->header_mode = hb ? 1 : 0;
        return 1;
    }
    o->header_mode = 2;
    char** items = NULL;
    size_t n = 0;
    if (raw[0] == '\x05') {
        if (!xpath_map_seq_items(raw, &items, &n)) {
            csv_err(ctx, "XPTY0004", "header must be boolean or string*");
            return 0;
        }
    } else {
        items = (char**)calloc(1, sizeof(char*));
        if (!items) return 0;
        items[0] = leptris_strdup(raw);
        n = 1;
    }
    o->header_names = items;
    o->n_header_names = n;
    return 1;
}

static int csv_parse_select_opt(XPathContext* ctx, const char* raw,
                                CsvOpts* o) {
    if (!raw) return 1;
    char** items = NULL;
    size_t n = 0;
    if (raw[0] == '\x05') {
        if (!xpath_map_seq_items(raw, &items, &n)) {
            csv_err(ctx, "XPTY0004",
                    "select-columns must be a sequence of integers");
            return 0;
        }
    } else {
        items = (char**)calloc(1, sizeof(char*));
        if (!items) return 0;
        items[0] = leptris_strdup(raw);
        n = 1;
    }
    long long* sel = n ? (long long*)calloc(n, sizeof(long long)) : NULL;
    int ok = sel != NULL || n == 0;
    for (size_t i = 0; i < n; i++) {
        const char* v = items[i] ? items[i] : "";
        if (v[0] == '\x03' && v[1] &&
            (v[1] == 'N' || v[1] == 'D' || v[1] == 'O' ||
             (v[1] == 'F' && v[2] != 'N' && v[2] != 'R')))
            v += 2;
        char* end = NULL;
        long long k = strtoll(v, &end, 10);
        if (ok && (end == v || (end && *end != '\0'))) {
            csv_err(ctx, "XPTY0004",
                    "select-columns must be a sequence of integers");
            ok = 0;
        } else if (ok) {
            sel[i] = k;
        }
        free(items[i]);
    }
    free(items);
    if (!ok) {
        free(sel);
        return 0;
    }
    o->sel = sel;
    o->n_sel = n;
    o->has_select = 1;
    return 1;
}

static void csv_opts_free(CsvOpts* o) {
    for (size_t i = 0; i < o->n_header_names; i++)
        free(o->header_names[i]);
    free(o->header_names);
    free(o->sel);
    o->header_names = NULL;
    o->sel = NULL;
    o->n_header_names = 0;
    o->n_sel = 0;
}

static int utf8_cp_len(const char* s, size_t n) {
    if (n == 0) return 0;
    unsigned char c = (unsigned char)s[0];
    size_t l;
    if (c < 0x80) l = 1;
    else if ((c & 0xE0) == 0xC0) l = 2;
    else if ((c & 0xF0) == 0xE0) l = 3;
    else if ((c & 0xF8) == 0xF0) l = 4;
    else return 0;
    if (l != n) return 0;
    for (size_t i = 1; i < l; i++)
        if (((unsigned char)s[i] & 0xC0) != 0x80) return 0;
    return (int)l;
}

static int csv_set_char_option(XPathContext* ctx, const char* name,
                               const char* raw, char out[8],
                               size_t* out_len) {
    if (!raw || raw[0] == '\x05' || utf8_cp_len(raw, strlen(raw)) <= 0) {
        char msg[96];
        snprintf(msg, sizeof(msg),
                 "%s must be a single character", name);
        csv_err(ctx, "FOCV0002", msg);
        return 0;
    }
    if (strcmp(raw, "\n") == 0 || strcmp(raw, "\r") == 0) {
        char msg[96];
        snprintf(msg, sizeof(msg),
                 "%s must not be a newline", name);
        csv_err(ctx, "FOCV0002", msg);
        return 0;
    }
    size_t n = strlen(raw);
    memcpy(out, raw, n);
    out[n] = '\0';
    *out_len = n;
    return 1;
}

static int csv_bool_value(const char* raw, int* out) {
    if (!raw) { *out = 0; return 1; }
    return map_bool_raw(raw, out);
}

static int csv_parse_options(XPathContext* ctx, const char* mapcontent,
                             CsvOpts* o) {
    MapEntries me = {0};
    if (mapcontent) map_entries_decode(&me, mapcontent + 4);
    int ok = 1;
    for (size_t i = 0; i < me.n && ok; i++) {
        const char* k = me.k[i];
        const char* v = me.v[i];
        if (strcmp(k, "separator") == 0 ||
            strcmp(k, "quote-character") == 0 ||
            strcmp(k, "comment-marker") == 0) {
            char tmp[8];
            size_t tl = 0;
            if (!csv_set_char_option(ctx, k, v, tmp, &tl)) {
                ok = 0;
                break;
            }
            if (strcmp(k, "separator") == 0) {
                memcpy(o->sep, tmp, tl + 1);
                o->sep_len = tl;
            } else if (strcmp(k, "quote-character") == 0) {
                memcpy(o->quote, tmp, tl + 1);
                o->quote_len = tl;
            } else {
                memcpy(o->comment, tmp, tl + 1);
                o->comment_len = tl;
                o->has_comment = 1;
            }
        } else if (strcmp(k, "trim-whitespace") == 0) {
            int b = 0;
            if (!csv_bool_value(v, &b)) {
                csv_err(ctx, "XPTY0004",
                        "trim-whitespace must be a boolean");
                ok = 0;
                break;
            }
            o->trim_ws = b;
        } else if (strcmp(k, "trim-rows") == 0) {
            int b = 0;
            if (!csv_bool_value(v, &b)) {
                csv_err(ctx, "XPTY0004", "trim-rows must be a boolean");
                ok = 0;
                break;
            }
            o->trim_rows = b;
        } else if (strcmp(k, "header") == 0) {
            if (!csv_parse_header_opt(ctx, v, o)) {
                ok = 0;
                break;
            }
        } else if (strcmp(k, "select-columns") == 0) {
            if (!csv_parse_select_opt(ctx, v, o)) {
                ok = 0;
                break;
            }
        } else {
            csv_err(ctx, "XPTY0004", "unknown parse-csv option");
            ok = 0;
            break;
        }
    }
    map_entries_free(&me);
    if (!ok) return 0;
    if (o->sep_len == o->quote_len &&
        memcmp(o->sep, o->quote, o->sep_len) == 0) {
        csv_err(ctx, "FOCV0002",
                "separator and quote-character must differ");
        return 0;
    }
    if (o->has_comment) {
        if (o->comment_len == o->sep_len &&
            memcmp(o->comment, o->sep, o->comment_len) == 0) {
            csv_err(ctx, "FOCV0002",
                    "comment-marker and separator must differ");
            return 0;
        }
        if (o->comment_len == o->quote_len &&
            memcmp(o->comment, o->quote, o->comment_len) == 0) {
            csv_err(ctx, "FOCV0002",
                    "comment-marker and quote-character must differ");
            return 0;
        }
    }
    return 1;
}

static int csv_buf_put(char** b, size_t* len, size_t* cap,
                       const char* s, size_t n) {
    while (*len + n + 1 > *cap) {
        size_t nc = *cap ? *cap * 2 : 32;
        while (nc < *len + n + 1) nc *= 2;
        char* nb = (char*)realloc(*b, nc);
        if (!nb) return 0;
        *b = nb;
        *cap = nc;
    }
    if (n) memcpy(*b + *len, s, n);
    *len += n;
    (*b)[*len] = '\0';
    return 1;
}

static int csv_is_ws_c(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static int csv_tokenize(XPathContext* ctx, const char* s, size_t len,
                        const CsvOpts* o, CsvRows* out) {
    size_t i = 0;
    while (i < len) {
        if (o->has_comment && o->comment_len &&
            i + o->comment_len <= len &&
            memcmp(s + i, o->comment, o->comment_len) == 0) {
            while (i < len && s[i] != '\r' && s[i] != '\n') i++;
            if (i < len) {
                if (s[i] == '\r') {
                    i++;
                    if (i < len && s[i] == '\n') i++;
                } else {
                    i++;
                }
            }
            continue;
        }
        if (s[i] == '\r' || s[i] == '\n') {
            CsvRow empty = {0};
            if (!csv_rows_push(out, empty)) {
                csv_rows_free(out);
                return 0;
            }
            if (s[i] == '\r') {
                i++;
                if (i < len && s[i] == '\n') i++;
            } else {
                i++;
            }
            continue;
        }
        CsvRow row = {0};
        int only_ws = 1;
        int ended_delim = 0;
        int oom = 0;
        for (;;) {
            char* fb = NULL;
            size_t fl = 0, fcap = 0;
            int quoted = 0;
            if (o->quote_len && i + o->quote_len <= len &&
                memcmp(s + i, o->quote, o->quote_len) == 0) {
                quoted = 1;
                i += o->quote_len;
                int closed = 0;
                while (i < len) {
                    if (o->quote_len && i + o->quote_len <= len &&
                        memcmp(s + i, o->quote, o->quote_len) == 0) {
                        if (i + 2 * o->quote_len <= len &&
                            memcmp(s + i + o->quote_len, o->quote,
                                   o->quote_len) == 0) {
                            if (!csv_buf_put(&fb, &fl, &fcap, o->quote,
                                             o->quote_len)) {
                                oom = 1;
                                break;
                            }
                            i += 2 * o->quote_len;
                            continue;
                        }
                        i += o->quote_len;
                        closed = 1;
                        break;
                    }
                    if (s[i] == '\r') {
                        if (!csv_buf_put(&fb, &fl, &fcap, "\n", 1)) {
                            oom = 1;
                            break;
                        }
                        i++;
                        if (i < len && s[i] == '\n') i++;
                        continue;
                    }
                    if (!csv_buf_put(&fb, &fl, &fcap, s + i, 1)) {
                        oom = 1;
                        break;
                    }
                    i++;
                }
                if (oom) {
                    free(fb);
                    csv_row_clear(&row);
                    csv_rows_free(out);
                    return 0;
                }
                if (!closed) {
                    free(fb);
                    csv_row_clear(&row);
                    csv_rows_free(out);
                    csv_err(ctx, "FOCV0001",
                            "unclosed quoted field");
                    return 0;
                }
                if (i < len) {
                    int at_sep = o->sep_len &&
                                 i + o->sep_len <= len &&
                                 memcmp(s + i, o->sep,
                                        o->sep_len) == 0;
                    if (!at_sep && s[i] != '\r' && s[i] != '\n') {
                        free(fb);
                        csv_row_clear(&row);
                        csv_rows_free(out);
                        csv_err(ctx, "FOCV0001",
                                "unexpected character after closing "
                                "quote");
                        return 0;
                    }
                }
            } else {
                size_t start = i;
                while (i < len && s[i] != '\r' && s[i] != '\n' &&
                       !(o->sep_len && i + o->sep_len <= len &&
                         memcmp(s + i, o->sep, o->sep_len) == 0))
                    i++;
                const char* fp = s + start;
                size_t fpl = i - start;
                if (o->trim_ws) {
                    while (fpl && (fp[0] == ' ' || fp[0] == '\t')) {
                        fp++;
                        fpl--;
                    }
                    while (fpl &&
                           (fp[fpl - 1] == ' ' || fp[fpl - 1] == '\t'))
                        fpl--;
                }
                if (!csv_buf_put(&fb, &fl, &fcap, fp, fpl)) {
                    oom = 1;
                    free(fb);
                    csv_row_clear(&row);
                    csv_rows_free(out);
                    return 0;
                }
            }
            if (quoted) {
                only_ws = 0;
            } else {
                for (size_t k = 0; k < fl; k++)
                    if (!csv_is_ws_c(fb[k])) {
                        only_ws = 0;
                        break;
                    }
            }
            if (!csv_row_push(&row, fb ? fb : "", fl)) {
                free(fb);
                csv_row_clear(&row);
                csv_rows_free(out);
                return 0;
            }
            free(fb);
            int at_sep = i < len && o->sep_len &&
                         i + o->sep_len <= len &&
                         memcmp(s + i, o->sep, o->sep_len) == 0;
            if (at_sep) {
                only_ws = 0;
                i += o->sep_len;
                continue;
            }
            if (i < len) {
                ended_delim = 1;
                if (s[i] == '\r') {
                    i++;
                    if (i < len && s[i] == '\n') i++;
                } else if (s[i] == '\n') {
                    i++;
                }
            }
            break;
        }
        if (o->trim_ws && only_ws) {
            if (!ended_delim) {
                /* trailing whitespace-only tail after the final
                 * row delimiter is not a row */
                csv_row_clear(&row);
                break;
            }
            csv_row_clear(&row);
            CsvRow empty = {0};
            if (!csv_rows_push(out, empty)) {
                csv_rows_free(out);
                return 0;
            }
        } else if (!csv_rows_push(out, row)) {
            csv_row_clear(&row);
            csv_rows_free(out);
            return 0;
        }
    }
    return 1;
}

static char* csv_strndup_trim(const char* s, size_t n, int do_trim) {
    if (do_trim) {
        while (n && csv_is_ws_c(s[0])) {
            s++;
            n--;
        }
        while (n && csv_is_ws_c(s[n - 1])) n--;
    }
    char* cp = (char*)malloc(n + 1);
    if (!cp) return NULL;
    if (n) memcpy(cp, s, n);
    cp[n] = '\0';
    return cp;
}

typedef struct {
    CsvRows rows;
    char** columns;
    size_t n_columns;
} CsvResult;

static void csv_result_free(CsvResult* r) {
    if (!r) return;
    for (size_t i = 0; i < r->n_columns; i++) free(r->columns[i]);
    free(r->columns);
    csv_rows_free(&r->rows);
    memset(r, 0, sizeof(*r));
}

static int csv_process(CsvRows* raw, const CsvOpts* o, CsvResult* out) {
    memset(out, 0, sizeof(*out));
    if (o->header_mode == 1 && raw->n > 0) {
        CsvRow* hr = &raw->rows[0];
        size_t cnt = o->has_select ? o->n_sel : hr->n;
        out->n_columns = cnt;
        out->columns = cnt ? (char**)calloc(cnt, sizeof(char*)) : NULL;
        if (cnt && !out->columns) return 0;
        for (size_t k = 0; k < cnt; k++) {
            const char* v = "";
            if (o->has_select) {
                long long idx = o->sel[k];
                if (idx >= 1 && (unsigned long long)idx <= hr->n)
                    v = hr->f[idx - 1];
            } else {
                v = hr->f[k];
            }
            out->columns[k] = csv_strndup_trim(v, strlen(v), 1);
            if (!out->columns[k]) return 0;
        }
        csv_row_clear(&raw->rows[0]);
        for (size_t r = 1; r < raw->n; r++)
            raw->rows[r - 1] = raw->rows[r];
        raw->n--;
    } else if (o->header_mode == 2) {
        out->n_columns = o->n_header_names;
        out->columns = out->n_columns
                           ? (char**)calloc(out->n_columns,
                                            sizeof(char*))
                           : NULL;
        if (out->n_columns && !out->columns) return 0;
        for (size_t k = 0; k < out->n_columns; k++) {
            const char* v = o->header_names[k] ? o->header_names[k] : "";
            out->columns[k] = csv_strndup_trim(v, strlen(v), 0);
            if (!out->columns[k]) return 0;
        }
    }
    if (o->has_select) {
        for (size_t r = 0; r < raw->n; r++) {
            CsvRow* row = &raw->rows[r];
            CsvRow nr = {0};
            for (size_t k = 0; k < o->n_sel; k++) {
                long long idx = o->sel[k];
                const char* v = "";
                if (idx >= 1 && (unsigned long long)idx <= row->n)
                    v = row->f[idx - 1];
                if (!csv_row_push(&nr, v, strlen(v))) {
                    csv_row_clear(&nr);
                    return 0;
                }
            }
            csv_row_clear(row);
            *row = nr;
        }
    }
    if (o->trim_rows) {
        size_t width;
        if (o->header_mode == 1 ||
            (o->header_mode == 2 && o->n_header_names > 0)) {
            width = out->n_columns;
        } else if (raw->n > 0) {
            width = raw->rows[0].n;
        } else {
            width = 0;
        }
        for (size_t r = 0; r < raw->n; r++) {
            CsvRow* row = &raw->rows[r];
            if (row->n > width) {
                for (size_t k = width; k < row->n; k++) free(row->f[k]);
                row->n = width;
            } else {
                while (row->n < width) {
                    if (!csv_row_push(row, "", 0)) return 0;
                }
            }
        }
    }
    out->rows = *raw;
    raw->rows = NULL;
    raw->n = 0;
    return 1;
}

static void csv_sort_entries(MapEntries* e) {
    for (size_t a = 1; a < e->n; a++) {
        char* ek = e->k[a];
        char* ev = e->v[a];
        size_t b = a;
        while (b > 0) {
            const char* pk = e->k[b - 1];
            size_t pl = strlen(pk), el = strlen(ek);
            size_t ml = pl < el ? pl : el;
            int c = strncmp(pk, ek, ml);
            if (c == 0) c = pl < el ? -1 : pl > el ? 1 : 0;
            if (c <= 0) break;
            e->k[b] = e->k[b - 1];
            e->v[b] = e->v[b - 1];
            b--;
        }
        e->k[b] = ek;
        e->v[b] = ev;
    }
}

static char* csv_seq_value(char** items, size_t n) {
    char* buf = NULL;
    size_t len = 0, cap = 0;
    map_seq_append_raw(&buf, &len, &cap, "\x05", 1);
    for (size_t i = 0; i < n; i++) {
        char idx[32];
        int il = snprintf(idx, sizeof(idx), "\x0B%zu\x0C", i + 1);
        map_seq_append_raw(&buf, &len, &cap, idx, (size_t)il);
        const char* it = items[i] ? items[i] : "";
        map_seq_append_item(&buf, &len, &cap, it, strlen(it));
    }
    return buf ? buf : leptris_strdup("\x05");
}

static char* csv_colindex_raw(const CsvResult* res) {
    MapEntries e = {0};
    for (size_t i = 0; i < res->n_columns; i++) {
        const char* name = res->columns[i];
        if (!name || !name[0]) continue;
        int dup = 0;
        for (size_t j = 0; j < e.n; j++)
            if (strcmp(e.k[j], name) == 0) {
                dup = 1;
                break;
            }
        if (dup) continue;
        char pos[24];
        int pl = snprintf(pos, sizeof(pos), "%zu", i + 1);
        map_entries_push(&e, name, strlen(name), pos, (size_t)pl);
    }
    csv_sort_entries(&e);
    char* raw = xpath_map_encode(&e);
    map_entries_free(&e);
    return raw;
}

static char* csv_row_array_raw(const CsvRow* row) {
    MapEntries e = {0};
    for (size_t j = 0; j < row->n; j++) {
        char key[24];
        int kl = snprintf(key, sizeof(key), "%zu", j + 1);
        const char* v = row->f[j] ? row->f[j] : "";
        map_entries_push(&e, key, (size_t)kl, v, strlen(v));
    }
    char* raw = xpath_array_encode(&e);
    map_entries_free(&e);
    return raw;
}

static char* csv_build_result_map(const CsvResult* res) {
    char* ci_raw = csv_colindex_raw(res);
    char* ci_val = NULL;
    size_t cl = 0, cc = 0;
    if (ci_raw) {
        map_seq_append_escaped(&ci_val, &cl, &cc, ci_raw,
                               strlen(ci_raw));
        free(ci_raw);
    }
    if (!ci_val) ci_val = leptris_strdup("");
    char* cols_val = res->n_columns
                         ? csv_seq_value(res->columns, res->n_columns)
                         : leptris_strdup("\x05");
    if (!cols_val) cols_val = leptris_strdup("\x05");
    char* rows_val = NULL;
    size_t rl = 0, rc = 0;
    map_seq_append_raw(&rows_val, &rl, &rc, "\x05", 1);
    for (size_t r = 0; r < res->rows.n; r++) {
        char* ac = csv_row_array_raw(&res->rows.rows[r]);
        if (!ac) ac = leptris_strdup("\x03LST");
        char idx[32];
        int il = snprintf(idx, sizeof(idx), "\x0B%zu\x0C", r + 1);
        map_seq_append_raw(&rows_val, &rl, &rc, idx, (size_t)il);
        map_seq_append_item(&rows_val, &rl, &rc, ac, strlen(ac));
        free(ac);
    }
    if (!rows_val) rows_val = leptris_strdup("\x05");
    size_t rvl = rows_val ? strlen(rows_val) : 0;
    size_t civl = ci_val ? strlen(ci_val) : 0;
    char* payload = (char*)malloc(64 + rvl + civl);
    char* get_val = NULL;
    if (payload) {
        size_t o = (size_t)snprintf(payload, 48, "%zu:", rvl);
        memcpy(payload + o, rows_val ? rows_val : "", rvl);
        o += rvl;
        o += (size_t)snprintf(payload + o, 32, "%zu:", civl);
        memcpy(payload + o, ci_val ? ci_val : "", civl);
        o += civl;
        payload[o] = '\0';
        char* carrier = (char*)malloc(o + 32);
        if (carrier) {
            int co = snprintf(carrier, 32, "\x03" "FB2:csvget:");
            if (co > 0) {
                memcpy(carrier + co, payload, o);
                carrier[co + (int)o] = '\0';
                char* gv = NULL;
                size_t gl = 0, gc = 0;
                map_seq_append_escaped(&gv, &gl, &gc, carrier,
                                       strlen(carrier));
                get_val = gv;
            }
            free(carrier);
        }
        free(payload);
    }
    if (!get_val) get_val = leptris_strdup("");
    MapEntries me = {0};
    map_entries_push(&me, "column-index", 12, ci_val ? ci_val : "",
                     strlen(ci_val ? ci_val : ""));
    map_entries_push(&me, "columns", 7, cols_val ? cols_val : "",
                     strlen(cols_val ? cols_val : ""));
    map_entries_push(&me, "get", 3, get_val ? get_val : "",
                     strlen(get_val ? get_val : ""));
    map_entries_push(&me, "rows", 4, rows_val ? rows_val : "",
                     strlen(rows_val ? rows_val : ""));
    csv_sort_entries(&me);
    char* out = xpath_map_encode(&me);
    map_entries_free(&me);
    free(ci_val);
    free(cols_val);
    free(get_val);
    free(rows_val);
    return out;
}

static struct leptris_xpath_result* csv_map_result(char* content) {
    if (!content) return NULL;
    XPathNodeSet* ns = xpath_nodeset_new();
    if (!ns) {
        free(content);
        return NULL;
    }
    ns->owns_synthetic_text = 1;
    ns->is_sequence = 1;
    XPathTextNode* tn = xpath_synth_text(content, strlen(content));
    free(content);
    if (!tn) {
        xpath_nodeset_free(ns);
        return NULL;
    }
    xpath_nodeset_add(ns, tn);
    struct leptris_xpath_result* r = xpath_result_new(XPATH_RESULT_NODESET);
    if (!r) {
        xpath_nodeset_free(ns);
        return NULL;
    }
    r->value.nodeset_value = ns;
    return r;
}

static struct leptris_xpath_result* csv_empty_result(void) {
    struct leptris_xpath_result* r = xpath_result_new(XPATH_RESULT_NODESET);
    if (!r) return NULL;
    r->value.nodeset_value = xpath_nodeset_new();
    if (!r->value.nodeset_value) {
        xpath_result_free(r);
        return NULL;
    }
    return r;
}

/* Evaluate argument `idx` as a string; *out == NULL signals the empty
 * sequence (returns 1 with *out NULL). Returns 0 when the argument
 * expression itself raised an error. */
static int csv_arg_string(XPathContext* ctx, XPathASTNode** args,
                          size_t idx, char** out) {
    *out = NULL;
    struct leptris_xpath_result* r = xpath_evaluate(ctx, args[idx]);
    if (!r) return 0;
    if (r->type == XPATH_RESULT_NODESET &&
        (!r->value.nodeset_value || r->value.nodeset_value->count == 0)) {
        leptris_xpath_result_free(r);
        return 1;
    }
    char* s = xpath_to_string(r);
    leptris_xpath_result_free(r);
    *out = s;
    return 1;
}

/* Evaluate the options argument: empty/absent -> *out NULL; a map
 * carrier -> copied map content. */
static int csv_arg_options(XPathContext* ctx, XPathASTNode** args,
                           size_t idx, int present, char** out) {
    *out = NULL;
    if (!present) return 1;
    struct leptris_xpath_result* r = xpath_evaluate(ctx, args[idx]);
    if (!r) return 0;
    if (r->type == XPATH_RESULT_NODESET &&
        (!r->value.nodeset_value || r->value.nodeset_value->count == 0)) {
        leptris_xpath_result_free(r);
        return 1;
    }
    const char* c = NULL;
    if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value &&
        r->value.nodeset_value->count == 1)
        c = xpath_synth_content(r->value.nodeset_value->nodes[0]);
    if (!c || !xpath_carrier_is_map(c)) {
        leptris_xpath_result_free(r);
        csv_err(ctx, "XPTY0004", "options argument must be a map");
        return 0;
    }
    *out = leptris_strdup(c);
    leptris_xpath_result_free(r);
    return *out != NULL;
}

static struct leptris_xpath_result* fn_parse_csv(XPathContext* ctx,
                                                 XPathASTNode** args,
                                                 size_t n) {
    char* input = NULL;
    if (!csv_arg_string(ctx, args, 0, &input)) return NULL;
    if (!input) return csv_empty_result();
    char* optc = NULL;
    if (!csv_arg_options(ctx, args, 1, n >= 2, &optc)) {
        free(input);
        return NULL;
    }
    CsvOpts o;
    csv_opts_init(&o);
    int ok = csv_parse_options(ctx, optc, &o);
    free(optc);
    CsvRows raw = {0};
    CsvResult res;
    memset(&res, 0, sizeof(res));
    if (ok) ok = csv_tokenize(ctx, input, strlen(input), &o, &raw);
    free(input);
    if (ok) ok = csv_process(&raw, &o, &res);
    if (!ok) {
        csv_rows_free(&raw);
        csv_result_free(&res);
        csv_opts_free(&o);
        return NULL;
    }
    char* content = csv_build_result_map(&res);
    csv_result_free(&res);
    csv_opts_free(&o);
    return csv_map_result(content);
}

typedef struct {
    char* b;
    size_t len;
    size_t cap;
} CsvXml;

static void cx_put(CsvXml* x, const char* s, size_t n) {
    (void)csv_buf_put(&x->b, &x->len, &x->cap, s, n);
}

static void cx_adds(CsvXml* x, const char* s) {
    cx_put(x, s, strlen(s));
}

static void cx_esc(CsvXml* x, const char* s, int attr) {
    for (const char* p = s ? s : ""; *p; p++) {
        if (*p == '&') cx_adds(x, "&amp;");
        else if (*p == '<') cx_adds(x, "&lt;");
        else if (*p == '>') cx_adds(x, "&gt;");
        else if (attr && *p == '"') cx_adds(x, "&quot;");
        else if (attr && *p == '\n') cx_adds(x, "&#10;");
        else if (attr && *p == '\r') cx_adds(x, "&#13;");
        else if (attr && *p == '\t') cx_adds(x, "&#9;");
        else cx_put(x, p, 1);
    }
}

static char* csv_to_xml_markup(const CsvResult* res) {
    CsvXml x = {0};
    int any_col = 0;
    for (size_t i = 0; i < res->n_columns; i++)
        if (res->columns[i] && res->columns[i][0]) {
            any_col = 1;
            break;
        }
    cx_adds(&x, "<csv xmlns=\"http://www.w3.org/2005/xpath-functions\">");
    if (any_col) {
        cx_adds(&x, "<columns>");
        for (size_t i = 0; i < res->n_columns; i++) {
            const char* name = res->columns[i] ? res->columns[i] : "";
            if (!name[0]) {
                cx_adds(&x, "<column/>");
            } else {
                cx_adds(&x, "<column>");
                cx_esc(&x, name, 0);
                cx_adds(&x, "</column>");
            }
        }
        cx_adds(&x, "</columns>");
    }
    cx_adds(&x, "<rows>");
    for (size_t r = 0; r < res->rows.n; r++) {
        const CsvRow* row = &res->rows.rows[r];
        if (row->n == 0) {
            cx_adds(&x, "<row/>");
            continue;
        }
        cx_adds(&x, "<row>");
        for (size_t j = 0; j < row->n; j++) {
            const char* colname = NULL;
            if (j < res->n_columns && res->columns[j] &&
                res->columns[j][0])
                colname = res->columns[j];
            const char* v = row->f[j] ? row->f[j] : "";
            cx_adds(&x, "<field");
            if (colname) {
                cx_adds(&x, " column=\"");
                cx_esc(&x, colname, 1);
                cx_adds(&x, "\"");
            }
            if (!v[0]) {
                cx_adds(&x, "/>");
            } else {
                cx_adds(&x, ">");
                cx_esc(&x, v, 0);
                cx_adds(&x, "</field>");
            }
        }
        cx_adds(&x, "</row>");
    }
    cx_adds(&x, "</rows></csv>");
    return x.b;
}

static struct leptris_xpath_result* fn_csv_to_xml(XPathContext* ctx,
                                                  XPathASTNode** args,
                                                  size_t n) {
    char* input = NULL;
    if (!csv_arg_string(ctx, args, 0, &input)) return NULL;
    if (!input) return csv_empty_result();
    char* optc = NULL;
    if (!csv_arg_options(ctx, args, 1, n >= 2, &optc)) {
        free(input);
        return NULL;
    }
    CsvOpts o;
    csv_opts_init(&o);
    int ok = csv_parse_options(ctx, optc, &o);
    free(optc);
    CsvRows raw = {0};
    CsvResult res;
    memset(&res, 0, sizeof(res));
    if (ok) ok = csv_tokenize(ctx, input, strlen(input), &o, &raw);
    free(input);
    if (ok) ok = csv_process(&raw, &o, &res);
    if (!ok) {
        csv_rows_free(&raw);
        csv_result_free(&res);
        csv_opts_free(&o);
        return NULL;
    }
    char* markup = csv_to_xml_markup(&res);
    csv_result_free(&res);
    csv_opts_free(&o);
    if (!markup) return NULL;
    LeptrisDocument pdoc = leptris_parse_string(markup, strlen(markup), NULL);
    free(markup);
    if (!pdoc) {
        csv_err(ctx, "FODC0002", "csv-to-xml: cannot build document");
        return NULL;
    }
    if (xq_anchor_on_source(ctx, pdoc) != 0) {
        csv_err(ctx, "FODC0002", "csv-to-xml: cannot anchor document");
        return NULL;
    }
    LeptrisNode* dn = leptris_document_get_node(pdoc);
    if (!dn) {
        csv_err(ctx, "FODC0002", "csv-to-xml: cannot build document node");
        return NULL;
    }
    LeptrisDocumentNode* dnode = (LeptrisDocumentNode*)dn;
    if (dnode->doc && dnode->doc->doc_children_head == (void*)dn)
        dnode->doc->doc_children_head = NULL;
    XPathNodeSet* ns = xpath_nodeset_new();
    struct leptris_xpath_result* out =
        ns ? xpath_result_new(XPATH_RESULT_NODESET) : NULL;
    if (!out) {
        if (ns) xpath_nodeset_free(ns);
        return NULL;
    }
    out->value.nodeset_value = ns;
    xpath_nodeset_add(ns, dn);
    return out;
}

static int csv_utf8_valid(const unsigned char* s, size_t len) {
    size_t i = 0;
    while (i < len) {
        unsigned char c = s[i];
        if (c < 0x80) {
            i++;
            continue;
        }
        size_t need;
        unsigned int cp;
        if ((c & 0xE0) == 0xC0) {
            need = 2;
            cp = c & 0x1F;
        } else if ((c & 0xF0) == 0xE0) {
            need = 3;
            cp = c & 0x0F;
        } else if ((c & 0xF8) == 0xF0) {
            need = 4;
            cp = c & 0x07;
        } else {
            return 0;
        }
        if (i + need > len) return 0;
        for (size_t k = 1; k < need; k++) {
            if ((s[i + k] & 0xC0) != 0x80) return 0;
            cp = (cp << 6) | (s[i + k] & 0x3F);
        }
        if ((need == 2 && cp < 0x80) || (need == 3 && cp < 0x800) ||
            (need == 4 && cp < 0x10000))
            return 0;
        if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return 0;
        i += need;
    }
    return 1;
}

static char* csv_decode_bytes(const unsigned char* data, size_t len) {
    const unsigned char* p = data;
    size_t n = len;
    if (n >= 3 && p[0] == 0xEF && p[1] == 0xBB && p[2] == 0xBF) {
        p += 3;
        n -= 3;
    } else if (n >= 2 && ((p[0] == 0xFF && p[1] == 0xFE) ||
                          (p[0] == 0xFE && p[1] == 0xFF))) {
        utf16_encoding_t enc =
            p[0] == 0xFF ? UTF16_LE : UTF16_BE;
        p += 2;
        n -= 2;
        if (n % 2 != 0) return NULL;
        size_t need = utf16_to_utf8_size(p, n, enc);
        char* out = (char*)malloc(need ? need : 1);
        if (!out) return NULL;
        size_t got = utf16_to_utf8(p, n, out, need, enc);
        out[got] = '\0';
        return out;
    }
    if (!csv_utf8_valid(p, n)) return NULL;
    char* out = (char*)malloc(n + 1);
    if (!out) return NULL;
    if (n) memcpy(out, p, n);
    out[n] = '\0';
    return out;
}

static struct leptris_xpath_result* fn_csv_doc(XPathContext* ctx,
                                                XPathASTNode** args,
                                                size_t n) {
    char* path = NULL;
    if (!csv_arg_string(ctx, args, 0, &path)) return NULL;
    if (!path) return csv_empty_result();
    char* optc = NULL;
    if (!csv_arg_options(ctx, args, 1, n >= 2, &optc)) {
        free(path);
        return NULL;
    }
    if (path[0] && path[0] != '/' && path[0] != '\\' &&
        !leptris_uri_is_absolute(path) && ctx->xquery_base_uri &&
        ctx->xquery_base_uri[0]) {
        char merged[8192];
        if (leptris_uri_merge(ctx->xquery_base_uri, path, merged,
                              sizeof(merged)) == 0) {
            char* resolved = leptris_strdup(merged);
            if (resolved) {
                free(path);
                path = resolved;
            }
        }
    }
    size_t flen = 0;
    char* buf = read_file_text(path, &flen);
    free(path);
    if (!buf) {
        free(optc);
        csv_err(ctx, "FOUT1170", "csv-doc: cannot read resource");
        return NULL;
    }
    char* text = csv_decode_bytes((const unsigned char*)buf, flen);
    free(buf);
    if (!text) {
        free(optc);
        csv_err(ctx, "FOUT1200", "csv-doc: invalid encoding");
        return NULL;
    }
    CsvOpts o;
    csv_opts_init(&o);
    int ok = csv_parse_options(ctx, optc, &o);
    free(optc);
    CsvRows raw = {0};
    CsvResult res;
    memset(&res, 0, sizeof(res));
    if (ok) ok = csv_tokenize(ctx, text, strlen(text), &o, &raw);
    free(text);
    if (ok) ok = csv_process(&raw, &o, &res);
    if (!ok) {
        csv_rows_free(&raw);
        csv_result_free(&res);
        csv_opts_free(&o);
        return NULL;
    }
    char* content = csv_build_result_map(&res);
    csv_result_free(&res);
    csv_opts_free(&o);
    return csv_map_result(content);
}

/* Builtin closure dispatcher ("\x03FB" carriers, #2612 slice 26):
 * the fn:parse-csv()/fn:csv-doc() result map's `get` entry is a
 * 2-argument function item whose payload carries the encoded rows
 * and column index. */
struct leptris_xpath_result* xpath_call_builtin_fn(
        XPathContext* ctx, const char* cc, char** argv, size_t argc) {
    if (!cc || strncmp(cc, "\x03" "FB", 3) != 0) return NULL;
    const char* p = cc + 3;
    const char* c1 = strchr(p, ':');
    if (!c1) return NULL;
    const char* name = c1 + 1;
    const char* c2 = strchr(name, ':');
    if (!c2) return NULL;
    size_t nlen = (size_t)(c2 - name);
    if (nlen != 6 || strncmp(name, "csvget", 6) != 0) return NULL;
    const char* payload = c2 + 1;
    if (argc != 2 || !argv || !argv[0] || !argv[1]) {
        csv_err(ctx, "XPTY0004", "get() requires two arguments");
        return NULL;
    }
    size_t plen = strlen(payload);
    char* end = NULL;
    unsigned long rl = strtoul(payload, &end, 10);
    if (end == payload || *end != ':') {
        csv_err(ctx, "XPTY0004", "get(): malformed payload");
        return NULL;
    }
    const char* rv = end + 1;
    if ((size_t)(rv - payload) + rl > plen) {
        csv_err(ctx, "XPTY0004", "get(): malformed payload");
        return NULL;
    }
    const char* p2 = rv + rl;
    unsigned long cl = strtoul(p2, &end, 10);
    if (end == p2 || *end != ':') {
        csv_err(ctx, "XPTY0004", "get(): malformed payload");
        return NULL;
    }
    const char* cv = end + 1;
    if ((size_t)(cv - payload) + cl > plen) {
        csv_err(ctx, "XPTY0004", "get(): malformed payload");
        return NULL;
    }
    char* e1 = NULL;
    long long rowno = strtoll(argv[0], &e1, 10);
    if (!e1 || *e1 != '\0' || e1 == argv[0]) {
        csv_err(ctx, "XPTY0004", "get(): row must be an integer");
        return NULL;
    }
    char* e2 = NULL;
    long long colno = strtoll(argv[1], &e2, 10);
    int col_is_int = e2 && *e2 == '\0' && e2 != argv[1];
    if (!col_is_int) {
        char* cmap = (char*)malloc(cl + 1);
        if (!cmap) return NULL;
        memcpy(cmap, cv, cl);
        cmap[cl] = '\0';
        xpath_agg_unescape_inplace(cmap);
        int found = 0;
        if (xpath_carrier_is_map(cmap)) {
            MapEntries ce = {0};
            map_entries_decode(&ce, cmap + 4);
            for (size_t i = 0; i < ce.n; i++) {
                if (strcmp(ce.k[i], argv[1]) == 0) {
                    colno = strtoll(ce.v[i], NULL, 10);
                    found = 1;
                    break;
                }
            }
            map_entries_free(&ce);
        }
        free(cmap);
        if (!found) {
            csv_err(ctx, "FOCV0004", "get(): no such column");
            return NULL;
        }
    }
    char* rows_copy = (char*)malloc(rl + 1);
    if (!rows_copy) return NULL;
    memcpy(rows_copy, rv, rl);
    rows_copy[rl] = '\0';
    char** rows = NULL;
    size_t nrows = 0;
    if (!xpath_map_seq_items(rows_copy, &rows, &nrows)) {
        free(rows_copy);
        csv_err(ctx, "XPTY0004", "get(): malformed rows");
        return NULL;
    }
    free(rows_copy);
    char* field = NULL;
    if (rowno >= 1 && (unsigned long long)rowno <= nrows && colno >= 1) {
        const char* ac = rows[rowno - 1];
        if (ac && xpath_carrier_is_array(ac)) {
            MapEntries re = {0};
            map_entries_decode(&re, ac + 4);
            for (size_t i = 0; i < re.n; i++) {
                long long k = strtoll(re.k[i], NULL, 10);
                if (k == colno) {
                    field = leptris_strdup(re.v[i] ? re.v[i] : "");
                    break;
                }
            }
            map_entries_free(&re);
        }
    }
    for (size_t i = 0; i < nrows; i++) free(rows[i]);
    free(rows);
    struct leptris_xpath_result* out =
        xpath_result_new(XPATH_RESULT_STRING);
    if (out) out->value.string_value = field ? field : leptris_strdup("");
    else free(field);
    return out;
}

/* ---- F&O 4.0 small function sets (slice 36) ----
 * fn:seconds, fn:duration-to-seconds, fn:days-in-month,
 * fn:collation-available. Typed-argument evaluation shared below. */

typedef struct {
    int empty;
    int many;
    char* value;
    const char* type;
    char* decimal_lex;
} Fn40Arg;

static void fn40_arg_free(Fn40Arg* a) {
    if (!a) return;
    free(a->value);
    free(a->decimal_lex);
    a->value = NULL;
    a->decimal_lex = NULL;
}

static const char* fn40_mark_type(char m, const char* payload) {
    switch (m) {
        case 'N': return "xs:integer";
        case 'D': return "xs:decimal";
        case 'O': return "xs:double";
        case 'F': return "xs:float";
        case 'B': return "xs:boolean";
        case 'T': return "xs:dateTime";
        case 'E': return "xs:date";
        case 't': return "xs:time";
        case 'Y': return "xs:gYear";
        case 'J': return "xs:gYearMonth";
        case 'K': return "xs:gMonthDay";
        case 'Q': return "xs:gDay";
        case 'H': return "xs:gMonth";
        case 'X': return "xs:hexBinary";
        case 'W': return "xs:base64Binary";
        case 'Z': return "xs:QName";
        case 'U': return "xs:untypedAtomic";
        case 'd': {
            double tmp = 0;
            if (payload && leptris_dur_try_seconds(payload, &tmp))
                return "xs:dayTimeDuration";
            if (payload && leptris_dur_try_months(payload, &tmp))
                return "xs:yearMonthDuration";
            return "xs:duration";
        }
        default: return "fn:item";
    }
}

static int fn40_arg_eval(XPathContext* ctx, XPathASTNode** args, size_t i,
                         Fn40Arg* a) {
    memset(a, 0, sizeof(*a));
    struct leptris_xpath_result* r = xpath_evaluate(ctx, args[i]);
    if (!r) return 0;
    if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value) {
        XPathNodeSet* ns = r->value.nodeset_value;
        if (ns->count == 0) {
            a->empty = 1;
            xpath_result_free(r);
            return 1;
        }
        if (ns->count > 1) {
            a->many = 1;
            xpath_result_free(r);
            return 1;
        }
        void* nd = ns->nodes[0];
        int tag = nd ? (int)XPATH_NODE_TYPE(nd) : -1;
        const char* mc = NULL;
        if (tag == (int)LEPTRIS_NODE_TEXT && nd)
            mc = ((XPathTextNode*)nd)->content;
        if (mc && mc[0] == '\x03' && mc[1] == 'E' && mc[2] == '\0') {
            a->empty = 1;
            xpath_result_free(r);
            return 1;
        }
        if (mc && mc[0] == '\x03' && mc[1]) {
            char mark = mc[1];
            const char* payload = mc + 2;
            if ((mark == 'N' || mark == 'D' || mark == 'O' ||
                 mark == 'F') && *payload == '\x02')
                payload++;
            if (mark == 'F' &&
                (payload[0] == 'R' ||
                 (payload[0] == 'N' && payload[1] == '\x02'))) {
                a->type = "fn:function";
                a->value = leptris_strdup(payload);
            } else {
                a->type = fn40_mark_type(mark, payload);
                a->value = leptris_strdup(payload);
                if (mark == 'D' || mark == 'N')
                    a->decimal_lex = leptris_strdup(payload);
            }
        } else if (mc) {
            a->type = "xs:string";
            a->value = leptris_strdup(mc);
        } else {
            a->type = "xs:untypedAtomic";
            a->value = get_node_text(nd);
            if (!a->value) a->value = leptris_strdup("");
        }
        xpath_result_free(r);
        return 1;
    }
    if (r->type == XPATH_RESULT_NUMBER) {
        a->type = r->atomic_type ? r->atomic_type : "xs:integer";
        if (r->decimal_lex)
            a->decimal_lex = leptris_strdup(r->decimal_lex);
        if (!a->decimal_lex && r->is_int) {
            char ib[32];
            snprintf(ib, sizeof ib, "%lld", r->int_value);
            a->decimal_lex = leptris_strdup(ib);
        }
        a->value = scalar_str(r);
        xpath_result_free(r);
        return 1;
    }
    if (r->type == XPATH_RESULT_BOOLEAN) {
        a->type = "xs:boolean";
        a->value = leptris_strdup(r->value.boolean_value ? "true"
                                                         : "false");
        xpath_result_free(r);
        return 1;
    }
    if (r->type == XPATH_RESULT_STRING) {
        a->type = r->atomic_type ? r->atomic_type : "xs:string";
        a->value = scalar_str(r);
        if (args[i] && args[i]->type == XPATH_AST_FUNCTION_CALL &&
            args[i]->value &&
            strcmp(args[i]->value, "xs:untypedAtomic") == 0 &&
            strcmp(a->type, "xs:string") == 0)
            a->type = "xs:untypedAtomic";
        xpath_result_free(r);
        return 1;
    }
    xpath_result_free(r);
    a->type = NULL;
    a->value = leptris_strdup("");
    return 1;
}

static char* fn40_dec_clean(const char* s) {
    if (!s) return NULL;
    size_t n = strlen(s);
    char* out = (char*)malloc(n + 1);
    if (!out) return NULL;
    size_t k = 0;
    for (size_t i = 0; i < n; i++)
        if (s[i] != '_') out[k++] = s[i];
    out[k] = 0;
    return out;
}

static int fn40_dec_is_plain(const char* s) {
    if (!s || !*s) return 0;
    const char* p = s;
    if (*p == '+' || *p == '-') p++;
    int digits = 0;
    while (*p >= '0' && *p <= '9') { p++; digits++; }
    if (*p == '.') {
        p++;
        while (*p >= '0' && *p <= '9') { p++; digits++; }
    }
    return digits > 0 && *p == '\0';
}

/* Convert a plain decimal seconds value to the canonical
 * xs:dayTimeDuration lexical (days/hours/minutes/seconds). Returns 1
 * on success, 0 on invalid lexical, -1 on overflow. */
static int fn40_seconds_from_decimal(const char* dec, char* buf,
                                     size_t cap) {
    if (!dec) return 0;
    const char* p = dec;
    int neg = 0;
    if (*p == '-') { neg = 1; p++; }
    else if (*p == '+') p++;
    const char* dot = strchr(p, '.');
    const char* ip = p;
    size_t ilen = dot ? (size_t)(dot - p) : strlen(p);
    const char* fp = dot ? dot + 1 : "";
    size_t flen = dot ? strlen(fp) : 0;
    for (size_t i = 0; i < ilen; i++)
        if (ip[i] < '0' || ip[i] > '9') return 0;
    for (size_t i = 0; i < flen; i++)
        if (fp[i] < '0' || fp[i] > '9') return 0;
    if (ilen == 0 && flen == 0) return 0;
    while (ilen > 0 && *ip == '0') { ip++; ilen--; }
    while (flen > 0 && fp[flen - 1] == '0') flen--;
    if (ilen > 18) return -1;
    unsigned long long whole = 0;
    for (size_t i = 0; i < ilen; i++) {
        unsigned d = (unsigned)(ip[i] - '0');
        if (whole > (ULLONG_MAX - d) / 10ULL) return -1;
        whole = whole * 10ULL + d;
    }
    unsigned long long days = whole / 86400ULL;
    unsigned long long rem = whole % 86400ULL;
    unsigned long long hours = rem / 3600ULL;
    rem %= 3600ULL;
    unsigned long long mins = rem / 60ULL;
    unsigned long long secs = rem % 60ULL;
    int frac_any = 0;
    for (size_t i = 0; i < flen; i++)
        if (fp[i] != '0') { frac_any = 1; break; }
    if (whole == 0 && !frac_any) neg = 0;
    char out[256];
    size_t o = 0;
    o += (size_t)snprintf(out + o, sizeof out - o, "%sP",
                          neg ? "-" : "");
    if (days)
        o += (size_t)snprintf(out + o, sizeof out - o, "%lluD", days);
    int need_t = (days == 0) || hours || mins || secs || flen > 0;
    if (need_t) {
        o += (size_t)snprintf(out + o, sizeof out - o, "T");
        if (hours)
            o += (size_t)snprintf(out + o, sizeof out - o, "%lluH",
                                  hours);
        if (mins)
            o += (size_t)snprintf(out + o, sizeof out - o, "%lluM",
                                  mins);
        if (flen > 0) {
            o += (size_t)snprintf(out + o, sizeof out - o, "%llu.",
                                  secs);
            for (size_t i = 0; i < flen && o + 2 < sizeof out; i++)
                out[o++] = fp[i];
            o += (size_t)snprintf(out + o, sizeof out - o, "S");
        } else if (secs || (!hours && !mins)) {
            o += (size_t)snprintf(out + o, sizeof out - o, "%lluS",
                                  secs);
        }
    }
    snprintf(buf, cap, "%s", out);
    return 1;
}

static struct leptris_xpath_result* fn_seconds(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    (void)n;
    Fn40Arg a;
    if (!fn40_arg_eval(ctx, args, 0, &a)) return NULL;
    if (a.empty) { fn40_arg_free(&a); return seq_new(); }
    if (a.many) {
        fn40_arg_free(&a);
        return fn40_err(ctx, "XPTY0004",
                        "seconds: expected a single numeric value");
    }
    const char* t = a.type ? a.type : "";
    int numeric = strcmp(t, "xs:integer") == 0 ||
                  strcmp(t, "xs:decimal") == 0 ||
                  strcmp(t, "xs:double") == 0 ||
                  strcmp(t, "xs:float") == 0 ||
                  strcmp(t, "xs:numeric") == 0 ||
                  strcmp(t, "xs:untypedAtomic") == 0;
    if (!numeric) {
        fn40_arg_free(&a);
        return fn40_err(ctx, "XPTY0004",
                        "seconds: argument must be numeric");
    }
    char* dec = NULL;
    if (a.decimal_lex) {
        char* cleaned = fn40_dec_clean(a.decimal_lex);
        if (cleaned && fn40_dec_is_plain(cleaned)) dec = cleaned;
        else free(cleaned);
    }
    if (!dec && a.value) {
        char* cleaned = fn40_dec_clean(a.value);
        if (cleaned && fn40_dec_is_plain(cleaned) &&
            (strcmp(t, "xs:untypedAtomic") == 0 ||
             strcmp(t, "xs:integer") == 0 ||
             strcmp(t, "xs:decimal") == 0))
            dec = cleaned;
        else
            free(cleaned);
    }
    if (!dec) {
        double d = a.value ? strtod(a.value, NULL) : NAN;
        if (!isfinite(d)) {
            fn40_arg_free(&a);
            return fn40_err(ctx, "FOCA0002",
                            "seconds: value is not finite");
        }
        char tmp[64];
        snprintf(tmp, sizeof tmp, "%.17g", d);
        dec = fn40_dec_clean(tmp);
        if (dec && !fn40_dec_is_plain(dec) &&
            isfinite(d) && fabs(d) < 9.0e18) {
            free(dec);
            snprintf(tmp, sizeof tmp, "%.0f", d);
            dec = fn40_dec_clean(tmp);
        }
    }
    if (!dec) {
        fn40_arg_free(&a);
        return fn40_err(ctx, "FODT0002", "seconds: value out of range");
    }
    char dbuf[256];
    int rc = fn40_seconds_from_decimal(dec, dbuf, sizeof dbuf);
    free(dec);
    fn40_arg_free(&a);
    if (rc != 1)
        return fn40_err(ctx, "FODT0002", "seconds: value out of range");
    struct leptris_xpath_result* out =
        xpath_result_new(XPATH_RESULT_STRING);
    if (!out) return NULL;
    out->value.string_value = leptris_strdup(dbuf);
    out->atomic_type = "xs:dayTimeDuration";
    return out;
}

typedef struct {
    int ok;
    int neg;
    int months_nonzero;
    int frac_other;
    unsigned long long whole_secs;
    char frac[80];
} Fn40DurParts;

static Fn40DurParts fn40_parse_duration_lex(const char* lex) {
    Fn40DurParts d;
    memset(&d, 0, sizeof d);
    if (!lex) return d;
    const char* s = lex;
    if (*s == '-') { d.neg = 1; s++; }
    else if (*s == '+') s++;
    if (*s != 'P') return d;
    s++;
    int in_time = 0, any = 0;
    unsigned long long days = 0, hours = 0, mins = 0, secs = 0;
    while (*s) {
        if (*s == 'T') {
            if (in_time) return d;
            in_time = 1;
            s++;
            if (!*s) return d;
            continue;
        }
        if (*s < '0' || *s > '9') return d;
        unsigned long long iv = 0;
        while (*s >= '0' && *s <= '9') {
            unsigned v = (unsigned)(*s - '0');
            if (iv > (ULLONG_MAX - v) / 10ULL) return d;
            iv = iv * 10ULL + v;
            s++;
        }
        const char* fstart = NULL;
        size_t fl = 0;
        if (*s == '.') {
            s++;
            fstart = s;
            while (*s >= '0' && *s <= '9') s++;
            fl = (size_t)(s - fstart);
            if (fl == 0) return d;
        }
        char unit = *s;
        if (!unit) return d;
        s++;
        int frac_nz = 0;
        for (size_t i = 0; i < fl; i++)
            if (fstart[i] != '0') { frac_nz = 1; break; }
        if (unit == 'Y') {
            if (in_time) return d;
            if (iv != 0 || frac_nz) d.months_nonzero = 1;
        } else if (unit == 'M' && !in_time) {
            if (iv != 0 || frac_nz) d.months_nonzero = 1;
        } else if (unit == 'D') {
            if (in_time) return d;
            if (frac_nz) d.frac_other = 1;
            days = iv;
        } else if (unit == 'H') {
            if (!in_time) return d;
            if (frac_nz) d.frac_other = 1;
            hours = iv;
        } else if (unit == 'M') {
            if (!in_time) return d;
            if (frac_nz) d.frac_other = 1;
            mins = iv;
        } else if (unit == 'S') {
            if (!in_time) return d;
            secs = iv;
            if (fl) {
                size_t k = fl < sizeof d.frac - 1
                               ? fl : sizeof d.frac - 1;
                memcpy(d.frac, fstart, k);
                d.frac[k] = 0;
            }
        } else {
            return d;
        }
        any = 1;
    }
    if (!any) return d;
    if (days > (ULLONG_MAX - hours * 3600ULL) / 86400ULL) return d;
    if (mins > (ULLONG_MAX - days * 86400ULL - hours * 3600ULL) / 60ULL)
        return d;
    unsigned long long whole = days * 86400ULL + hours * 3600ULL +
                               mins * 60ULL;
    if (secs > ULLONG_MAX - whole) return d;
    whole += secs;
    size_t flen = strlen(d.frac);
    while (flen > 0 && d.frac[flen - 1] == '0') d.frac[--flen] = 0;
    d.whole_secs = whole;
    d.ok = 1;
    return d;
}

static struct leptris_xpath_result* fn_duration_to_seconds(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    (void)n;
    Fn40Arg a;
    if (!fn40_arg_eval(ctx, args, 0, &a)) return NULL;
    if (a.empty) { fn40_arg_free(&a); return seq_new(); }
    if (a.many) {
        fn40_arg_free(&a);
        return fn40_err(ctx, "XPTY0004",
                        "duration-to-seconds: expected a single duration");
    }
    const char* t = a.type ? a.type : "";
    int accepted = strcmp(t, "xs:dayTimeDuration") == 0 ||
                   strcmp(t, "xs:duration") == 0 ||
                   strcmp(t, "xs:yearMonthDuration") == 0 ||
                   strcmp(t, "xs:untypedAtomic") == 0;
    if (!accepted) {
        fn40_arg_free(&a);
        return fn40_err(ctx, "XPTY0004",
                        "duration-to-seconds: expected a duration");
    }
    Fn40DurParts p = fn40_parse_duration_lex(a.value ? a.value : "");
    if (!p.ok || p.months_nonzero) {
        fn40_arg_free(&a);
        return fn40_err(ctx, "XPTY0004",
                        "duration-to-seconds: expected a dayTimeDuration");
    }
    char decbuf[192];
    if (p.frac_other) {
        double dv = 0;
        if (!leptris_dur_try_seconds(a.value ? a.value : "", &dv) ||
            !isfinite(dv)) {
            fn40_arg_free(&a);
            return fn40_err(ctx, "XPTY0004",
                            "duration-to-seconds: invalid duration");
        }
        snprintf(decbuf, sizeof decbuf, "%.17g", dv);
    } else {
        int neg = p.neg && (p.whole_secs != 0 || p.frac[0] != 0);
        char wb[32];
        snprintf(wb, sizeof wb, "%llu", p.whole_secs);
        if (p.frac[0])
            snprintf(decbuf, sizeof decbuf, "%s%s.%s",
                     neg ? "-" : "", wb, p.frac);
        else
            snprintf(decbuf, sizeof decbuf, "%s%s",
                     neg ? "-" : "", wb);
    }
    double dv = strtod(decbuf, NULL);
    fn40_arg_free(&a);
    struct leptris_xpath_result* out =
        xpath_result_new(XPATH_RESULT_NUMBER);
    if (!out) return NULL;
    out->value.number_value = dv;
    out->decimal_lex = leptris_strdup(decbuf);
    out->atomic_type = "xs:decimal";
    return out;
}

static struct leptris_xpath_result* fn_days_in_month(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    (void)n;
    Fn40Arg a;
    if (!fn40_arg_eval(ctx, args, 0, &a)) return NULL;
    if (a.empty) { fn40_arg_free(&a); return seq_new(); }
    if (a.many) {
        fn40_arg_free(&a);
        return fn40_err(ctx, "XPTY0004",
                        "days-in-month: expected a single date value");
    }
    const char* t = a.type ? a.type : "";
    int accepted = strcmp(t, "xs:date") == 0 ||
                   strcmp(t, "xs:dateTime") == 0 ||
                   strcmp(t, "xs:gYearMonth") == 0 ||
                   strcmp(t, "xs:untypedAtomic") == 0;
    if (!accepted) {
        fn40_arg_free(&a);
        return fn40_err(ctx, "XPTY0004",
                        "days-in-month: expected a date or gYearMonth");
    }
    int y = 0, mo = 0;
    const char* s = a.value ? a.value : "";
    if (sscanf(s, "%d-%d", &y, &mo) != 2 || mo < 1 || mo > 12) {
        fn40_arg_free(&a);
        return fn40_err(ctx, "FORG0001",
                        "days-in-month: invalid date lexical");
    }
    fn40_arg_free(&a);
    static const int mlen[12] = { 31,28,31,30,31,30,
                                  31,31,30,31,30,31 };
    int days = mlen[mo - 1];
    if (mo == 2) {
        int leap = ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0);
        days += leap;
    }
    struct leptris_xpath_result* out =
        xpath_result_new(XPATH_RESULT_NUMBER);
    if (!out) return NULL;
    out->value.number_value = (double)days;
    out->atomic_type = "xs:integer";
    out->is_int = 1;
    out->int_value = days;
    return out;
}

static struct leptris_xpath_result* fn_collation_available(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    (void)n;
    Fn40Arg a;
    if (!fn40_arg_eval(ctx, args, 0, &a)) return NULL;
    if (a.many) {
        fn40_arg_free(&a);
        return fn40_err(ctx, "XPTY0004",
                        "collation-available: expected a collation URI");
    }
    int ok = 0;
    if (!a.empty) {
        const char* t = a.type ? a.type : "";
        int accepted = strcmp(t, "xs:string") == 0 ||
                       strcmp(t, "xs:anyURI") == 0 ||
                       strcmp(t, "xs:untypedAtomic") == 0;
        if (!accepted) {
            fn40_arg_free(&a);
            return fn40_err(ctx, "XPTY0004",
                            "collation-available: expected a string URI");
        }
        leptris_collation coll;
        ok = leptris_collation_from_uri(a.value ? a.value : "",
                                        &coll) == 0;
    }
    fn40_arg_free(&a);
    struct leptris_xpath_result* out =
        xpath_result_new(XPATH_RESULT_BOOLEAN);
    if (out) out->value.boolean_value = ok;
    return out;
}

/* ---- F&O 4.0 fn:type-of (slice 39) ---- */
static const char* fn40_typeof_tag(int tag) {
    switch (tag) {
        case (int)LEPTRIS_NODE_TYPE_ELEMENT: return "element()";
        case (int)LEPTRIS_NODE_TYPE_TEXT:
        case (int)LEPTRIS_NODE_TYPE_CDATA: return "text()";
        case (int)LEPTRIS_NODE_TYPE_COMMENT: return "comment()";
        case (int)LEPTRIS_NODE_TYPE_PI:
            return "processing-instruction()";
        case (int)LEPTRIS_NODE_TYPE_DOCUMENT: return "document-node()";
        case (int)LEPTRIS_NODE_ATTRIBUTE: return "attribute()";
        case (int)LEPTRIS_NODE_NAMESPACE: return "namespace-node()";
        default: return "item()";
    }
}

static void fn40_typeof_member(void* nd, char* buf, size_t cap) {
    int tag = nd ? (int)XPATH_NODE_TYPE(nd) : -1;
    if (tag == (int)LEPTRIS_NODE_TEXT) {
        const char* c = ((XPathTextNode*)nd)->content;
        if (c && c[0] == '\x03' && c[1]) {
            char m = c[1];
            if (strncmp(c, "\x03MAP", 4) == 0) {
                snprintf(buf, cap, "map(*)");
                return;
            }
            if (strncmp(c, "\x03LST", 4) == 0 ||
                strncmp(c, "\x03SEQ", 4) == 0) {
                snprintf(buf, cap, "array(*)");
                return;
            }
            if (m == 'F' &&
                (c[2] == 'R' ||
                 (c[2] == 'N' && c[3] == '\x02') || c[2] == 'P' ||
                 c[2] == 'B')) {
                snprintf(buf, cap, "fn(*)");
                return;
            }
            if (m == 'P') {
                void* cn = xpath_carrier_node_of(c);
                if (cn) {
                    snprintf(buf, cap, "%s",
                             fn40_typeof_tag((int)XPATH_NODE_TYPE(cn)));
                    return;
                }
                snprintf(buf, cap, "xs:string");
                return;
            }
            if (m == 'd') {
                double tmp = 0;
                snprintf(buf, cap,
                         leptris_dur_try_seconds(c + 2, &tmp)
                             ? "xs:dayTimeDuration"
                             : "xs:yearMonthDuration");
                return;
            }
            static const struct {
                char m;
                const char* t;
            } k_marks[] = {
                {'N', "xs:integer"}, {'D', "xs:decimal"},
                {'O', "xs:double"}, {'F', "xs:float"},
                {'B', "xs:boolean"}, {'T', "xs:dateTime"},
                {'E', "xs:date"}, {'t', "xs:time"},
                {'Y', "xs:gYear"}, {'J', "xs:gYearMonth"},
                {'K', "xs:gMonthDay"}, {'Q', "xs:gDay"},
                {'H', "xs:gMonth"}, {'X', "xs:hexBinary"},
                {'W', "xs:base64Binary"}, {'Z', "xs:QName"},
                {'U', "xs:untypedAtomic"},
            };
            for (size_t i = 0; i < sizeof k_marks / sizeof k_marks[0]; i++)
                if (m == k_marks[i].m) {
                    snprintf(buf, cap, "%s", k_marks[i].t);
                    return;
                }
        }
        snprintf(buf, cap, "xs:string");
        return;
    }
    if (tag >= 0) {
        snprintf(buf, cap, "%s", fn40_typeof_tag(tag));
        return;
    }
    snprintf(buf, cap, "xs:string");
}

static struct leptris_xpath_result* fn_type_of(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    (void)n;
    struct leptris_xpath_result* r = xpath_evaluate(ctx, args[0]);
    if (!r) return NULL;
    char out[256];
    out[0] = 0;
    if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value) {
        XPathNodeSet* ns = r->value.nodeset_value;
        int empty = 0;
        size_t i0 = 0;
        if (ns->count == 0) {
            empty = 1;
        } else {
            /* synthetic empty-sequence marker member */
            while (i0 < ns->count && ns->nodes[i0] &&
                   (int)XPATH_NODE_TYPE(ns->nodes[i0]) ==
                       LEPTRIS_NODE_TEXT) {
                const char* c =
                    ((XPathTextNode*)ns->nodes[i0])->content;
                if (c && strcmp(c, "\x03E") == 0) {
                    i0++;
                    continue;
                }
                break;
            }
            if (i0 >= ns->count) empty = 1;
        }
        if (empty) {
            snprintf(out, sizeof out, "empty-sequence()");
        } else if (ns->count - i0 == 1) {
            fn40_typeof_member(ns->nodes[i0], out, sizeof out);
        } else {
            char types[16][64];
            size_t nt = 0;
            for (size_t i = i0; i < ns->count; i++) {
                if (!ns->nodes[i]) continue;
                char tb[64];
                fn40_typeof_member(ns->nodes[i], tb, sizeof tb);
                if (strcmp(tb, "empty-sequence()") == 0) continue;
                int found = 0;
                for (size_t j = 0; j < nt; j++)
                    if (strcmp(types[j], tb) == 0) { found = 1; break; }
                if (!found && nt < 16)
                    snprintf(types[nt++], sizeof types[0], "%s", tb);
            }
            if (nt == 0) {
                snprintf(out, sizeof out, "empty-sequence()");
            } else if (nt == 1) {
                snprintf(out, sizeof out, "%s+", types[0]);
            } else {
                size_t o = 0;
                o += (size_t)snprintf(out + o, sizeof out - o, "(");
                for (size_t j = 0;
                     j < nt && o + 4 < sizeof out; j++) {
                    if (j)
                        o += (size_t)snprintf(out + o,
                                              sizeof out - o, "|");
                    o += (size_t)snprintf(out + o, sizeof out - o,
                                          "%s", types[j]);
                }
                snprintf(out + o, sizeof out - o, ")+");
            }
        }
    } else if (r->type == XPATH_RESULT_NUMBER) {
        const char* at = r->atomic_type;
        if (!at)
            snprintf(out, sizeof out, "xs:integer");
        else
            snprintf(out, sizeof out, "%s", at);
    } else if (r->type == XPATH_RESULT_BOOLEAN) {
        snprintf(out, sizeof out, "xs:boolean");
    } else if (r->type == XPATH_RESULT_STRING) {
        snprintf(out, sizeof out, "%s",
                 r->atomic_type ? r->atomic_type : "xs:string");
    } else {
        snprintf(out, sizeof out, "item()");
    }
    xpath_result_free(r);
    struct leptris_xpath_result* res =
        xpath_result_new(XPATH_RESULT_STRING);
    if (!res) return NULL;
    res->value.string_value = leptris_strdup(out);
    return res;
}

/* F&O 4.0 fn:parse-QName($value as xs:string?) as xs:QName?
 * Parses an NCName, prefix:local (resolved in the static context),
 * or Q{uri}local lexical QName. */
static struct leptris_xpath_result* fn_parse_qname(XPathContext* ctx,
        XPathASTNode** args, size_t n) {
    (void)n;
    Fn40Arg a;
    if (!fn40_arg_eval(ctx, args, 0, &a)) return NULL;
    if (a.empty) {
        fn40_arg_free(&a);
        return seq_new();
    }
    const char* ty = a.type ? a.type : "";
    if (a.many ||
        (strcmp(ty, "xs:string") != 0 &&
         strcmp(ty, "xs:untypedAtomic") != 0)) {
        fn40_arg_free(&a);
        return fn40_err(ctx, "XPTY0004",
                        "parse-QName: expected a string");
    }
    const char* v = a.value ? a.value : "";
    while (isspace((unsigned char)*v)) v++;
    size_t vl = strlen(v);
    while (vl && isspace((unsigned char)v[vl - 1])) vl--;
    char* lex = (char*)malloc(vl + 1);
    if (!lex) {
        fn40_arg_free(&a);
        return NULL;
    }
    memcpy(lex, v, vl);
    lex[vl] = 0;
    fn40_arg_free(&a);
    char* uri = NULL;
    char* outlex = NULL;
    int err = 0;
    if (lex[0] == 'Q' && lex[1] == '{') {
        const char* close = strchr(lex + 2, '}');
        if (!close) {
            err = 1;
        } else {
            for (const char* p = lex + 2; p < close; p++)
                if (*p == '{') { err = 1; break; }
            if (!err) {
                const char* local = close + 1;
                if (!fn40_is_ncname(local)) {
                    err = 1;
                } else {
                    size_t ul = (size_t)(close - (lex + 2));
                    uri = (char*)malloc(ul + 1);
                    if (uri) {
                        memcpy(uri, lex + 2, ul);
                        uri[ul] = 0;
                    }
                    outlex = leptris_strdup(local);
                }
            }
        }
    } else {
        const char* colon = strchr(lex, ':');
        if (colon) {
            if (strchr(colon + 1, ':')) {
                err = 1;
            } else {
                size_t pl = (size_t)(colon - lex);
                char pfx[80];
                if (pl == 0 || pl >= sizeof pfx) {
                    err = 1;
                } else {
                    memcpy(pfx, lex, pl);
                    pfx[pl] = 0;
                    const char* local = colon + 1;
                    if (!fn40_is_ncname(pfx) ||
                        !fn40_is_ncname(local)) {
                        err = 1;
                    } else {
                        const char* u =
                            xq_qname_prefix_uri(ctx, pfx, pl);
                        if (!u || !u[0]) {
                            err = 2;
                        } else {
                            uri = leptris_strdup(u);
                            outlex = leptris_strdup(lex);
                        }
                    }
                }
            }
        } else if (!fn40_is_ncname(lex)) {
            err = 1;
        } else {
            uri = leptris_strdup("");
            outlex = leptris_strdup(lex);
        }
    }
    free(lex);
    if (err) {
        free(uri);
        free(outlex);
        return fn40_err(ctx, err == 2 ? "FONS0004" : "FOCA0002",
                        "parse-QName: invalid lexical QName");
    }
    struct leptris_xpath_result* out =
        xpath_result_new(XPATH_RESULT_STRING);
    if (!out) {
        free(uri);
        free(outlex);
        return NULL;
    }
    out->value.string_value = outlex;
    out->atomic_type = "xs:QName";
    out->decimal_lex = xq_qname_canonical(outlex ? outlex : "",
                                          uri ? uri : "");
    snprintf(last_qname_uri, sizeof(last_qname_uri), "%s",
             uri ? uri : "");
    free(uri);
    return out;
}

void xpath_register_fn31(XPathFunctionRegistry* registry) {
    if (!registry) return;
    xpath_function_registry_register(registry, "exists", fn_exists, 1, 1);
    xpath_function_registry_register(registry, "empty", fn_empty, 1, 1);
    xpath_function_registry_register(registry, "head", fn_head, 1, 1);
    xpath_function_registry_register(registry, "tail", fn_tail, 1, 1);
    xpath_function_registry_register(registry, "reverse", fn_reverse, 1, 1);
    xpath_function_registry_register(registry, "unordered", fn_unordered, 1, 1);
    /* fn:data (F&O 2.4, #2183): atomization, zero-arg rides the
     * context item */
    xpath_function_registry_register(registry, "data", fn_data, 0, 1);
    xpath_function_registry_register(registry, "doc", fn_doc, 1, 1);
    xpath_function_registry_register(registry, "parse-xml",
                                     fn_parse_xml, 1, 1);
    xpath_function_registry_register(registry, "parse-xml-fragment",
                                     fn_parse_xml_fragment, 1, 1);
    xpath_function_registry_register(registry, "collection",
                                     fn_collection, 0, 1);
    xpath_function_registry_register(registry, "subsequence", fn_subsequence, 2, 3);
    xpath_function_registry_register(registry, "remove", fn_remove, 2, 2);
    xpath_function_registry_register(registry, "insert-before", fn_insert_before, 3, 3);
    xpath_function_registry_register(registry, "index-of", fn_index_of, 2, 3);
    xpath_function_registry_register(registry, "distinct-values", fn_distinct_values, 1, 2);
    xpath_function_registry_register(registry, "avg", fn_avg, 1, 1);
    xpath_function_registry_register(registry, "min", fn_min, 1, 1);
    xpath_function_registry_register(registry, "max", fn_max, 1, 1);
    xpath_function_registry_register(registry, "zero-or-one", fn_zero_or_one, 1, 1);
    xpath_function_registry_register(registry, "one-or-more", fn_one_or_more, 1, 1);
    xpath_function_registry_register(registry, "exactly-one", fn_exactly_one, 1, 1);

    xpath_function_registry_register(registry, "function-lookup", fn_function_lookup, 2, 2);
    xpath_function_registry_register(registry, "function-name", fn_function_name, 1, 1);
    xpath_function_registry_register(registry, "function-arity", fn_function_arity, 1, 1);
    xpath_function_registry_register(registry, "for-each", fn_for_each, 2, 2);
    xpath_function_registry_register(registry, "filter", fn_filter, 2, 2);
    xpath_function_registry_register(registry, "every", fn_every, 1, 2);
    xpath_function_registry_register(registry, "some", fn_some, 1, 2);
    xpath_function_registry_register(registry, "fold-left", fn_fold_left, 3, 3);
    xpath_function_registry_register(registry, "fold-right", fn_fold_right, 3, 3);
    xpath_function_registry_register(registry, "for-each-pair", fn_for_each_pair, 3, 3);
    xpath_function_registry_register(registry, "sort", fn_sort_seq, 1, 3);
    xpath_function_registry_register(registry, "apply", fn_apply, 2, 2);

    xpath_function_registry_register(registry, "map:for-each", fn_map_for_each, 2, 2);

    xpath_function_registry_register(registry, "array:for-each", fn_array_for_each, 2, 2);
    xpath_function_registry_register(registry, "array:filter", fn_array_filter, 2, 2);
    xpath_function_registry_register(registry, "array:fold-left", fn_array_fold_left, 3, 3);
    xpath_function_registry_register(registry, "array:fold-right", fn_array_fold_right, 3, 3);

    xpath_function_registry_register(registry, "math:sqrt", fn_sqrt, 1, 1);
    xpath_function_registry_register(registry, "innermost", fn_innermost, 1, 1);
    xpath_function_registry_register(registry, "outermost", fn_outermost, 1, 1);
    xpath_function_registry_register(registry, "has-children", fn_has_children, 0, 1);
    xpath_function_registry_register(registry, "nilled", fn_nilled, 0, 1);
    xpath_function_registry_register(registry, "path", fn_path, 0, 1);
    /* fn:root (F&O 14.5): the tree's root node — the engine's '/' on
     * an attached tree, the context element itself on a parentless
     * one (the §3.12.4 CTA data model, #2277) */
    xpath_function_registry_register(registry, "root", fn_root, 0, 1);
    xpath_function_registry_register(registry, "base-uri", fn_base_uri, 0, 1);
    xpath_function_registry_register(registry, "document-uri", fn_document_uri, 0, 1);
    xpath_function_registry_register(registry, "static-base-uri", fn_static_base_uri, 0, 0);
    xpath_function_registry_register(registry, "doc-available", fn_doc_available, 1, 1);
    xpath_function_registry_register(registry, "json-doc", fn_json_doc, 1, 1);
    xpath_function_registry_register(registry, "compare", fn_compare, 2, 3);
#if LEPTRIS_HAS_DUCET
    xpath_function_registry_register(registry, "collation-key",
                                     fn_collation_key, 1, 2);
#endif
    xpath_function_registry_register(registry, "codepoint-equal", fn_codepoint_equal, 2, 2);
#ifdef LEPTRIS_HAS_UTF8PROC
    xpath_function_registry_register(registry, "normalize-unicode", fn_normalize_unicode, 1, 2);
#endif
    xpath_function_registry_register(registry, "resolve-QName", fn_resolve_qname, 2, 2);
    xpath_function_registry_register(registry, "in-scope-prefixes", fn_in_scope_prefixes, 1, 1);
    xpath_function_registry_register(registry, "environment-variable", fn_environment_variable, 1, 1);
    xpath_function_registry_register(registry, "available-environment-variables", fn_available_env_vars, 0, 0);
    xpath_function_registry_register(registry, "unparsed-text", fn_unparsed_text, 1, 2);
    xpath_function_registry_register(registry, "unparsed-text-lines", fn_unparsed_text_lines, 1, 2);
    xpath_function_registry_register(registry, "unparsed-text-available", fn_unparsed_text_available, 1, 2);
    xpath_function_registry_register(registry, "uri-collection", fn_uri_collection, 0, 1);
    xpath_function_registry_register(registry, "random-number-generator", fn_random_number_generator, 0, 1);
    xpath_function_registry_register(registry, "format-number", fn_format_number_plain, 2, 3);
    xpath_function_registry_register(registry, "snapshot", fn_snapshot, 1, 1);
#ifdef LEPTRIS_HAVE_POSIX_RE
    xpath_function_registry_register(registry, "analyze-string", fn_analyze_string, 2, 3);
#endif
    xpath_function_registry_register(registry, "math:pow", fn_pow, 2, 2);
    xpath_function_registry_register(registry, "math:exp", fn_exp, 1, 1);
    xpath_function_registry_register(registry, "math:exp10", fn_exp10, 1, 1);
    xpath_function_registry_register(registry, "math:log", fn_log, 1, 1);
    xpath_function_registry_register(registry, "math:log10", fn_log10, 1, 1);
    xpath_function_registry_register(registry, "math:sin", fn_sin, 1, 1);
    xpath_function_registry_register(registry, "math:cos", fn_cos, 1, 1);
    xpath_function_registry_register(registry, "math:tan", fn_tan, 1, 1);
    xpath_function_registry_register(registry, "math:asin", fn_asin, 1, 1);
    xpath_function_registry_register(registry, "math:acos", fn_acos, 1, 1);
    xpath_function_registry_register(registry, "math:atan", fn_atan, 1, 1);
    xpath_function_registry_register(registry, "math:atan2", fn_atan2, 2, 2);
    xpath_function_registry_register(registry, "math:sinh", fn_sinh, 1, 1);
    xpath_function_registry_register(registry, "math:cosh", fn_cosh, 1, 1);
    xpath_function_registry_register(registry, "math:tanh", fn_tanh, 1, 1);
    xpath_function_registry_register(registry, "math:pi", fn_pi, 0, 0);
    xpath_function_registry_register(registry, "math:e", fn_e, 0, 0);
    xpath_function_registry_register(registry, "abs", fn_abs, 1, 1);
    xpath_function_registry_register(registry, "identity", fn_identity, 1, 1);
    xpath_function_registry_register(registry, "round-half-to-even", fn_round_half_even, 1, 2);

    xpath_function_registry_register(registry, "format-integer", fn_format_integer, 2, 3);
    xpath_function_registry_register(registry, "contains-token", fn_contains_token, 2, 3);
    xpath_function_registry_register(registry, "default-collation", fn_default_collation, 0, 0);
    xpath_function_registry_register(registry, "collation-available", fn_collation_available, 1, 1);
    xpath_function_registry_register(registry, "seconds", fn_seconds, 1, 1);
    xpath_function_registry_register(registry, "duration-to-seconds", fn_duration_to_seconds, 1, 1);
    xpath_function_registry_register(registry, "days-in-month", fn_days_in_month, 1, 1);
    xpath_function_registry_register(registry, "type-of", fn_type_of, 1, 1);
    xpath_function_registry_register(registry, "parse-QName", fn_parse_qname, 1, 1);
    xpath_function_registry_register(registry, "default-language", fn_default_language, 0, 0);
    xpath_function_registry_register(registry, "string-to-codepoints", fn_string_to_codepoints, 1, 1);
    xpath_function_registry_register(registry, "codepoints-to-string", fn_codepoints_to_string, 1, 1);
    xpath_function_registry_register(registry, "encode-for-uri", fn_encode_for_uri, 1, 1);
    xpath_function_registry_register(registry, "iri-to-uri", fn_iri_to_uri, 1, 1);
    xpath_function_registry_register(registry, "escape-html-uri", fn_escape_html_uri, 1, 1);
    xpath_function_registry_register(registry, "QName", fn_qname, 2, 2);
    xpath_function_registry_register(registry, "local-name-from-QName", fn_local_from_qname, 1, 1);
    xpath_function_registry_register(registry, "prefix-from-QName", fn_prefix_from_qname, 1, 1);
    xpath_function_registry_register(registry, "namespace-uri-from-QName", fn_ns_from_qname, 1, 1);
    xpath_function_registry_register(registry, "expanded-QName", fn_expanded_qname, 1, 1);
    xpath_function_registry_register(registry, "node-name", fn_node_name, 0, 1);
    /* Dates & durations (05, first slice) — canonical xs: prefix. */
    xpath_function_registry_register(registry, "xs:date", fn_xs_date_t, 1, 1);
    /* Atomic constructors (06) — canonical xs: prefix. */
    xpath_function_registry_register(registry, "xs:string", fn_passthrough_ctor, 1, 1);
    xpath_function_registry_register(registry, "xs:NCName", fn_ncname_ctor, 1, 1);
    xpath_function_registry_register(registry, "xs:Name", fn_name_ctor, 1, 1);
    xpath_function_registry_register(registry, "xs:token", fn_token_ctor, 1, 1);
    xpath_function_registry_register(registry, "xs:normalizedString", fn_normalizedstring_ctor, 1, 1);
    xpath_function_registry_register(registry, "xs:language", fn_language_ctor, 1, 1);
    xpath_function_registry_register(registry, "xs:NMTOKEN", fn_nmtoken_ctor, 1, 1);
    xpath_function_registry_register(registry, "xs:ID", fn_id_ctor, 1, 1);
    xpath_function_registry_register(registry, "xs:IDREF", fn_idref_ctor, 1, 1);
    xpath_function_registry_register(registry, "xs:ENTITY", fn_entity_ctor, 1, 1);
    xpath_function_registry_register(registry, "xs:anyURI", fn_passthrough_ctor, 1, 1);
    xpath_function_registry_register(registry, "xs:integer", fn_xs_integer, 1, 1);
    xpath_function_registry_register(registry, "xs:double", fn_xs_double, 1, 1);
    xpath_function_registry_register(registry, "xs:float", fn_xs_float, 1, 1);
    xpath_function_registry_register(registry, "xs:decimal", fn_xs_decimal, 1, 1);
    xpath_function_registry_register(registry, "xs:byte", fn_xs_byte, 1, 1);
    xpath_function_registry_register(registry, "xs:unsignedByte", fn_xs_ubyte, 1, 1);
    xpath_function_registry_register(registry, "xs:unsignedInt", fn_xs_uint, 1, 1);
    xpath_function_registry_register(registry, "xs:int", fn_xs_int, 1, 1);
    xpath_function_registry_register(registry, "xs:long", fn_xs_long, 1, 1);
    xpath_function_registry_register(registry, "xs:short", fn_xs_short, 1, 1);
    xpath_function_registry_register(registry, "xs:unsignedShort", fn_xs_ushort, 1, 1);
    xpath_function_registry_register(registry, "xs:unsignedLong", fn_xs_ulong, 1, 1);
    xpath_function_registry_register(registry, "xs:negativeInteger", fn_xs_negint, 1, 1);
    xpath_function_registry_register(registry, "xs:positiveInteger", fn_xs_posint, 1, 1);
    xpath_function_registry_register(registry, "xs:nonPositiveInteger", fn_xs_nonpos, 1, 1);
    xpath_function_registry_register(registry, "xs:nonNegativeInteger", fn_xs_nonneg, 1, 1);
    xpath_function_registry_register(registry, "xs:boolean", fn_xs_boolean, 1, 1);
    xpath_function_registry_register(registry, "xs:dateTime", fn_xs_datetime_t, 1, 1);
    xpath_function_registry_register(registry, "xs:dateTimeStamp", fn_xs_datetimestamp_t, 1, 1);
    xpath_function_registry_register(registry, "xs:time", fn_time_ctor, 1, 1);
    xpath_function_registry_register(registry, "xs:duration", fn_duration_ctor, 1, 1);
    xpath_function_registry_register(registry, "xs:dayTimeDuration", fn_daytimeduration_ctor, 1, 1);
    xpath_function_registry_register(registry, "xs:yearMonthDuration", fn_yearmonthduration_ctor, 1, 1);
    xpath_function_registry_register(registry, "xs:QName", fn_qname_ctor, 1, 2);
    /* String-classed and gREG surface (QT3 deep-equal/index-of/
     * distinct-values families): untypedAtomic is string-equal;
     * binary/gREG compare by lexical form in this engine. */
    xpath_function_registry_register(registry, "xs:untypedAtomic", fn_untypedatomic_ctor, 1, 1);
    xpath_function_registry_register(registry, "xs:hexBinary", fn_hexbinary_ctor, 1, 1);
    xpath_function_registry_register(registry, "xs:base64Binary", fn_base64binary_ctor, 1, 1);
    xpath_function_registry_register(registry, "xs:gYear", fn_gyear_ctor, 1, 1);
    xpath_function_registry_register(registry, "xs:gYearMonth", fn_gyearmonth_ctor, 1, 1);
    xpath_function_registry_register(registry, "xs:gMonthDay", fn_gmonthday_ctor, 1, 1);
    xpath_function_registry_register(registry, "xs:gMonth", fn_gmonth_ctor, 1, 1);
    xpath_function_registry_register(registry, "xs:gDay", fn_gday_ctor, 1, 1);
    xpath_function_registry_register(registry, "implicit-timezone", fn_implicit_tz, 0, 0);
    xpath_function_registry_register(registry, "current-dateTime", fn_current_dt, 0, 0);
    xpath_function_registry_register(registry, "current-date", fn_current_date, 0, 0);
    xpath_function_registry_register(registry, "current-time", fn_current_time, 0, 0);
    xpath_function_registry_register(registry, "adjust-dateTime-to-timezone", fn_adjust_dttz, 1, 2);
    xpath_function_registry_register(registry, "adjust-date-to-timezone", fn_adjust_dtetz, 1, 2);
    xpath_function_registry_register(registry, "adjust-time-to-timezone", fn_adjust_ttz, 1, 2);
    xpath_function_registry_register(registry, "format-dateTime", fn_format_dttz, 2, 5);
    xpath_function_registry_register(registry, "format-date", fn_format_dtetz, 2, 5);
    xpath_function_registry_register(registry, "format-time", fn_format_ttz, 2, 5);
    xpath_function_registry_register(registry, "year-from-dateTime", fn_year_from_dt, 1, 1);
    xpath_function_registry_register(registry, "year-from-date", fn_year_from_dt, 1, 1);
    xpath_function_registry_register(registry, "month-from-date", fn_month_from_dt, 1, 1);
    xpath_function_registry_register(registry, "day-from-date", fn_day_from_dt, 1, 1);
    xpath_function_registry_register(registry, "hours-from-dateTime", fn_hours_from_t, 1, 1);
    xpath_function_registry_register(registry, "minutes-from-dateTime", fn_minutes_from_t, 1, 1);
    xpath_function_registry_register(registry, "seconds-from-dateTime", fn_seconds_from_t, 1, 1);
    xpath_function_registry_register(registry, "minutes-from-duration", fn_minutes_from_dur, 1, 1);
    xpath_function_registry_register(registry, "months-from-duration", fn_months_from_dur, 1, 1);
    xpath_function_registry_register(registry, "years-from-duration", fn_years_from_dur, 1, 1);
    xpath_function_registry_register(registry, "seconds-from-duration", fn_seconds_from_dur, 1, 1);
    xpath_function_registry_register(registry, "timezone-from-dateTime", fn_timezone_from, 1, 1);
    xpath_function_registry_register(registry, "timezone-from-date", fn_timezone_from, 1, 1);
    xpath_function_registry_register(registry, "timezone-from-time", fn_timezone_from, 1, 1);
    xpath_function_registry_register(registry, "parse-ietf-date", fn_parse_ietf_date, 1, 1);
    xpath_function_registry_register(registry, "month-from-dateTime", fn_month_from_dt, 1, 1);
    xpath_function_registry_register(registry, "day-from-dateTime", fn_day_from_dt, 1, 1);
    xpath_function_registry_register(registry, "hours-from-time", fn_hours_from_t, 1, 1);
    xpath_function_registry_register(registry, "minutes-from-time", fn_minutes_from_t, 1, 1);
    xpath_function_registry_register(registry, "seconds-from-time", fn_seconds_from_t, 1, 1);
    xpath_function_registry_register(registry, "days-from-duration", fn_days_from_dur, 1, 1);
    xpath_function_registry_register(registry, "hours-from-duration", fn_hours_from_dur, 1, 1);
    xpath_function_registry_register(registry, "matches", fn_matches, 2, 3);
    xpath_function_registry_register(registry, "replace", fn_replace, 3, 4);
    xpath_function_registry_register(registry, "tokenize", fn_tokenize, 1, 3);
    /* Maps (08, first slice) — canonical map: prefix. */
    xpath_function_registry_register(registry, "map:get", fn_map_get, 2, 3);
    xpath_function_registry_register(registry, "map:entry", fn_map_entry, 2, 2);
    xpath_function_registry_register(registry, "map:size", fn_map_size, 1, 1);
    xpath_function_registry_register(registry, "map:keys", fn_map_keys, 1, 1);
    xpath_function_registry_register(registry, "map:contains", fn_map_contains, 2, 2);
    xpath_function_registry_register(registry, "map:put", fn_map_put, 3, 3);
    xpath_function_registry_register(registry, "map:remove", fn_map_remove, 2, 2);
    xpath_function_registry_register(registry, "map:merge", fn_map_merge, 1, 2);
    xpath_function_registry_register(registry, "map:build", fn_map_build, 1, 4);
    xpath_function_registry_register(registry, "map:empty", fn_map_empty, 1, 1);
    xpath_function_registry_register(registry, "map:entries", fn_map_entries, 1, 1);
    xpath_function_registry_register(registry, "map:items", fn_map_items, 1, 1);
    xpath_function_registry_register(registry, "map:filter", fn_map_filter, 2, 2);
    xpath_function_registry_register(registry, "map:find", fn_map_find, 2, 2);
    /* Arrays (08C) — canonical array: prefix, over the map repr. */
    xpath_function_registry_register(registry, "array:size", fn_array_size, 1, 1);
    xpath_function_registry_register(registry, "array:empty", fn_array_empty, 1, 1);
    xpath_function_registry_register(registry, "array:head", fn_array_head, 1, 1);
    xpath_function_registry_register(registry, "array:foot", fn_array_foot, 1, 1);
    xpath_function_registry_register(registry, "array:tail", fn_array_tail, 1, 1);
    xpath_function_registry_register(registry, "array:trunk", fn_array_trunk, 1, 1);
    xpath_function_registry_register(registry, "array:items", fn_array_items, 1, 1);
    xpath_function_registry_register(registry, "array:split", fn_array_split, 1, 1);
    xpath_function_registry_register(registry, "array:slice", fn_array_slice, 1, 4);
    xpath_function_registry_register(registry, "array:flatten", fn_array_flatten, 1, 1);
    xpath_function_registry_register(registry, "array:reverse", fn_array_reverse, 1, 1);
    xpath_function_registry_register(registry, "array:insert-before",
                                     fn_array_insert_before, 3, 3);
    xpath_function_registry_register(registry, "array:index-of",
                                     fn_array_index_of, 2, 3);
    xpath_function_registry_register(registry, "array:index-where",
                                     fn_array_index_where, 2, 2);
    xpath_function_registry_register(registry, "array:for-each-pair",
                                     fn_array_for_each_pair, 3, 3);
    xpath_function_registry_register(registry, "array:build",
                                     fn_array_build, 1, 2);
    xpath_function_registry_register(registry, "array:get", fn_array_get, 2, 3);
    xpath_function_registry_register(registry, "array:append", fn_array_append, 2, 2);
    xpath_function_registry_register(registry, "array:put", fn_array_put, 3, 3);
    xpath_function_registry_register(registry, "array:remove", fn_array_remove, 2, 2);
    xpath_function_registry_register(registry, "array:join", fn_array_join, 1, 1);
    xpath_function_registry_register(registry, "array:subarray",
                                     fn_array_subarray, 2, 3);
    /* JSON (08D). */
    xpath_function_registry_register(registry, "parse-json", fn_parse_json, 1, 1);
    xpath_function_registry_register(registry, "json-to-xml", fn_json_to_xml, 1, 1);
    xpath_function_registry_register(registry, "xml-to-json", fn_xml_to_json, 1, 1);
    xpath_function_registry_register(registry, "serialize", fn_serialize, 1, 2);
    /* F&O 4.0 (QT4 P2, #2612). */
    xpath_function_registry_register(registry, "foot", fn_foot, 1, 1);
    xpath_function_registry_register(registry, "trunk", fn_trunk, 1, 1);
    xpath_function_registry_register(registry, "characters", fn_characters, 1, 1);
    xpath_function_registry_register(registry, "is-NaN", fn_is_nan, 1, 1);
    xpath_function_registry_register(registry, "decode-from-uri",
                                     fn_decode_from_uri, 1, 1);
    xpath_function_registry_register(registry, "parse-uri", fn_parse_uri, 1, 2);
    xpath_function_registry_register(registry, "build-uri", fn_build_uri, 1, 2);
    xpath_function_registry_register(registry, "element-to-map",
                                     fn_element_to_map, 1, 2);
    xpath_function_registry_register(registry, "element-to-map-plan",
                                     fn_element_to_map_plan, 1, 1);
    xpath_function_registry_register(registry, "map-to-element",
                                     fn_map_to_element, 1, 2);
    xpath_function_registry_register(registry, "partial-apply",
                                     fn_partial_apply, 2, 2);
    xpath_function_registry_register(registry, "parse-integer",
                                     fn_parse_integer, 1, 2);
    xpath_function_registry_register(registry, "insert-separator",
                                     fn_insert_separator, 2, 2);
    xpath_function_registry_register(registry, "replicate", fn_replicate, 2, 2);
    xpath_function_registry_register(registry, "items-at", fn_items_at, 2, 2);
    xpath_function_registry_register(registry, "take-while", fn_take_while, 2, 2);
    xpath_function_registry_register(registry, "drop-while", fn_drop_while, 2, 2);
    xpath_function_registry_register(registry, "while-do", fn_while_do, 3, 3);
    xpath_function_registry_register(registry, "do-until", fn_do_until, 3, 3);
    xpath_function_registry_register(registry, "void", fn_void, 0, 1);
    xpath_function_registry_register(registry, "collation", fn_collation, 1, 1);
    xpath_function_registry_register(registry, "generate", fn_generate, 2, 2);
    xpath_function_registry_register(registry, "index-where",
                                     fn_index_where, 2, 2);
    xpath_function_registry_register(registry, "all-equal",
                                     fn_all_equal_fn, 1, 2);
    xpath_function_registry_register(registry, "all-different",
                                     fn_all_different_fn, 1, 2);
    xpath_function_registry_register(registry, "partition", fn_partition, 2, 2);
    xpath_function_registry_register(registry, "slice", fn_slice, 1, 4);
    xpath_function_registry_register(registry, "trim-space", fn_trim_space, 0, 2);
    xpath_function_registry_register(registry, "distinct-ordered-nodes",
                                     fn_distinct_ordered_nodes, 1, 1);
    xpath_function_registry_register(registry, "siblings", fn_siblings, 0, 1);
    xpath_function_registry_register(registry, "transitive-closure",
                                     fn_transitive_closure, 2, 2);
    xpath_function_registry_register(registry, "duplicate-values",
                                     fn_duplicate_values, 1, 2);
    xpath_function_registry_register(registry, "contains-subsequence",
                                     fn_contains_subsequence, 2, 3);
    xpath_function_registry_register(registry, "starts-with-subsequence",
                                     fn_starts_with_subsequence, 2, 3);
    xpath_function_registry_register(registry, "ends-with-subsequence",
                                     fn_ends_with_subsequence, 2, 3);
    xpath_function_registry_register(registry, "char", fn_char, 1, 1);
    xpath_function_registry_register(registry, "highest", fn_highest, 1, 3);
    xpath_function_registry_register(registry, "lowest", fn_lowest, 1, 3);
    xpath_function_registry_register(registry, "op", fn_op, 1, 1);
    xpath_function_registry_register(registry, "scan", fn_scan, 3, 3);
    xpath_function_registry_register(registry, "pad-string", fn_pad_string,
                                     2, 3);
    xpath_function_registry_register(registry, "index-of-substring",
                                     fn_index_of_substring, 2, 2);
    /* F&O 4.0 fn:dateTime-record family (#2612 slice 25). */
    xpath_function_registry_register(registry, "parts-of-dateTime",
                                     fn_parts_of_datetime, 1, 1);
    xpath_function_registry_register(registry, "build-dateTime",
                                     fn_build_datetime, 1, 1);
    xpath_function_registry_register(registry, "atomic-equal",
                                     fn_atomic_equal, 2, 2);
    /* F&O 4.0 CSV family (#2612 slice 26). */
    xpath_function_registry_register(registry, "parse-csv", fn_parse_csv,
                                     1, 2);
    xpath_function_registry_register(registry, "csv-to-xml",
                                     fn_csv_to_xml, 1, 2);
    xpath_function_registry_register(registry, "csv-doc", fn_csv_doc, 1, 2);
}
