/* evaluator_types.c - XPath type conversion functions
 * Copyright (c) 2024, Ribose Inc.
 *
 * Type conversions per XPath 1.0 specification Section 4
 */

#include "evaluator_internal.h"
#include "xpath_carrier.h"
#include "../leptris_internal.h"
#include "../dom/element.h"
#include "../dom/document_node.h"  /* For LeptrisElement structure */
#include "../dom/text.h"
#include "../dom/comment.h"
#include "../dom/cdata.h"
#include "../dom/pi.h"
#include <stdio.h>
#include <math.h>
#include <string.h>
#include <ctype.h>
#include <limits.h>

/* F&O array string value (functions_ext31.c). */
char* xpath_array_string_value(const char* content);

/* ============================================================================
 * Type Conversions (XPath 1.0 Spec Section 4)
 * ============================================================================ */

/* Number→string, libxml2 xmlXPathFormatNumber parity (the libxslt
 * suite's ground truth): int32-integral values print bare; other
 * values with magnitude in [1e-5, 1e9] print decimal with 15
 * significant digits, trailing zeros trimmed; everything else
 * prints scientific (%.14e, mantissa zeros trimmed, exponent kept).
 * Returns a malloc'd string. */
char* xpath_int_to_string(long long v) {
    char buf[32];
    snprintf(buf, sizeof(buf), "%lld", v);
    return leptris_strdup(buf);
}

int xpath_result_is_float(const struct leptris_xpath_result* r) {
    if (!r) return 0;
    if (r->type != XPATH_RESULT_NODESET)
        return r->atomic_type &&
               strcmp(r->atomic_type, "xs:float") == 0;
    if (!r->value.nodeset_value || r->value.nodeset_value->count != 1)
        return 0;
    void* nd = r->value.nodeset_value->nodes[0];
    if ((int)XPATH_NODE_TYPE(nd) != LEPTRIS_NODE_TEXT) return 0;
    const char* c = ((XPathTextNode*)nd)->content;
    return c && c[0] == '\x03' && c[1] == 'F';
}

char* xpath_number_to_string(double number) {
    if (isnan(number)) return leptris_strdup("NaN");
    if (isinf(number))
        return leptris_strdup(number > 0 ? "Infinity" : "-Infinity");
    if (number == 0.0) return leptris_strdup("0");
    if (number > (double)INT_MIN && number < (double)INT_MAX &&
        number == (double)(int)number) {
        char buf[32];
        snprintf(buf, sizeof(buf), "%d", (int)number);
        return leptris_strdup(buf);
    }

    char work[64];
    int size;
    double absolute_value = fabs(number);
    if (absolute_value > 1e9 || absolute_value < 1e-5) {
        /* Scientific: %21.14e (the width only pads; spaces stripped
         * below), then size stops AT the 'e' so the trim keeps it. */
        size = (int)snprintf(work, sizeof(work), "%21.14e", number);
        while (size > 0 && work[size] != 'e') size--;
    } else {
        /* Decimal: 15 significant digits — the fraction precision
         * spends the budget left after the integer digits. */
        int integer_place, fraction_place;
        if (absolute_value > 0.0) {
            integer_place = (int)log10(absolute_value);
            fraction_place = integer_place > 0 ? 15 - integer_place - 1
                                               : 15 - integer_place;
        } else {
            fraction_place = 1;
        }
        size = (int)snprintf(work, sizeof(work), "%0.*f",
                             fraction_place, number);
    }

    char* start = work;
    while (*start == ' ') start++;
    /* Trim trailing fraction zeros: for the decimal form the tail is
     * just the NUL; for the scientific form it is the exponent. */
    char* after = work + size;
    char* ptr = after;
    while (ptr > start && *(--ptr) == '0') { }
    if (*ptr != '.') ptr++;
    memmove(ptr, after, strlen(after) + 1);
    return leptris_strdup(start);
}

/* XQuery-atomic number spelling (Saxon/QT3): integral doubles print
 * PLAIN up to 1e18, fractions print PLAIN down to 1e-18, everything
 * else scientific; INF/-INF for infinities. The XPath 1.0 surface
 * keeps libxml2 xmlXPathFormatNumber parity (pinned by
 * XsltNumberFormat.MatchesLibxml2 and the libxslt suite), so this
 * spelling is only used where the context sets xquery_spelling. */
char* xpath_number_to_string_xq(double number) {
    return xpath_number_to_string_xq_typed(number, 0);
}

/* float_prec: the value is a float32-widened double — the shortest
 * round-trip loop reads back at float precision so xs:float spells
 * "3.4028235E38", not the widened-double digits. Arithmetic on the
 * double carrier can leave a non-float-representable value; a
 * float-tagged number IS a float, so snap it into the float domain
 * before spelling. */
char* xpath_number_to_string_xq_typed(double number, int float_prec) {
    if (float_prec) number = (double)(float)number;
    if (isnan(number)) return leptris_strdup("NaN");
    if (isinf(number))
        return leptris_strdup(number > 0 ? "INF" : "-INF");
    /* IEEE -0 is == 0.0; XQuery spells negative zero "-0"
     * (round(-0.01) is -0, not 0). */
    if (number == 0.0)
        return leptris_strdup(signbit(number) ? "-0" : "0");
    if (number > -1e18 && number < 1e18 &&
        number == (double)(long long)number) {
        char buf[32];
        snprintf(buf, sizeof(buf), "%lld", (long long)number);
        return leptris_strdup(buf);
    }

    char work[128];
    int size;
    double absolute_value = fabs(number);
    if (absolute_value > 1e18 || absolute_value < 1e-18) {
        /* Shortest round-trip scientific spelling (Saxon/QT3): the
         * fewest mantissa digits that read back as the same double,
         * in canonical form — E separator, exponent sign only for
         * negatives, no trailing zeros ("1.7976931348623157E308",
         * "2E6", "4.9E-324"). Returns directly: the shared trim
         * below must not eat exponent digits. */
        char mant[64];
        int prec;
        for (prec = 1; prec <= 17; prec++) {
            snprintf(mant, sizeof(mant), "%.*e", prec, number);
            double back = strtod(mant, NULL);
            if (float_prec) back = (double)((float)back);
            if (back == number) break;
        }
        char* e = strchr(mant, 'e');
        if (!e) return leptris_strdup(mant);
        *e = 0;
        char* last = mant + strlen(mant);
        while (last > mant && *(last - 1) == '0') last--;
        if (last > mant && *(last - 1) == '.') last--;
        *last = 0;
        const char* exp = e + 1;
        if (*exp == '+') exp++;
        snprintf(work, sizeof(work), "%sE%s", mant, exp);
        return leptris_strdup(work);
    } else {
        /* Shortest round-trip PLAIN spelling: discover the minimal
         * significant-digit count via the e-form (float-aware like
         * the scientific branch), then render fixed-point. The old
         * 15-digit budget truncated the 17th digit, colliding
         * distinct xs:decimals ("1.2" vs "1.2000000000000002")
         * into one spelling. */
        char mant[64];
        int prec;
        for (prec = 1; prec <= 17; prec++) {
            snprintf(mant, sizeof(mant), "%.*e", prec, number);
            double back = strtod(mant, NULL);
            if (float_prec) back = (double)((float)back);
            if (back == number) break;
        }
        int exp10 = 0;
        char* e = strchr(mant, 'e');
        if (e) exp10 = atoi(e + 1);
        /* %.*e prints `prec` digits AFTER the mantissa point, so
         * fixed-point decimals = prec - exp10 ("2.5e+00" -> 1). */
        int decimals = prec - exp10;
        if (decimals < 0) decimals = 0;
        /* tiny plain-range values (1e-18) need exp10 digits of
         * fraction — no 17 cap here or they truncate to "0" */
        if (decimals > 40) decimals = 40;
        size = (int)snprintf(work, sizeof(work), "%.*f",
                             decimals, number);
    }

    char* start = work;
    while (*start == ' ') start++;
    /* Trim trailing fraction zeros ONLY when a decimal point is
     * present: an integral fixed rendering ("%.0f" of 1e18) has no
     * dot, and stripping its zeros destroys the magnitude. */
    if (strchr(start, '.')) {
        char* after = work + size;
        char* ptr = after;
        while (ptr > start && *(--ptr) == '0') { }
        if (*ptr != '.') ptr++;
        memmove(ptr, after, strlen(after) + 1);
    }
    return leptris_strdup(start);
}

/* Get the XPath string-value of a node (all node kinds). Returns a
 * malloc'd string the caller owns. */
char* get_node_text(void* node) {
    if (!node) return leptris_strdup("");

    /* Unified tag space (issue #477): real DOM nodes carry public
     * LeptrisNodeKind values, synthetic nodes carry 6/7/8. */
    int node_type = (int)XPATH_NODE_TYPE(node);

    switch (node_type) {
        case LEPTRIS_NODE_ELEMENT: {
            LeptrisElement element = (LeptrisElement)node;

            /* Use the New DOM text extraction function */
            return leptris_element_get_text_content(element);
        }

        case LEPTRIS_NODE_ATTRIBUTE: {
            LeptrisAttributeNode* attr_node = (LeptrisAttributeNode*)node;
            return leptris_strdup(attr_node->value ? attr_node->value : "");
        }

        case LEPTRIS_NODE_NAMESPACE: {
            /* The string-value of a namespace node is its URI. */
            LeptrisNamespaceNode* ns = (LeptrisNamespaceNode*)node;
            return leptris_strdup(ns->uri ? ns->uri : "");
        }

        case LEPTRIS_NODE_TYPE_DOCUMENT: {
            struct leptris_document* d =
                ((LeptrisDocumentNode*)node)->doc;
            /* XPath string-value of a document node: ALL descendant
             * text nodes in document order. Walk the doc-children
             * chain: text/CDATA children contribute their content and
             * element children their whole subtree text — concatenated
             * in order (mixed RTF fragments: "Hello " + <b>bold</b> +
             * " tail" → "Hello bold tail"; the old direct-text-only
             * scan returned just "Hello  tail" or the root's "bold").
             * Fall back to the root element when a doc has no element
             * on its children chain. */
            size_t cap = 64, len = 0;
            char* acc = (char*)malloc(cap);
            if (!acc) return leptris_strdup("");
            acc[0] = '\0';
            int saw_element = 0;
            for (LeptrisNodeRef c =
                     (LeptrisNodeRef)d->doc_children_head;
                 c; c = leptris_node_get_next_sibling(c)) {
                int ty = leptris_node_get_type(c);
                const char* t = NULL;
                char* owned = NULL;
                if (ty == LEPTRIS_NODE_TYPE_TEXT) {
                    /* #1285 slice 4b: text and CDATA structs no
                     * longer share `content`'s offset — use the
                     * matching accessor. */
                    t = leptris_text_get_content((LeptrisTextNode*)c);
                } else if (ty == LEPTRIS_NODE_TYPE_CDATA) {
                    t = leptris_cdata_get_content((LeptrisCDATANode*)c);
                } else if (ty == LEPTRIS_NODE_TYPE_ELEMENT) {
                    saw_element = 1;
                    owned = leptris_element_get_text_content(
                        (LeptrisElement)c);
                    t = owned;
                }
                if (t && *t) {
                    size_t tl = strlen(t);
                    while (len + tl + 1 > cap) cap *= 2;
                    char* grown = (char*)realloc(acc, cap);
                    if (!grown) {
                        free(owned);
                        free(acc);
                        return leptris_strdup("");
                    }
                    acc = grown;
                    memcpy(acc + len, t, tl + 1);
                    len += tl;
                }
                if (owned) free(owned);
            }
            LeptrisElement root = (LeptrisElement)d->new_dom_root;
            if (!root) root = d->root;
            if (!saw_element && root) {
                char* rt = leptris_element_get_text_content(root);
                if (rt && *rt) {
                    size_t tl = strlen(rt);
                    while (len + tl + 1 > cap) cap *= 2;
                    char* grown = (char*)realloc(acc, cap);
                    if (!grown) {
                        free(rt);
                        free(acc);
                        return leptris_strdup("");
                    }
                    acc = grown;
                    memcpy(acc + len, rt, tl + 1);
                    len += tl;
                }
                free(rt);
            }
            return acc;
        }

        case LEPTRIS_NODE_TYPE_TEXT: {
            const char* s =
                leptris_text_get_content((LeptrisTextNode*)node);
            return leptris_strdup(s ? s : "");
        }

        case LEPTRIS_NODE_TYPE_CDATA: {
            const char* s =
                leptris_cdata_get_content((LeptrisCDATANode*)node);
            return leptris_strdup(s ? s : "");
        }

        case LEPTRIS_NODE_TYPE_COMMENT: {
            const char* s =
                leptris_comment_get_content((LeptrisCommentNode*)node);
            return leptris_strdup(s ? s : "");
        }

        case LEPTRIS_NODE_TYPE_PI: {
            const char* s = leptris_pi_get_data((LeptrisPINode*)node);
            return leptris_strdup(s ? s : "");
        }

        case LEPTRIS_NODE_TEXT: {
            XPathTextNode* text = (XPathTextNode*)node;
            const char* c = text->content ? text->content : "";
            /* Numeric sequence members carry a "\x03N" marker for
             * per-member type checks (instance of). \x03 is invalid
             * in XML 1.0 text, so it can never collide with real
             * content — strip it for every string consumer. */
            if (c[0] == '\x03') {
                if (c[1] == 'A') {
                    /* attribute ctor carrier: string value is the
                     * part after the "\x01" separator */
                    const char* sep = strchr(c, '\x01');
                    return leptris_strdup(sep ? sep + 1 : "");
                }
                if (c[1] == 'B')
                    return leptris_strdup(c[2] == 't' ? "true" : "false");
                if (c[1] == 'Z') {
                    /* dual QName carrier "\x03Z<lexical>\x1A<canonical>":
                     * the string value is the lexical name. */
                    const char* sep = strchr(c + 2, '\x1A');
                    if (sep) {
                        size_t n = (size_t)(sep - (c + 2));
                        char* out = (char*)malloc(n + 1);
                        if (!out) return leptris_strdup("");
                        memcpy(out, c + 2, n);
                        out[n] = '\0';
                        return out;
                    }
                }
                if (c[1] == 'N' || c[1] == 'D' || c[1] == 'O' ||
                    (c[1] == 'F' &&
                     !((c[2] == 'N' && c[3] == '\x02') || c[2] == 'R' ||
                       c[2] == 'P')) ||
                    (c[1] && strchr("ETtYJKQHXWZdOU", c[1])))
                    c += 2;
            }
            return leptris_strdup(c);
        }

        default:
            return leptris_strdup("");
    }
}

/* #2463: borrowed string-value — the read-only twin of get_node_text.
 *
 * Returns a NUL-terminated pointer that lives exactly as long as the
 * NODE when the node already holds one: synthetic attribute and
 * namespace nodes (their own heap strings) and real DOM text, CDATA,
 * comment and PI content (document-owned). Returns NULL for every kind
 * whose string-value has to be BUILT — elements (descendant text,
 * concatenated), documents (the whole chain) and synthetic sequence
 * members (their \x03 typed marker is stripped differently per marker).
 *
 * get_node_text hands back a copy the caller frees, so a predicate
 * comparison paid strdup + free per node per comparison; on
 * `//book[@price > 100]` (499 books) that copy was the largest single
 * allocation in the scorecard row. Callers must only READ the result. */
const char* xpath_node_text_borrowed(void* node) {
    if (!node) return "";
    switch ((int)XPATH_NODE_TYPE(node)) {
        case LEPTRIS_NODE_ATTRIBUTE: {
            LeptrisAttributeNode* a = (LeptrisAttributeNode*)node;
            return a->value ? a->value : "";
        }
        case LEPTRIS_NODE_NAMESPACE: {
            LeptrisNamespaceNode* ns = (LeptrisNamespaceNode*)node;
            return ns->uri ? ns->uri : "";
        }
        case LEPTRIS_NODE_TYPE_TEXT: {
            const char* s = leptris_text_get_content((LeptrisTextNode*)node);
            return s ? s : "";
        }
        case LEPTRIS_NODE_TYPE_CDATA: {
            const char* s =
                leptris_cdata_get_content((LeptrisCDATANode*)node);
            return s ? s : "";
        }
        case LEPTRIS_NODE_TYPE_COMMENT: {
            const char* s =
                leptris_comment_get_content((LeptrisCommentNode*)node);
            return s ? s : "";
        }
        case LEPTRIS_NODE_TYPE_PI: {
            const char* s = leptris_pi_get_data((LeptrisPINode*)node);
            return s ? s : "";
        }
        default:
            return NULL;
    }
}

int xpath_to_boolean(struct leptris_xpath_result* result) {
    if (!result) return 0;

    switch (result->type) {
        case XPATH_RESULT_BOOLEAN:
            return result->value.boolean_value;
        case XPATH_RESULT_NUMBER:
            return result->value.number_value != 0.0 && !isnan(result->value.number_value);
        case XPATH_RESULT_STRING:
            return result->value.string_value && result->value.string_value[0] != '\0';
        case XPATH_RESULT_NODESET: {
            XPathNodeSet* ns = result->value.nodeset_value;
            size_t cnt = ns ? xpath_nodeset_count(ns) : 0;
            /* A var-bound synthetic carrier rides a nodeset without
             * the sequence flag (function parameters); a singleton
             * \x03-marked member is an atomic carrier — XML 1.0
             * forbids raw control characters in real text content,
             * so the marker cannot collide with document data. */
            if (ns && cnt == 1 && !ns->is_sequence) {
                void* nd = ns->nodes[0];
                if (nd && XPATH_NODE_TYPE(nd) == LEPTRIS_NODE_TEXT) {
                    const char* c = ((XPathTextNode*)nd)->content;
                    if (c && c[0] == '\x03') {
                        if (c[1] == 'B') return c[2] == 't';
                        if (c[1] == 'N' || c[1] == 'F' || c[1] == 'D' ||
                            c[1] == 'O') {
                            double d = strtod(c + 2, NULL);
                            return d != 0.0 && !isnan(d);
                        }
                    }
                }
            }
            /* XQuery sequence EBV: a singleton atomic carries the
             * item's EBV (fn:remove round-trips a false boolean as
             * falsy), while XPath node-existence EBV applies to
             * real nodes and multi-item sequences. */
            if (!ns || !ns->is_sequence) return cnt > 0;
            if (cnt != 1) return cnt > 0;
            void* nd = ns->nodes[0];
            if (!nd || XPATH_NODE_TYPE(nd) != LEPTRIS_NODE_TEXT)
                return 1;
            const char* c = ((XPathTextNode*)nd)->content;
            if (!c) return 1;
            if (c[0] == '\x03') {
                if (c[1] == 'B') return c[2] == 't';
                if (c[1] == 'N' || c[1] == 'F' || c[1] == 'D' ||
                            c[1] == 'O') {
                    double d = strtod(c + 2, NULL);
                    return d != 0.0 && !isnan(d);
                }
                return 1;
            }
            return c[0] != '\0';
        }
        default:
            return 0;
    }
}

/* #2463: number(string) over a NUL-terminated buffer. Shared by the
 * STRING result case and the NODESET case below (which used to
 * duplicate it around a heap copy). */
static double xpath_number_from_cstr(const char* s) {
    if (!s) return NAN;
    const char* p = s;
    while (isspace((unsigned char)*p)) p++;
    /* XPath 1.0 §4.4 number(string): a string that is not
     * optional-whitespace + a valid Number converts to NaN — the
     * empty string included (bug-61: number('') is NaN; the old 0.0
     * misread the spec, masked by the interpreter-only path). */
    if (*p == '\0') return NAN;
    char* endptr;
    double value = strtod(p, &endptr);
    while (isspace((unsigned char)*endptr)) endptr++;
    /* Must consume the entire string */
    return (*endptr == '\0') ? value : NAN;
}

double xpath_to_number(struct leptris_xpath_result* result) {
    if (!result) return NAN;

    switch (result->type) {
        case XPATH_RESULT_NUMBER:
            return result->value.number_value;
        case XPATH_RESULT_BOOLEAN:
            return result->value.boolean_value ? 1.0 : 0.0;
        case XPATH_RESULT_STRING:
            return xpath_number_from_cstr(result->value.string_value);
        case XPATH_RESULT_NODESET: {
            /* Convert first node's string value to number */
            XPathNodeSet* nodeset = result->value.nodeset_value;
            if (!nodeset || xpath_nodeset_count(nodeset) == 0) {
                return NAN;
            }
            void* first = xpath_nodeset_get(nodeset, 0);
            /* #2463: a node that already holds a NUL-terminated
             * string-value (every attribute in a predicate comparison
             * — the synthetic node's own heap copy) is parsed in
             * place. The strdup + free this replaces was ~2% of the
             * transform-predicate-fan scorecard row on its own. */
            const char* borrowed = xpath_node_text_borrowed(first);
            if (borrowed) return xpath_number_from_cstr(borrowed);
            char* str = get_node_text(first);
            if (!str) return NAN;
            double value = xpath_number_from_cstr(str);
            LEPTRIS_FREE(str);
            return value;
        }
        default:
            return NAN;
    }
}

char* xpath_to_string(struct leptris_xpath_result* result) {
    if (!result) return leptris_strdup("");

    switch (result->type) {
        case XPATH_RESULT_STRING:
            return leptris_strdup(result->value.string_value ?
                               result->value.string_value : "");
        case XPATH_RESULT_NUMBER: {
            if (result->is_int) return xpath_int_to_string(result->int_value);
            return xpath_number_to_string(result->value.number_value);
        }
        case XPATH_RESULT_BOOLEAN:
            return leptris_strdup(result->value.boolean_value ? "true" : "false");
        case XPATH_RESULT_NODESET: {
            XPathNodeSet* nodeset = result->value.nodeset_value;
            if (!nodeset || xpath_nodeset_count(nodeset) == 0) {
                return leptris_strdup("");
            }
            void* first = xpath_nodeset_get(nodeset, 0);
            if (first &&
                (int)XPATH_NODE_TYPE(first) ==
                    (int)LEPTRIS_NODE_TEXT) {
                const char* c = ((XPathTextNode*)first)->content;
                if (c && xpath_carrier_is_array(c)) {
                    char* av = xpath_array_string_value(c);
                    if (av) return av;
                }
            }
            return get_node_text(first);
        }
        default:
            return leptris_strdup("");
    }
}