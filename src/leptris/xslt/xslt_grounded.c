/* xslt/xslt_grounded.c — XSLT 3.0 §19.2/§19.8 streamability check
 * (#2684): when a stylesheet declares an xsl:mode streamable="yes",
 * every template rule in that mode (and the global variables) must be
 * a pragmatic grounded-expression subset. Violations are static
 * errors XTSE3430 naming the offending construct.
 *
 * The check runs over the stylesheet DOM (the compiled instruction
 * forest does not keep the raw expression text; the source tree does)
 * and is deliberately conservative: the design's grounded subset
 * (docs/XSLT30-STREAMING-DESIGN.md §3.1/§3.3) accepts literals,
 * child/attribute/self steps over relative paths, atomizing and
 * atomic functions, variables and accumulators, and rejects
 * descendant-or-self (//), parent/ancestor/following/preceding axes,
 * absolute paths, position()/last(), document-scope functions
 * (root/key/id/doc/document/collection) and unknown functions. */
#include "xslt_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define XG_XSLT_NS "http://www.w3.org/1999/XSL/Transform"

static int xg_is_name_start(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' ||
           (unsigned char)c >= 0x80;
}

static int xg_is_name_char(char c) {
    return xg_is_name_start(c) || (c >= '0' && c <= '9') || c == '-' ||
           c == '.';
}

static int xg_word_in(const char* w, size_t len, const char* const* list) {
    for (int i = 0; list[i]; i++)
        if (strlen(list[i]) == len && strncmp(list[i], w, len) == 0)
            return 1;
    return 0;
}

/* Functions whose result is grounded over grounded arguments in the
 * streamed context. Node-kind tests and expression keywords followed
 * by '(' are listed too (they are not function calls but the scanner
 * cannot tell without full parsing). */
static const char* const xg_ok_fns[] = {
    "string", "data", "name", "local-name", "namespace-uri", "node-name",
    "number", "boolean", "not", "true", "false", "concat", "string-join",
    "substring", "string-length", "normalize-space", "upper-case",
    "lower-case", "contains", "starts-with", "ends-with", "translate",
    "matches", "replace", "tokenize", "sum", "count", "avg", "min", "max",
    "round", "round-half-to-even", "floor", "ceiling", "abs", "exists",
    "empty", "distinct-values", "deep-equal", "compare",
    "codepoints-to-string", "string-to-codepoints", "encode-for-uri",
    "escape-html-uri", "iri-to-uri", "format-number", "format-date",
    "generate-id", "system-property", "trace", "error", "contains-token",
    "normalize-unicode", "accumulator-before", "accumulator-after",
    "node", "text", "comment", "processing-instruction", "element",
    "attribute", "schema-element", "schema-attribute", "document-node",
    "if", "function", "fn", "map", "array",
    NULL
};

/* Document-scope / streaming-hostile functions: rejected even when
 * prefixed (fn:root(), xs:... never hits these locals). */
static const char* const xg_bad_fns[] = {
    "root", "key", "id", "idref", "document", "doc", "doc-available",
    "collection", "uri-collection", "unparsed-text",
    "unparsed-text-available", "unparsed-text-lines", "position", "last",
    "current", "snapshot", "element-with-id", NULL
};

static int xg_fn_allowed(const char* whole, size_t whole_len,
                         const char* local, size_t local_len) {
    if (xg_word_in(local, local_len, xg_bad_fns)) return 0;
    if (whole_len > local_len) {
        /* prefixed call: standard-function / constructor namespaces are
         * grounded after the rejected-name scan above */
        size_t plen = whole_len - local_len - 1;
        if ((plen == 2 && strncmp(whole, "xs", 2) == 0) ||
            (plen == 2 && strncmp(whole, "fn", 2) == 0) ||
            (plen == 4 && strncmp(whole, "math", 4) == 0) ||
            (plen == 3 && strncmp(whole, "map", 3) == 0) ||
            (plen == 5 && strncmp(whole, "array", 5) == 0) ||
            (plen == 2 && strncmp(whole, "op", 2) == 0))
            return 1;
    }
    return xg_word_in(local, local_len, xg_ok_fns);
}

/* Returns 1 when `expr` is in the pragmatically grounded subset, 0
 * otherwise with a reason in `why`. */
static int xg_expr_grounded(const char* expr, char* why, size_t cap) {
    if (!expr) return 1;
    const char* p = expr;
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    if (!*p) return 1;
    char prev = 0;
    for (; *p;) {
        unsigned char c = (unsigned char)*p;
        if (c == '\'' || c == '"') {
            char q = (char)c;
            p++;
            while (*p && *p != q) p++;
            if (*p) p++;
            prev = q;
            continue;
        }
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') { p++; continue; }
        if (c == '/') {
            if (p[1] == '/') {
                snprintf(why, cap, "descendant-or-self step '//' is not grounded");
                return 0;
            }
            /* '/' begins an absolute path at the start of the
             * expression or after an operator/delimiter; inside a
             * relative path (a/b) it is a child step. */
            if (prev == 0 || prev == '(' || prev == ',' || prev == '[' ||
                prev == '|' || prev == '=' || prev == '!' || prev == '<' ||
                prev == '>' || prev == '+' || prev == '-' || prev == '*') {
                snprintf(why, cap, "absolute path '/' is not grounded");
                return 0;
            }
            prev = '/';
            p++;
            continue;
        }
        if (c == '.' && p[1] == '.') {
            char nxt = p[2];
            if (!xg_is_name_char(nxt) && nxt != '(') {
                snprintf(why, cap, "parent step '..' is not grounded");
                return 0;
            }
        }
        if (xg_is_name_start((char)c)) {
            const char* s = p;
            while (xg_is_name_char(*p)) p++;
            size_t len = (size_t)(p - s);
            if (p[0] == ':' && p[1] == ':') {
                if (!((len == 5 && strncmp(s, "child", 5) == 0) ||
                      (len == 9 && strncmp(s, "attribute", 9) == 0) ||
                      (len == 4 && strncmp(s, "self", 4) == 0))) {
                    snprintf(why, cap, "axis '%.*s::' is not grounded",
                             (int)(len > 32 ? 32 : len), s);
                    return 0;
                }
                prev = ':';
                p += 2;
                continue;
            }
            const char* local = s;
            size_t llen = len;
            const char* whole = s;
            size_t whole_len = len;
            if (p[0] == ':' && p[1] != '=' && p[1] != ':') {
                const char* s2 = p + 1;
                const char* q = s2;
                while (xg_is_name_char(*q)) q++;
                if (q > s2) {
                    local = s2;
                    llen = (size_t)(q - s2);
                    whole_len = (size_t)(q - whole);
                    p = q;
                }
            }
            const char* q = p;
            while (*q == ' ' || *q == '\t' || *q == '\n' || *q == '\r') q++;
            if (*q == '(') {
                if (!xg_fn_allowed(whole, whole_len, local, llen)) {
                    char fname[64];
                    size_t fl = whole_len < sizeof(fname) - 1
                                    ? whole_len : sizeof(fname) - 1;
                    memcpy(fname, whole, fl);
                    fname[fl] = 0;
                    snprintf(why, cap, "function %s() is not grounded", fname);
                    return 0;
                }
                prev = '(';
                p = q + 1;
                continue;
            }
            prev = 'a';
            continue;
        }
        prev = (char)c;
        p++;
    }
    return 1;
}

static int xg_avt_grounded(const char* v, char* why, size_t cap) {
    if (!v) return 1;
    for (const char* p = v; *p;) {
        if (*p == '{') {
            if (p[1] == '{') { p += 2; continue; }
            const char* s = p + 1;
            int depth = 1;
            const char* q = s;
            while (*q && depth > 0) {
                if (*q == '\'' || *q == '"') {
                    char qq = *q++;
                    while (*q && *q != qq) q++;
                    if (*q) q++;
                    continue;
                }
                if (*q == '{') depth++;
                else if (*q == '}') { depth--; if (depth == 0) break; }
                q++;
            }
            if (depth != 0) {
                snprintf(why, cap, "unterminated AVT expression");
                return 0;
            }
            size_t elen = (size_t)(q - s);
            char* ex = (char*)malloc(elen + 1);
            if (!ex) { snprintf(why, cap, "out of memory"); return 0; }
            memcpy(ex, s, elen);
            ex[elen] = 0;
            char w2[192];
            int ok = xg_expr_grounded(ex, w2, sizeof(w2));
            free(ex);
            if (!ok) {
                snprintf(why, cap, "%s", w2);
                return 0;
            }
            p = q + 1;
            continue;
        }
        if (*p == '}' && p[1] == '}') { p += 2; continue; }
        p++;
    }
    return 1;
}

static const char* xg_xsl_local(LeptrisElement e) {
    if (!e) return NULL;
    const char* uri = leptris_element_get_namespace_uri(e);
    const char* pfx = leptris_element_prefix(e);
    if (!uri || strcmp(uri, XG_XSLT_NS) != 0) {
        /* accept the conventional xsl prefix when no URI was recorded */
        if (!(pfx && strcmp(pfx, "xsl") == 0)) return NULL;
    }
    const char* n = leptris_element_get_name(e);
    if (!n) return NULL;
    const char* colon = strchr(n, ':');
    return colon ? colon + 1 : n;
}

typedef struct xg_ctx {
    char* errbuf;
    size_t errcap;
    int failed;
} XgCtx;

static void xg_fail_expr(XgCtx* c, const char* inst, const char* attr,
                         const char* why, const char* expr) {
    if (c->failed) return;
    c->failed = 1;
    if (!c->errbuf || !c->errcap) return;
    char short_expr[96];
    size_t n = expr ? strlen(expr) : 0;
    if (n >= sizeof(short_expr)) n = sizeof(short_expr) - 1;
    if (expr) memcpy(short_expr, expr, n);
    short_expr[n] = 0;
    if (attr)
        snprintf(c->errbuf, c->errcap,
                 "XTSE3430: %s at xsl:%s/@%s (%s)", why, inst, attr,
                 short_expr);
    else
        snprintf(c->errbuf, c->errcap, "XTSE3430: %s at xsl:%s", why, inst);
}

static void xg_fail_lre_attr(XgCtx* c, const char* elem, const char* attr,
                             const char* why, const char* expr) {
    if (c->failed) return;
    c->failed = 1;
    if (!c->errbuf || !c->errcap) return;
    char short_expr[96];
    size_t n = expr ? strlen(expr) : 0;
    if (n >= sizeof(short_expr)) n = sizeof(short_expr) - 1;
    if (expr) memcpy(short_expr, expr, n);
    short_expr[n] = 0;
    snprintf(c->errbuf, c->errcap,
             "XTSE3430: %s at literal result element <%s>/@%s (%s)", why,
             elem ? elem : "?", attr, short_expr);
}

static void xg_fail_instr(XgCtx* c, const char* inst, const char* why) {
    if (c->failed) return;
    c->failed = 1;
    if (c->errbuf && c->errcap)
        snprintf(c->errbuf, c->errcap, "XTSE3430: %s at xsl:%s", why, inst);
}

static void xg_check_children(XgCtx* c, LeptrisElement el);

/* @attr is an XPath expression: grounded when present (required flag
 * for @select on instructions that need one). */
static void xg_check_expr_attr(XgCtx* c, LeptrisElement el,
                               const char* inst, const char* attr,
                               int required) {
    const char* v = leptris_element_attribute(el, attr);
    if (!v) {
        if (required) xg_fail_instr(c, inst, "missing required expression");
        return;
    }
    if (!*v) return;
    char why[192];
    if (!xg_expr_grounded(v, why, sizeof(why)))
        xg_fail_expr(c, inst, attr, why, v);
}

static void xg_check_avt_attr(XgCtx* c, LeptrisElement el, const char* inst,
                              const char* attr) {
    const char* v = leptris_element_attribute(el, attr);
    if (!v || !strchr(v, '{')) return;
    char why[192];
    if (!xg_avt_grounded(v, why, sizeof(why)))
        xg_fail_expr(c, inst, attr, why, v);
}

/* Instruction kinds that are streamable in the pragmatic subset
 * (docs/XSLT30-STREAMING-DESIGN.md §3.1) and how their expression
 * attributes are checked. */
static void xg_check_instruction(XgCtx* c, LeptrisElement el,
                                 const char* local) {
    if (strcmp(local, "value-of") == 0) {
        const char* sel = leptris_element_attribute(el, "select");
        if (sel) xg_check_expr_attr(c, el, local, "select", 0);
        else xg_check_children(c, el);
        return;
    }
    if (strcmp(local, "sequence") == 0) {
        xg_check_expr_attr(c, el, local, "select", 0);
        xg_check_children(c, el);
        return;
    }
    if (strcmp(local, "apply-templates") == 0) {
        xg_check_expr_attr(c, el, local, "select", 0);
        xg_check_children(c, el);
        return;
    }
    if (strcmp(local, "for-each") == 0) {
        xg_check_expr_attr(c, el, local, "select", 1);
        xg_check_children(c, el);
        return;
    }
    if (strcmp(local, "if") == 0) {
        xg_check_expr_attr(c, el, local, "test", 1);
        xg_check_children(c, el);
        return;
    }
    if (strcmp(local, "when") == 0) {
        xg_check_expr_attr(c, el, local, "test", 1);
        xg_check_children(c, el);
        return;
    }
    if (strcmp(local, "choose") == 0 ||
        strcmp(local, "otherwise") == 0) {
        xg_check_children(c, el);
        return;
    }
    if (strcmp(local, "copy") == 0) {
        xg_check_expr_attr(c, el, local, "select", 0);
        xg_check_children(c, el);
        return;
    }
    if (strcmp(local, "copy-of") == 0) {
        xg_check_expr_attr(c, el, local, "select", 0);
        xg_check_children(c, el);
        return;
    }
    if (strcmp(local, "comment") == 0) {
        xg_check_expr_attr(c, el, local, "select", 0);
        xg_check_children(c, el);
        return;
    }
    if (strcmp(local, "processing-instruction") == 0) {
        xg_check_expr_attr(c, el, local, "select", 0);
        xg_check_avt_attr(c, el, local, "name");
        xg_check_children(c, el);
        return;
    }
    if (strcmp(local, "text") == 0) return;
    if (strcmp(local, "variable") == 0 ||
        strcmp(local, "param") == 0 ||
        strcmp(local, "with-param") == 0) {
        const char* sel = leptris_element_attribute(el, "select");
        if (sel) xg_check_expr_attr(c, el, local, "select", 0);
        else xg_check_children(c, el);
        return;
    }
    if (strcmp(local, "sort") == 0) {
        xg_check_expr_attr(c, el, local, "select", 0);
        xg_check_children(c, el);
        return;
    }
    if (strcmp(local, "call-template") == 0) {
        xg_check_children(c, el);
        return;
    }
    if (strcmp(local, "message") == 0) {
        xg_check_expr_attr(c, el, local, "select", 0);
        xg_check_children(c, el);
        return;
    }
    if (strcmp(local, "fallback") == 0) return;
    {
        char why[128];
        snprintf(why, sizeof(why), "instruction xsl:%s is not streamable",
                 local);
        xg_fail_instr(c, local, why);
    }
}

static void xg_check_children(XgCtx* c, LeptrisElement el) {
    for (LeptrisNodeRef n =
             leptris_node_first_child(leptris_element_as_node(el));
         n && !c->failed; n = leptris_node_next_sibling(n)) {
        if (leptris_node_get_type(n) != LEPTRIS_NODE_TYPE_ELEMENT) continue;
        LeptrisElement child = (LeptrisElement)n;
        const char* local = xg_xsl_local(child);
        if (!local) {
            /* literal result element: check its AVT attributes */
            for (LeptrisAttribute a =
                     leptris_element_first_attribute(child);
                 a && !c->failed; a = leptris_attribute_next(a)) {
                const char* an = leptris_attribute_get_name(a);
                const char* av = leptris_attribute_get_value(child, a);
                if (!av || !strchr(av, '{')) continue;
                char why[192];
                if (!xg_avt_grounded(av, why, sizeof(why))) {
                    const char* en = leptris_element_get_name(child);
                    xg_fail_lre_attr(c, en, an ? an : "?", why, av);
                }
            }
            xg_check_children(c, child);
        } else {
            xg_check_instruction(c, child, local);
        }
    }
}

int xslt_grounded_check(const XsltStylesheet* sheet, LeptrisDocument doc,
                        LeptrisElement root, char* errbuf, size_t errcap) {
    (void)doc;
    if (errbuf && errcap) errbuf[0] = 0;
    if (!sheet || !root) return 0;
    int any_stream = 0;
    for (const XsltModeDecl* d = sheet->mode_decls; d; d = d->next)
        if (d->streamable == 1) { any_stream = 1; break; }
    if (!any_stream) return 0;

    XgCtx c = { errbuf, errcap, 0 };
    for (LeptrisNodeRef n =
             leptris_node_first_child(leptris_element_as_node(root));
         n && !c.failed; n = leptris_node_next_sibling(n)) {
        if (leptris_node_get_type(n) != LEPTRIS_NODE_TYPE_ELEMENT) continue;
        LeptrisElement e = (LeptrisElement)n;
        const char* local = xg_xsl_local(e);
        if (!local) continue;
        if (strcmp(local, "template") == 0) {
            const char* mode = leptris_element_attribute(e, "mode");
            if (!xslt_sheet_mode_streamable(sheet, mode)) continue;
            xg_check_children(&c, e);
        } else if (strcmp(local, "variable") == 0 ||
                   strcmp(local, "param") == 0) {
            const char* v = leptris_element_attribute(e, "select");
            if (v && *v) {
                char why[192];
                if (!xg_expr_grounded(v, why, sizeof(why)))
                    xg_fail_expr(&c, local, "select", why, v);
            }
        }
    }
    return c.failed ? -1 : 0;
}
