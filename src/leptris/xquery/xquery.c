/* xquery.c — XQuery 1.0 core (TODO.xslt-full/11, #684-A).
 *
 * An orchestration layer over the XPath engine (SSOT): the prolog
 * binds into the evaluation context, FLWOR clauses drive the same
 * FOR/LET binding discipline the XPath 2.0+ forms use, and results
 * reuse the XPath result model. No second evaluator.
 *
 * Ground truth: Saxon-HE 12.7 net.sf.saxon.Query (/tmp/probe9/xq).
 */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../include/leptris.h"
#include "../../include/leptris/xquery/xquery.h"
#include "../leptris_internal.h"
#include "../xpath/xpath_carrier.h"
#include "../xpath/evaluator.h"
#include "../xpath/evaluator_internal.h"
#include "../xpath/functions.h"
#include "../xpath/parser.h"
#include "../xpath/xpath_variables.h"

extern struct leptris_xpath_result* evaluate_expr(XPathContext*,
                                                  XPathASTNode*);
extern struct leptris_xpath_result* xpath_call_function_item(
    XPathContext* ctx, const char* cc, char** argv, size_t argc);
extern XPathNodeSet* xpath_nodeset_deep_copy(const XPathNodeSet* src);

/* Declared-function recursion depth (XPDY0130): each nested declared
 * call adds ~6 KiB of C stack (evaluate_expr + evaluate_operator +
 * xpath_call_function_item frames), so runaway recursion overflows
 * an 8 MiB main stack around 1200-1400 frames (measured: depth 1000
 * completes, 1400 segfaults). The limit turns that into a clean
 * err:XPDY0130 dynamic error before the stack guard page is hit
 * (XPath 4.0 §2.5.1: an implementation-dependent limit exceeded
 * MUST raise XPDY0130). */
#define LEPTRIS_XQ_FN_DEPTH_LIMIT 500

/* ---- query model ---- */

typedef enum { XQ_DECL_VAR, XQ_DECL_NS, XQ_DECL_FN, XQ_DECL_DEFAULT_NS,
                 XQ_DECL_BASE_URI, XQ_DECL_DEFAULT_COLLATION,
                 XQ_DECL_DECIMAL_FORMAT, XQ_DECL_ORDERING, XQ_DECL_OPTION,
                 XQ_DECL_SKIP } XqDeclKind;

typedef struct {
    XqDeclKind kind;
    char* name;        /* var name (bare), ns prefix, or fn qname */
    char* uri;         /* XQ_DECL_NS */
    char* params;      /* XQ_DECL_FN: '\x01'-joined param names */
    char* props;       /* XQ_DECL_DECIMAL_FORMAT: name \x1f value
                        * \x1e pairs in source order */
    size_t arity;
    XPathASTNode* ast; /* var initializer / fn body */
    int external;      /* XQ_DECL_VAR: `declare variable $x
                        * external [:= default]` — ast is default */
} XqDecl;

typedef struct {
    int sliding;                     /* 0 = tumbling */
    char* win_var;
    char* s_var, *s_pos_var;
    XPathASTNode* s_when;
    char* e_var, *e_pos_var;
    XPathASTNode* e_when;
    XPathASTNode* domain;
} XqWindow;

typedef struct {
    int is_for;        /* 0 = let; 1 = for; 2 = window;
                        * 3 = for member; 4 = for key; 5 = for value;
                        * 6 = for key … value (#2612 slice 17);
                        * 7 = count $v; 8 = trace ExprSingle;
                        * 9 = where (in-position filter);
                        * 10 = count $v after order by (#2612 slice 24) */
    char* var;
    char* var2;        /* key/value second binding variable (kind 6) */
    char* pos_var;     /* XQuery `for $x at $i` — NULL if none */
    char* type1;       /* `as` sequence type text (canonical; advisory
                        * except node-kind tests and let/pattern checks) */
    char* type2;       /* `as` type of the key … value second binding */
    int pat_kind;      /* XQuery 4.0 let destructuring: 0 plain let,
                        * 1 sequence $(), 2 array $[], 3 map ${} */
    char* pat_vars;    /* pattern entries '\x01'-joined "name\x02type" */
    int allowing_empty;/* regular for `allowing empty` */
    XPathASTNode* expr;
    XqWindow win;
} XqClause;

typedef struct {
    XPathASTNode* key;
    int descending;
    int empty_least;   /* `empty least` — the default empty mode is
                        * greatest (XQuery 3.0 impl-defined; Saxon) */
    int strmode;       /* key evaluated to xs:string — codepoint
                        * order, never numerically re-parsed */
    size_t clause;     /* which `order by` clause this key came
                        * from — clauses apply as sequential stable
                        * sorts (XQuery 3.0 allows repeated order by) */
} XqOrderKey;

struct LeptrisXQueryInternal {
    XqDecl* decls;
    size_t ndecls;
    XqClause* clauses;
    size_t nclauses;
    XPathASTNode* where_ast;
    XPathASTNode* post_where_ast;  /* where AFTER group by (12) */
    XqOrderKey* keys;
    size_t nkeys;
    char** group_vars;     /* group by $k [:= Expr], ... (12) */
    XPathASTNode** group_keys;
    size_t ngroup;
    char* wrap_tag;        /* hoisted `<tag>{ FLWOR }</tag>` wrap */
    XPathASTNode* return_ast;
};

/* ---- scanning helpers ---- */

typedef struct {
    const char* p;
    const char* end;
} Scan;

static void scan_ws(Scan* s) {
    for (;;) {
        while (s->p < s->end && isspace((unsigned char)*s->p)) s->p++;
        /* XQuery comments (: ... :) — nestable. */
        if (s->p + 1 < s->end && s->p[0] == '(' && s->p[1] == ':') {
            int depth = 1;
            s->p += 2;
            while (s->p < s->end && depth > 0) {
                if (s->p + 1 < s->end && s->p[0] == '(' &&
                    s->p[1] == ':') {
                    depth++;
                    s->p += 2;
                } else if (s->p + 1 < s->end && s->p[0] == ':' &&
                           s->p[1] == ')') {
                    depth--;
                    s->p += 2;
                } else {
                    s->p++;
                }
            }
            continue;
        }
        return;
    }
}

/* Word at the cursor: [A-Za-z_][A-Za-z0-9.-]* (NCName set). */
static size_t scan_word(Scan* s, const char** out) {
    *out = s->p;
    if (s->p >= s->end ||
        !(isalpha((unsigned char)*s->p) || *s->p == '_'))
        return 0;
    const char* q = s->p;
    while (q < s->end &&
           (isalnum((unsigned char)*q) || *q == '_' || *q == '-' ||
            *q == '.'))
        q++;
    return (size_t)(q - s->p);
}

static int word_is(const char* w, size_t len, const char* kw) {
    return strlen(kw) == len && strncmp(w, kw, len) == 0;
}

/* Skip a quoted string ('...' / "..." with doubled-quote escapes). */
static void scan_string(Scan* s) {
    char q = *s->p;
    s->p++;
    while (s->p < s->end) {
        if (*s->p == q) {
            if (s->p + 1 < s->end && s->p[1] == q) {
                s->p += 2;
                continue;
            }
            s->p++;
            return;
        }
        s->p++;
    }
}

static int is_clause_word(const char* w, size_t len) {
    return word_is(w, len, "for") || word_is(w, len, "let") ||
           word_is(w, len, "where") || word_is(w, len, "order") ||
           word_is(w, len, "by") || word_is(w, len, "return") ||
           word_is(w, len, "stable") || word_is(w, len, "ascending") ||
           word_is(w, len, "descending") || word_is(w, len, "group") ||
           word_is(w, len, "collation") ||
           word_is(w, len, "tumbling") || word_is(w, len, "sliding") ||
           word_is(w, len, "window") || word_is(w, len, "start") ||
           word_is(w, len, "end") || word_is(w, len, "when") ||
           word_is(w, len, "at");
}

/* Context-sensitive FLWOR clause keywords (#2612 slice 24): the
 * XQuery 3.0 CountClause (`count $v`) and XPath 4.0 TraceClause
 * (`trace ExprSingle`) only bound an expression segment when they
 * follow a complete expression term — the dollar lookahead keeps
 * `count(...)` function calls and `count` name tests intact, and
 * the previous-character test keeps path steps like `/trace`,
 * `child::trace` or `@trace` expression text. */
static int is_flwor_clause_word(const char* w, size_t len,
                                const char* after, const char* end,
                                int seen_token, char prev_sig) {
    if (is_clause_word(w, len)) return 1;
    if (!seen_token) return 0;
    int count = word_is(w, len, "count");
    int trace = word_is(w, len, "trace");
    if (!count && !trace) return 0;
    if (count) {
        const char* p = after;
        while (p < end && isspace((unsigned char)*p)) p++;
        if (p >= end || *p != '$') return 0;
    } else if (after < end && !isspace((unsigned char)*after)) {
        return 0;
    }
    switch (prev_sig) {
        case '/': case ':': case '@': case '(': case '[': case '{':
        case ',': case '*': case '|': case '=': case '+': case '-':
        case '?': case '!': case '<': case '>': case '&': case '$':
        case 0:
            return 0;
        default:
            return 1;
    }
}

/* Advance over one FLWOR expression segment: stops before a clause
 * keyword at nesting depth 0 (a bare word delimited by whitespace
 * or segment end). */
static void scan_expr_segment(Scan* s, int stop_at_comma,
                              int allow_bare_flwor) {
    int depth = 0;
    /* A binding expression that STARTS with for/let is a bare
     * nested FLWOR (let $x := for ... return ...): its clause
     * keywords are inert and `return` closes the nesting. Segments
     * that merely CONTAIN a depth-0 for/let after a complete
     * expression (for $i in (1,2,3) let ...) keep the old boundary.
     * allow_bare_flwor arms the check for the first word only. */
    int flwor_nest = 0;
    int seen_token = 0;   /* any non-space token consumed yet? */
    /* Typeswitch nesting: a `typeswitch (E) case … return E … default
     * return E` expression carries `return` keywords that are NOT
     * FLWOR clause boundaries. State: 0 none, 1 expect an arm's
     * `return`, 2 inside an arm expression. */
    int ts_state = 0;
    int ts_brace = 0;
    const char* base = s->p;
    while (s->p < s->end) {
        char c = *s->p;
        if (c == '\'' || c == '"') {
            scan_string(s);
            seen_token = 1;
            continue;
        }
        if (c == '`') {
            s->p++;
            while (s->p < s->end && *s->p != '`') s->p++;
            if (s->p < s->end) s->p++;
            seen_token = 1;
            continue;
        }
        if (c == '(' || c == '[' || c == '{') {
            if (depth == 0 && c == '{' && ts_state != 0) ts_brace = 1;
            depth++;
            seen_token = 1;
        }
        else if (c == ')' || c == ']' || c == '}') {
            if (depth == 0) return;   /* segment boundary */
            depth--;
            if (depth == 0 && c == '}' && ts_brace) {
                ts_state = 0;
                ts_brace = 0;
            }
            seen_token = 1;
        } else if (c == ',' && depth == 0 && stop_at_comma) {
            return;
        } else if (depth == 0 &&
                   (isalpha((unsigned char)c) || c == '_')) {
            const char* w;
            const char* wstart = s->p;
            size_t wl = scan_word(s, &w);
            if (wl) {
                const char* after = w + wl;
                int at_boundary =
                    after >= s->end || isspace((unsigned char)*after);
                const char* pp = wstart;
                while (pp > base && isspace((unsigned char)pp[-1])) pp--;
                char prev_sig = pp > base ? pp[-1] : 0;
                if (ts_state == 0 &&
                    (at_boundary ||
                     (after < s->end && *after == '(')) &&
                    word_is(w, wl, "typeswitch") &&
                    prev_sig != '/' && prev_sig != '@' &&
                    prev_sig != ':' && prev_sig != '$' &&
                    prev_sig != '?') {
                    ts_state = 1;
                    seen_token = 1;
                    s->p += wl;
                    continue;
                }
                if (ts_state != 0 && at_boundary &&
                    (word_is(w, wl, "case") ||
                     word_is(w, wl, "default"))) {
                    ts_state = 1;
                    seen_token = 1;
                    s->p += wl;
                    continue;
                }
                if (ts_state == 1 && at_boundary &&
                    word_is(w, wl, "return")) {
                    ts_state = 2;
                    seen_token = 1;
                    s->p += wl;
                    continue;
                }
                if (is_flwor_clause_word(w, wl, after, s->end,
                                         seen_token, prev_sig)) {
                    /* A clause keyword only at a word boundary followed
                     * by whitespace/segment end. scan_word does not
                     * advance the cursor — look past the word. */
                    if (at_boundary && !seen_token && allow_bare_flwor &&
                        (word_is(w, wl, "for") ||
                         word_is(w, wl, "let"))) {
                        flwor_nest = 1;
                        seen_token = 1;
                        s->p += wl;
                        continue;
                    }
                    if (at_boundary && flwor_nest > 0) {
                        if (word_is(w, wl, "return")) flwor_nest--;
                        seen_token = 1;
                        s->p += wl;
                        continue;
                    }
                    seen_token = 1;
                    if (at_boundary) return;
                }
            }
            seen_token = 1;
            s->p += wl ? wl : 1;
            continue;
        }
        if (!isspace((unsigned char)c)) seen_token = 1;
        s->p++;
    }
}

typedef struct { char* s; size_t len, cap; } Buf;
static void buf_put(Buf* b, const char* s, size_t n);
static const char* xq_expr_close(const char* p, const char* cb);
static const char* xq_ctor_end(const char* ca, const char* cb);
static const char* xq_enclosed_end(const char* p, const char* end);
static const char* xq_elem_ctor_end(const char* p, const char* end);
static void buf_str(Buf* b, const char* s);
static const char* xq_translate_element(const char* p, const char* e,
                                        Buf* out);
static void xq_translate_content(const char* s, const char* e, Buf* out);
static int xq_is_name_start(char c);
static int xq_is_name_char(char c);
static void buf_lit(Buf* b, const char* s, size_t n);

/* Direct comment/PI constructors: open token at p -> position past
 * "-->" / "?>", or NULL (not one / unterminated). */
static const char* xq_pi_comment_end(const char* p, const char* e) {
    if (p + 3 < e && p[0] == '<' && p[1] == '!' && p[2] == '-' &&
        p[3] == '-') {
        const char* close = p + 4;
        while (close + 2 < e && !(close[0] == '-' && close[1] == '-' &&
                                  close[2] == '>'))
            close++;
        return (close + 2 < e) ? close + 3 : NULL;
    }
    if (p + 2 < e && p[0] == '<' && p[1] == '?') {
        const char* n = p + 2;
        if (!xq_is_name_start(*n)) return NULL;
        n++;
        while (n < e && xq_is_name_char(*n)) n++;
        while (n < e && isspace((unsigned char)*n)) n++;
        const char* close = n;
        while (close + 1 < e && !(close[0] == '?' && close[1] == '>'))
            close++;
        return (close + 1 < e) ? close + 2 : NULL;
    }
    return NULL;
}

/* Rewrite the direct form to its computed form: <!--c--> ->
 * comment {"c"}; <?t c?> -> processing-instruction t {"c"}. Only
 * call after xq_pi_comment_end accepted the span. */
static void xq_translate_pi_comment(const char* p, const char* e,
                                    Buf* out) {
    if (p[1] == '!') {
        const char* c = p + 4;
        const char* close = c;
        while (close + 2 < e && !(close[0] == '-' && close[1] == '-' &&
                                  close[2] == '>'))
            close++;
        buf_str(out, "comment { ");
        buf_lit(out, c, (size_t)(close - c));
        buf_str(out, " }");
        return;
    }
    const char* n = p + 2;
    while (n < e && xq_is_name_char(*n)) n++;
    const char* nend = n;
    while (n < e && isspace((unsigned char)*n)) n++;
    const char* close = n;
    while (close + 1 < e && !(close[0] == '?' && close[1] == '>'))
        close++;
    buf_str(out, "processing-instruction ");
    buf_put(out, p + 2, (size_t)(nend - (p + 2)));
    buf_str(out, " { ");
    if (close > n)
        buf_lit(out, n, (size_t)(close - n));
    else
        buf_str(out, "\"\"");
    buf_str(out, " }");
}

/* Splice rewriter (#684): an expression span keeps its text
 * verbatim; every DIRECT element constructor inside it is replaced
 * by its computed form. Content-translating the whole span (the old
 * approach) mangled expressions that merely CONTAIN a constructor —
 * `count(document { <a/> }//b)` turned into text items. Adjacent
 * constructors join with ", " (a top-level multi-ctor sequence). */
static char* xq_splice_ctors(const char* a, const char* b) {
    Buf tb = {0};
    const char* p = a;
    int prev_ctor = 0;
    while (p < b) {
        if (*p == '`') {
            /* String template: copied verbatim; the XPath 4.0 parser
             * compiles and evaluates it natively. */
            const char* e = xq_ctor_end(p + 1, b);
            const char* q = e ? e + 1 : b;
            buf_put(&tb, p, (size_t)(q - p));
            p = q;
            prev_ctor = 0;
            continue;
        }
        if (*p == '\'' || *p == '"') {
            const char* q = p + 1;
            while (q < b && *q != *p) q++;
            buf_put(&tb, p, (size_t)((q < b ? q + 1 : b) - p));
            p = (q < b) ? q + 1 : b;
            prev_ctor = 0;
            continue;
        }
        if (*p == '<' && p + 1 < b &&
            (p[1] == '!' || p[1] == '?') &&
            xq_pi_comment_end(p, b)) {
            if (prev_ctor && tb.len) buf_str(&tb, ", ");
            buf_str(&tb, "(");
            xq_translate_pi_comment(p, b, &tb);
            buf_str(&tb, ")");
            p = xq_pi_comment_end(p, b);
            prev_ctor = 1;
            continue;
        }
        if (*p == '<' && p + 1 < b && xq_is_name_start(p[1])) {
            if (prev_ctor && tb.len) buf_str(&tb, ", ");
            /* Parenthesize: the computed form is a primary, and a
             * following path step (`<a/>//x`) is only legal over a
             * parenthesized primary. */
            buf_str(&tb, "(");
            const char* end = xq_translate_element(p, b, &tb);
            buf_str(&tb, ")");
            p = end ? end : p + 1;
            prev_ctor = 1;
            continue;
        }
        if (!isspace((unsigned char)*p)) prev_ctor = 0;
        buf_put(&tb, p, 1);
        p++;
    }
    if (!tb.s) {
        tb.s = (char*)calloc(1, 1);
        return tb.s;
    }
    tb.s[tb.len] = 0;
    return tb.s;
}

/* Scan helpers shared by the direct-constructor splice and the
 * order-mode stripper: back-tick string templates (XPath 4.0 /
 * XQuery 4.0) and quoted strings are copied verbatim — a `<a/>` or a
 * brace inside one is literal text, not a constructor. The template
 * itself is parsed and evaluated natively by the XPath 4.0 parser, so
 * no rewrite pass is needed. */
static const char* xq_skip_quoted(const char* q, const char* b) {
    char qt = *q;
    q++;
    while (q < b) {
        if (*q == qt && q + 1 < b && q[1] == qt) { q += 2; continue; }
        if (*q == qt) return q + 1;
        q++;
    }
    return b;
}

/* Closing backtick of a ctor whose content starts at ca, or NULL.
 * A doubled back-tick inside the content is the escaped literal
 * back-tick (XQuery 3.1 string constructors / XPath 4.0 string
 * templates). */
static const char* xq_ctor_end(const char* ca, const char* cb) {
    const char* p = ca;
    while (p < cb) {
        if (*p == '`') {
            if (p + 1 < cb && p[1] == '`') { p += 2; continue; }
            return p;
        }
        if (*p == '{' && p + 1 < cb && p[1] == '{') { p += 2; continue; }
        if (*p == '}' && p + 1 < cb && p[1] == '}') { p += 2; continue; }
        if (*p == '{') {
            const char* e = xq_expr_close(p, cb);
            if (!e) return NULL;
            p = e + 1;
            continue;
        }
        p++;
    }
    return NULL;
}

/* Matching '}' for the '{' at p, or NULL. Skips quoted strings and
 * nested string constructors inside the expression. */
static const char* xq_expr_close(const char* p, const char* cb) {
    int depth = 1;
    const char* q = p + 1;
    while (q < cb && depth > 0) {
        if (*q == '\'' || *q == '"') {
            q = xq_skip_quoted(q, cb);
        } else if (*q == '`') {
            const char* e = xq_ctor_end(q + 1, cb);
            if (!e) return NULL;
            q = e + 1;
        } else {
            if (*q == '{') depth++;
            else if (*q == '}') depth--;
            q++;
        }
    }
    return depth == 0 ? q - 1 : NULL;
}

/* unordered{E} / ordered{E} are order-irrelevant in this engine's
 * sequence model: strip to (E) (K2-SeqReverseFunc-2). Keywords are
 * recognized at name boundaries with a brace-enclosed body; nested
 * modes and ctors inside ride the linear scan with a per-brace
 * order-mode stack, so map{}/computed-ctor braces copy verbatim.
 * NULL when the span has no order-mode constructor. */
static char* xq_strip_order_modes(const char* a, const char* b) {
    const char* kw = strstr(a, "unordered{");
    if (!kw || kw >= b) kw = strstr(a, "unordered {");
    const char* kw2 = strstr(a, "ordered{");
    if (!kw2 || kw2 >= b) kw2 = strstr(a, "ordered {");
    if ((!kw || kw >= b) && (!kw2 || kw2 >= b)) return NULL;
    Buf ob = {0};
    /* growable flag-per-open-brace stack */
    size_t stk_cap = 16, stk_len = 0;
    char* stk = (char*)malloc(stk_cap);
    if (!stk) return NULL;
    const char* p = a;
    while (p < b) {
        if (*p == '`') {
            const char* e = xq_ctor_end(p + 1, b);
            const char* q = e ? e + 1 : b;
            buf_put(&ob, p, (size_t)(q - p));
            p = q;
            continue;
        }
        if (*p == '\'' || *p == '"') {
            const char* q = p + 1;
            while (q < b && *q != *p) q++;
            buf_put(&ob, p, (size_t)((q < b ? q + 1 : b) - p));
            p = (q < b) ? q + 1 : b;
            continue;
        }
        if (*p == '{') {
            if (stk_len == stk_cap) {
                stk_cap *= 2;
                char* grown = (char*)realloc(stk, stk_cap);
                if (!grown) { free(stk); free(ob.s); return NULL; }
                stk = grown;
            }
            /* order-mode when the word before '{' (skipping ws) is
             * unordered/ordered at a name boundary */
            const char* w = p;
            while (w > a && isspace((unsigned char)w[-1])) w--;
            size_t wl = 0;
            const char* r = w;
            while (r > a && (isalnum((unsigned char)r[-1]) ||
                             r[-1] == '_'))
                { r--; wl++; }
            int om = (wl == 9 && strncmp(r, "unordered", 9) == 0) ||
                     (wl == 7 && strncmp(r, "ordered", 7) == 0);
            stk[stk_len++] = (char)om;
            if (om) {
                /* drop the keyword + separating ws, '{' -> '(' */
                ob.len -= (size_t)(p - r);
                ob.s[ob.len] = 0;
                buf_put(&ob, "(", 1);
            } else {
                buf_put(&ob, "{", 1);
            }
            p++;
            continue;
        }
        if (*p == '}' && stk_len) {
            stk_len--;
            buf_put(&ob, stk[stk_len] ? ")" : "}", 1);
            p++;
            continue;
        }
        buf_put(&ob, p, 1);
        p++;
    }
    free(stk);
    if (!ob.s) {
        ob.s = (char*)calloc(1, 1);
        return ob.s;
    }
    ob.s[ob.len] = 0;
    return ob.s;
}

static XPathASTNode* parse_expr_span(const char* a, const char* b) {
    if (a >= b) return NULL;
    char* stripped = xq_strip_order_modes(a, b);
    if (stripped) {
        a = stripped;
        b = stripped + strlen(stripped);
    }
    int has_ctor = 0;
    for (const char* q = a; q < b && !has_ctor; ) {
        if (*q == '\'' || *q == '"') {
            q = xq_skip_quoted(q, b);
            continue;
        }
        if (*q == '`') {
            const char* e = xq_ctor_end(q + 1, b);
            q = e ? e + 1 : b;
            continue;
        }
        if (*q == '<' && q + 1 < b &&
            (xq_is_name_start(q[1]) ||
             ((q[1] == '!' || q[1] == '?') &&
              q + 3 < b && xq_pi_comment_end(q, b))))
            has_ctor = 1;
        q++;
    }
    char* translated = NULL;
    if (has_ctor) {
        translated = xq_splice_ctors(a, b);
        if (!translated) { free(stripped); return NULL; }
        a = translated;
        b = translated + strlen(translated);
    }
    XPathParser* parser = xpath_parser_new(a, (size_t)(b - a));
    if (!parser) {
        free(translated);
        free(stripped);
        return NULL;
    }
    XPathASTNode* ast = xpath_parse(parser);
    xpath_parser_free(parser);
    free(translated);
    free(stripped);
    return ast;
}

static char* span_dup(const char* a, const char* b) {
    size_t n = (size_t)(b - a);
    char* s = (char*)malloc(n + 1);
    if (!s) return NULL;
    memcpy(s, a, n);
    s[n] = 0;
    return s;
}

/* ---- parse ---- */

static void xq_free(struct LeptrisXQueryInternal* q) {
    if (!q) return;
    for (size_t i = 0; i < q->ndecls; i++) {
        free(q->decls[i].name);
        free(q->decls[i].uri);
        free(q->decls[i].params);
        free(q->decls[i].props);
        if (q->decls[i].ast) ast_node_free(q->decls[i].ast);
    }
    free(q->decls);
    for (size_t i = 0; i < q->nclauses; i++) {
        free(q->clauses[i].var);
        free(q->clauses[i].var2);
        free(q->clauses[i].pos_var);
        free(q->clauses[i].type1);
        free(q->clauses[i].type2);
        free(q->clauses[i].pat_vars);
        if (q->clauses[i].expr) ast_node_free(q->clauses[i].expr);
        if (q->clauses[i].is_for == 2) {
            XqWindow* w = &q->clauses[i].win;
            free(w->win_var);
            free(w->s_var);
            free(w->s_pos_var);
            free(w->e_var);
            free(w->e_pos_var);
            if (w->s_when) ast_node_free(w->s_when);
            if (w->e_when) ast_node_free(w->e_when);
            if (w->domain) ast_node_free(w->domain);
        }
    }
    free(q->clauses);
    if (q->where_ast) ast_node_free(q->where_ast);
    if (q->post_where_ast) ast_node_free(q->post_where_ast);
    for (size_t i = 0; i < q->nkeys; i++)
        if (q->keys[i].key) ast_node_free(q->keys[i].key);
    free(q->keys);
    for (size_t i = 0; i < q->ngroup; i++) {
        free(q->group_vars[i]);
        if (q->group_keys[i]) ast_node_free(q->group_keys[i]);
    }
    free(q->group_vars);
    free(q->group_keys);
    free(q->wrap_tag);
    if (q->return_ast) ast_node_free(q->return_ast);
    free(q);
}

static void xq_clause_partial_free(XqClause* c) {
    if (c->is_for != 2) {
        free(c->var);
        free(c->var2);
        free(c->pos_var);
        free(c->type1);
        free(c->type2);
        free(c->pat_vars);
        if (c->expr) ast_node_free(c->expr);
        return;
    }
    XqWindow* w = &c->win;
    free(w->win_var);
    free(w->s_var);
    free(w->s_pos_var);
    free(w->e_var);
    free(w->e_pos_var);
    if (w->s_when) ast_node_free(w->s_when);
    if (w->e_when) ast_node_free(w->e_when);
    if (w->domain) ast_node_free(w->domain);
}

/* Parse one `$name` reference; returns the bare name (malloc). */
static char* parse_dollar_name(Scan* s) {
    scan_ws(s);
    if (s->p >= s->end || *s->p != '$') return NULL;
    s->p++;
    /* Variable names are QNames — a ':' belongs to the name only when
     * an NCName follows (`$p:weight`); `$x:=1` leaves the ':' as the
     * binding operator (no-space `:=` spelling). */
    const char* w = s->p;
    while (s->p < s->end &&
           (isalnum((unsigned char)*s->p) || *s->p == '_' ||
            *s->p == '-' || *s->p == '.'))
        s->p++;
    while (s->p + 1 < s->end && *s->p == ':' &&
           (isalpha((unsigned char)s->p[1]) || s->p[1] == '_')) {
        s->p++;
        while (s->p < s->end &&
               (isalnum((unsigned char)*s->p) || *s->p == '_' ||
                *s->p == '-' || *s->p == '.'))
            s->p++;
    }
    if (s->p == w) return NULL;
    return span_dup(w, s->p);
}

/* Scan an optional `as SequenceType` on a let binding / destructuring
 * pattern: the type runs to a depth-0 ':=' (quotes/brackets/parens
 * aware). Returns the canonical type spelling (malloc) and advances
 * `s` past the type; returns NULL when there is no `as` or the type
 * is malformed (cursor unchanged in the latter case, so the caller's
 * `:=` check fails cleanly). */
static char* xq_parse_let_as_type(Scan* s) {
    Scan at = *s;
    scan_ws(&at);
    const char* aw;
    size_t awl = scan_word(&at, &aw);
    if (!awl || !word_is(aw, awl, "as")) return NULL;
    at.p = aw + awl;
    int td = 0;
    const char* start = at.p;
    while (at.p < at.end) {
        char tc = *at.p;
        if (tc == '\'' || tc == '"') {
            scan_string(&at);
            continue;
        }
        if (tc == '(' || tc == '[' || tc == '{') {
            td++;
            at.p++;
            continue;
        }
        if (tc == ')' || tc == ']' || tc == '}') {
            if (td == 0) break;
            td--;
            at.p++;
            continue;
        }
        if (td == 0 && tc == ':' && at.p + 1 < at.end &&
            at.p[1] == '=')
            break;
        at.p++;
    }
    if (td != 0 || at.p <= start) return NULL;
    const char* te = at.p;
    while (start < te && isspace((unsigned char)*start)) start++;
    while (te > start && isspace((unsigned char)te[-1])) te--;
    if (te <= start) return NULL;
    char* raw = span_dup(start, te);
    if (!raw) return NULL;
    char* canon = xpath_canonical_sequence_type(raw);
    free(raw);
    if (!canon) return NULL;
    s->p = at.p;
    return canon;
}

/* XQuery 4.0 destructuring let pattern: `$(` seq, `$[` array, `${`
 * map — entries `$name [as SequenceType]`, comma-separated, no empty
 * pattern. Returns 1 and fills kind/vars (vars '\x01'-joined
 * "name\x02type"), 0 when the cursor does not start a pattern, -1 on
 * a syntax error. */
static int xq_try_parse_let_pattern(Scan* s, int* kind_out,
                                    char** vars_out) {
    *kind_out = 0;
    *vars_out = NULL;
    Scan p = *s;
    if (p.p >= p.end || *p.p != '$') return 0;
    p.p++;
    scan_ws(&p);
    if (p.p >= p.end) return 0;
    char open = *p.p;
    int kind = open == '(' ? 1 : open == '[' ? 2 : open == '{' ? 3 : 0;
    if (!kind) return 0;
    char close = open == '(' ? ')' : open == '[' ? ']' : '}';
    p.p++;
    Buf b;
    memset(&b, 0, sizeof(b));
    scan_ws(&p);
    if (p.p < p.end && *p.p == close) {
        free(b.s);
        return -1;   /* empty pattern is XPST0003 */
    }
    for (;;) {
        scan_ws(&p);
        if (p.p >= p.end || *p.p != '$') {
            free(b.s);
            return -1;
        }
        char* name = parse_dollar_name(&p);
        if (!name) {
            free(b.s);
            return -1;
        }
        scan_ws(&p);
        char* ty = NULL;
        {
            Scan at = p;
            const char* aw;
            size_t awl = scan_word(&at, &aw);
            if (awl && word_is(aw, awl, "as")) {
                at.p = aw + awl;
                int td = 0;
                const char* ts = at.p;
                while (at.p < at.end) {
                    char tc = *at.p;
                    if (tc == '\'' || tc == '"') {
                        scan_string(&at);
                        continue;
                    }
                    if (tc == '(' || tc == '[' || tc == '{') {
                        td++;
                        at.p++;
                        continue;
                    }
                    if (tc == ')' || tc == ']' || tc == '}') {
                        if (td == 0) break;
                        td--;
                        at.p++;
                        continue;
                    }
                    if (td == 0 && tc == ',') break;
                    at.p++;
                }
                const char* te = at.p;
                while (ts < te && isspace((unsigned char)*ts)) ts++;
                while (te > ts && isspace((unsigned char)te[-1])) te--;
                if (te > ts) {
                    char* raw = span_dup(ts, te);
                    ty = raw ? xpath_canonical_sequence_type(raw)
                             : NULL;
                    free(raw);
                    if (!ty) {
                        free(name);
                        free(b.s);
                        return -1;
                    }
                    p = at;
                } else {
                    free(name);
                    free(b.s);
                    return -1;
                }
                scan_ws(&p);
            }
        }
        if (b.len) buf_put(&b, "\x01", 1);
        buf_str(&b, name);
        buf_put(&b, "\x02", 1);
        if (ty) buf_str(&b, ty);
        free(name);
        free(ty);
        if (p.p < p.end && *p.p == ',') {
            p.p++;
            continue;
        }
        break;
    }
    scan_ws(&p);
    if (p.p >= p.end || *p.p != close) {
        free(b.s);
        return -1;
    }
    p.p++;
    *kind_out = kind;
    *vars_out = b.s ? b.s : (char*)calloc(1, 1);
    if (!*vars_out) return -1;
    *s = p;
    return 1;
}

/* Skip an optional `as SequenceType`; when `out` is non-NULL the type
 * text (trimmed) is captured for the node-kind checks at binding time
 * (`as node()` etc.); every other annotation stays advisory (the value
 * model is dynamic). Bracket-aware; stops before the clause keywords
 * that can follow a for-binding type (`in`, `at`, `allowing empty`,
 * `value $v`, `key $k`, `member $m`). Advances `s` past the type and
 * trailing whitespace. */
static void xq_skip_as_type(Scan* s, char** out) {
    if (out) *out = NULL;
    scan_ws(s);
    Scan at = *s;
    const char* aw;
    size_t awl = scan_word(&at, &aw);
    if (!awl || !word_is(aw, awl, "as")) return;
    int td = 0;
    at.p = aw + awl;
    while (at.p < at.end) {
        char tc = *at.p;
        if (tc == '\'' || tc == '"') { scan_string(&at); continue; }
        if (tc == '(' || tc == '[' || tc == '{') { td++; at.p++; continue; }
        if (tc == ')' || tc == ']' || tc == '}') {
            if (td == 0) break;
            td--;
            at.p++;
            continue;
        }
        if (td == 0 && (isalpha((unsigned char)tc) || tc == '_')) {
            const char* fw;
            Scan ft = at;
            size_t fwl = scan_word(&ft, &fw);
            if (fwl && (word_is(fw, fwl, "in") || word_is(fw, fwl, "at") ||
                        word_is(fw, fwl, "allowing") ||
                        word_is(fw, fwl, "value") || word_is(fw, fwl, "key") ||
                        word_is(fw, fwl, "member")))
                break;
            at.p = fw + fwl;
            continue;
        }
        at.p++;
    }
    if (td != 0 || at.p <= aw + awl) return;
    if (out) {
        const char* ts = aw + awl;
        const char* te = at.p;
        while (ts < te && isspace((unsigned char)*ts)) ts++;
        while (te > ts && isspace((unsigned char)te[-1])) te--;
        if (te > ts) *out = span_dup(ts, te);
    }
    *s = at;
    scan_ws(s);
}

/* Emit one `let $v := E` / `for $v [at $p] in E` binding as a nested
 * single-clause expression prefix; advances s past the binding.
 * Returns 1 on success, 0 when the span is not a rewriteable
 * binding. */
static int xq_fn_emit_binding(Buf* out, Scan* s, int is_for) {
    char* vn = parse_dollar_name(s);
    if (!vn) return 0;
    char* atn = NULL;
    const char* kw = NULL;
    size_t kwl = 0;
    scan_ws(s);
    if (is_for) {
        Scan t = *s;
        kw = NULL;
        kwl = scan_word(&t, &kw);
        if (kwl && word_is(kw, kwl, "at")) {
            s->p = kw + kwl;
            atn = parse_dollar_name(s);
            if (!atn) { free(vn); return 0; }
            scan_ws(s);
        }
        kwl = scan_word(s, &kw);
        if (!kwl || !word_is(kw, kwl, "in")) {
            free(vn); free(atn);
            return 0;
        }
        s->p = kw + kwl;
    } else {
        if (s->p + 1 >= s->end || s->p[0] != ':' || s->p[1] != '=') {
            free(vn);
            return 0;
        }
        s->p += 2;
    }
    Scan e = *s;
    scan_expr_segment(&e, 1, 1);
    buf_str(out, is_for ? "for $" : "let $");
    buf_str(out, vn);
    if (atn) {
        buf_str(out, " at $");
        buf_str(out, atn);
    }
    buf_str(out, is_for ? " in (" : " := (");
    buf_put(out, s->p, (size_t)(e.p - s->p));
    buf_str(out, ") return ");
    free(vn);
    free(atn);
    *s = e;
    return 1;
}

/* Declared-function bodies are parsed by the XPath parser (the
 * closure thunk evaluates an XPathASTNode). XQuery allows repeated
 * FLWOR clauses (`let $a := E1 let $b := E2 return B`, or comma
 * bindings `let $a := E1, $b := E2 return B`) that the XPath
 * parser's single-clause `let`/`for` expressions reject — rewrite a
 * clause chain into nested single-clause expressions (each later
 * binding still sees the earlier ones: nesting is semantically
 * identical to the sequential clause chain). Returns a malloc'd
 * XPath-parseable rewrite, or NULL when the span is not a
 * rewriteable clause chain. */
static char* xq_fn_body_to_xpath(const char* a, const char* b) {
    Buf out;
    memset(&out, 0, sizeof(out));
    Scan s = { a, b };
    int clauses = 0;
    for (;;) {
        scan_ws(&s);
        const char* w;
        size_t wl = scan_word(&s, &w);
        if (!wl) { free(out.s); return NULL; }
        if (word_is(w, wl, "let") || word_is(w, wl, "for")) {
            int is_for = word_is(w, wl, "for");
            s.p = w + wl;
            if (!xq_fn_emit_binding(&out, &s, is_for)) {
                free(out.s);
                return NULL;
            }
            clauses++;
            /* same-clause comma bindings: `let $a := E1, $b := E2`
             * rewrite to nested single-binding expressions. */
            for (;;) {
                scan_ws(&s);
                if (s.p >= s.end || *s.p != ',') break;
                s.p++;
                if (!xq_fn_emit_binding(&out, &s, is_for)) {
                    free(out.s);
                    return NULL;
                }
                clauses++;
            }
            continue;
        }
        if (word_is(w, wl, "trace")) {
            /* XPath/XQuery 4.0 TraceClause (#2612 slice 24): the
             * message is evaluated for its effect per tuple; the
             * result is unchanged. The XPath engine has no trace
             * clause operator, so bind the message to a scratch
             * let-variable the return expression ignores. */
            if (!clauses) { free(out.s); return NULL; }
            s.p = w + wl;
            Scan e = s;
            scan_expr_segment(&e, 1, 1);
            const char* ts = s.p;
            while (ts < e.p && isspace((unsigned char)*ts)) ts++;
            if (ts >= e.p) { free(out.s); return NULL; }
            char trname[40];
            snprintf(trname, sizeof(trname), "_xq_trace%zu",
                     (size_t)clauses + 1);
            buf_str(&out, "let $");
            buf_str(&out, trname);
            buf_str(&out, " := (");
            buf_put(&out, s.p, (size_t)(e.p - s.p));
            buf_str(&out, ") return ");
            clauses++;
            s = e;
            continue;
        }
        if (word_is(w, wl, "return")) {
            if (!clauses) { free(out.s); return NULL; }
            buf_put(&out, w + wl, (size_t)(s.end - (w + wl)));
            break;
        }
        free(out.s);
        return NULL;
    }
    return out.s;
}

/* `declare [default] decimal-format [QName] prop="value" ... ;`
 * (#2612): capture the property list as name \x1f value \x1e pairs;
 * semantic validation and QName expansion happen at eval time (when
 * the query's namespace declarations are in scope). */
static int parse_decimal_format_decl(Scan* s, XqDecl* out,
                                     int is_default) {
    scan_ws(s);
    if (!is_default) {
        const char* q = s->p;
        while (q < s->end &&
               (isalnum((unsigned char)*q) || *q == '_' || *q == '-' ||
                *q == '.' || *q == ':'))
            q++;
        if (q == s->p) return 0;
        out->name = span_dup(s->p, q);
        if (!out->name) return 0;
        s->p = q;
    }
    Buf b;
    memset(&b, 0, sizeof(b));
    for (;;) {
        scan_ws(s);
        if (s->p < s->end && *s->p == ';') {
            s->p++;
            break;
        }
        const char* ks = s->p;
        while (s->p < s->end &&
               (isalnum((unsigned char)*s->p) || *s->p == '-' ||
                *s->p == '_' || *s->p == '.'))
            s->p++;
        if (s->p == ks) goto bad;
        const char* ke = s->p;
        scan_ws(s);
        if (s->p >= s->end || *s->p != '=') goto bad;
        s->p++;
        scan_ws(s);
        if (s->p >= s->end || (*s->p != '"' && *s->p != '\'')) goto bad;
        {
            char qt = *s->p;
            const char* vs = s->p + 1;
            scan_string(s);
            if (s->p > s->end || s->p[-1] != qt || s->p - 1 < vs)
                goto bad;
            const char* ve = s->p - 1;
            buf_put(&b, ks, (size_t)(ke - ks));
            buf_put(&b, "\x1f", 1);
            buf_put(&b, vs, (size_t)(ve - vs));
            buf_put(&b, "\x1e", 1);
        }
    }
    out->kind = XQ_DECL_DECIMAL_FORMAT;
    out->props = b.s ? b.s : (char*)calloc(1, 1);
    if (!out->props) goto bad;
    return 1;
bad:
    free(b.s);
    free(out->name);
    out->name = NULL;
    return 0;
}

static int parse_decl(struct LeptrisXQueryInternal* q, Scan* s,
                      XqDecl* out) {
    memset(out, 0, sizeof(*out));
    scan_ws(s);
    /* XQuery annotations `declare %private function …` /
     * `%public` / `%updating`: skip any `%QName[(args)]` prefixes
     * (trans-closure-003a/004a declare %private functions). */
    for (;;) {
        scan_ws(s);
        if (s->p >= s->end || *s->p != '%') break;
        s->p++;
        while (s->p < s->end &&
               (isalnum((unsigned char)*s->p) || *s->p == '_' ||
                *s->p == '-' || *s->p == '.' || *s->p == ':'))
            s->p++;
        scan_ws(s);
        if (s->p < s->end && *s->p == '(') {
            int adepth = 1;
            s->p++;
            while (s->p < s->end && adepth > 0) {
                char ac = *s->p;
                if (ac == '\'' || ac == '"') {
                    scan_string(s);
                    continue;
                }
                if (ac == '(') adepth++;
                else if (ac == ')') adepth--;
                s->p++;
            }
        }
    }
    const char* w;
    size_t wl = scan_word(s, &w);
    s->p = w + wl;
    if (word_is(w, wl, "decimal-format")) {
        if (!parse_decimal_format_decl(s, out, 0)) return 0;
        return 1;
    }
    if (word_is(w, wl, "option")) {
        /* `declare option [QName] "value";` — option declarations are
         * implementation-defined; a prefixed option name must use a
         * prefix that is declared (or predeclared) in the prolog
         * (XPST0081 otherwise); an unprefixed option name is accepted
         * in XQ 3.0+ (K-OptionDeclarationProlog-2/3/4).
         *
         * Serialization options (the output namespace, predeclared as
         * `output` in XQuery 4.0): the parameter must be a known
         * serialization parameter (XQST0109 — use-character-maps is
         * not settable from the prolog) and each parameter may be
         * declared only once (XQST0110) — checked at parse time. */
        scan_ws(s);
        const char* qs = s->p;
        const char* qw;
        size_t qwl = scan_word(s, &qw);
        if (!qwl) return 0;
        const char* prefix_c = qs;
        size_t prefix_l = qwl;
        const char* local_c = qw;
        size_t local_l = qwl;
        int has_prefix = 0;
        s->p = qw + qwl;
        if (s->p < s->end && *s->p == ':') {
            s->p++;
            const char* lw;
            size_t lwl = scan_word(s, &lw);
            if (!lwl) return 0;               /* localpartmissing: */
            local_c = lw;
            local_l = lwl;
            s->p = lw + lwl;
            if (s->p < s->end && *s->p == ':') return 0;
            has_prefix = 1;
        }
        const char* resolved_uri = NULL;
        if (has_prefix) {
            char* prefix = span_dup(prefix_c, prefix_c + prefix_l);
            if (!prefix) return 0;
            int declared =
                strcmp(prefix, "local") == 0 ||
                strcmp(prefix, "xml") == 0 || strcmp(prefix, "xs") == 0 ||
                strcmp(prefix, "xsi") == 0 || strcmp(prefix, "fn") == 0 ||
                strcmp(prefix, "math") == 0 || strcmp(prefix, "map") == 0 ||
                strcmp(prefix, "array") == 0 || strcmp(prefix, "err") == 0 ||
                strcmp(prefix, "output") == 0;
            for (size_t di = 0; !resolved_uri && di < q->ndecls; di++) {
                if (q->decls[di].kind == XQ_DECL_NS && q->decls[di].name &&
                    strcmp(q->decls[di].name, prefix) == 0) {
                    declared = 1;
                    resolved_uri = q->decls[di].uri;
                }
            }
            if (!resolved_uri && strcmp(prefix, "output") == 0)
                resolved_uri =
                    "http://www.w3.org/2010/xslt-xquery-serialization";
            free(prefix);
            if (!declared) return 0;          /* XPST0081 */
        }
        scan_ws(s);
        if (s->p >= s->end || (*s->p != '"' && *s->p != '\''))
            return 0;
        scan_string(s);
        scan_ws(s);
        if (s->p < s->end && *s->p == ';') s->p++;
        if (has_prefix && resolved_uri &&
            strcmp(resolved_uri,
                   "http://www.w3.org/2010/xslt-xquery-serialization") ==
                0) {
            char* local = span_dup(local_c, local_c + local_l);
            if (!local) return 0;
            static const char* const k_ser_ok[] = {
                "allow-duplicate-names", "byte-order-mark",
                "cdata-section-elements", "doctype-public",
                "doctype-system", "encoding", "escape-uri-attributes",
                "html-version", "include-content-type", "indent",
                "item-separator", "json-node-output-method", "media-type",
                "method", "normalization-form", "omit-xml-declaration",
                "parameter-document", "standalone", "suppress-indentation",
                "undeclare-prefixes", "version", NULL};
            int known = 0;
            for (int si = 0; k_ser_ok[si]; si++)
                if (strcmp(local, k_ser_ok[si]) == 0) known = 1;
            if (!known) {
                free(local);
                return 0;   /* XQST0109: unknown / forbidden parameter */
            }
            for (size_t di = 0; di < q->ndecls; di++)
                if (q->decls[di].kind == XQ_DECL_OPTION &&
                    q->decls[di].name &&
                    strcmp(q->decls[di].name, local) == 0) {
                    free(local);
                    return 0;   /* XQST0110: duplicate serialization option */
                }
            out->kind = XQ_DECL_OPTION;
            out->name = local;
            return 1;
        }
        out->kind = XQ_DECL_SKIP;
        return 1;
    }
    if (word_is(w, wl, "variable")) {
        char* name = parse_dollar_name(s);
        if (!name) return 0;
        scan_ws(s);
        /* Optional `as SequenceType` — skipped textually: walk to
         * `external` or `:=` at depth 0 before the ';'. */
        {
            Scan at = *s;
            const char* aw;
            size_t awl = scan_word(&at, &aw);
            if (awl && word_is(aw, awl, "as")) {
                const char* p = aw + awl;
                int depth = 0;
                const char* stop = NULL;
                while (p < s->end) {
                    char c = *p;
                    if (c == '\'' || c == '"') {
                        const char* q = p + 1;
                        while (q < s->end && *q != c) q++;
                        p = (q < s->end) ? q + 1 : s->end;
                        continue;
                    }
                    if (c == '(' || c == '[' || c == '{') depth++;
                    else if (c == ')' || c == ']' || c == '}') depth--;
                    else if (c == ';' && depth == 0) break;
                    else if (depth == 0 && p + 1 < s->end &&
                             p[0] == ':' && p[1] == '=') {
                        stop = p;
                        break;
                    } else if (depth == 0 &&
                               (isalpha((unsigned char)c) || c == '_')) {
                        const char* ww;
                        size_t wwl = scan_word(&((Scan){p, s->end}), &ww);
                        if (wwl && word_is(ww, wwl, "external")) {
                            stop = ww;
                            break;
                        }
                        p += wwl ? wwl : 1;
                        continue;
                    }
                    p++;
                }
                if (!stop) {
                    free(name);
                    return 0;
                }
                s->p = stop;
                scan_ws(s);
            }
        }
        {
            Scan t = *s;
            const char* ew;
            size_t ewl = scan_word(&t, &ew);
            if (ewl && word_is(ew, ewl, "external")) {
                s->p = ew + ewl;
                scan_ws(s);
                out->kind = XQ_DECL_VAR;
                out->name = name;
                out->external = 1;
                if (s->p + 1 < s->end &&
                    s->p[0] == ':' && s->p[1] == '=') {
                    s->p += 2;
                    Scan e = *s;
                    {
                        int depth = 0;
                        while (e.p < e.end) {
                            char c = *e.p;
                            if (c == '\'' || c == '"') {
                                scan_string(&e);
                                continue;
                            }
                            if (c == '(' || c == '[' || c == '{') depth++;
                            else if (c == ')' || c == ']' || c == '}') depth--;
                            else if (c == ';' && depth == 0) break;
                            e.p++;
                        }
                    }
                    out->ast = parse_expr_span(s->p, e.p);
                    if (!out->ast) {
                        return 0;
                    }
                    s->p = (e.p < e.end) ? e.p + 1 : e.end;
                } else if (s->p < s->end && *s->p == ';') {
                    s->p++;
                }
                return 1;
            }
        }
        if (s->p + 1 >= s->end || s->p[0] != ':' || s->p[1] != '=') {
            free(name);
            return 0;
        }
        s->p += 2;
        /* initializer runs to the terminating ';' at depth 0 */
        Scan e = *s;
        {
            int depth = 0;
            while (e.p < e.end) {
                char c = *e.p;
                if (c == '\'' || c == '"') {
                    scan_string(&e);
                    continue;
                }
                if (c == '(' || c == '[' || c == '{') depth++;
                else if (c == ')' || c == ']' || c == '}') depth--;
                else if (c == ';' && depth == 0) break;
                e.p++;
            }
        }
        out->kind = XQ_DECL_VAR;
        out->name = name;
        out->ast = parse_expr_span(s->p, e.p);
        if (!out->ast) return 0;
        s->p = (e.p < e.end) ? e.p + 1 : e.end;   /* ';' */
        return 1;
    }
    if (word_is(w, wl, "base-uri")) {
        /* `declare base-uri "URI";` — CAPTURED (#2183): the static
         * base URI anchors fn:doc's relative-URI resolution inside
         * assertion test expressions (the XSD lane delivers the
         * schema's directory). Collation anchoring is unchanged
         * (codepoint ordering is URI-independent, QT3 orderBy60). */
        scan_ws(s);
        if (s->p >= s->end || (*s->p != '"' && *s->p != '\''))
            return 0;
        const char* lit = s->p;
        scan_string(s);
        size_t ll = (size_t)(s->p - lit);
        if (ll >= 2) {
            out->uri = span_dup(lit + 1, lit + ll - 1);
            if (!out->uri) return 0;
        }
        scan_ws(s);
        if (s->p < s->end && *s->p == ';') s->p++;
        out->kind = XQ_DECL_BASE_URI;
        return 1;
    }
    if (word_is(w, wl, "default")) {
        /* `declare default function namespace "URI";` (also
         * element/function collation variants — accepted and
         * skipped: local-name resolution is unchanged, which is
         * what the corpus gates). `default element namespace` is
         * CAPTURED: unprefixed path names and constructed elements
         * resolve in it. */
        scan_ws(s);
        wl = scan_word(s, &w);
        s->p = w + wl;
        if (!wl) return 0;
        if (word_is(w, wl, "decimal-format")) {
            if (!parse_decimal_format_decl(s, out, 1)) return 0;
            return 1;
        }
        if (word_is(w, wl, "function") || word_is(w, wl, "element") ||
            word_is(w, wl, "collation") || word_is(w, wl, "order")) {
            int is_elem = word_is(w, wl, "element");
            int is_coll = word_is(w, wl, "collation");
            /* optional "empty" / "namespace" filler words */
            scan_ws(s);
            Scan t2 = *s;
            size_t w2l = scan_word(&t2, &w);
            if (w2l && (word_is(w, w2l, "namespace") ||
                        word_is(w, w2l, "empty"))) {
                s->p = w + w2l;
                scan_ws(s);
            }
            if (s->p >= s->end || (*s->p != '"' && *s->p != '\'')) return 0;
            if ((is_elem && w2l && word_is(w, w2l, "namespace")) ||
                is_coll) {
                /* `declare default element namespace "URI"` and
                 * `declare default collation "URI"` are CAPTURED
                 * (#2612): the element namespace anchors unprefixed
                 * names; the collation URI becomes the static
                 * default collation the F&O 4.0 functions read. */
                const char* lit = s->p;
                scan_string(s);
                size_t ll = (size_t)(s->p - lit);
                if (ll >= 2) {
                    out->uri = span_dup(lit + 1, lit + ll - 1);
                    if (!out->uri) return 0;
                }
            } else {
                scan_string(s);
            }
            scan_ws(s);
            if (s->p < s->end && *s->p == ';') s->p++;
            out->kind = is_elem ? XQ_DECL_DEFAULT_NS
                                : (is_coll ? XQ_DECL_DEFAULT_COLLATION
                                           : XQ_DECL_SKIP);
            return 1;
        }
        return 0;
    }
    if (word_is(w, wl, "ordering")) {
        /* `declare ordering ordered;|unordered;` (XQ10+ prolog):
         * accepted as a no-op — evaluation is order-preserving over
         * the document-order model either way (fn/reverse
         * K2-SeqReverseFunc-6). A second ordering-mode declaration
         * in the same prolog is a static error (XQST0065:
         * orderDecl-1 / K-DefaultOrderingProlog-3) — rejected at
         * parse time. */
        for (size_t di = 0; di < q->ndecls; di++)
            if (q->decls[di].kind == XQ_DECL_ORDERING) return 0;
        scan_ws(s);
        wl = scan_word(s, &w);
        s->p = w + wl;
        if (!wl || !(word_is(w, wl, "ordered") ||
                     word_is(w, wl, "unordered")))
            return 0;
        scan_ws(s);
        if (s->p < s->end && *s->p == ';') s->p++;
        out->kind = XQ_DECL_ORDERING;
        return 1;
    }
    if (word_is(w, wl, "namespace")) {
        scan_ws(s);
        wl = scan_word(s, &w);
        if (!wl) return 0;
        s->p = w + wl;
        char* prefix = span_dup(w, w + wl);
        scan_ws(s);
        if (s->p >= s->end || *s->p != '=') {
            free(prefix);
            return 0;
        }
        s->p++;
        scan_ws(s);
        if (s->p >= s->end || (*s->p != '"' && *s->p != '\'')) {
            free(prefix);
            return 0;
        }
        const char* qs = s->p;
        scan_string(s);
        out->kind = XQ_DECL_NS;
        out->name = prefix;
        out->uri = span_dup(qs + 1, s->p - 1);
        scan_ws(s);
        if (s->p < s->end && *s->p == ';') s->p++;
        return out->uri != NULL;
    }
    if (word_is(w, wl, "function")) {
        scan_ws(s);
        /* function names are QNames — include ':' */
        {
            const char* q = s->p;
            while (q < s->end &&
                   (isalnum((unsigned char)*q) || *q == '_' ||
                    *q == '-' || *q == '.' || *q == ':'))
                q++;
            wl = (size_t)(q - s->p);
            w = s->p;
        }
        if (!wl) return 0;
        s->p = w + wl;
        char* fname = span_dup(w, w + wl);
        scan_ws(s);
        if (s->p >= s->end || *s->p != '(') {
            free(fname);
            return 0;
        }
        s->p++;
        /* parameters */
        char params[256];
        size_t plen = 0;
        params[0] = 0;
        size_t arity = 0;
        for (;;) {
            scan_ws(s);
            if (s->p < s->end && *s->p == ')') {
                s->p++;
                break;
            }
            char* pn = parse_dollar_name(s);
            if (!pn) {
                free(fname);
                return 0;
            }
            arity++;
            size_t pnlen = strlen(pn);
            if (plen && plen + 1 < sizeof(params))
                params[plen++] = '\x01';
            if (plen + pnlen < sizeof(params)) {
                memcpy(params + plen, pn, pnlen);
                plen += pnlen;
            }
            params[plen] = 0;
            free(pn);
            scan_ws(s);
            /* optional `as SequenceType` — skip to a depth-0 ',' or
             * ')'. Function-test types carry their own commas
             * (`$f as function(item()*, item()) as item()*`,
             * fold-left-101..104) — a raw walk stops inside them
             * and breaks the parameter list. */
            {
                int ty_depth = 0;
                while (s->p < s->end) {
                    char c = *s->p;
                    if (c == '\'' || c == '"') {
                        scan_string(s);
                        continue;
                    }
                    if (c == '(' || c == '[' || c == '{') {
                        ty_depth++;
                    } else if (c == ')' || c == ']' || c == '}') {
                        if (ty_depth == 0 && c == ')') break;
                        ty_depth--;
                    } else if (c == ',' && ty_depth == 0) {
                        break;
                    }
                    s->p++;
                }
            }
            if (s->p < s->end && *s->p == ',') s->p++;
        }
        /* optional `as SequenceType` — skip to '{' */
        scan_ws(s);
        while (s->p < s->end && *s->p != '{') s->p++;
        if (s->p >= s->end) {
            free(fname);
            return 0;
        }
        s->p++;   /* '{' */
        /* body: to the matching '}' */
        int depth = 1;
        const char* body = s->p;
        while (s->p < s->end && depth > 0) {
            char c = *s->p;
            if (c == '\'' || c == '"') {
                scan_string(s);
                continue;
            }
            if (c == '{') depth++;
            else if (c == '}') depth--;
            if (depth == 0) break;
            s->p++;
        }
        out->kind = XQ_DECL_FN;
        out->name = fname;
        out->params = span_dup(params, params + plen);
        out->arity = arity;
        out->ast = parse_expr_span(body, s->p);
        if (!out->ast) {
            /* XQuery-style repeated FLWOR clauses (let ... let ...
             * return) — rewrite the clause chain into nested
             * single-clause expressions the XPath parser takes. */
            char* rw = xq_fn_body_to_xpath(body, s->p);
            if (rw) {
                out->ast = parse_expr_span(rw, rw + strlen(rw));
                free(rw);
            }
        }
        if (s->p < s->end) s->p++;   /* '}' */
        scan_ws(s);
        if (s->p < s->end && *s->p == ';') s->p++;
        return out->ast != NULL && out->params != NULL;
    }
    return 0;   /* import / option / default / base-uri */
}

/* Matching '}' for the '{' at p — quote, comment and nested
 * element-ctor aware. */
static const char* xq_enclosed_end(const char* p, const char* end) {
    int depth = 1;
    const char* i = p + 1;
    while (i < end && depth > 0) {
        if (*i == '\'' || *i == '"') {
            char qt = *i++;
            while (i < end && *i != qt) i++;
            if (i < end) i++;
            continue;
        }
        if (i + 1 < end && i[0] == '(' && i[1] == ':') {
            i += 2;
            int cd = 1;
            while (i + 1 < end && cd > 0) {
                if (i[0] == '(' && i[1] == ':') { cd++; i += 2; }
                else if (i[0] == ':' && i[1] == ')') { cd--; i += 2; }
                else i++;
            }
            continue;
        }
        if (*i == '<' && i + 1 < end && xq_is_name_start(i[1])) {
            i = xq_elem_ctor_end(i, end);
            if (!i) return NULL;
            continue;
        }
        if (*i == '{') depth++;
        else if (*i == '}') depth--;
        i++;
    }
    return depth == 0 ? i - 1 : NULL;
}

/* End (past '>') of the element constructor starting at p ('<').
 * Attribute quotes, nested ctors and enclosed expressions are
 * skipped structurally. */
static const char* xq_elem_ctor_end(const char* p, const char* end) {
    const char* i = p + 1;
    while (i < end && !isspace((unsigned char)*i) && *i != '>' &&
           *i != '/')
        i++;
    size_t nl = (size_t)(i - (p + 1));
    if (!nl) return NULL;
    while (i < end && *i != '>' && *i != '/') {
        if (*i == '"' || *i == '\'') {
            char qt = *i++;
            while (i < end && *i != qt) i++;
            if (i < end) i++;
        } else {
            i++;
        }
    }
    if (i >= end) return NULL;
    if (*i == '/') {
        if (i + 1 < end && i[1] == '>') return i + 2;
        return NULL;
    }
    i++;   /* past '>' — mixed content until </name> */
    while (i < end) {
        if (*i == '<') {
            if (i + 1 < end && i[1] == '/') {
                const char* j = i + 2;
                while (j < end && !isspace((unsigned char)*j) &&
                       *j != '>')
                    j++;
                if ((size_t)(j - (i + 2)) == nl &&
                    memcmp(i + 2, p + 1, nl) == 0) {
                    while (j < end && *j != '>') j++;
                    return j < end ? j + 1 : NULL;
                }
                return NULL;
            }
            if (i + 1 < end && xq_is_name_start(i[1])) {
                const char* e = xq_elem_ctor_end(i, end);
                if (!e) return NULL;
                i = e;
                continue;
            }
            i++;
            continue;
        }
        if (*i == '{') {
            const char* e = xq_enclosed_end(i, end);
            if (!e) return NULL;
            i = e + 1;
            continue;
        }
        i++;
    }
    return NULL;
}

/* Hoist `<tag>{ FLWOR }</tag>` — a direct ctor whose ENTIRE
 * content is one FLWOR carrying group by / order by. Those clauses
 * only run at the XQuery layer (the XPath-side for has no group
 * by), so the FLWOR is parsed bare and the ctor wraps the result
 * sequence once (tag_out). Returns a malloc'd rewritten query, or
 * NULL when the shape does not apply. */
static char* xq_hoist_ctor_flwor(const char* q, size_t len,
                                 char** tag_out) {
    const char* end = q + len;
    const char* p = q;
    /* prolog: `xquery version ...;` and `declare ...;` statements
     * (quote-aware ';' scan). */
    for (;;) {
        while (p < end && isspace((unsigned char)*p)) p++;
        if (p + 7 <= end && memcmp(p, "xquery", 6) == 0 &&
            isspace((unsigned char)p[6])) {
            /* skip to ';' */
            while (p < end && *p != ';') {
                if (*p == '\'' || *p == '"') {
                    char qt = *p++;
                    while (p < end && *p != qt) p++;
                }
                p++;
            }
            if (p < end) p++;
            continue;
        }
        if (p + 8 <= end && memcmp(p, "declare", 7) == 0 &&
            isspace((unsigned char)p[7])) {
            while (p < end && *p != ';') {
                if (*p == '\'' || *p == '"') {
                    char qt = *p++;
                    while (p < end && *p != qt) p++;
                }
                p++;
            }
            if (p < end) p++;
            continue;
        }
        break;
    }
    if (p >= end || *p != '<' || p + 1 >= end ||
        !xq_is_name_start(p[1]))
        return NULL;
    const char* tag = p + 1;
    const char* tp = tag;
    while (tp < end && !isspace((unsigned char)*tp) && *tp != '>')
        tp++;
    size_t taglen = (size_t)(tp - tag);
    if (!taglen || tp >= end || *tp != '>') return NULL;  /* attrs */
    p = tp + 1;
    while (p < end && isspace((unsigned char)*p)) p++;
    if (p >= end || *p != '{') return NULL;
    const char* inner = p + 1;
    /* matching close brace (ctor/quote/comment aware) */
    const char* ib = xq_enclosed_end(p, end);
    if (!ib) return NULL;
    const char* inner_end = ib;
    /* tail: `</tag>` then end */
    p = ib + 1;
    while (p < end && isspace((unsigned char)*p)) p++;
    if (p + 2 + taglen + 1 > end || p[0] != '<' || p[1] != '/' ||
        memcmp(p + 2, tag, taglen) != 0)
        return NULL;
    p += 2 + taglen;
    if (p >= end || *p != '>') return NULL;
    p++;
    while (p < end && isspace((unsigned char)*p)) p++;
    if (p != end) return NULL;
    /* inner must be a FLWOR with group by / order by */
    {
        const char* s2 = inner;
        while (s2 < inner_end && isspace((unsigned char)*s2)) s2++;
        if (s2 + 3 <= inner_end && memcmp(s2, "for", 3) == 0 &&
            (s2 + 3 == inner_end ||
             isspace((unsigned char)s2[3]))) {
            /* ok */
        } else if (s2 + 3 <= inner_end &&
                   memcmp(s2, "let", 3) == 0 &&
                   (s2 + 3 == inner_end ||
                    isspace((unsigned char)s2[3]))) {
            /* ok */
        } else {
            return NULL;
        }
    }
    Buf sb = {0};
    buf_put(&sb, inner, (size_t)(inner_end - inner));
    if (!sb.s) return NULL;
    sb.s[sb.len] = 0;
    int has_clause = 0;
    for (const char* c = sb.s; c + 5 <= sb.s + sb.len; c++) {
        if ((c == sb.s || isspace((unsigned char)c[-1])) &&
            memcmp(c, "group", 5) == 0 &&
            (c + 5 == sb.s + sb.len ||
             isspace((unsigned char)c[5])))
            has_clause = 1;
        if ((c == sb.s || isspace((unsigned char)c[-1])) &&
            memcmp(c, "order", 5) == 0 &&
            (c + 5 == sb.s + sb.len ||
             isspace((unsigned char)c[5])))
            has_clause = 1;
        /* A FLWOR carrying a CountClause (#2612 slice 24) is
         * hoisted so the native FLWOR evaluator numbers the tuple
         * stream (the XPath-engine for-expression has no count
         * clause). */
        if ((c == sb.s || isspace((unsigned char)c[-1])) &&
            memcmp(c, "count", 5) == 0 &&
            (c + 5 == sb.s + sb.len ||
             isspace((unsigned char)c[5]))) {
            const char* d = c + 5;
            while (d < sb.s + sb.len && isspace((unsigned char)*d)) d++;
            if (d < sb.s + sb.len && *d == '$') has_clause = 1;
        }
    }
    if (!has_clause) {
        free(sb.s);
        return NULL;
    }
    /* split at the FIRST depth-0 `return` */
    const char* split = NULL;
    {
        int d2 = 0;
        const char* c = sb.s;
        const char* se = sb.s + sb.len;
        while (c < se) {
            if (*c == '\'' || *c == '"') {
                char qt = *c++;
                while (c < se && *c != qt) c++;
                if (c < se) c++;
                continue;
            }
            if (c + 1 < se && c[0] == '(' && c[1] == ':') {
                c += 2;
                int cd = 1;
                while (c + 1 < se && cd > 0) {
                    if (c[0] == '(' && c[1] == ':') { cd++; c += 2; }
                    else if (c[0] == ':' && c[1] == ')') { cd--; c += 2; }
                    else c++;
                }
                continue;
            }
            if (*c == '<' && c + 1 < se && xq_is_name_start(c[1])) {
                c = xq_elem_ctor_end(c, se);
                if (!c) break;
                continue;
            }
            if (*c == '(' || *c == '[' || *c == '{') d2++;
            else if (*c == ')' || *c == ']' || *c == '}') {
                if (d2 > 0) d2--;
            } else if (d2 == 0 &&
                       (c == sb.s || !isalnum((unsigned char)c[-1])) &&
                       memcmp(c, "return", 6) == 0 &&
                       (c + 6 == se ||
                        isspace((unsigned char)c[6]))) {
                split = c;
                break;
            }
            c++;
        }
    }
    if (!split) {
        free(sb.s);
        return NULL;
    }
    size_t ret_off = (size_t)(split - sb.s) + 6;
    Buf out = {0};
    /* prefix: the PROLOG only — the ctor wraps the RESULT once at
     * eval (wrap_tag), not per tuple. */
    buf_put(&out, q, (size_t)(tag - 1 - q));
    buf_put(&out, sb.s, (size_t)(split - sb.s));
    buf_str(&out, " return ");
    buf_put(&out, sb.s + ret_off, sb.len - ret_off);
    free(sb.s);
    if (!out.s) return NULL;
    out.s[out.len] = 0;
    if (tag_out) *tag_out = span_dup(tag, tag + taglen);
    return out.s;
}

/* ---- #2184 (d4_3_15si04): static function resolution ---------------
 *
 * §3.13.2/§3.16.4: an assert (or assertion-facet) test must be a
 * VALID XPath expression — an unknown function call is the static
 * XPST0017 error and fails the SCHEMA, not the §3.13.4 "evaluation
 * error = false" channel (that channel stays the DYNAMIC errors'
 * law). The parse alone cannot judge it: leptris_xquery_parse
 * accepts calls the evaluator would reject at run time, and the
 * "NULL = assertion false" capture posture turns a static error
 * into a silent not-enforced assertion. The resolution mirrors the
 * evaluator's call-time rules EXACTLY (the shared tables in
 * xpath_function_ns_for_prefix / xpath_uri_is_function_ns): the
 * standard registry (functions and xs: constructors), the prebound
 * prefixes, the query's own declare-namespace bindings, and the
 * caller's map (the schema document's bindings — the prolog omits
 * the XML vocabulary's own prefix). A name the engine does not
 * IMPLEMENT but that is a STANDARD library member (the fn:/math:/
 * map:/array: catalog below — ns4's in-scope-prefixes) stays
 * valid: the schema compiles and the assert keeps today's
 * not-enforced posture. Returns 1 when every call resolves; 0 with
 * the offending name copied into `bad` (best effort, NULL
 * tolerated). */

/* The standard function library's LOCAL names (XPath F&O 1.0-3.1
 * core, math, map, array) — the validity catalog for names the
 * engine may not implement. Sorted; linear scan (compile-time
 * only). */
static const char* const k_std_fn_catalog[] = {
    "abs", "acos", "acosh", "adjust-date-to-timezone",
    "adjust-dateTime-to-timezone", "adjust-time-to-timezone",
    "analyze-string", "append", "apply", "asin", "asin", "asinh",
    "atan", "atan2", "atanh", "avg", "base-uri", "boolean",
    "ceiling", "char", "characters", "codepoint-equal",
    "codepoints-to-string", "collation", "collation-key", "collection",
    "compare", "concat", "contains", "contains-token", "copy-of",
    "cos", "cosh", "count", "current-date", "current-dateTime",
    "current-time", "current-uri", "data", "date-time", "dateTime",
    "day-from-date", "day-from-dateTime", "days-from-duration",
    "deep-equal", "default-collation", "default-language",
    "distinct-values", "doc", "doc-available", "document-uri",
    "element-with-id", "empty", "encode-for-uri", "ends-with",
    "entries", "environment-variable", "error", "escape-html-uri",
    "exists", "exp", "exp10", "false", "filter", "flatten", "floor",
    "fold-left", "fold-right", "foot", "for-each", "format-date",
    "format-dateTime", "format-integer", "format-number",
    "format-time", "function-arity", "function-lookup",
    "function-name", "generate-id", "get", "head", "id", "idref",
    "implicit-timezone", "index-of", "innermost", "in-scope-prefixes",
    "insert-before", "iri-to-uri", "join", "json-doc", "json-to-xml",
    "keys", "lang", "last", "local-name", "local-name-from-QName",
    "log", "log10", "lower-case", "map", "matches", "max", "merge",
    "min", "minutes-from-duration", "minutes-from-time",
    "month-from-date", "month-from-dateTime", "months-from-duration",
    "name", "namespace-uri", "namespace-uri-for-prefix",
    "namespace-uri-from-QName", "nilled", "node-name",
    "normalize-space", "normalize-unicode", "not", "number",
    "one-or-more", "outermost", "parse-ietf-date", "parse-json",
    "parse-xml", "parse-xml-fragment", "path", "pi", "position",
    "pow", "prefix-from-QName", "put", "random-number-generator",
    "remove", "replace", "resolve-QName", "resolve-uri", "reverse",
    "root", "round", "round-half-to-even", "seconds",
    "seconds-from-duration", "seconds-from-time", "serialize", "sin",
    "sinh", "size", "sort", "sqrt", "starts-with", "string",
    "string-join", "string-length", "string-to-codepoints",
    "subarray", "submap", "subsequence", "substring",
    "substring-after", "substring-before", "sum", "tail", "tan",
    "tanh", "timezone-from-date", "timezone-from-dateTime",
    "timezone-from-time", "tokenize", "trace", "translate", "true",
    "unordered", "unparsed-entity-public-id", "unparsed-entity-uri",
    "upper-case", "xml-to-json", "year-from-date",
    "year-from-dateTime", "years-from-duration", "zero-or-one", NULL
};

static int xq_name_in_std_catalog(const char* local) {
    if (!local) return 0;
    for (int i = 0; k_std_fn_catalog[i]; i++)
        if (strcmp(k_std_fn_catalog[i], local) == 0) return 1;
    return 0;
}

static int xq_function_known(struct LeptrisXQueryInternal* q,
                             const char* const* pfx,
                             const char* const* uri, size_t n,
                             const char* name) {
    if (!name || !name[0]) return 1;
    XPathFunctionRegistry* reg = xpath_function_registry_get_standard();
    if (xpath_function_registry_get(reg, name)) return 1;
    for (size_t i = 0; q && i < q->ndecls; i++)
        if (q->decls[i].kind == XQ_DECL_FN && q->decls[i].name &&
            strcmp(q->decls[i].name, name) == 0)
            return 1;
    const char* colon = strchr(name, ':');
    if (!colon || !colon[1]) {
        /* §3.13.2: the assert test's unprefixed function names
         * resolve in the DEFAULT function namespace — the XPath
         * fn: library (a schema document has no prolog to rebind
         * it). A name the standard library declares but the engine
         * does not implement stays valid (the not-enforced
         * posture); anything else is the static XPST0017 error. */
        return xq_name_in_std_catalog(name);
    }
    size_t pl = (size_t)(colon - name);
    char p[64];
    if (pl >= sizeof(p)) return 0;
    memcpy(p, name, pl);
    p[pl] = 0;
    const char* ns = NULL;
    for (size_t i = 0; q && i < q->ndecls; i++)
        if (q->decls[i].kind == XQ_DECL_NS && q->decls[i].name &&
            q->decls[i].uri && strcmp(q->decls[i].name, p) == 0) {
            ns = q->decls[i].uri;
            break;
        }
    /* the caller's map (the schema document's bindings — including
     * the XML vocabulary's own prefix, which the prolog omits)
     * outranks the prebound table, mirroring the eval-time order */
    if (!ns) {
        for (size_t i = 0; i < n; i++)
            if (pfx && uri && pfx[i] && uri[i] &&
                strcmp(pfx[i], p) == 0) {
                ns = uri[i];
                break;
            }
    }
    if (!ns) ns = xpath_function_ns_for_prefix(p);
    if (!xpath_uri_is_function_ns(ns)) return 0;
    char local[256];
    if (snprintf(local, sizeof(local), "%s", colon + 1) >=
        (int)sizeof(local))
        return 0;
    if (xpath_function_registry_get(reg, local)) return 1;
    static const char k_fn_uri[] =
        "http://www.w3.org/2005/xpath-functions";
    static const char k_math_uri[] =
        "http://www.w3.org/2005/xpath-functions/math";
    static const char k_map_uri[] =
        "http://www.w3.org/2005/xpath-functions/map";
    static const char k_array_uri[] =
        "http://www.w3.org/2005/xpath-functions/array";
    if (ns && (strcmp(ns, k_fn_uri) == 0 || strcmp(ns, k_math_uri) == 0 ||
               strcmp(ns, k_map_uri) == 0 ||
               strcmp(ns, k_array_uri) == 0))
        return xq_name_in_std_catalog(local);
    /* a prefix bound to the XML SCHEMA namespace spells a
     * CONSTRUCTOR call (assert024's xsd:QName / the guard's
     * zd:date) — the registry stores those under the canonical
     * xs: spelling */
    static const char k_schema_uri[] =
        "http://www.w3.org/2001/XMLSchema";
    if (ns && strcmp(ns, k_schema_uri) == 0) {
        char ctor[288];
        if (snprintf(ctor, sizeof(ctor), "xs:%s", local) <
            (int)sizeof(ctor))
            return xpath_function_registry_get(reg, ctor) != NULL;
    }
    return 0;
}

static int xq_ast_functions_resolve(const XPathASTNode* ast,
                                    struct LeptrisXQueryInternal* q,
                                    const char* const* pfx,
                                    const char* const* uri, size_t n,
                                    char* bad, size_t cap, int depth) {
    if (!ast || depth > 64) return 1;
    if (ast->type == XPATH_AST_FUNCTION_CALL &&
        !xq_function_known(q, pfx, uri, n, ast->value)) {
        if (bad && cap) {
            snprintf(bad, cap, "%s", ast->value ? ast->value : "?");
        }
        return 0;
    }
    for (size_t i = 0; i < ast->child_count; i++)
        if (!xq_ast_functions_resolve(ast->children[i], q, pfx, uri,
                                      n, bad, cap, depth + 1))
            return 0;
    return 1;
}

int leptris_xquery_functions_resolve(LeptrisXQuery query,
                                     const char* const* pfx,
                                     const char* const* uri, size_t n,
                                     char* bad, size_t cap) {
    struct LeptrisXQueryInternal* q =
        (struct LeptrisXQueryInternal*)query;
    if (!q) return 1;
    for (size_t i = 0; i < q->ndecls; i++)
        if (q->decls[i].ast &&
            !xq_ast_functions_resolve(q->decls[i].ast, q, pfx, uri, n,
                                      bad, cap, 0))
            return 0;
    return xq_ast_functions_resolve(q->return_ast, q, pfx, uri, n, bad,
                                    cap, 0);
}

/* Does a FLWOR `return` expression span carry a depth-0 comma? An
 * ExprSingle ends at a top-level comma: `FLWOR return A, B` is the
 * outer sequence `(FLWOR), B`, where B cannot see the FLWOR
 * bindings (K-LetExprWithout-1 / let-seq-019 expect XPST0008) —
 * reject it as a parse error. Direct constructors and string
 * templates are skipped opaquely so their content commas never
 * count. */
static int xq_return_tail_has_comma(const char* a, const char* b) {
    int depth = 0;
    const char* p = a;
    while (p < b) {
        if (*p == '\'' || *p == '"') {
            char q = *p++;
            while (p < b && *p != q) p++;
            if (p < b) p++;
            continue;
        }
        if (*p == '`') {
            const char* e = xq_ctor_end(p + 1, b);
            p = e ? e + 1 : b;
            continue;
        }
        if (*p == '<' && p + 1 < b) {
            if (p[1] == '!' || p[1] == '?') {
                const char* e = xq_pi_comment_end(p, b);
                if (e) {
                    p = e;
                    continue;
                }
            }
            if (xq_is_name_start(p[1])) {
                const char* e = xq_elem_ctor_end(p, b);
                if (e) {
                    p = e;
                    continue;
                }
            }
        }
        if (*p == '(' || *p == '[' || *p == '{') {
            depth++;
        } else if (*p == ')' || *p == ']' || *p == '}') {
            if (depth > 0) depth--;
        } else if (*p == ',' && depth == 0) {
            return 1;
        }
        p++;
    }
    return 0;
}

LEPTRIS_API LeptrisXQuery leptris_xquery_parse(const char* query,
                                               size_t len) {
    if (!query || !len) return NULL;
    /* ctor-enclosed group/order FLWOR: hoist the ctor into a
     * single result wrap (single level — the hoisted body starts
     * with for/let and does not rematch). */
    {
        char* wrap_tag = NULL;
        char* hoisted = xq_hoist_ctor_flwor(query, len, &wrap_tag);
        if (hoisted) {
            LeptrisXQuery h =
                leptris_xquery_parse(hoisted, strlen(hoisted));
            free(hoisted);
            if (h) {
                ((struct LeptrisXQueryInternal*)h)->wrap_tag =
                    wrap_tag;
                return h;
            }
            free(wrap_tag);
            /* fall through: parse the original */
        }
    }
    struct LeptrisXQueryInternal* q =
        (struct LeptrisXQueryInternal*)calloc(1, sizeof(*q));
    if (!q) return NULL;

    Scan s = {query, query + len};

    /* Prolog. */
    scan_ws(&s);
    for (;;) {
        /* XQuery version declaration: `xquery version 'X';`
         * (+ optional `encoding "enc";`) — accepted and skipped
         * (the engine's semantics are version-independent; #684). */
        {
            Scan t = s;
            const char* w;
            size_t wl = scan_word(&t, &w);
            if (wl && word_is(w, wl, "xquery")) {
                t.p = w + wl;
                scan_ws(&t);
                wl = scan_word(&t, &w);
                if (wl && word_is(w, wl, "version")) {
                    t.p = w + wl;
                    scan_ws(&t);
                    if (t.p < t.end &&
                        (*t.p == '"' || *t.p == '\'')) {
                        scan_string(&t);
                        scan_ws(&t);
                        /* optional encoding decl */
                        {
                            Scan e = t;
                            const char* ew;
                            size_t ewl = scan_word(&e, &ew);
                            if (ewl && word_is(ew, ewl, "encoding")) {
                                e.p = ew + ewl;
                                scan_ws(&e);
                                if (e.p < e.end &&
                                    (*e.p == '"' || *e.p == '\'')) {
                                    scan_string(&e);
                                    t = e;
                                    scan_ws(&t);
                                }
                            }
                        }
                        if (t.p < t.end && *t.p == ';') {
                            t.p++;
                            s = t;
                            scan_ws(&s);
                            continue;
                        }
                    }
                }
            }
        }
        const char* w;
        Scan t = s;
        size_t wl = scan_word(&t, &w);
        if (!wl || !word_is(w, wl, "declare")) break;
        t.p = w + wl;
        XqDecl d;
        if (!parse_decl(q, &t, &d)) {
            xq_free(q);
            return NULL;
        }
        XqDecl* grown = (XqDecl*)realloc(q->decls,
                                         (q->ndecls + 1) * sizeof(XqDecl));
        if (!grown) {
            xq_free(q);
            return NULL;
        }
        q->decls = grown;
        q->decls[q->ndecls++] = d;
        s = t;
        scan_ws(&s);
    }

    /* Body. */
    scan_ws(&s);
    {
        const char* w;
        Scan t = s;
        size_t wl = scan_word(&t, &w);
        if (wl && (word_is(w, wl, "for") || word_is(w, wl, "let"))) {
            /* FLWOR */
            for (;;) {
                scan_ws(&s);
                const char* kw;
                size_t kwl = scan_word(&s, &kw);
                if (!kwl) {
                    xq_free(q);
                    return NULL;
                }
                s.p = kw + kwl;
                if (word_is(kw, kwl, "stable")) continue;
                if (word_is(kw, kwl, "for") || word_is(kw, kwl, "let")) {
                    int is_for = word_is(kw, kwl, "for");
                    /* window clause: for tumbling|sliding window
                     * $w in D start ... end ... (TODO 12) */
                    {
                        Scan wk = s;
                        scan_ws(&wk);
                        const char* wword;
                        size_t wwl = scan_word(&wk, &wword);
                        if (is_for && wwl &&
                            (word_is(wword, wwl, "tumbling") ||
                             word_is(wword, wwl, "sliding"))) {
                            int sliding =
                                word_is(wword, wwl, "sliding");
                            s.p = wword + wwl;
                            scan_ws(&s);
                            const char* kw2;
                            size_t k2 = scan_word(&s, &kw2);
                            if (!k2 || !word_is(kw2, k2, "window")) {
                                xq_free(q);
                                return NULL;
                            }
                            s.p = kw2 + k2;
                            XqClause wc;
                            memset(&wc, 0, sizeof(wc));
                            wc.is_for = 2;
                            wc.win.sliding = sliding;
                            wc.win.win_var = parse_dollar_name(&s);
                            if (!wc.win.win_var) {
                                xq_free(q);
                                return NULL;
                            }
                            scan_ws(&s);
                            const char* iw;
                            size_t iwl = scan_word(&s, &iw);
                            if (!iwl || !word_is(iw, iwl, "in")) {
                                xq_clause_partial_free(&wc);
                                xq_free(q);
                                return NULL;
                            }
                            s.p = iw + iwl;
                            Scan e = s;
                            scan_expr_segment(&e, 0, 0);
                            wc.win.domain = parse_expr_span(s.p, e.p);
                            if (!wc.win.domain) {
                                xq_clause_partial_free(&wc);
                                xq_free(q);
                                return NULL;
                            }
                            s = e;
                            /* start clause */
                            scan_ws(&s);
                            const char* sw;
                            size_t swl = scan_word(&s, &sw);
                            if (!swl || !word_is(sw, swl, "start")) {
                                xq_clause_partial_free(&wc);
                                xq_free(q);
                                return NULL;
                            }
                            s.p = sw + swl;
                            scan_ws(&s);
                            if (s.p < s.end && *s.p == '$') {
                                wc.win.s_var = parse_dollar_name(&s);
                                if (!wc.win.s_var) {
                                    xq_clause_partial_free(&wc);
                                    xq_free(q);
                                    return NULL;
                                }
                                scan_ws(&s);
                                const char* aw;
                                size_t awl = scan_word(&s, &aw);
                                if (awl && word_is(aw, awl, "at")) {
                                    s.p = aw + awl;
                                    wc.win.s_pos_var =
                                        parse_dollar_name(&s);
                                    if (!wc.win.s_pos_var) {
                                        xq_clause_partial_free(&wc);
                                        xq_free(q);
                                        return NULL;
                                    }
                                    scan_ws(&s);
                                }
                            }
                            {
                                const char* ww;
                                size_t wwl2 = scan_word(&s, &ww);
                                if (wwl2 && word_is(ww, wwl2, "when")) {
                                    s.p = ww + wwl2;
                                    Scan se = s;
                                    scan_expr_segment(&se, 0, 0);
                                    wc.win.s_when =
                                        parse_expr_span(s.p, se.p);
                                    if (!wc.win.s_when) {
                                        xq_clause_partial_free(&wc);
                                        xq_free(q);
                                        return NULL;
                                    }
                                    s = se;
                                }
                            }
                            /* optional end clause */
                            scan_ws(&s);
                            {
                                const char* ew;
                                size_t ewl = scan_word(&s, &ew);
                                if (ewl && word_is(ew, ewl, "end")) {
                                    s.p = ew + ewl;
                                    scan_ws(&s);
                                    if (s.p < s.end && *s.p == '$') {
                                        wc.win.e_var =
                                            parse_dollar_name(&s);
                                        if (!wc.win.e_var) {
                                            xq_clause_partial_free(&wc);
                                            xq_free(q);
                                            return NULL;
                                        }
                                        scan_ws(&s);
                                        const char* aw;
                                        size_t awl = scan_word(&s, &aw);
                                        if (awl &&
                                            word_is(aw, awl, "at")) {
                                            s.p = aw + awl;
                                            wc.win.e_pos_var =
                                                parse_dollar_name(&s);
                                            if (!wc.win.e_pos_var) {
                                                xq_clause_partial_free(
                                                    &wc);
                                                xq_free(q);
                                                return NULL;
                                            }
                                            scan_ws(&s);
                                        }
                                    }
                                    const char* ww;
                                    size_t wwl2 = scan_word(&s, &ww);
                                    if (wwl2 && word_is(ww, wwl2, "when")) {
                                        s.p = ww + wwl2;
                                        Scan ee = s;
                                        scan_expr_segment(&ee, 0, 0);
                                        wc.win.e_when =
                                            parse_expr_span(s.p, ee.p);
                                        if (!wc.win.e_when) {
                                            xq_clause_partial_free(&wc);
                                            xq_free(q);
                                            return NULL;
                                        }
                                        s = ee;
                                    }
                                }
                            }
                            XqClause* grown =
                                (XqClause*)realloc(
                                    q->clauses, (q->nclauses + 1) *
                                                    sizeof(XqClause));
                            if (!grown) {
                                xq_clause_partial_free(&wc);
                                xq_free(q);
                                return NULL;
                            }
                            q->clauses = grown;
                            q->clauses[q->nclauses++] = wc;
                            continue;
                        }
                    }
                    /* Binding list: one clause binds VAR (:=|in) ExprSingle
                     * ("," BINDING ...)*. XPath 4.0 adds the member / key /
                     * value binding modifiers (#2612 slice 17):
                     *   for member $m in E        (kind 3)
                     *   for key $k in E           (kind 4)
                     *   for value $v in E         (kind 5)
                     *   for key $k value $v in E  (kind 6)
                     * `allowing empty` stays a regular-for modifier only;
                     * `member`/`value` combined with further modifiers and
                     * `value $v key $k` are static errors. */
                    for (;;) {
                        int kind = is_for;   /* 0 let; 1 for; 3..6 member/key/value */
                        char* var = NULL;
                        char* var2 = NULL;
                        char* pos_var = NULL;
                        char* type1 = NULL;
                        char* type2 = NULL;
                        int pat_kind = 0;
                        char* pat_vars = NULL;
                        int allowing_empty = 0;
                        scan_ws(&s);
                        if (is_for) {
                            Scan bt = s;
                            const char* bw;
                            size_t bwl = scan_word(&bt, &bw);
                            if (bwl && word_is(bw, bwl, "member")) {
                                kind = 3;
                                s.p = bw + bwl;
                            } else if (bwl && word_is(bw, bwl, "value")) {
                                kind = 5;
                                s.p = bw + bwl;
                            } else if (bwl && word_is(bw, bwl, "key")) {
                                kind = 4;
                                s.p = bw + bwl;
                            }
                            var = parse_dollar_name(&s);
                            if (!var) {
                                xq_free(q);
                                return NULL;
                            }
                            scan_ws(&s);
                            xq_skip_as_type(&s, &type1);
                            if (kind == 4) {
                                /* key [value $v] */
                                Scan vt = s;
                                scan_ws(&vt);
                                const char* vw;
                                size_t vwl = scan_word(&vt, &vw);
                                if (vwl && word_is(vw, vwl, "value")) {
                                    s.p = vw + vwl;
                                    var2 = parse_dollar_name(&s);
                                    if (!var2) {
                                        free(var);
                                        free(type1);
                                        xq_free(q);
                                        return NULL;
                                    }
                                    scan_ws(&s);
                                    xq_skip_as_type(&s, &type2);
                                    kind = 6;
                                }
                            } else if (kind == 3 || kind == 5) {
                                /* member / value take no further modifier */
                                Scan vt = s;
                                scan_ws(&vt);
                                const char* vw;
                                size_t vwl = scan_word(&vt, &vw);
                                if (vwl && (word_is(vw, vwl, "key") ||
                                            word_is(vw, vwl, "value") ||
                                            word_is(vw, vwl, "member"))) {
                                    free(var);
                                    free(var2);
                                    free(type1);
                                    free(type2);
                                    xq_free(q);
                                    return NULL;
                                }
                            }
                            /* `allowing empty` — regular for only */
                            {
                                Scan at3 = s;
                                scan_ws(&at3);
                                const char* aw3;
                                size_t awl3 = scan_word(&at3, &aw3);
                                if (awl3 && word_is(aw3, awl3, "allowing")) {
                                    if (kind != 1) {
                                        free(var);
                                        free(var2);
                                        free(type1);
                                        free(type2);
                                        xq_free(q);
                                        return NULL;
                                    }
                                    at3.p = aw3 + awl3;
                                    Scan et3 = at3;
                                    scan_ws(&et3);
                                    const char* ew3;
                                    size_t ewl3 = scan_word(&et3, &ew3);
                                    if (!ewl3 || !word_is(ew3, ewl3, "empty")) {
                                        free(var);
                                        free(var2);
                                        free(type1);
                                        free(type2);
                                        xq_free(q);
                                        return NULL;
                                    }
                                    at3.p = ew3 + ewl3;
                                    s = at3;
                                    allowing_empty = 1;
                                }
                            }
                            /* positional: for $x at $i in ... */
                            {
                                Scan at = s;
                                scan_ws(&at);
                                const char* aw;
                                size_t awl = scan_word(&at, &aw);
                                if (awl && word_is(aw, awl, "at") &&
                                    aw + awl < s.end) {
                                    s.p = aw + awl;
                                    pos_var = parse_dollar_name(&s);
                                    if (!pos_var) {
                                        free(var);
                                        free(var2);
                                        free(type1);
                                        free(type2);
                                        xq_free(q);
                                        return NULL;
                                    }
                                    scan_ws(&s);
                                }
                            }
                            if ((var2 && strcmp(var, var2) == 0) ||
                                (pos_var &&
                                 (strcmp(pos_var, var) == 0 ||
                                  (var2 && strcmp(pos_var, var2) == 0)))) {
                                /* `for key $dupl value $dupl` /
                                 * `for key $dupl at $dupl`: duplicate
                                 * variable name in one binding is a
                                 * static error (#2612 slice 17). */
                                free(var);
                                free(var2);
                                free(pos_var);
                                free(type1);
                                free(type2);
                                xq_free(q);
                                return NULL;
                            }
                            {
                                Scan it = s;
                                scan_ws(&it);
                                const char* iw;
                                size_t iwl = scan_word(&it, &iw);
                                if (!iwl || !word_is(iw, iwl, "in")) {
                                    free(var);
                                    free(var2);
                                    free(pos_var);
                                    free(type1);
                                    free(type2);
                                    xq_free(q);
                                    return NULL;
                                }
                                s.p = iw + iwl;
                            }
                        } else {
                            /* XQuery 4.0 destructuring patterns:
                             * `let $($x, $y) := E`, `let $[$x] := E`,
                             * `let ${$x} := E` — each variable carries
                             * an optional `as SequenceType`; the whole
                             * pattern may carry a trailing `as
                             * SequenceType`. Plain lets also capture
                             * their `as SequenceType` (canonical). */
                            int pk = xq_try_parse_let_pattern(
                                &s, &pat_kind, &pat_vars);
                            if (pk < 0) {
                                free(pat_vars);
                                xq_free(q);
                                return NULL;
                            }
                            if (pk == 0) {
                                var = parse_dollar_name(&s);
                                if (!var) {
                                    xq_free(q);
                                    return NULL;
                                }
                                scan_ws(&s);
                            }
                            type1 = xq_parse_let_as_type(&s);
                            scan_ws(&s);
                            if (s.p + 1 >= s.end || s.p[0] != ':' ||
                                s.p[1] != '=') {
                                free(var);
                                free(type1);
                                free(pat_vars);
                                xq_free(q);
                                return NULL;
                            }
                            s.p += 2;
                        }
                        Scan e = s;
                        scan_expr_segment(&e, 1, 1);
                        XPathASTNode* expr = parse_expr_span(s.p, e.p);
                        if (!expr) {
                            free(var);
                            free(var2);
                            free(pos_var);
                            free(type1);
                            free(type2);
                            free(pat_vars);
                            xq_free(q);
                            return NULL;
                        }
                        XqClause* grown = (XqClause*)realloc(
                            q->clauses,
                            (q->nclauses + 1) * sizeof(XqClause));
                        if (!grown) {
                            free(var);
                            free(var2);
                            free(pos_var);
                            free(type1);
                            free(type2);
                            free(pat_vars);
                            ast_node_free(expr);
                            xq_free(q);
                            return NULL;
                        }
                        q->clauses = grown;
                        memset(&q->clauses[q->nclauses], 0,
                               sizeof(XqClause));
                        q->clauses[q->nclauses].is_for = kind;
                        q->clauses[q->nclauses].var = var;
                        q->clauses[q->nclauses].var2 = var2;
                        q->clauses[q->nclauses].pos_var = pos_var;
                        q->clauses[q->nclauses].type1 = type1;
                        q->clauses[q->nclauses].type2 = type2;
                        q->clauses[q->nclauses].pat_kind = pat_kind;
                        q->clauses[q->nclauses].pat_vars = pat_vars;
                        q->clauses[q->nclauses].allowing_empty =
                            allowing_empty;
                        q->clauses[q->nclauses].expr = expr;
                        q->nclauses++;
                        s = e;
                        scan_ws(&s);
                        if (s.p < s.end && *s.p == ',') {
                            s.p++;
                            scan_ws(&s);
                            continue;
                        }
                        break;
                    }
                } else if (word_is(kw, kwl, "count")) {
                    /* XQuery 3.0 CountClause `count $v` (#2612 slice
                     * 24): binds the 1-based position of the tuple in
                     * the stream produced by the clauses so far. A
                     * count after `order by` numbers the SORTED stream
                     * (kind 10, bound in the output phase). */
                    char* cvar = parse_dollar_name(&s);
                    if (!cvar) {
                        xq_free(q);
                        return NULL;
                    }
                    XqClause* grown = (XqClause*)realloc(
                        q->clauses,
                        (q->nclauses + 1) * sizeof(XqClause));
                    if (!grown) {
                        free(cvar);
                        xq_free(q);
                        return NULL;
                    }
                    q->clauses = grown;
                    memset(&q->clauses[q->nclauses], 0,
                           sizeof(XqClause));
                    q->clauses[q->nclauses].is_for =
                        q->nkeys ? 10 : 7;
                    q->clauses[q->nclauses].var = cvar;
                    q->nclauses++;
                } else if (word_is(kw, kwl, "trace")) {
                    /* XPath/XQuery 4.0 TraceClause `trace ExprSingle`
                     * (#2612 slice 24): the message is ONE ExprSingle
                     * — a top-level comma is a static error
                     * (TraceClause-005) — evaluated per tuple for its
                     * effect; the binding stream is unchanged. */
                    Scan e = s;
                    scan_expr_segment(&e, 1, 1);
                    XPathASTNode* t_ast = parse_expr_span(s.p, e.p);
                    if (!t_ast) {
                        xq_free(q);
                        return NULL;
                    }
                    XqClause* grown = (XqClause*)realloc(
                        q->clauses,
                        (q->nclauses + 1) * sizeof(XqClause));
                    if (!grown) {
                        ast_node_free(t_ast);
                        xq_free(q);
                        return NULL;
                    }
                    q->clauses = grown;
                    memset(&q->clauses[q->nclauses], 0,
                           sizeof(XqClause));
                    q->clauses[q->nclauses].is_for = 8;
                    q->clauses[q->nclauses].expr = t_ast;
                    q->nclauses++;
                    s = e;
                } else if (word_is(kw, kwl, "where")) {
                    Scan e = s;
                    scan_expr_segment(&e, 0, 0);
                    XPathASTNode* w_ast = parse_expr_span(s.p, e.p);
                    if (!w_ast) {
                        xq_free(q);
                        return NULL;
                    }
                    if (q->ngroup) {
                        /* WHERE after GROUP BY filters the GROUPED
                         * tuples (aggregates see the whole group) */
                        if (q->post_where_ast)
                            ast_node_free(w_ast);
                        else
                            q->post_where_ast = w_ast;
                    } else {
                        /* WHERE before GROUP BY filters IN POSITION
                         * (#2612 slice 24): tuples rejected here never
                         * reach later clauses (`count` numbering,
                         * `let`/`for` domains), and repeated where
                         * clauses AND together. */
                        XqClause* grown = (XqClause*)realloc(
                            q->clauses,
                            (q->nclauses + 1) * sizeof(XqClause));
                        if (!grown) {
                            ast_node_free(w_ast);
                            xq_free(q);
                            return NULL;
                        }
                        q->clauses = grown;
                        memset(&q->clauses[q->nclauses], 0,
                               sizeof(XqClause));
                        q->clauses[q->nclauses].is_for = 9;
                        q->clauses[q->nclauses].expr = w_ast;
                        q->nclauses++;
                    }
                    s = e;
                } else if (word_is(kw, kwl, "group")) {
                    scan_ws(&s);
                    const char* bw;
                    size_t bwl = scan_word(&s, &bw);
                    if (!bwl || !word_is(bw, bwl, "by")) {
                        xq_free(q);
                        return NULL;
                    }
                    s.p = bw + bwl;
                    /* GroupingSpec list: `$k := E` or bare `$k`
                     * (key = the variable's own value), comma
                     * separated (XQuery 3.0 §3.8.1). */
                    for (;;) {
                        scan_ws(&s);
                        const char* vstart = s.p;
                        char* gvar = parse_dollar_name(&s);
                        if (!gvar) {
                            xq_free(q);
                            return NULL;
                        }
                        const char* vend = s.p;
                        scan_ws(&s);
                        /* optional `as SequenceType` — accepted and
                         * ignored (the value model is dynamic) */
                        {
                            Scan at = s;
                            const char* aw;
                            size_t awl = scan_word(&at, &aw);
                            if (awl && word_is(aw, awl, "as")) {
                                at.p = aw + awl;
                                scan_ws(&at);
                                const char* tw2 = at.p;
                                while (at.p < at.end &&
                                       (isalnum((unsigned char)*at.p) ||
                                        *at.p == ':' || *at.p == '_' ||
                                        *at.p == '.' || *at.p == '-'))
                                    at.p++;
                                if (at.p > tw2) {
                                    scan_ws(&at);
                                    if (at.p < at.end &&
                                        (*at.p == '?' || *at.p == '*' ||
                                         *at.p == '+'))
                                        at.p++;
                                    s = at;
                                    scan_ws(&s);
                                }
                            }
                        }
                        XPathASTNode* gk;
                        if (s.p + 1 < s.end && s.p[0] == ':' &&
                            s.p[1] == '=') {
                            s.p += 2;
                            Scan e = s;
                            scan_expr_segment(&e, 0, 0);
                            gk = parse_expr_span(s.p, e.p);
                            if (!gk) {
                                free(gvar);
                                xq_free(q);
                                return NULL;
                            }
                            s = e;
                        } else {
                            gk = parse_expr_span(vstart, vend);
                            if (!gk) {
                                free(gvar);
                                xq_free(q);
                                return NULL;
                            }
                        }
                        char** gv = (char**)realloc(
                            q->group_vars,
                            (q->ngroup + 1) * sizeof(char*));
                        if (!gv) {
                            free(gvar);
                            ast_node_free(gk);
                            xq_free(q);
                            return NULL;
                        }
                        q->group_vars = gv;
                        XPathASTNode** gks = (XPathASTNode**)realloc(
                            q->group_keys,
                            (q->ngroup + 1) * sizeof(XPathASTNode*));
                        if (!gks) {
                            free(gvar);
                            ast_node_free(gk);
                            xq_free(q);
                            return NULL;
                        }
                        q->group_keys = gks;
                        q->group_vars[q->ngroup] = gvar;
                        q->group_keys[q->ngroup] = gk;
                        q->ngroup++;
                        scan_ws(&s);
                        /* optional CollationSpec: accepted and
                         * ignored (codepoint is the engine's
                         * ordering) */
                        {
                            Scan ct = s;
                            const char* cw;
                            size_t cwl = scan_word(&ct, &cw);
                            if (cwl && word_is(cw, cwl, "collation")) {
                                ct.p = cw + cwl;
                                scan_ws(&ct);
                                if (ct.p < ct.end &&
                                    (*ct.p == '"' || *ct.p == '\'')) {
                                    scan_string(&ct);
                                    s = ct;
                                    scan_ws(&s);
                                }
                            }
                        }
                        if (s.p < s.end && *s.p == ',') {
                            s.p++;
                            continue;
                        }
                        break;
                    }
                } else if (word_is(kw, kwl, "order")) {
                    scan_ws(&s);
                    const char* bw;
                    size_t bwl = scan_word(&s, &bw);
                    if (!bwl || !word_is(bw, bwl, "by")) {
                        xq_free(q);
                        return NULL;
                    }
                    s.p = bw + bwl;
                    size_t kclause =
                        q->nkeys ? q->keys[q->nkeys - 1].clause + 1 : 0;
                    for (;;) {
                        scan_ws(&s);
                        Scan e = s;
                        scan_expr_segment(&e, 1, 1);   /* stop at ',' */
                        XPathASTNode* key = parse_expr_span(s.p, e.p);
                        if (!key) {
                            xq_free(q);
                            return NULL;
                        }
                        int desc = 0;
                        int eleast = 0;
                        s = e;
                        scan_ws(&s);
                        const char* dw;
                        Scan dt = s;
                        size_t dwl = scan_word(&dt, &dw);
                        if (dwl && (word_is(dw, dwl, "descending"))) {
                            desc = 1;
                            s.p = dw + dwl;
                            scan_ws(&s);
                            dt = s;
                            dwl = scan_word(&dt, &dw);
                        } else if (dwl &&
                                   word_is(dw, dwl, "ascending")) {
                            s.p = dw + dwl;
                            scan_ws(&s);
                            dt = s;
                            dwl = scan_word(&dt, &dw);
                        }
                        /* `empty greatest|least` — the empty-sequence
                         * ordering mode; optional `collation "URI"`
                         * is accepted (codepoint ordering). */
                        if (dwl && word_is(dw, dwl, "empty")) {
                            Scan et = dt;
                            const char* ew;
                            size_t ewl = scan_word(&et, &ew);
                            if (ewl &&
                                (word_is(ew, ewl, "least") ||
                                 word_is(ew, ewl, "greatest"))) {
                                eleast = word_is(ew, ewl, "least");
                                s.p = ew + ewl;
                                scan_ws(&s);
                                dt = s;
                                dwl = scan_word(&dt, &dw);
                            }
                        }
                        if (dwl && word_is(dw, dwl, "collation")) {
                            Scan ct2 = dt;
                            const char* cw2;
                            size_t c2l = scan_word(&ct2, &cw2);
                            (void)c2l;
                            (void)cw2;
                            s.p = dw + dwl;
                            scan_ws(&s);
                            if (s.p < s.end &&
                                (*s.p == '"' || *s.p == '\'')) {
                                scan_string(&s);
                                scan_ws(&s);
                            }
                        }
                        XqOrderKey* grown = (XqOrderKey*)realloc(
                            q->keys, (q->nkeys + 1) * sizeof(XqOrderKey));
                        if (!grown) {
                            ast_node_free(key);
                            xq_free(q);
                            return NULL;
                        }
                        q->keys = grown;
                        q->keys[q->nkeys].key = key;
                        q->keys[q->nkeys].descending = desc;
                        q->keys[q->nkeys].empty_least = eleast;
                        q->keys[q->nkeys].clause = kclause;
                        q->nkeys++;
                        scan_ws(&s);
                        if (s.p < s.end && *s.p == ',') {
                            s.p++;
                            continue;
                        }
                        break;
                    }
                } else if (word_is(kw, kwl, "return")) {
                    if (xq_return_tail_has_comma(s.p, s.end)) {
                        xq_free(q);
                        return NULL;
                    }
                    q->return_ast = parse_expr_span(s.p, s.end);
                    if (!q->return_ast) {
                        xq_free(q);
                        return NULL;
                    }
                    return q;
                } else {
                    xq_free(q);
                    return NULL;
                }
            }
        }
    }

    /* Plain XPath expression body. */
    q->return_ast = parse_expr_span(s.p, s.end);
    if (!q->return_ast) {
        xq_free(q);
        return NULL;
    }
    return q;
}

static LeptrisXPathResult xq_eval_impl(
    LeptrisXQuery query, LeptrisDocument doc, LeptrisElement context_node,
    const char* const* param_names, const char* const* param_selects,
    size_t nparams, unsigned flags, char* out_error_code,
    size_t error_code_cap);

LEPTRIS_API LeptrisXPathResult leptris_xquery_eval(LeptrisXQuery query,
                                                   LeptrisDocument doc,
                                                   LeptrisElement context_node) {
    return xq_eval_impl(query, doc, context_node, NULL, NULL, 0, 0,
                        NULL, 0);
}

LEPTRIS_API LeptrisXPathResult leptris_xquery_eval_params(
    LeptrisXQuery query, LeptrisDocument doc, LeptrisElement context_node,
    const char* const* names, const char* const* selects, size_t count) {
    if (count && (!names || !selects)) return NULL;
    return xq_eval_impl(query, doc, context_node, names, selects, count,
                        0, NULL, 0);
}

LEPTRIS_API LeptrisXPathResult leptris_xquery_eval_params_ex(
    LeptrisXQuery query, LeptrisDocument doc, LeptrisElement context_node,
    const char* const* names, const char* const* selects, size_t count,
    unsigned flags) {
    if (count && (!names || !selects)) return NULL;
    return xq_eval_impl(query, doc, context_node, names, selects, count,
                        flags, NULL, 0);
}

LEPTRIS_API LeptrisXPathResult leptris_xquery_eval_params_ec(
    LeptrisXQuery query, LeptrisDocument doc, LeptrisElement context_node,
    const char* const* names, const char* const* selects, size_t count,
    unsigned flags, char* out_error_code, size_t error_code_cap) {
    if (count && (!names || !selects)) return NULL;
    return xq_eval_impl(query, doc, context_node, names, selects, count,
                        flags, out_error_code, error_code_cap);
}

LEPTRIS_API void leptris_xquery_free(LeptrisXQuery query) {
    xq_free((struct LeptrisXQueryInternal*)query);
}

/* ---- evaluation ---- */

/* local:function thunk: user_data = "\x03FN..." closure content. */
static struct leptris_xpath_result* xq_fn_thunk(XPathContext* ctx,
                                                XPathASTNode** args,
                                                size_t arg_count) {
    const char* cc = (const char*)ctx->current_fn_user_data;
    if (!cc) return NULL;
    char** argv = NULL;
    if (arg_count) {
        argv = (char**)calloc(arg_count, sizeof(char*));
        if (!argv) return NULL;
    }
    struct leptris_xpath_result* out = NULL;
    int ok = 1;
    for (size_t i = 0; i < arg_count; i++) {
        struct leptris_xpath_result* r = evaluate_expr(ctx, args[i]);
        char* v;
        if (r && r->type == XPATH_RESULT_BOOLEAN) {
            /* "\x03B" rides the argv so closure-param bindings keep
             * falsiness (fold-left boolean accumulators). */
            v = (char*)malloc(4);
            if (v) {
                v[0] = '\x03';
                v[1] = 'B';
                v[2] = r->value.boolean_value ? 't' : 'f';
                v[3] = 0;
            }
        } else if (r && r->type == XPATH_RESULT_NODESET) {
            /* Sequence arguments must bind one node per member —
             * a raw stringification collapses them (declared
             * local:fold-left recursion: tail($seq) went empty,
             * fold-left-101..104 summed to one item). Empty
             * sequences ride the explicit \x03E carrier. */
            if (!r->value.nodeset_value ||
                r->value.nodeset_value->count == 0) {
                v = (char*)malloc(3);
                if (v) {
                    v[0] = '\x03';
                    v[1] = 'E';
                    v[2] = 0;
                }
            } else {
                v = xpath_seq_carrier_of(r);
                if (!v) {
                    /* Single marked member: keep the RAW content —
                     * the mark survives into the binding (boolean
                     * accumulators through recursion, fold-*-104). */
                    if (r->value.nodeset_value->count == 1 &&
                        (int)XPATH_NODE_TYPE(
                            r->value.nodeset_value->nodes[0]) ==
                            (int)LEPTRIS_NODE_TEXT) {
                        const char* mc =
                            ((XPathTextNode*)
                                 r->value.nodeset_value->nodes[0])
                                ->content;
                        v = (mc && mc[0] == '\x03')
                                ? leptris_strdup(mc) : NULL;
                    }
                    /* carrier-by-pointer: a lone ELEMENT rides its
                     * pointer — the string-value fallback collapses
                     * every element to its text and node identity
                     * dies (fold-left-016's context arg;
                     * seq_carrier_of only covers count >= 2). */
                    if (!v &&
                        r->value.nodeset_value->count == 1 &&
                        (int)XPATH_NODE_TYPE(
                            r->value.nodeset_value->nodes[0]) ==
                            (int)LEPTRIS_NODE_TYPE_ELEMENT) {
                        char pc[24];
                        snprintf(pc, sizeof(pc), "\x03P%016llx",
                                 (unsigned long long)(uintptr_t)
                                     r->value.nodeset_value->nodes[0]);
                        v = leptris_strdup(pc);
                    }
                    if (!v) v = xpath_to_string(r);
                }
            }
        } else {
            v = r ? xpath_to_string(r) : NULL;
        }
        if (r) xpath_result_free(r);
        argv[i] = v ? v : strdup("");
        if (!argv[i]) ok = 0;
    }
    if (ok) {
        if (ctx->xquery_fn_depth >= LEPTRIS_XQ_FN_DEPTH_LIMIT) {
            snprintf(ctx->error_code, sizeof(ctx->error_code),
                     "XPDY0130");
            snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                     "Too many nested function calls (implementation "
                     "limit %d)", LEPTRIS_XQ_FN_DEPTH_LIMIT);
            ok = 0;
        } else {
            ctx->xquery_fn_depth++;
            out = xpath_call_function_item(ctx, cc, argv, arg_count);
            ctx->xquery_fn_depth--;
        }
    }
    for (size_t i = 0; i < arg_count; i++) free(argv[i]);
    free(argv);
    return out;
}

/* Bind a variable to an evaluated result (FOR/LET/prolog): nodeset
 * results deep-copy synthetic members; scalars ride one synthetic
 * member (numeric-marker discipline). */
static int xq_bind(XPathContext* ctx, const char* name,
                   struct leptris_xpath_result* v) {
    XPathNodeSet* one;
    if (v->type == XPATH_RESULT_NODESET && v->value.nodeset_value) {
        one = xpath_nodeset_deep_copy(v->value.nodeset_value);
    } else {
        one = xpath_nodeset_new();
        if (one) {
            one->owns_synthetic_text = 1;
            if (v->type == XPATH_RESULT_NUMBER) {
                char* s = xpath_to_string(v);
                size_t sl = s ? strlen(s) : 0;
                char* marked = (char*)malloc(sl + 3);
                if (marked) {
                    marked[0] = '\x03';
                    /* Preserve the typed-scalar label through the
                     * binding (same vocabulary as the sequence
                     * fold): fn:min/max over `let $x := (...)`
                     * classifies its items from these marks — a
                     * bare 'N' demotes xs:double-spelled-"2" to
                     * integer (fn-min/max-10). */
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
                    if (tn) xpath_nodeset_add(one, tn);
                }
                free(s);
            } else if (v->type == XPATH_RESULT_BOOLEAN) {
                /* "\x03B" keeps falsiness through the binding:
                 * `let $x := false() return if ($x)...` reads the
                 * item's EBV, not node existence (fold-left
                 * accumulators bind through this path). */
                const char* bm = v->value.boolean_value
                                     ? "\x03" "Bt" : "\x03" "Bf";
                XPathTextNode* tn = xpath_synth_text(bm, 3);
                if (tn) xpath_nodeset_add(one, tn);
            } else {
                /* Typed atomic strings (map:get returns the stored
                 * integer/boolean/QName/duration as a STRING result
                 * with atomic_type) keep their type mark through the
                 * binding: map{$val: …} keys and node-name()
                 * predicates see the atomic type (#2612 slice 30). */
                char mark = 0;
                if (v->type == XPATH_RESULT_STRING && v->atomic_type) {
                    if (strcmp(v->atomic_type, "xs:QName") == 0) mark = 'Z';
                    else if (strcmp(v->atomic_type, "xs:string") != 0 &&
                             strcmp(v->atomic_type, "xs:anyURI") != 0)
                        mark = xpath_atomic_mark_for_type(v->atomic_type);
                }
                char* carried = NULL;
                if (mark == 'Z' && v->decimal_lex) {
                    const char* lex = v->value.string_value
                                          ? v->value.string_value : "";
                    const char* canon = v->decimal_lex;
                    size_t ll = strlen(lex), cl = strlen(canon);
                    carried = (char*)malloc(ll + cl + 4);
                    if (carried) {
                        carried[0] = '\x03';
                        carried[1] = 'Z';
                        memcpy(carried + 2, lex, ll);
                        carried[2 + ll] = '\x1A';
                        memcpy(carried + 3 + ll, canon, cl + 1);
                    }
                } else if (mark) {
                    char* s = xpath_to_string(v);
                    size_t sl = s ? strlen(s) : 0;
                    carried = (char*)malloc(sl + 3);
                    if (carried) {
                        carried[0] = '\x03';
                        carried[1] = mark;
                        if (sl) memcpy(carried + 2, s, sl);
                        carried[2 + sl] = 0;
                    }
                    free(s);
                } else {
                    carried = xpath_to_string(v);
                }
                XPathTextNode* tn =
                    xpath_synth_text(carried ? carried : "",
                                     carried ? strlen(carried) : 0);
                free(carried);
                if (tn) xpath_nodeset_add(one, tn);
            }
        }
    }
    if (!one) return 0;
    XPathVariable* var = xpath_variable_set_add(
        (XPathVariableSet*)ctx->variable_set, name,
        XPATH_VAR_TYPE_NODE_SET);
    if (!var) {
        xpath_nodeset_free(one);
        return 0;
    }
    xpath_variable_set_nodeset(var, one);   /* var owns it */
    return 1;
}

/* Tuple snapshot: per var, a LIST of members (nodes or raw
 * synthetic contents) — group by rebinds vars to whole-group
 * sequences. */
typedef struct {
    char** names;
    char*** contents;  /* contents[i][j]; NULL member = node */
    void*** nodes;
    unsigned char** owns_node;  /* per member: tuple owns (disposable) */
    size_t* counts;
    size_t n;
    char** keys;       /* order-key strings */
    size_t nkeys;
} XqTuple;

/* Clone a varset-owned synthetic member so the TUPLE outlives the
 * variable binding it was captured from (attribute/namespace nodes
 * die at unbind — dangling keys were the QT3 group-by reds). */
static void* xq_clone_synth(void* nd) {
    int ty = XPATH_NODE_TYPE(nd);
    if (ty == LEPTRIS_NODE_ATTRIBUTE) {
        LeptrisAttributeNode* a = (LeptrisAttributeNode*)nd;
        LeptrisAttributeNode* c = LEPTRIS_ALLOC(LeptrisAttributeNode);
        if (!c) return NULL;
        memset(c, 0, sizeof(*c));
        c->node_type = LEPTRIS_NODE_ATTRIBUTE;
        c->name = a->name ? leptris_strdup(a->name) : NULL;
        c->value = a->value ? leptris_strdup(a->value) : NULL;
        c->namespace_uri = a->namespace_uri
                               ? leptris_strdup(a->namespace_uri) : NULL;
        c->owner = a->owner;
        return c;
    }
    if (ty == LEPTRIS_NODE_NAMESPACE) {
        LeptrisNamespaceNode* ns = (LeptrisNamespaceNode*)nd;
        LeptrisNamespaceNode* c = LEPTRIS_ALLOC(LeptrisNamespaceNode);
        if (!c) return NULL;
        memset(c, 0, sizeof(*c));
        c->node_type = LEPTRIS_NODE_NAMESPACE;
        c->prefix = ns->prefix ? leptris_strdup(ns->prefix) : NULL;
        c->uri = ns->uri ? leptris_strdup(ns->uri) : NULL;
        c->owner = ns->owner;
        return c;
    }
    return NULL;
}

/* Capture one nodeset member into tuple storage. Synthetic
 * attribute/namespace members are CLONED (tuple-owned); text goes
 * to contents; document nodes are shared. */
static void xq_capture_member(void* nd, char** content_out,
                              void** node_out,
                              unsigned char* owns_out) {
    *content_out = NULL;
    *node_out = NULL;
    *owns_out = 0;
    if (!nd) return;
    int ty = XPATH_NODE_TYPE(nd);
    if (ty == LEPTRIS_NODE_ATTRIBUTE || ty == LEPTRIS_NODE_NAMESPACE) {
        void* c = xq_clone_synth(nd);
        if (c) {
            *node_out = c;
            *owns_out = 1;
            return;
        }
        /* OOM fallback: keep the string value at least */
        char* s = get_node_text(nd);
        *content_out = s ? s : strdup("");
        return;
    }
    if (ty == LEPTRIS_NODE_TEXT) {
        const char* c = ((XPathTextNode*)nd)->content;
        *content_out = strdup(c ? c : "");
        return;
    }
    *node_out = nd;
}

static void xq_tuple_free(XqTuple* t) {
    for (size_t i = 0; i < t->n; i++) {
        free(t->names[i]);
        for (size_t j = 0; j < t->counts[i]; j++) {
            if (t->contents[i]) free(t->contents[i][j]);
            if (t->owns_node && t->owns_node[i] && t->nodes[i] &&
                t->owns_node[i][j])
                xpath_nodeset_dispose_node(t->nodes[i][j]);
        }
        free(t->contents[i]);
        free(t->nodes[i]);
        if (t->owns_node) free(t->owns_node[i]);
    }
    free(t->names);
    free(t->contents);
    free(t->nodes);
    free(t->owns_node);
    free(t->counts);
    for (size_t i = 0; i < t->nkeys; i++) free(t->keys[i]);
    free(t->keys);
}

/* Number of variables in a destructuring pattern spec
 * ('\x01'-joined "name\x02type"). */
static size_t xq_pat_var_count(const char* pv) {
    size_t n = 0;
    if (!pv) return 0;
    for (const char* p = pv; *p;) {
        n++;
        const char* e = strchr(p, '\x01');
        if (!e) break;
        p = e + 1;
    }
    return n;
}

/* Duplicate the i-th pattern variable name. */
static char* xq_pat_var_name(const char* pv, size_t i) {
    for (const char* p = pv; p && *p;) {
        const char* e = strchr(p, '\x01');
        const char* end = e ? e : p + strlen(p);
        if (i == 0) {
            const char* sep =
                (const char*)memchr(p, '\x02', (size_t)(end - p));
            return span_dup(p, sep ? sep : end);
        }
        i--;
        p = e ? e + 1 : NULL;
    }
    return NULL;
}

static void xq_unbind_all(XPathContext* ctx, XqClause* clauses,
                          size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (clauses[i].is_for == 2) {
            XqWindow* w = &clauses[i].win;
            if (w->win_var)
                xpath_variable_set_remove(
                    (XPathVariableSet*)ctx->variable_set,
                    w->win_var);
            if (w->s_var)
                xpath_variable_set_remove(
                    (XPathVariableSet*)ctx->variable_set, w->s_var);
            if (w->s_pos_var)
                xpath_variable_set_remove(
                    (XPathVariableSet*)ctx->variable_set,
                    w->s_pos_var);
            if (w->e_var)
                xpath_variable_set_remove(
                    (XPathVariableSet*)ctx->variable_set, w->e_var);
            if (w->e_pos_var)
                xpath_variable_set_remove(
                    (XPathVariableSet*)ctx->variable_set,
                    w->e_pos_var);
            continue;
        }
        if (clauses[i].pat_kind) {
            size_t np = xq_pat_var_count(clauses[i].pat_vars);
            for (size_t k = 0; k < np; k++) {
                char* pn = xq_pat_var_name(clauses[i].pat_vars, k);
                if (!pn) continue;
                xpath_variable_set_remove(
                    (XPathVariableSet*)ctx->variable_set, pn);
                free(pn);
            }
            continue;
        }
        xpath_variable_set_remove((XPathVariableSet*)ctx->variable_set,
                                  clauses[i].var);
        if (clauses[i].var2)
            xpath_variable_set_remove(
                (XPathVariableSet*)ctx->variable_set, clauses[i].var2);
        if (clauses[i].pos_var)
            xpath_variable_set_remove(
                (XPathVariableSet*)ctx->variable_set,
                clauses[i].pos_var);
    }
}

/* Snapshot the current clause bindings. */
static int xq_snapshot(XPathContext* ctx, XqClause* clauses, size_t n,
                       XqTuple* t) {
    /* var + optional pos var per clause; windows carry up to 5;
     * destructuring patterns carry one per pattern variable. */
    size_t max_entries = 1;
    for (size_t i = 0; i < n; i++) {
        if (clauses[i].is_for == 2)
            max_entries += 5;
        else if (clauses[i].pat_kind)
            max_entries += xq_pat_var_count(clauses[i].pat_vars) + 1;
        else
            max_entries += 3;
    }
    t->names = (char**)calloc(max_entries, sizeof(char*));
    t->contents = (char***)calloc(max_entries, sizeof(char**));
    t->nodes = (void***)calloc(max_entries, sizeof(void**));
    t->owns_node =
        (unsigned char**)calloc(max_entries, sizeof(unsigned char*));
    t->counts = (size_t*)calloc(max_entries, sizeof(size_t));
    t->n = 0;
    t->keys = NULL;
    t->nkeys = 0;
    if (!t->names || !t->contents || !t->nodes || !t->owns_node ||
        !t->counts)
        return 0;
    for (size_t i = 0; i < n; i++) {
        if (clauses[i].pat_kind) {
            size_t np = xq_pat_var_count(clauses[i].pat_vars);
            for (size_t k = 0; k < np; k++) {
                char* pn = xq_pat_var_name(clauses[i].pat_vars, k);
                if (!pn) continue;
                int dup = 0;
                for (size_t q = 0; q < t->n; q++)
                    if (t->names[q] &&
                        strcmp(t->names[q], pn) == 0) {
                        dup = 1;
                        break;
                    }
                if (dup || t->n + 1 >= max_entries) {
                    free(pn);
                    continue;
                }
                XPathVariable* var = xpath_variable_set_get(
                    (XPathVariableSet*)ctx->variable_set, pn);
                XPathNodeSet* ns =
                    (var && var->value.type == XPATH_VAR_TYPE_NODE_SET)
                        ? var->value.v.nodeset_value
                        : NULL;
                size_t cnt = ns ? ns->count : 0;
                t->names[t->n] = pn;
                t->contents[t->n] =
                    (char**)calloc(cnt ? cnt : 1, sizeof(char*));
                t->nodes[t->n] =
                    (void**)calloc(cnt ? cnt : 1, sizeof(void*));
                t->owns_node[t->n] =
                    (unsigned char*)calloc(cnt ? cnt : 1, 1);
                t->counts[t->n] = cnt;
                if (!t->contents[t->n] || !t->nodes[t->n] ||
                    !t->owns_node[t->n])
                    return 0;
                for (size_t m = 0; m < cnt; m++)
                    xq_capture_member(ns->nodes[m],
                                      &t->contents[t->n][m],
                                      &t->nodes[t->n][m],
                                      &t->owns_node[t->n][m]);
                t->n++;
            }
            continue;
        }
        if (clauses[i].is_for == 2) {
            /* window: $w is the whole member list; the boundary
             * vars are single members. */
            XqWindow* w = &clauses[i].win;
            const char* singles[4];
            singles[0] = w->s_var;
            singles[1] = w->s_pos_var;
            singles[2] = w->e_var;
            singles[3] = w->e_pos_var;
            if (w->win_var) {
                XPathVariable* var = xpath_variable_set_get(
                    (XPathVariableSet*)ctx->variable_set, w->win_var);
                if (var && var->value.v.nodeset_value) {
                    XPathNodeSet* ns = var->value.v.nodeset_value;
                    t->names[t->n] = strdup(w->win_var);
                    t->contents[t->n] = (char**)calloc(
                        ns->count ? ns->count : 1, sizeof(char*));
                    t->nodes[t->n] = (void**)calloc(
                        ns->count ? ns->count : 1, sizeof(void*));
                    t->owns_node[t->n] = (unsigned char*)calloc(
                        ns->count ? ns->count : 1, 1);
                    t->counts[t->n] = ns->count;
                    if (!t->contents[t->n] || !t->nodes[t->n] ||
                        !t->owns_node[t->n])
                        return 0;
                    for (size_t m = 0; m < ns->count; m++)
                        xq_capture_member(
                            ns->nodes[m], &t->contents[t->n][m],
                            &t->nodes[t->n][m], &t->owns_node[t->n][m]);
                    t->n++;
                }
            }
            for (int k = 0; k < 4; k++) {
                if (!singles[k]) continue;
                XPathVariable* var = xpath_variable_set_get(
                    (XPathVariableSet*)ctx->variable_set, singles[k]);
                if (!var) continue;
                XPathNodeSet* ns = var->value.v.nodeset_value;
                void* node = (ns && ns->count) ? ns->nodes[0] : NULL;
                t->names[t->n] = strdup(singles[k]);
                t->contents[t->n] = (char**)calloc(1, sizeof(char*));
                t->nodes[t->n] = (void**)calloc(1, sizeof(void*));
                t->owns_node[t->n] = (unsigned char*)calloc(1, 1);
                t->counts[t->n] = 1;
                if (!t->contents[t->n] || !t->nodes[t->n] ||
                    !t->owns_node[t->n])
                    return 0;
                xq_capture_member(node, &t->contents[t->n][0],
                                  &t->nodes[t->n][0],
                                  &t->owns_node[t->n][0]);
                t->n++;
            }
            continue;
        }
        const char* names[3];
        names[0] = clauses[i].var;
        names[1] = clauses[i].var2;
        names[2] = clauses[i].pos_var;
        for (int k = 0; k < 3; k++) {
            if (!names[k]) continue;
            if (t->n >= 6 * n) break;
            XPathVariable* var = xpath_variable_set_get(
                (XPathVariableSet*)ctx->variable_set, names[k]);
            if (!var) continue;
            XPathNodeSet* ns = var->value.v.nodeset_value;
            int full_capture =
                (clauses[i].is_for == 0 && k == 0) ||
                (clauses[i].is_for == 3 && k == 0) ||
                (clauses[i].is_for == 5 && k == 0) ||
                (clauses[i].is_for == 6 && k == 1);
            if (full_capture && ns && ns->count) {
                /* LET / member / value bindings: the binding is the
                 * whole sequence, not the first member (group
                 * semantics reuse this list form). */
                size_t cnt = ns->count;
                t->names[t->n] = strdup(names[k]);
                t->contents[t->n] = (char**)calloc(cnt, sizeof(char*));
                t->nodes[t->n] = (void**)calloc(cnt, sizeof(void*));
                t->owns_node[t->n] = (unsigned char*)calloc(cnt, 1);
                t->counts[t->n] = cnt;
                if (!t->contents[t->n] || !t->nodes[t->n] ||
                    !t->owns_node[t->n])
                    return 0;
                for (size_t m = 0; m < cnt; m++)
                    xq_capture_member(ns->nodes[m],
                                      &t->contents[t->n][m],
                                      &t->nodes[t->n][m],
                                      &t->owns_node[t->n][m]);
                t->n++;
                continue;
            }
            void* node = (ns && ns->count) ? ns->nodes[0] : NULL;
            t->names[t->n] = strdup(names[k]);
            t->contents[t->n] = (char**)calloc(1, sizeof(char*));
            t->nodes[t->n] = (void**)calloc(1, sizeof(void*));
            t->owns_node[t->n] = (unsigned char*)calloc(1, 1);
            t->counts[t->n] = 1;
            if (!t->contents[t->n] || !t->nodes[t->n] ||
                !t->owns_node[t->n])
                return 0;
            xq_capture_member(node, &t->contents[t->n][0],
                              &t->nodes[t->n][0], &t->owns_node[t->n][0]);
            t->n++;
        }
    }
    return 1;
}

/* Rebind a snapshot into the context (member lists join as one
 * nodeset — group sequences included). */
static int xq_rebind(XPathContext* ctx, const XqTuple* t) {
    for (size_t i = 0; i < t->n; i++) {
        XPathNodeSet* one = xpath_nodeset_new();
        if (!one) return 0;
        int made_synth = 0;
        for (size_t j = 0; j < t->counts[i]; j++) {
            if (t->nodes[i][j]) {
                void* nd = t->nodes[i][j];
                int ty = XPATH_NODE_TYPE(nd);
                /* Attribute/namespace members are CLONED into the
                 * varset so the binding is freed independently of
                 * the tuple — sharing left a UAF when group-by
                 * freed the source tuples while the last rebind's
                 * vars still held the pointers (ASAN on
                 * OrderByClause). Document elements stay shared. */
                if (ty == LEPTRIS_NODE_ATTRIBUTE ||
                    ty == LEPTRIS_NODE_NAMESPACE) {
                    void* c = xq_clone_synth(nd);
                    if (!c) {
                        xpath_nodeset_free(one);
                        return 0;
                    }
                    xpath_nodeset_add(one, c);
                    if (ty == LEPTRIS_NODE_ATTRIBUTE)
                        one->owns_attributes = 1;
                    else
                        one->owns_namespaces = 1;
                } else {
                    xpath_nodeset_add(one, nd);
                }
            } else if (t->contents[i][j]) {
                XPathTextNode* tn = xpath_synth_text(
                    t->contents[i][j], strlen(t->contents[i][j]));
                if (tn) {
                    xpath_nodeset_add(one, tn);
                    made_synth = 1;
                }
            }
        }
        /* Ownership is per-member: a tuple whose members are all real
         * DOM nodes must NOT carry the synthetic-text flag — fn:root
         * (and other consumers) read owns_synthetic_text as "this set
         * is only engine-made carrier nodes" and rejected `root($x)`
         * after a FLWOR rebind (trans-closure-003/004). */
        one->owns_synthetic_text = made_synth;
        XPathVariable* var = xpath_variable_set_add(
            (XPathVariableSet*)ctx->variable_set, t->names[i],
            XPATH_VAR_TYPE_NODE_SET);
        if (!var) {
            xpath_nodeset_free(one);
            return 0;
        }
        xpath_variable_set_nodeset(var, one);
    }
    return 1;
}

static void xq_window_bind(XPathContext* ctx, XqWindow* w,
                           XPathNodeSet* ns, size_t start,
                           size_t n) {
    (void)n;
    if (w->s_var) {
        XPathNodeSet* one = xpath_nodeset_new();
        if (one) {
            xpath_nodeset_add(one, ns->nodes[start]);
            XPathVariable* var = xpath_variable_set_add(
                (XPathVariableSet*)ctx->variable_set, w->s_var,
                XPATH_VAR_TYPE_NODE_SET);
            if (var) xpath_variable_set_nodeset(var, one);
            else xpath_nodeset_free(one);
        }
    }
    if (w->s_pos_var) {
        char nb[24];
        int nl = snprintf(nb, sizeof(nb), "\x03N%zu", start + 1);
        XPathNodeSet* pone = xpath_nodeset_new();
        if (pone) {
            pone->owns_synthetic_text = 1;
            XPathTextNode* ptn = xpath_synth_text(nb, (size_t)nl);
            if (ptn) xpath_nodeset_add(pone, ptn);
            XPathVariable* var = xpath_variable_set_add(
                (XPathVariableSet*)ctx->variable_set,
                w->s_pos_var, XPATH_VAR_TYPE_NODE_SET);
            if (var) xpath_variable_set_nodeset(var, pone);
            else xpath_nodeset_free(pone);
        }
    }
}

static void xq_window_unbind(XPathContext* ctx, XqWindow* w) {
    if (w->s_var)
        xpath_variable_set_remove(
            (XPathVariableSet*)ctx->variable_set, w->s_var);
    if (w->s_pos_var)
        xpath_variable_set_remove(
            (XPathVariableSet*)ctx->variable_set, w->s_pos_var);
    if (w->e_var)
        xpath_variable_set_remove(
            (XPathVariableSet*)ctx->variable_set, w->e_var);
    if (w->e_pos_var)
        xpath_variable_set_remove(
            (XPathVariableSet*)ctx->variable_set, w->e_pos_var);
}

static int key_cmp(const char* a, const char* b) {
    char *ea = NULL, *eb = NULL;
    double va = strtod(a, &ea);
    double vb = strtod(b, &eb);
    int na = ea && *ea == '\0' && ea != a;
    int nb = eb && *eb == '\0' && eb != b;
    if (na && nb) {
        /* XQuery order by (Saxon/QT3): NaN sorts as the LEAST
         * numeric value — first ascending, last descending; INF
         * sorts above every finite value. */
        int ana = (va != va);
        int bnb = (vb != vb);
        if (ana || bnb) {
            if (ana && bnb) return 0;
            return ana ? -1 : 1;
        }
        return (va < vb) ? -1 : (va > vb) ? 1 : 0;
    }
    /* time-shaped keys order by the timezone-normalized instant
     * (cbcl-distinct-values-007) */
    double ta, tb;
    if (leptris_time_norm_seconds(a, NULL, &ta) &&
        leptris_time_norm_seconds(b, NULL, &tb))
        return (ta < tb) ? -1 : (ta > tb) ? 1 : 0;
    return strcmp(a, b);
}

/* Bind a freshly created NODESET result to `name` (ownership of the
 * nodeset moves to the variable; the result shell is freed). #2612
 * slice 17: shared by the for member / key / value bindings. */
static int xq_bind_owned_ns(XPathContext* ctx, const char* name,
                            struct leptris_xpath_result* r) {
    if (!r || !name) {
        if (r) xpath_result_free(r);
        return 0;
    }
    XPathNodeSet* ns = (r->type == XPATH_RESULT_NODESET)
        ? r->value.nodeset_value : NULL;
    if (!ns) {
        xpath_result_free(r);
        return 0;
    }
    r->value.nodeset_value = NULL;
    xpath_result_free(r);
    XPathVariable* var = xpath_variable_set_add(
        (XPathVariableSet*)ctx->variable_set, name,
        XPATH_VAR_TYPE_NODE_SET);
    if (!var) {
        xpath_nodeset_free(ns);
        return 0;
    }
    xpath_variable_set_nodeset(var, ns);
    return 1;
}

/* Bind `name` to the 1-based position as a numeric-marked item. */
static int xq_bind_pos_var(XPathContext* ctx, const char* name, size_t pos) {
    char nb[32];
    int nl = snprintf(nb, sizeof(nb), "\x03N%zu", pos);
    XPathNodeSet* pone = xpath_nodeset_new();
    if (!pone) return 0;
    pone->owns_synthetic_text = 1;
    XPathTextNode* tn = xpath_synth_text(nb, (size_t)nl);
    if (!tn) {
        xpath_nodeset_free(pone);
        return 0;
    }
    xpath_nodeset_add(pone, tn);
    XPathVariable* pvar = xpath_variable_set_add(
        (XPathVariableSet*)ctx->variable_set, name,
        XPATH_VAR_TYPE_NODE_SET);
    if (!pvar) {
        xpath_nodeset_free(pone);
        return 0;
    }
    xpath_variable_set_nodeset(pvar, pone);
    return 1;
}

/* An empty sequence domain (nodeset count 0, or the "\x03E" empty
 * marker) — used by `for $x allowing empty in ()`. */
static int xq_result_is_empty(struct leptris_xpath_result* r) {
    if (!r) return 1;
    if (r->type != XPATH_RESULT_NODESET) return 0;
    XPathNodeSet* ns = r->value.nodeset_value;
    if (!ns || ns->count == 0) return 1;
    if (ns->count == 1 && ns->nodes[0] &&
        (int)XPATH_NODE_TYPE(ns->nodes[0]) == (int)LEPTRIS_NODE_TEXT) {
        const char* c = ((XPathTextNode*)ns->nodes[0])->content;
        if (c && c[0] == '\x03' && c[1] == 'E' && c[2] == 0) return 1;
    }
    return 0;
}

/* Minimal FLWOR `as` type enforcement (#2612 slice 20): the value
 * model is dynamic, so only the node-kind tests are decided on the
 * carrier — node() / element() / text() / comment() /
 * processing-instruction() / document-node() reject an ATOMIC binding
 * (kind-8 synthetic text: string/number/boolean, or an array/map
 * carrier) with XPTY0004 (for-map-key-019 / for-map-value-019). An
 * empty binding satisfies every test (optionality not enforced) and
 * every other annotation stays advisory (array members keep an
 * untyped lexical). */
static int xq_binding_matches_as_type(XPathContext* ctx, const char* type,
                                      XPathNodeSet* ns) {
    if (!type || !type[0]) return 1;
    size_t tl = strlen(type);
    if (tl && (type[tl - 1] == '?' || type[tl - 1] == '*' ||
               type[tl - 1] == '+'))
        tl--;
    int want = 0;
    if (tl == 6 && strncmp(type, "node()", 6) == 0) want = 1;
    else if (tl >= 8 && strncmp(type, "element(", 8) == 0) want = 2;
    else if (tl == 6 && strncmp(type, "text()", 6) == 0) want = 3;
    else if (tl == 9 && strncmp(type, "comment()", 9) == 0) want = 4;
    else if (tl >= 22 && strncmp(type, "processing-instruction", 22) == 0)
        want = 5;
    else if (tl >= 13 && strncmp(type, "document-node", 13) == 0) want = 6;
    else return 1;
    if (!ns || ns->count == 0) return 1;
    for (size_t i = 0; i < ns->count; i++) {
        void* nd = ns->nodes[i];
        if (!nd) continue;
        int ty = (int)XPATH_NODE_TYPE(nd);
        if (ty == (int)LEPTRIS_NODE_TEXT) {
            const char* c = ((XPathTextNode*)nd)->content;
            void* cn = c ? xpath_carrier_node_of(c) : NULL;
            if (!cn) {
                snprintf(ctx->error_code, sizeof(ctx->error_code),
                         "XPTY0004");
                snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                         "for binding does not match declared type");
                return 0;
            }
            ty = (int)XPATH_NODE_TYPE(cn);
        }
        int ok = 1;
        if (want == 2) ok = (ty == (int)LEPTRIS_NODE_ELEMENT);
        else if (want == 3)
            ok = (ty == (int)LEPTRIS_NODE_TYPE_TEXT ||
                  ty == (int)LEPTRIS_NODE_TYPE_CDATA);
        else if (want == 4) ok = (ty == (int)LEPTRIS_NODE_TYPE_COMMENT);
        else if (want == 5) ok = (ty == (int)LEPTRIS_NODE_TYPE_PI);
        else if (want == 6) ok = (ty == (int)LEPTRIS_NODE_TYPE_DOCUMENT);
        if (!ok) {
            snprintf(ctx->error_code, sizeof(ctx->error_code),
                     "XPTY0004");
            snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                     "for binding does not match declared type");
            return 0;
        }
    }
    return 1;
}

static int xq_check_bound_type(XPathContext* ctx, const char* type,
                               const char* var) {
    if (!type || !type[0]) return 1;
    XPathVariable* v = xpath_variable_set_get(
        (XPathVariableSet*)ctx->variable_set, var);
    if (!v || v->value.type != XPATH_VAR_TYPE_NODE_SET) return 1;
    return xq_binding_matches_as_type(ctx, type,
                                      v->value.v.nodeset_value);
}

/* Enumerate tuples (phase 1): recursive clause walker. `counters`
 * carries one running tuple ordinal per CountClause (#2612 slice 24,
 * indexed by clause) — shared across the whole FLWOR execution so
 * nested loops number continuously, and fresh per evaluation. */
static int xq_enumerate(struct LeptrisXQueryInternal* q, XPathContext* ctx,
                        size_t idx, XqTuple** out, size_t* out_n,
                        size_t* out_cap, size_t* counters) {
    if (idx == q->nclauses) {
        /* Legacy leaf filter: where clauses before GROUP BY are now
         * in-position clause kind 9; q->where_ast stays NULL. */
        if (q->where_ast) {
            struct leptris_xpath_result* w =
                evaluate_expr(ctx, q->where_ast);
            int truth = w ? xpath_to_boolean(w) : 0;
            if (w) xpath_result_free(w);
            if (!truth) return 1;   /* filtered out, not an error */
        }
        if (*out_n == *out_cap) {
            *out_cap = *out_cap ? *out_cap * 2 : 8;
            *out = (XqTuple*)realloc(*out, *out_cap * sizeof(XqTuple));
            if (!*out) return 0;
        }
        XqTuple* t = &(*out)[(*out_n)++];
        memset(t, 0, sizeof(*t));
        if (!xq_snapshot(ctx, q->clauses, q->nclauses, t)) return 0;
        /* Order keys are evaluated at the EVAL phase — after
         * group by, they see the grouped bindings (Saxon). */
        return 1;
    }

    XqClause* c = &q->clauses[idx];
    if (c->is_for == 7) {
        /* count $v (#2612 slice 24): 1-based position in the tuple
         * stream reaching this clause. */
        size_t pos = ++counters[idx];
        if (!xq_bind_pos_var(ctx, c->var, pos)) return 0;
        int r = xq_enumerate(q, ctx, idx + 1, out, out_n, out_cap,
                             counters);
        xpath_variable_set_remove((XPathVariableSet*)ctx->variable_set,
                                  c->var);
        return r;
    }
    if (c->is_for == 8) {
        /* trace ExprSingle (#2612 slice 24): evaluate the message per
         * tuple for its effect; the tuple stream is unchanged. */
        struct leptris_xpath_result* msg = evaluate_expr(ctx, c->expr);
        if (!msg) return 0;
        xpath_result_free(msg);
        return xq_enumerate(q, ctx, idx + 1, out, out_n, out_cap,
                            counters);
    }
    if (c->is_for == 9) {
        /* where — in-position filter (#2612 slice 24): rejected
         * tuples never reach later clauses. */
        struct leptris_xpath_result* w = evaluate_expr(ctx, c->expr);
        int truth = w ? xpath_to_boolean(w) : 0;
        if (w) xpath_result_free(w);
        if (!truth) return 1;   /* filtered out, not an error */
        return xq_enumerate(q, ctx, idx + 1, out, out_n, out_cap,
                            counters);
    }
    if (c->is_for == 10) {
        /* count after order by: numbered in the output phase on the
         * sorted stream — pass through during enumeration. */
        return xq_enumerate(q, ctx, idx + 1, out, out_n, out_cap,
                            counters);
    }
    if (c->is_for == 2) {
        /* Window clause (TODO 12): enumerate windows, each binding
         * $w to the member list and the boundary vars. */
        XqWindow* w = &c->win;
        struct leptris_xpath_result* domain =
            evaluate_expr(ctx, w->domain);
        if (!domain) return 0;
        int ok = 1;
        if (domain->type != XPATH_RESULT_NODESET ||
            !domain->value.nodeset_value) {
            xpath_result_free(domain);
            return 1;   /* empty/atomic domain: no windows */
        }
        XPathNodeSet* ns = domain->value.nodeset_value;
        size_t n = ns->count;
        size_t start = 0;
        while (start < n && ok) {
            /* start condition */
            int starts = 1;
            if (w->s_when) {
                xq_window_unbind(ctx, w);
                xq_window_bind(ctx, w, ns, start, n);
                struct leptris_xpath_result* r =
                    evaluate_expr(ctx, w->s_when);
                starts = r ? xpath_to_boolean(r) : 0;
                if (r) xpath_result_free(r);
            }
            if (!starts) {
                start++;
                continue;
            }
            /* end: first position >= start whose condition holds
             * (default: the last item). */
            size_t end = n - 1;
            if (w->e_when) {
                end = 0;
                for (size_t p = start + 1; p < n; p++) {
                    xq_window_unbind(ctx, w);
                    xq_window_bind(ctx, w, ns, start, n);
                    /* candidate end at p */
                    if (w->e_var) {
                        XPathNodeSet* one = xpath_nodeset_new();
                        if (one) {
                            xpath_nodeset_add(one, ns->nodes[p]);
                            XPathVariable* var = xpath_variable_set_add(
                                (XPathVariableSet*)ctx->variable_set,
                                w->e_var, XPATH_VAR_TYPE_NODE_SET);
                            if (var)
                                xpath_variable_set_nodeset(var, one);
                            else
                                xpath_nodeset_free(one);
                        }
                    }
                    if (w->e_pos_var) {
                        char nb[24];
                        int nl2 = snprintf(nb, sizeof(nb),
                                           "\x03N%zu", p + 1);
                        XPathNodeSet* pone = xpath_nodeset_new();
                        if (pone) {
                            pone->owns_synthetic_text = 1;
                            XPathTextNode* ptn =
                                xpath_synth_text(nb, (size_t)nl2);
                            if (ptn) xpath_nodeset_add(pone, ptn);
                            XPathVariable* var =
                                xpath_variable_set_add(
                                    (XPathVariableSet*)
                                        ctx->variable_set,
                                    w->e_pos_var,
                                    XPATH_VAR_TYPE_NODE_SET);
                            if (var)
                                xpath_variable_set_nodeset(var, pone);
                            else
                                xpath_nodeset_free(pone);
                        }
                    }
                    struct leptris_xpath_result* r =
                        evaluate_expr(ctx, w->e_when);
                    int ends = r ? xpath_to_boolean(r) : 0;
                    if (r) xpath_result_free(r);
                    if (ends) {
                        end = p;
                        break;
                    }
                }
                if (end == 0 && start + 1 <= n - 1 && n > 0) {
                    /* no end matched: window runs to the end */
                    end = n - 1;
                } else if (end == 0) {
                    end = n - 1;
                }
            }
            /* bind the window vars and recurse */
            xq_window_unbind(ctx, w);
            {
                /* $w = member list */
                XPathNodeSet* all = xpath_nodeset_new();
                if (!all) { ok = 0; break; }
                for (size_t k = start; k <= end; k++)
                    xpath_nodeset_add(all, ns->nodes[k]);
                /* members are BORROWED from the domain nodeset —
                 * claiming ownership would free them on unbind
                 * while the domain still uses them. */
                all->owns_synthetic_text = 0;
                XPathVariable* var = xpath_variable_set_add(
                    (XPathVariableSet*)ctx->variable_set,
                    w->win_var, XPATH_VAR_TYPE_NODE_SET);
                if (var) xpath_variable_set_nodeset(var, all);
                else { xpath_nodeset_free(all); ok = 0; break; }
            }
            xq_window_bind(ctx, w, ns, start, n);
            if (w->e_var || w->e_pos_var) {
                if (w->e_var) {
                    XPathNodeSet* one = xpath_nodeset_new();
                    if (one) {
                        xpath_nodeset_add(one, ns->nodes[end]);
                        XPathVariable* var = xpath_variable_set_add(
                            (XPathVariableSet*)ctx->variable_set,
                            w->e_var, XPATH_VAR_TYPE_NODE_SET);
                        if (var)
                            xpath_variable_set_nodeset(var, one);
                        else xpath_nodeset_free(one);
                    }
                }
                if (w->e_pos_var) {
                    char nb[24];
                    int nl3 = snprintf(nb, sizeof(nb),
                                       "\x03N%zu", end + 1);
                    XPathNodeSet* pone = xpath_nodeset_new();
                    if (pone) {
                        pone->owns_synthetic_text = 1;
                        XPathTextNode* ptn =
                            xpath_synth_text(nb, (size_t)nl3);
                        if (ptn) xpath_nodeset_add(pone, ptn);
                        XPathVariable* var = xpath_variable_set_add(
                            (XPathVariableSet*)ctx->variable_set,
                            w->e_pos_var,
                            XPATH_VAR_TYPE_NODE_SET);
                        if (var)
                            xpath_variable_set_nodeset(var, pone);
                        else xpath_nodeset_free(pone);
                    }
                }
            }
            ok = xq_enumerate(q, ctx, idx + 1, out, out_n, out_cap,
                              counters);
            xq_window_unbind(ctx, w);
            xpath_variable_set_remove(
                (XPathVariableSet*)ctx->variable_set, w->win_var);
            if (!w->sliding)
                start = end + 1;   /* tumbling: next after the end */
            else
                start++;
        }
        xpath_result_free(domain);
        return ok;
    }
    if (c->is_for >= 3 && c->is_for <= 6) {
        /* XPath 4.0 `for member / key / value` (#2612 slice 17):
         * 3 = member (array members), 4 = key, 5 = value,
         * 6 = key … value. Every domain item must be an array
         * (member) or a map (key/value); members/keys/values bind in
         * stored order and `at $p` counts continuously across the
         * domain. */
        struct leptris_xpath_result* domain = evaluate_expr(ctx, c->expr);
        if (!domain) return 0;
        int is_member = (c->is_for == 3);
        int ok = 1;
        size_t pos = 0;
        XPathNodeSet* dns =
            (domain->type == XPATH_RESULT_NODESET)
                ? domain->value.nodeset_value : NULL;
        size_t items_n = dns ? dns->count : 1;
        for (size_t i = 0; i < items_n && ok; i++) {
            char* raw = dns ? get_node_text(dns->nodes[i])
                            : xpath_to_string(domain);
            int is_arr = raw && xpath_carrier_is_array(raw);
            int is_map = raw && xpath_carrier_is_map(raw);
            if ((is_member && !is_arr) || (!is_member && !is_map)) {
                snprintf(ctx->error_code, sizeof(ctx->error_code),
                         "XPTY0004");
                snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                         is_member
                             ? "for member: item is not an array"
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
                int bound = 0;
                if (c->is_for == 3) {
                    bound = xq_bind_owned_ns(
                        ctx, c->var, xpath_agg_value_result(vals[j]));
                } else if (c->is_for == 4) {
                    bound = xq_bind_owned_ns(
                        ctx, c->var, xpath_text_item_result(keys[j]));
                } else if (c->is_for == 5) {
                    bound = xq_bind_owned_ns(
                        ctx, c->var, xpath_agg_value_result(vals[j]));
                } else {
                    bound = xq_bind_owned_ns(
                                ctx, c->var,
                                xpath_text_item_result(keys[j])) &&
                            xq_bind_owned_ns(
                                ctx, c->var2,
                                xpath_agg_value_result(vals[j]));
                }
                if (bound) {
                    /* `as` node-kind tests (`as node()` etc.) reject an
                     * atomic binding with XPTY0004 (#2612 slice 20). */
                    if (!xq_check_bound_type(ctx, c->type1, c->var) ||
                        (c->is_for == 6 &&
                         !xq_check_bound_type(ctx, c->type2, c->var2)))
                        bound = 0;
                }
                if (!bound) {
                    ok = 0;
                } else {
                    if (c->pos_var)
                        xq_bind_pos_var(ctx, c->pos_var, pos);
                    ok = xq_enumerate(q, ctx, idx + 1, out, out_n,
                                      out_cap, counters);
                }
                if (c->pos_var)
                    xpath_variable_set_remove(
                        (XPathVariableSet*)ctx->variable_set,
                        c->pos_var);
                if (c->var2)
                    xpath_variable_set_remove(
                        (XPathVariableSet*)ctx->variable_set, c->var2);
                xpath_variable_set_remove(
                    (XPathVariableSet*)ctx->variable_set, c->var);
            }
            for (size_t j = 0; j < n; j++) {
                free(keys ? keys[j] : NULL);
                free(vals ? vals[j] : NULL);
            }
            free(keys);
            free(vals);
        }
        xpath_result_free(domain);
        return ok;
    }
    if (!c->is_for) {
        /* LET: evaluated per enclosing-FOR tuple — later clause
         * domains may reference it. XQuery 4.0: pattern bindings
         * `$($x, $y)` / `$[$x]` / `${$x}` destructure the value; a
         * plain `as SequenceType` is enforced (XPTY0004). */
        struct leptris_xpath_result* v = evaluate_expr(ctx, c->expr);
        if (!v) return 0;
        if (c->pat_kind) {
            size_t np = 0;
            char** pn = xpath_let_pattern_bind(
                ctx, c->pat_kind, c->pat_vars, c->type1, v, &np);
            xpath_result_free(v);
            if (!pn) return 0;
            int r = xq_enumerate(q, ctx, idx + 1, out, out_n, out_cap,
                                 counters);
            for (size_t i = 0; i < np; i++)
                xpath_variable_set_remove(
                    (XPathVariableSet*)ctx->variable_set, pn[i]);
            xpath_let_pattern_free_names(pn, np);
            return r;
        }
        if (c->type1 && c->type1[0] &&
            !xpath_let_check_type(ctx, c->type1, v)) {
            xpath_result_free(v);
            return 0;
        }
        int ok = xq_bind(ctx, c->var, v);
        xpath_result_free(v);
        if (!ok) return 0;
        int r = xq_enumerate(q, ctx, idx + 1, out, out_n, out_cap,
                             counters);
        xpath_variable_set_remove((XPathVariableSet*)ctx->variable_set,
                                  c->var);
        return r;
    }

    struct leptris_xpath_result* domain = evaluate_expr(ctx, c->expr);
    if (!domain) return 0;
    int ok = 1;
    if (c->allowing_empty && xq_result_is_empty(domain)) {
        /* `for $x allowing empty in ()` binds once to the empty
         * sequence (#2612 slice 17). */
        XPathNodeSet* one = xpath_nodeset_new();
        if (!one) {
            xpath_result_free(domain);
            return 0;
        }
        XPathVariable* var = xpath_variable_set_add(
            (XPathVariableSet*)ctx->variable_set, c->var,
            XPATH_VAR_TYPE_NODE_SET);
        if (!var) {
            xpath_nodeset_free(one);
            xpath_result_free(domain);
            return 0;
        }
        xpath_variable_set_nodeset(var, one);
        if (c->pos_var) xq_bind_pos_var(ctx, c->pos_var, 1);
        ok = xq_enumerate(q, ctx, idx + 1, out, out_n, out_cap,
                          counters);
        if (c->pos_var)
            xpath_variable_set_remove(
                (XPathVariableSet*)ctx->variable_set, c->pos_var);
        xpath_variable_set_remove((XPathVariableSet*)ctx->variable_set,
                                  c->var);
        xpath_result_free(domain);
        return ok;
    }
    if (domain->type == XPATH_RESULT_NODESET &&
        domain->value.nodeset_value) {
        XPathNodeSet* ns = domain->value.nodeset_value;
        for (size_t i = 0; i < ns->count && ok; i++) {
            XPathNodeSet* one = xpath_nodeset_new();
            if (!one) {
                ok = 0;
                break;
            }
            xpath_nodeset_add(one, ns->nodes[i]);
            XPathVariable* var = xpath_variable_set_add(
                (XPathVariableSet*)ctx->variable_set, c->var,
                XPATH_VAR_TYPE_NODE_SET);
            if (!var) {
                xpath_nodeset_free(one);
                ok = 0;
                break;
            }
            xpath_variable_set_nodeset(var, one);
            /* positional `at $i` — 1-based, numeric-marker member */
            if (c->pos_var) {
                char nb[24];
                int nl = snprintf(nb, sizeof(nb), "\x03N%zu", i + 1);
                XPathNodeSet* pone = xpath_nodeset_new();
                if (pone) {
                    pone->owns_synthetic_text = 1;
                    XPathTextNode* ptn = xpath_synth_text(nb, (size_t)nl);
                    if (ptn) xpath_nodeset_add(pone, ptn);
                    XPathVariable* pvar = xpath_variable_set_add(
                        (XPathVariableSet*)ctx->variable_set,
                        c->pos_var, XPATH_VAR_TYPE_NODE_SET);
                    if (pvar) xpath_variable_set_nodeset(pvar, pone);
                    else xpath_nodeset_free(pone);
                }
            }
            ok = xq_enumerate(q, ctx, idx + 1, out, out_n, out_cap,
                              counters);
            if (c->pos_var)
                xpath_variable_set_remove(
                    (XPathVariableSet*)ctx->variable_set, c->pos_var);
            xpath_variable_set_remove(
                (XPathVariableSet*)ctx->variable_set, c->var);
        }
    } else {
        ok = xq_bind(ctx, c->var, domain) &&
             xq_enumerate(q, ctx, idx + 1, out, out_n, out_cap,
                          counters);
        xpath_variable_set_remove((XPathVariableSet*)ctx->variable_set,
                                  c->var);
    }
    xpath_result_free(domain);
    return ok;
}

/* A param select evaluates in its own context over the document
 * (QT3: external-variable values are computed independently of
 * the query's own bindings). */
/* A param select evaluates on the QUERY's context (QT3: external
 * values are computed independently of the query's own local
 * bindings — none are bound at prolog time). Using the live ctx
 * keeps parse-xml()-owned documents anchored for the whole eval;
 * a throwaway context freed them under the variable. */
static struct leptris_xpath_result* xq_eval_param(
    XPathContext* ctx, const char* sel) {
    XPathASTNode* ast = parse_expr_span(sel, sel + strlen(sel));
    if (!ast) return NULL;
    struct leptris_xpath_result* v = evaluate_expr(ctx, ast);
    ast_node_free(ast);
    return v;
}

/* ---- XQuery `declare decimal-format` (#2612) ---- */

const char* leptris_xquery_prebound_ns(const char* prefix, size_t len) {
    if (!prefix) return NULL;
    if (len == 3 && memcmp(prefix, "xml", 3) == 0)
        return "http://www.w3.org/XML/1998/namespace";
    if (len == 5 && memcmp(prefix, "local", 5) == 0)
        return "http://www.w3.org/2005/xquery-local-functions";
    if (len == 2 && memcmp(prefix, "fn", 2) == 0)
        return "http://www.w3.org/2005/xpath-functions";
    if (len == 2 && memcmp(prefix, "xs", 2) == 0)
        return "http://www.w3.org/2001/XMLSchema";
    if (len == 4 && memcmp(prefix, "math", 4) == 0)
        return "http://www.w3.org/2005/xpath-functions/math";
    if (len == 3 && memcmp(prefix, "map", 3) == 0)
        return "http://www.w3.org/2005/xpath-functions/map";
    if (len == 5 && memcmp(prefix, "array", 5) == 0)
        return "http://www.w3.org/2005/xpath-functions/array";
    if (len == 3 && memcmp(prefix, "err", 3) == 0)
        return "http://www.w3.org/2005/xqt-errors";
    return NULL;
}

static char* xq_df_dup(const char* s, size_t n) {
    char* p = (char*)malloc(n + 1);
    if (p) {
        if (n) memcpy(p, s, n);
        p[n] = 0;
    }
    return p;
}

static char* xq_df_dupz(const char* s) {
    return s ? xq_df_dup(s, strlen(s)) : NULL;
}

static size_t xq_utf8_runelen(const char* s) {
    unsigned char c = (unsigned char)s[0];
    if (!c) return 0;
    if (c < 0x80) return 1;
    if ((c >> 5) == 0x6) return 2;
    if ((c >> 4) == 0xE) return 3;
    if ((c >> 3) == 0x1E) return 4;
    return 1;
}

static int xq_df_set_str(char** dst, const char* s, size_t n) {
    char* p = xq_df_dup(s, n);
    if (!p) return 0;
    free(*dst);
    *dst = p;
    return 1;
}

void leptris_xp_decimal_format_free(LeptrisXpDecimalFormat* list) {
    while (list) {
        LeptrisXpDecimalFormat* nx = list->next;
        free(list->name);
        free(list->uri);
        free(list->local);
        free(list->decimal_sep);
        free(list->grouping_sep);
        free(list->nan);
        free(list->infinity);
        free(list->percent);
        free(list->per_mille);
        free(list->exponent_sep);
        free(list->decimal_marker);
        free(list->grouping_marker);
        free(list->percent_marker);
        free(list->per_mille_marker);
        free(list->exponent_marker);
        free(list);
        list = nx;
    }
}

static LeptrisXpDecimalFormat* xq_df_new(void) {
    static const char PM_UTF8[] = "\xE2\x80\xB0";
    LeptrisXpDecimalFormat* df =
        (LeptrisXpDecimalFormat*)calloc(1, sizeof(*df));
    if (!df) return NULL;
    df->decimal_sep = xq_df_dupz(".");
    df->grouping_sep = xq_df_dupz(",");
    df->nan = xq_df_dupz("NaN");
    df->infinity = xq_df_dupz("Infinity");
    df->percent = xq_df_dupz("%");
    df->per_mille = xq_df_dupz(PM_UTF8);
    df->exponent_sep = xq_df_dupz("e");
    df->decimal_marker = xq_df_dupz(".");
    df->grouping_marker = xq_df_dupz(",");
    df->percent_marker = xq_df_dupz("%");
    df->per_mille_marker = xq_df_dupz(PM_UTF8);
    df->exponent_marker = xq_df_dupz("e");
    df->zero_digit = '0';
    df->minus_sign = '-';
    df->digit = '#';
    df->pattern_sep = ';';
    if (!df->decimal_sep || !df->grouping_sep || !df->nan ||
        !df->infinity || !df->percent || !df->per_mille ||
        !df->exponent_sep || !df->decimal_marker ||
        !df->grouping_marker || !df->percent_marker ||
        !df->per_mille_marker || !df->exponent_marker) {
        leptris_xp_decimal_format_free(df);
        return NULL;
    }
    return df;
}

/* A separator/indicator property value is either a single character
 * (marker == rendition) or "marker:rendition" (F&O 4.0 PR1638). */
static int xq_df_split_prop(const char* val, char** mark_out,
                            char** rend_out) {
    size_t rl = xq_utf8_runelen(val);
    if (!rl) return 0;
    if (val[rl] == 0) {
        char* m = xq_df_dup(val, rl);
        char* r = xq_df_dupz(val);
        if (!m || !r) {
            free(m);
            free(r);
            return 0;
        }
        *mark_out = m;
        *rend_out = r;
        return 1;
    }
    if (val[rl] == ':') {
        char* m = xq_df_dup(val, rl);
        char* r = xq_df_dupz(val + rl + 1);
        if (!m || !r) {
            free(m);
            free(r);
            return 0;
        }
        *mark_out = m;
        *rend_out = r;
        return 1;
    }
    return 0;
}

static int xq_df_single_ascii(const char* val, char* out) {
    size_t n = strlen(val);
    if (n != 1) return 0;
    *out = val[0];
    return 1;
}

static int xq_df_apply_props(LeptrisXpDecimalFormat* df,
                             const char* props) {
    unsigned seen = 0;
    const char* p = props;
    while (*p) {
        const char* sep = strchr(p, '\x1f');
        if (!sep) return 0;
        const char* v = sep + 1;
        const char* vs = strchr(v, '\x1e');
        if (!vs) return 0;
        size_t kl = (size_t)(sep - p);
        size_t vl = (size_t)(vs - v);
        char key[48];
        if (kl >= sizeof(key)) return 0;
        memcpy(key, p, kl);
        key[kl] = 0;
        char* val = xq_df_dup(v, vl);
        if (!val) return 0;
        int rc = 1;
        if (strcmp(key, "decimal-separator") == 0) {
            if (seen & 1u) rc = 0;
            seen |= 1u;
            char *m = NULL, *r = NULL;
            if (rc && !xq_df_split_prop(val, &m, &r)) rc = 0;
            if (rc) {
                free(df->decimal_marker);
                free(df->decimal_sep);
                df->decimal_marker = m;
                df->decimal_sep = r;
            } else {
                free(m);
                free(r);
            }
        } else if (strcmp(key, "grouping-separator") == 0) {
            if (seen & 2u) rc = 0;
            seen |= 2u;
            char *m = NULL, *r = NULL;
            if (rc && !xq_df_split_prop(val, &m, &r)) rc = 0;
            if (rc) {
                free(df->grouping_marker);
                free(df->grouping_sep);
                df->grouping_marker = m;
                df->grouping_sep = r;
            } else {
                free(m);
                free(r);
            }
        } else if (strcmp(key, "infinity") == 0) {
            if (seen & 4u) rc = 0;
            seen |= 4u;
            if (rc) rc = xq_df_set_str(&df->infinity, val, vl);
        } else if (strcmp(key, "minus-sign") == 0) {
            if (seen & 8u) rc = 0;
            seen |= 8u;
            if (rc) rc = xq_df_single_ascii(val, &df->minus_sign);
        } else if (strcmp(key, "NaN") == 0) {
            if (seen & 16u) rc = 0;
            seen |= 16u;
            if (rc) rc = xq_df_set_str(&df->nan, val, vl);
        } else if (strcmp(key, "percent") == 0) {
            if (seen & 32u) rc = 0;
            seen |= 32u;
            char *m = NULL, *r = NULL;
            if (rc && !xq_df_split_prop(val, &m, &r)) rc = 0;
            if (rc) {
                free(df->percent_marker);
                free(df->percent);
                df->percent_marker = m;
                df->percent = r;
            } else {
                free(m);
                free(r);
            }
        } else if (strcmp(key, "per-mille") == 0) {
            if (seen & 64u) rc = 0;
            seen |= 64u;
            char *m = NULL, *r = NULL;
            if (rc && !xq_df_split_prop(val, &m, &r)) rc = 0;
            if (rc) {
                free(df->per_mille_marker);
                free(df->per_mille);
                df->per_mille_marker = m;
                df->per_mille = r;
            } else {
                free(m);
                free(r);
            }
        } else if (strcmp(key, "zero-digit") == 0) {
            if (seen & 128u) rc = 0;
            seen |= 128u;
            if (rc) {
                if (strcmp(val, "0") == 0) df->zero_digit = '0';
                else rc = 0; /* must be a decimal digit of value 0 */
            }
        } else if (strcmp(key, "digit") == 0) {
            if (seen & 256u) rc = 0;
            seen |= 256u;
            if (rc) rc = xq_df_single_ascii(val, &df->digit);
        } else if (strcmp(key, "pattern-separator") == 0) {
            if (seen & 512u) rc = 0;
            seen |= 512u;
            if (rc) rc = xq_df_single_ascii(val, &df->pattern_sep);
        } else if (strcmp(key, "exponent-separator") == 0) {
            if (seen & 1024u) rc = 0;
            seen |= 1024u;
            char *m = NULL, *r = NULL;
            if (rc && !xq_df_split_prop(val, &m, &r)) rc = 0;
            if (rc) {
                free(df->exponent_marker);
                free(df->exponent_sep);
                df->exponent_marker = m;
                df->exponent_sep = r;
            } else {
                free(m);
                free(r);
            }
        } else {
            rc = 0; /* unknown property (currency-symbol, typo) */
        }
        free(val);
        if (!rc) return 0;
        p = vs + 1;
    }
    return 1;
}

/* Property markers must be distinct and outside the zero-digit's
 * digit family (XQST0098). */
static int xq_df_validate_markers(const LeptrisXpDecimalFormat* df) {
    char zb[2] = {df->zero_digit, 0};
    char db[2] = {df->digit, 0};
    char mb[2] = {df->minus_sign, 0};
    char pb[2] = {df->pattern_sep, 0};
    const char* m[9] = {
        df->decimal_marker, df->grouping_marker, df->percent_marker,
        df->per_mille_marker, df->exponent_marker, zb, db, mb, pb,
    };
    for (int i = 0; i < 9; i++) {
        if (!m[i] || !m[i][0]) return 0;
        if (i != 5 && strlen(m[i]) == 1) {
            unsigned char c = (unsigned char)m[i][0];
            unsigned char z = (unsigned char)df->zero_digit;
            if (c >= z && c <= (unsigned char)(z + 9)) return 0;
        }
        for (int j = 0; j < i; j++)
            if (strcmp(m[i], m[j]) == 0) return 0;
    }
    return 1;
}

/* Build + validate the query's decimal-format list in declaration
 * order. Returns 0 on success; -1 on any static error (duplicate
 * default/named format, unknown prefix, invalid property value or
 * clashing markers). */
static int xq_build_decimal_formats(struct LeptrisXQueryInternal* q,
                                    LeptrisXpDecimalFormat** out) {
    *out = NULL;
    LeptrisXpDecimalFormat* head = NULL;
    LeptrisXpDecimalFormat** tail = &head;
    for (size_t i = 0; i < q->ndecls; i++) {
        XqDecl* d = &q->decls[i];
        if (d->kind != XQ_DECL_DECIMAL_FORMAT) continue;
        LeptrisXpDecimalFormat* df = xq_df_new();
        int ok = df != NULL;
        if (ok && d->name) {
            const char* colon = strchr(d->name, ':');
            if (colon) {
                size_t pl = (size_t)(colon - d->name);
                const char* found = NULL;
                for (size_t j = 0; j < q->ndecls; j++)
                    if (q->decls[j].kind == XQ_DECL_NS &&
                        q->decls[j].name && q->decls[j].uri &&
                        strlen(q->decls[j].name) == pl &&
                        strncmp(q->decls[j].name, d->name, pl) == 0) {
                        found = q->decls[j].uri;
                        break;
                    }
                if (!found) found = leptris_xquery_prebound_ns(d->name, pl);
                if (!found) ok = 0;
                if (ok) {
                    df->uri = xq_df_dupz(found);
                    df->local = xq_df_dupz(colon + 1);
                    df->name = xq_df_dupz(d->name);
                    if (!df->uri || !df->local || !df->name) ok = 0;
                }
            } else {
                df->uri = xq_df_dupz("");
                df->local = xq_df_dupz(d->name);
                df->name = xq_df_dupz(d->name);
                if (!df->uri || !df->local || !df->name) ok = 0;
            }
        }
        if (ok) {
            for (LeptrisXpDecimalFormat* e = head; e; e = e->next) {
                if (!d->name && !e->name) { ok = 0; break; }
                if (d->name && e->name &&
                    strcmp(e->uri, df->uri) == 0 &&
                    strcmp(e->local, df->local) == 0) {
                    ok = 0;
                    break;
                }
            }
        }
        if (ok) ok = xq_df_apply_props(df, d->props ? d->props : "");
        if (ok) ok = xq_df_validate_markers(df);
        if (!ok) {
            leptris_xp_decimal_format_free(df);
            leptris_xp_decimal_format_free(head);
            return -1;
        }
        *tail = df;
        tail = &df->next;
    }
    *out = head;
    return 0;
}

/* Synthetic-text content carrying an atomic type mark that must
 * survive a FLWOR return (numeric / boolean / typed-atomic items):
 * literals, `let as` coercions and `instance of` probes read the 2-byte
 * mark back. Aggregate (\x03MAP/\x03LST), function (\x03FN/\x03FR/
 * \x03FP/\x03FB), attribute (\x03A), pointer (\x03P) and empty-marker
 * (\x03E) payloads are NOT preserved — their consumers decode them. */
static int xq_keep_mark(const char* c) {
    if (!c || c[0] != '\x03' || !c[1]) return 0;
    char m = c[1];
    if (m == 'F') {
        if (c[2] == 'N' && c[3] == '\x02') return 0;
        if (c[2] == 'R' || c[2] == 'P' || c[2] == 'B') return 0;
        return 1;
    }
    if (m == 'N' || m == 'O' || m == 'D' || m == 'B' || m == 'U')
        return 1;
    if (m != 'E' && m != 'A' && m != 'P' && m != 'M' && m != 'L' &&
        strchr("TtYJKQHXWZd", m))
        return 1;
    return 0;
}

static LeptrisXPathResult xq_eval_impl(
    LeptrisXQuery query, LeptrisDocument doc, LeptrisElement context_node,
    const char* const* param_names, const char* const* param_selects,
    size_t nparams, unsigned flags, char* out_error_code,
    size_t error_code_cap) {
    struct LeptrisXQueryInternal* q = (struct LeptrisXQueryInternal*)query;
    if (out_error_code && error_code_cap) out_error_code[0] = 0;
    if (!q || !doc) return NULL;

    LeptrisElement ctx_elem =
        context_node ? context_node : leptris_document_root(doc);
    if (!ctx_elem) return NULL;

    XPathContext ctx_storage;
    XPathContext* ctx = &ctx_storage;
    xpath_context_init(ctx, (struct leptris_document*)doc, ctx_elem);
    /* XSD 1.1 assertion data model (#2154): comments and PIs are
     * not part of the tree the query sees. */
    ctx->assert_data_model =
        (flags & (unsigned)LEPTRIS_XQUERY_ASSERT_DATA_MODEL) ? 1 : 0;
    /* #2183 §3.16.4: simple-type assertion facets evaluate with
     * NO context item — the owning element is a placeholder for
     * init only; position()/last() and relative paths raise
     * XPDY0002 (context_size 0 is the absent-focus sentinel). */
    if (flags & (unsigned)LEPTRIS_XQUERY_ASSERT_ABSENT_FOCUS) {
        ctx->context_node = NULL;
        ctx->context_position = 0;
        ctx->context_size = 0;
    }
    /* #2183 §3.13.4.1 cl. 1.3: complexType asserts see ONLY the
     * validated element's subtree — '/' and '//' select NOTHING
     * (the document root the paths reach for is not in the model;
     * d4_3_15ii14/ii31 pin both directions). */
    if (flags & (unsigned)LEPTRIS_XQUERY_ASSERT_ROOTED)
        ctx->xquery_assert_root = ctx_elem;
    /* #2277 §3.12.4: the CTA {test} data model's root node IS the
     * context element (the detached copy of E carries no parent), so
     * fn:root answers it rather than the scratch document's node. */
    if (flags & (unsigned)LEPTRIS_XQUERY_CONTEXT_IS_ROOT)
        ctx->xquery_context_is_root = 1;
    /* #2612: XPath/XQuery 4.0 evaluation mode — transitive numeric
     * value comparisons (a double/float operand converts to a decimal
     * without loss of precision). */
    if (flags & (unsigned)LEPTRIS_XQUERY_XPATH40)
        ctx->xpath40 = 1;

    /* local: functions: merged registry over the standard library.
     * Closure contents live for the eval; the registry itself is
     * freed by context cleanup. */
    char** fn_contents = NULL;
    size_t n_fn_contents = 0;
    int has_fn = 0;
    for (size_t i = 0; i < q->ndecls; i++)
        if (q->decls[i].kind == XQ_DECL_FN) {
            has_fn = 1;
            break;
        }
    if (has_fn) {
        XPathFunctionRegistry* reg = xpath_function_registry_new();
        if (reg) {
            xpath_function_registry_init_standard(reg);
            fn_contents = (char**)calloc(q->ndecls, sizeof(char*));
            for (size_t i = 0; i < q->ndecls; i++) {
                XqDecl* d = &q->decls[i];
                if (d->kind != XQ_DECL_FN) continue;
                size_t plen = d->params ? strlen(d->params) : 0;
                char* cc = (char*)malloc(plen + 24);
                if (!cc) continue;
                memcpy(cc, "\x03" "FN\x02", 4);
                size_t len = 4;
                if (plen) {
                    memcpy(cc + len, d->params, plen);
                    len += plen;
                }
                cc[len++] = '\x02';
                len += (size_t)snprintf(cc + len, 17, "%016llx",
                                        (unsigned long long)(uintptr_t)d->ast);
                fn_contents[n_fn_contents++] = cc;
                /* register_ud: a user fn SHADOWING a builtin is
                 * replaced IN PLACE — the old count-1 user_data
                 * write hit the wrong slot and the thunk lost its
                 * body (declare function unordered() over the
                 * builtin fn:unordered). */
                xpath_function_registry_register_ud(reg, d->name,
                                                    xq_fn_thunk,
                                                    (int)d->arity,
                                                    (int)d->arity,
                                                    cc);
            }
            ctx->function_registry = reg;
        }
    }

    /* xpath_context_cleanup treats variable_set as caller-borrowed
     * — the scratch set is ours to free (with every binding still
     * in it; set_free releases the owned nodesets). */
    XPathVariableSet* scratch_vs = NULL;
    if (!ctx->variable_set) {
        scratch_vs = xpath_variable_set_new();
        if (!scratch_vs) {
            xpath_context_cleanup(ctx);
            return NULL;
        }
        ctx->variable_set = scratch_vs;
    }

    /* Prolog in order: namespaces, then variables/functions as
     * declared (each sees the earlier ones). */
    int err = 0;
    ctx->xquery_spelling = 1;
    /* #2154: the declare-namespace prolog must ALSO reach the
     * path-test resolver — xpath_expr_prefix_uri reads ctx->ns_set
     * (the external-bindings channel), not namespace_mappings, so
     * `chess:white` never resolved its prefix and every
     * schema-prefix assert test matched nothing. Bridge the set;
     * freed with the eval's cleanup below. */
    {
        size_t nns = 0;
        for (size_t i = 0; i < q->ndecls; i++)
            if (q->decls[i].kind == XQ_DECL_NS) nns++;
        if (nns) {
            LeptrisXPathNsSet bridge = leptris_xpath_ns_set_new();
            if (bridge) {
                for (size_t i = 0; i < q->ndecls; i++)
                    if (q->decls[i].kind == XQ_DECL_NS)
                        leptris_xpath_ns_set_add(bridge,
                                                 q->decls[i].name,
                                                 q->decls[i].uri);
                ctx->ns_set = (struct leptris_xpath_ns_map*)bridge;
            }
        }
    }
    /* `declare decimal-format` definitions (#2612): build and
     * validate before any prolog variable initializer can call
     * format-number; a static error fails the evaluation. */
    LeptrisXpDecimalFormat* df_list = NULL;
    for (size_t i = 0; i < q->ndecls; i++)
        if (q->decls[i].kind == XQ_DECL_DECIMAL_FORMAT) {
            if (xq_build_decimal_formats(q, &df_list) != 0) {
                df_list = NULL;
                err = 1;
            } else {
                ctx->xquery_decimal_formats = df_list;
            }
            break;
        }
    for (size_t i = 0; i < q->ndecls && !err; i++) {
        XqDecl* d = &q->decls[i];
        if (d->kind == XQ_DECL_NS) {
            if (ctx->namespace_count == ctx->namespace_capacity) {
                ctx->namespace_capacity =
                    ctx->namespace_capacity ? ctx->namespace_capacity * 2 : 8;
                ctx->namespace_mappings = (XPathNamespaceMapping*)realloc(
                    ctx->namespace_mappings,
                    ctx->namespace_capacity * sizeof(XPathNamespaceMapping));
            }
            if (!ctx->namespace_mappings) {
                err = 1;
                break;
            }
            /* cleanup frees these with LEPTRIS_FREE — allocate
             * through the matching channel. */
            {
                size_t pn = strlen(d->name), un = strlen(d->uri);
                char* pfx = (char*)LEPTRIS_ALLOC_N(char, pn + 1);
                char* uri = (char*)LEPTRIS_ALLOC_N(char, un + 1);
                if (pfx) { memcpy(pfx, d->name, pn); pfx[pn] = 0; }
                if (uri) { memcpy(uri, d->uri, un); uri[un] = 0; }
                ctx->namespace_mappings[ctx->namespace_count].prefix = pfx;
                ctx->namespace_mappings[ctx->namespace_count].uri = uri;
            }
            ctx->namespace_count++;
            ctx->namespaces_collected = 1;   /* keep ours */
        } else if (d->kind == XQ_DECL_DEFAULT_NS) {
            /* unprefixed names resolve in the default element
             * namespace (XQuery §4.2.3): path tests and
             * constructed elements */
            ctx->xquery_default_ns = d->uri;
        } else if (d->kind == XQ_DECL_BASE_URI) {
            /* #2183: the query's static base URI — fn:doc's
             * relative URIs resolve against it (the XSD lane
             * anchors the schema document's directory) */
            ctx->xquery_base_uri = d->uri;
        } else if (d->kind == XQ_DECL_DEFAULT_COLLATION) {
            /* #2612: the query's default collation — the F&O 4.0
             * collation-aware functions read it when no explicit
             * collation argument is supplied. */
            ctx->xquery_default_collation = d->uri;
        } else if (d->kind == XQ_DECL_VAR) {
            struct leptris_xpath_result* v = NULL;
            if (d->external) {
                size_t pi = nparams;
                for (size_t i = 0; i < nparams; i++) {
                    if (param_names[i] &&
                        strcmp(param_names[i], d->name) == 0) {
                        pi = i;
                        break;
                    }
                }
                if (pi < nparams) {
                    v = xq_eval_param(ctx, param_selects[pi]);
                } else if (d->ast) {
                    v = evaluate_expr(ctx, d->ast);
                } else {
                    snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                            "unbound external variable $%s", d->name);
                }
            } else {
                v = evaluate_expr(ctx, d->ast);
            }
            if (!v) {
                err = 1;
                break;
            }
            int ok = xq_bind(ctx, d->name, v);
            xpath_result_free(v);
            if (!ok) {
                err = 1;
                break;
            }
        }
    }

    struct leptris_xpath_result* result = NULL;
    if (!err) {
        if (q->nclauses == 0) {
            result = evaluate_expr(ctx, q->return_ast);
        } else {
            /* Phase 1: tuples. */
            XqTuple* tuples = NULL;
            size_t n_tuples = 0, cap = 0;
            size_t* counters =
                (size_t*)calloc(q->nclauses, sizeof(size_t));
            if (!counters) {
                err = 1;
            } else if (!xq_enumerate(q, ctx, 0, &tuples, &n_tuples,
                                     &cap, counters)) {
                err = 1;
            } else if (q->ngroup) {
                /* group by (12): partition on the key-value tuple
                 * (components joined with \x01) in first-appearance
                 * order; every clause var is rebound to the group's
                 * member list, and each group var carries its key
                 * component. */
                char** gkeys = NULL;
                char*** gparts = NULL;  /* per group: key components */
                size_t** gmembers = NULL;   /* per group: tuple indices */
                size_t* gcounts = NULL;
                size_t n_groups = 0;
                XqTuple* grouped = NULL;
                size_t n_grouped = 0;
                int gerr = 0;
                gkeys = (char**)calloc(n_tuples ? n_tuples : 1,
                                       sizeof(char*));
                gparts = (char***)calloc(n_tuples ? n_tuples : 1,
                                         sizeof(char**));
                gmembers = (size_t**)calloc(n_tuples ? n_tuples : 1,
                                            sizeof(size_t*));
                gcounts = (size_t*)calloc(n_tuples ? n_tuples : 1,
                                          sizeof(size_t));
                grouped = (XqTuple*)calloc(n_tuples ? n_tuples : 1,
                                           sizeof(XqTuple));
                if (!gkeys || !gparts || !gmembers || !gcounts ||
                    !grouped)
                    gerr = 1;
                for (size_t ti = 0; ti < n_tuples && !gerr; ti++) {
                    xq_unbind_all(ctx, q->clauses, q->nclauses);
                    if (!xq_rebind(ctx, &tuples[ti])) {
                        gerr = 1;
                        break;
                    }
                    char** parts =
                        (char**)calloc(q->ngroup, sizeof(char*));
                    size_t klen = 0;
                    if (!parts) {
                        gerr = 1;
                        break;
                    }
                    for (size_t gi = 0; gi < q->ngroup; gi++) {
                        struct leptris_xpath_result* kr =
                            evaluate_expr(ctx, q->group_keys[gi]);
                        parts[gi] = kr ? xpath_to_string(kr) : NULL;
                        if (kr) xpath_result_free(kr);
                        if (!parts[gi]) parts[gi] = strdup("");
                        if (!parts[gi]) {
                            gerr = 1;
                            break;
                        }
                        klen += strlen(parts[gi]) + 1;
                    }
                    char* key = NULL;
                    if (!gerr) {
                        key = (char*)malloc(klen + 1);
                        if (key) {
                            key[0] = 0;
                            for (size_t gi = 0; gi < q->ngroup; gi++) {
                                strcat(key, parts[gi]);
                                strcat(key, "\x01");
                            }
                        } else {
                            gerr = 1;
                        }
                    }
                    if (gerr) {
                        for (size_t gi = 0; gi < q->ngroup; gi++)
                            free(parts[gi]);
                        free(parts);
                        break;
                    }
                    size_t g = n_groups;
                    for (size_t x = 0; x < n_groups; x++) {
                        if (strcmp(gkeys[x], key) == 0) {
                            g = x;
                            break;
                        }
                    }
                    if (g == n_groups) {
                        gkeys[g] = key;
                        gparts[g] = parts;
                        gcounts[g] = 0;
                        gmembers[g] = (size_t*)calloc(
                            n_tuples, sizeof(size_t));
                        if (!gmembers[g]) {
                            gerr = 1;
                            free(key);
                            gkeys[g] = NULL;
                            gparts[g] = NULL;
                            for (size_t gi = 0; gi < q->ngroup; gi++)
                                free(parts[gi]);
                            free(parts);
                            break;
                        }
                        n_groups++;
                    } else {
                        free(key);
                        for (size_t gi = 0; gi < q->ngroup; gi++)
                            free(parts[gi]);
                        free(parts);
                    }
                    gmembers[g][gcounts[g]++] = ti;
                }
                for (size_t g = 0; g < n_groups && !gerr; g++) {
                    /* Build the group tuple from the first member's
                     * shape, aggregating every member's values. */
                    XqTuple* first = &tuples[gmembers[g][0]];
                    XqTuple* gt = &grouped[n_grouped];
                    memset(gt, 0, sizeof(*gt));
                    gt->names = (char**)calloc(first->n + q->ngroup,
                                               sizeof(char*));
                    gt->contents = (char***)calloc(
                        first->n + q->ngroup, sizeof(char**));
                    gt->nodes = (void***)calloc(first->n + q->ngroup,
                                                sizeof(void**));
                    gt->owns_node = (unsigned char**)calloc(
                        first->n + q->ngroup, sizeof(unsigned char*));
                    gt->counts = (size_t*)calloc(first->n + q->ngroup,
                                                 sizeof(size_t));
                    if (!gt->names || !gt->contents || !gt->nodes ||
                        !gt->owns_node || !gt->counts) {
                        gerr = 1;
                        break;
                    }
                    gt->n = 0;
                    for (size_t v = 0; v < first->n; v++) {
                        gt->names[gt->n] = strdup(first->names[v]);
                        size_t total = 0;
                        for (size_t m = 0; m < gcounts[g]; m++)
                            total += tuples[gmembers[g][m]].counts[v];
                        gt->contents[gt->n] = (char**)calloc(
                            total ? total : 1, sizeof(char*));
                        gt->nodes[gt->n] = (void**)calloc(
                            total ? total : 1, sizeof(void*));
                        gt->owns_node[gt->n] = (unsigned char*)calloc(
                            total ? total : 1, 1);
                        if (!gt->contents[gt->n] || !gt->nodes[gt->n] ||
                            !gt->owns_node[gt->n]) {
                            gerr = 1;
                            break;
                        }
                        size_t w = 0;
                        for (size_t m = 0; m < gcounts[g]; m++) {
                            XqTuple* mt = &tuples[gmembers[g][m]];
                            for (size_t j = 0; j < mt->counts[v];
                                 j++) {
                                if (mt->nodes[v][j]) {
                                    /* member tuples are freed after
                                     * grouping — owned synthetic
                                     * members are cloned into the
                                     * group tuple */
                                    xq_capture_member(
                                        mt->nodes[v][j],
                                        &gt->contents[gt->n][w],
                                        &gt->nodes[gt->n][w],
                                        &gt->owns_node[gt->n][w]);
                                } else {
                                    gt->contents[gt->n][w] = strdup(
                                        mt->contents[v][j]);
                                }
                                w++;
                            }
                        }
                        gt->counts[gt->n] = total;
                        gt->n++;
                    }
                    if (gerr) break;
                    /* each group variable carries its key
                     * component */
                    for (size_t gi = 0; gi < q->ngroup; gi++) {
                        gt->names[gt->n] = strdup(q->group_vars[gi]);
                        gt->contents[gt->n] = (char**)calloc(
                            1, sizeof(char*));
                        gt->nodes[gt->n] =
                            (void**)calloc(1, sizeof(void*));
                        gt->owns_node[gt->n] =
                            (unsigned char*)calloc(1, 1);
                        if (!gt->names[gt->n] ||
                            !gt->contents[gt->n] || !gt->nodes[gt->n] ||
                            !gt->owns_node[gt->n]) {
                            gerr = 1;
                            break;
                        }
                        gt->contents[gt->n][0] = strdup(gparts[g][gi]);
                        gt->counts[gt->n] = 1;
                        gt->n++;
                    }
                    if (gerr) break;
                    n_grouped++;
                }
                for (size_t g = 0; g < n_groups; g++) {
                    free(gkeys[g]);
                    for (size_t gi = 0; gparts[g] && gi < q->ngroup;
                         gi++)
                        free(gparts[g][gi]);
                    free(gparts[g]);
                    free(gmembers[g]);
                }
                free(gkeys);
                free(gparts);
                free(gmembers);
                free(gcounts);
                /* Drop the last group-key rebind before disposing
                 * the source tuples (xq_rebind clones attrs, but
                 * clear vars so nothing can still observe them). */
                xq_unbind_all(ctx, q->clauses, q->nclauses);
                for (size_t ti = 0; ti < n_tuples; ti++)
                    xq_tuple_free(&tuples[ti]);
                free(tuples);
                if (gerr) {
                    for (size_t gi = 0; gi < n_grouped; gi++)
                        xq_tuple_free(&grouped[gi]);
                    free(grouped);
                    err = 1;
                } else {
                    tuples = grouped;
                    n_tuples = n_grouped;
                }
            }
            if (!err && q->post_where_ast) {
                /* WHERE after GROUP BY: filter the grouped tuples
                 * (the aggregates see the whole group). */
                size_t w = 0;
                for (size_t ti = 0; ti < n_tuples && !err; ti++) {
                    xq_unbind_all(ctx, q->clauses, q->nclauses);
                    for (size_t gi = 0; gi < q->ngroup; gi++)
                        xpath_variable_set_remove(
                            (XPathVariableSet*)ctx->variable_set,
                            q->group_vars[gi]);
                    if (!xq_rebind(ctx, &tuples[ti])) {
                        err = 1;
                        break;
                    }
                    struct leptris_xpath_result* pv =
                        evaluate_expr(ctx, q->post_where_ast);
                    int truth = pv ? xpath_to_boolean(pv) : 0;
                    if (pv) xpath_result_free(pv);
                    if (truth) tuples[w++] = tuples[ti];
                    else xq_tuple_free(&tuples[ti]);
                }
                n_tuples = w;
            }
            if (!err) {
                /* Order keys: evaluated against the (possibly
                 * grouped) bindings. */
                for (size_t ti = 0; ti < n_tuples && !err; ti++) {
                    xq_unbind_all(ctx, q->clauses, q->nclauses);
                    for (size_t gi = 0; gi < q->ngroup; gi++)
                        xpath_variable_set_remove(
                            (XPathVariableSet*)ctx->variable_set,
                            q->group_vars[gi]);
                    if (!xq_rebind(ctx, &tuples[ti])) {
                        err = 1;
                        break;
                    }
                    if (q->nkeys) {
                        tuples[ti].keys = (char**)calloc(
                            q->nkeys, sizeof(char*));
                        if (!tuples[ti].keys) {
                            err = 1;
                            break;
                        }
                        tuples[ti].nkeys = q->nkeys;
                        for (size_t k = 0; k < q->nkeys; k++) {
                            struct leptris_xpath_result* r =
                                evaluate_expr(ctx, q->keys[k].key);
                            /* Only a genuinely EMPTY SEQUENCE key
                             * takes the empty-mode; an empty STRING
                             * key is a real key and sorts by value
                             * ("" < "a" — cbcl-distinct-values-010).
                             * NULL slot = empty sequence. */
                            int empty_seq =
                                !r || (r->type == XPATH_RESULT_NODESET &&
                                       (!r->value.nodeset_value ||
                                        r->value.nodeset_value->count ==
                                            0));
                            char* ks =
                                empty_seq ? NULL
                                          : (r ? xpath_to_string(r)
                                               : NULL);
                            if (ti == 0)
                                q->keys[k].strmode =
                                    (r &&
                                     r->type == XPATH_RESULT_STRING);
                            xpath_result_free(r);
                            tuples[ti].keys[k] = ks;
                        }
                    }
                }
                /* Drop the last order-key rebind before the sort /
                 * phase-2 rebinds. */
                xq_unbind_all(ctx, q->clauses, q->nclauses);
                for (size_t gi = 0; gi < q->ngroup; gi++)
                    xpath_variable_set_remove(
                        (XPathVariableSet*)ctx->variable_set,
                        q->group_vars[gi]);
            }
            if (!err) {
                /* Stable order-by: insertion sort over key lists,
                 * ONE SORT PER `order by` CLAUSE (repeated clauses
                 * are legal XQuery 3.0; stability makes later
                 * clauses refine earlier orderings). */
                size_t nkey_clauses = 0;
                for (size_t k = 0; k < q->nkeys; k++)
                    if (q->keys[k].clause + 1 > nkey_clauses)
                        nkey_clauses = q->keys[k].clause + 1;
                for (size_t c = 0; c < nkey_clauses; c++) {
                for (size_t i = 1; i < n_tuples; i++) {
                    XqTuple tmp = tuples[i];
                    size_t j = i;
                    while (j > 0) {
                        int cmp = 0;
                        for (size_t k = 0; k < q->nkeys && !cmp; k++) {
                            if (q->keys[k].clause != c) continue;
                            const char* ka = tuples[j - 1].keys[k];
                            const char* kb = tmp.keys[k];
                            int c;
                            int ea = !ka;
                            int eb = !kb;
                            if (ea || eb) {
                                /* empty-sequence keys order by the
                                 * key's empty mode (greatest default) */
                                if (ea && eb)
                                    c = 0;
                                else if (q->keys[k].empty_least)
                                    c = ea ? -1 : 1;
                                else
                                    c = ea ? 1 : -1;
                            } else if (q->keys[k].strmode) {
                                /* time-shaped keys order by the
                                 * timezone-normalized instant
                                 * (cbcl-distinct-values-007) */
                                double ta, tb;
                                if (leptris_time_norm_seconds(ka, NULL, &ta) &&
                                    leptris_time_norm_seconds(kb, NULL, &tb))
                                    c = ta < tb ? -1 : ta > tb ? 1 : 0;
                                else
                                    c = strcmp(ka, kb);
                            } else {
                                c = key_cmp(ka, kb);
                            }
                            cmp = q->keys[k].descending ? -c : c;
                        }
                        if (cmp > 0) {
                            tuples[j] = tuples[j - 1];
                            j--;
                        } else {
                            break;
                        }
                    }
                    tuples[j] = tmp;
                }
                }

                /* Phase 2: rebind in output order, evaluate return. */
                XPathNodeSet* out = xpath_nodeset_new();
                result = xpath_result_new(XPATH_RESULT_NODESET);
                if (!out || !result) {
                    xpath_nodeset_free(out);
                    if (result) {
                        xpath_result_free(result);
                        result = NULL;
                    }
                    err = 1;
                } else {
                    out->owns_synthetic_text = 1;
                    out->is_sequence = 1;
                    int adopted = 0;
                    for (size_t ti = 0; ti < n_tuples; ti++) {
                        /* xpath_variable_set_nodeset overwrites
                         * without freeing — clear the key-loop
                         * bindings before rebinding. */
                        xq_unbind_all(ctx, q->clauses, q->nclauses);
                        for (size_t gi = 0; gi < q->ngroup; gi++)
                            xpath_variable_set_remove(
                                (XPathVariableSet*)ctx->variable_set,
                                q->group_vars[gi]);
                        xq_rebind(ctx, &tuples[ti]);
                        /* count clause after `order by` (#2612 slice
                         * 24): number the SORTED tuple stream. */
                        for (size_t ci = 0; ci < q->nclauses; ci++)
                            if (q->clauses[ci].is_for == 10)
                                xq_bind_pos_var(
                                    ctx, q->clauses[ci].var, ti + 1);
                        struct leptris_xpath_result* r =
                            evaluate_expr(ctx, q->return_ast);
                        if (r) {
                            /* A single tuple's atomic return IS
                             * the value: a false boolean must stay
                             * falsy at the boundary (a one-member
                             * text nodeset reads true). */
                            if (!adopted && n_tuples == 1 &&
                                r->type != XPATH_RESULT_NODESET) {
                                xpath_result_free(result);
                                result = r;
                                adopted = 1;
                            } else {
                                /* element and document node results
                                 * keep their NODE identity — the ctor
                                 * wrap and assert-xml serialize them;
                                 * text stays a synthetic member. A
                                 * multi-member sequence spreads one
                                 * member per item (K2: `return ($i,
                                 * 2)` is TWO members, not their
                                 * first) — including its atomic /
                                 * synthetic members when they sit
                                 * beside a kept element or document
                                 * node (`. , 9` in a return keeps
                                 * both sides). */
                                int kept = 0;
                                int spread = 0;
                                if (r->type == XPATH_RESULT_NODESET &&
                                    r->value.nodeset_value) {
                                    XPathNodeSet* rn =
                                        r->value.nodeset_value;
                                    for (size_t mi = 0; mi < rn->count;
                                         mi++) {
                                        void* nd = rn->nodes[mi];
                                        int kty =
                                            nd ? (int)XPATH_NODE_TYPE(nd)
                                               : -1;
                                        if (kty == (int)LEPTRIS_NODE_ELEMENT ||
                                            kty ==
                                                (int)LEPTRIS_NODE_TYPE_DOCUMENT) {
                                            xpath_nodeset_add(out, nd);
                                            kept = 1;
                                        } else if (rn->count > 1) {
                                            const char* raw = NULL;
                                            if (kty ==
                                                (int)LEPTRIS_NODE_TEXT)
                                                raw =
                                                    ((XPathTextNode*)nd)
                                                        ->content;
                                            XPathTextNode* tn = NULL;
                                            if (xq_keep_mark(raw)) {
                                                tn = xpath_synth_text(
                                                    raw,
                                                    strlen(raw));
                                            } else {
                                                char* s2 =
                                                    get_node_text(nd);
                                                tn = xpath_synth_text(
                                                    s2 ? s2 : "",
                                                    s2 ? strlen(s2)
                                                       : 0);
                                                free(s2);
                                            }
                                            if (tn)
                                                xpath_nodeset_add(out,
                                                                  tn);
                                            spread = 1;
                                        }
                                    }
                                }
                                if (!kept && !spread) {
                                        /* A single synthetic atomic
                                         * member keeps its type mark
                                         * (booleans stay falsy,
                                         * `instance of` probes see
                                         * numbers/dates). */
                                        int placed = 0;
                                        if (r->type ==
                                                XPATH_RESULT_NODESET &&
                                            r->value.nodeset_value &&
                                            r->value.nodeset_value
                                                    ->count == 1) {
                                            void* nd =
                                                r->value.nodeset_value
                                                    ->nodes[0];
                                            int kty =
                                                nd
                                                    ? (int)XPATH_NODE_TYPE(
                                                          nd)
                                                    : -1;
                                            if (kty ==
                                                (int)LEPTRIS_NODE_TEXT) {
                                                const char* raw =
                                                    ((XPathTextNode*)nd)
                                                        ->content;
                                                if (xq_keep_mark(raw)) {
                                                    XPathTextNode* tn =
                                                        xpath_synth_text(
                                                            raw,
                                                            strlen(
                                                                raw));
                                                    if (tn) {
                                                        xpath_nodeset_add(
                                                            out, tn);
                                                        placed = 1;
                                                    }
                                                }
                                            }
                                        }
                                        if (placed) {
                                            /* mark preserved */
                                        } else {
                                        /* Atomic returns render with
                                         * the XQuery number spelling
                                         * (xq_number_to_string), not
                                         * the libxml2-parity XPath
                                         * printer. */
                                        char* s =
                                            (r->type ==
                                                 XPATH_RESULT_NUMBER &&
                                             !r->is_int)
                                                ? xpath_number_to_string_xq(
                                                      r->value
                                                          .number_value)
                                                : xpath_to_string(r);
                                        XPathTextNode* tn =
                                            xpath_synth_text(
                                                s ? s : "",
                                                s ? strlen(s) : 0);
                                        free(s);
                                        if (tn)
                                            xpath_nodeset_add(out, tn);
                                        }
                                }
                                xpath_result_free(r);
                            }
                        } else {
                            /* a return expression that raised an error
                             * (NULL) must propagate it — not leave an
                             * empty result (#2612 XPTY0004 in FLWOR
                             * returns, enum/record param checks). */
                            err = 1;
                            break;
                        }
                        xq_unbind_all(ctx, q->clauses, q->nclauses);
                    }
                    if (err) {
                        xpath_nodeset_free(out);
                        xpath_result_free(result);
                        result = NULL;
                    } else if (adopted)
                        xpath_nodeset_free(out);
                    else
                        result->value.nodeset_value = out;
                }
            }
            for (size_t ti = 0; ti < n_tuples; ti++)
                xq_tuple_free(&tuples[ti]);
            free(tuples);
            free(counters);
        }
    }

    for (size_t i = 0; i < n_fn_contents; i++) free(fn_contents[i]);
    free(fn_contents);
    leptris_xp_decimal_format_free(df_list);
    ctx->xquery_decimal_formats = NULL;
    if (scratch_vs) {
        ctx->variable_set = NULL;
        xpath_variable_set_free(scratch_vs);
    }
    /* the #2154 declare-namespace bridge is eval-owned */
    if (ctx->ns_set) {
        leptris_xpath_ns_set_free((LeptrisXPathNsSet)ctx->ns_set);
        ctx->ns_set = NULL;
    }
    xpath_context_cleanup(ctx);
    /* #2183 error-code channel: a spec-defined dynamic error
     * (FOAR0001, XPDY0002, FODC0002, ...) rides out with the NULL
     * result so the XSD assertion lane can treat "the engine
     * assessed the expression and it raised" differently from "the
     * engine could not assess it". */
    if (out_error_code && error_code_cap) {
        if (!result && ctx->error_code[0])
            snprintf(out_error_code, error_code_cap, "%s",
                     ctx->error_code);
        else
            out_error_code[0] = 0;
    }
    /* Hoisted ctor wrapper (`<tag>{ FLWOR }</tag>`): the element
     * wraps the WHOLE FLWOR result sequence once (the hoist moved
     * it out of the per-tuple return). Element members serialize;
     * under a default element namespace the wrapper carries it. */
    if (result && q->wrap_tag &&
        leptris_xpath_result_type(result) == LEPTRIS_XPATH_NODESET) {
        size_t n = leptris_xpath_result_count(result);
        size_t tl = strlen(q->wrap_tag);
        size_t dnl = (ctx->xquery_default_ns &&
                      !strchr(q->wrap_tag, ':'))
                         ? strlen(ctx->xquery_default_ns)
                         : 0;
        size_t len = tl * 2 + 5 + n + (dnl ? dnl + 10 : 0);
        char** ser = (char**)calloc(n ? n : 1, sizeof(char*));
        if (!ser) return xpath_result_publish(result);
        for (size_t i = 0; i < n; i++) {
            LeptrisElement el = leptris_xpath_result_get(result, i);
            if (el)
                ser[i] = leptris_element_serialize(el, NULL);
            if (!ser[i]) {
                const char* v =
                    leptris_xpath_result_node_value(result, i);
                ser[i] = leptris_strdup(v ? v : "");
            }
            len += strlen(ser[i]);
        }
        char* s = (char*)malloc(len + 1);
        if (!s) {
            for (size_t i = 0; i < n; i++) leptris_free_string(ser[i]);
            free(ser);
            return xpath_result_publish(result);
        }
        size_t w2 = 0;
        memcpy(s + w2, "<", 1);
        w2 += 1;
        memcpy(s + w2, q->wrap_tag, tl);
        w2 += tl;
        if (dnl) {
            w2 += (size_t)snprintf(s + w2, len + 1 - w2,
                                   " xmlns=\"%s\"",
                                   ctx->xquery_default_ns);
        }
        s[w2++] = '>';
        for (size_t i = 0; i < n; i++) {
            LeptrisElement el = leptris_xpath_result_get(result, i);
            if (!el && i) s[w2++] = ' ';   /* text members join with
                                             * spaces (XQuery sequence
                                             * string form); elements
                                             * sit adjacent */
            size_t vl = strlen(ser[i]);
            memcpy(s + w2, ser[i], vl);
            w2 += vl;
            leptris_free_string(ser[i]);
        }
        free(ser);
        s[w2++] = '<';
        s[w2++] = '/';
        memcpy(s + w2, q->wrap_tag, tl);
        w2 += tl;
        s[w2++] = '>';
        s[w2] = 0;
        leptris_xpath_result_free(result);
        result = xpath_result_new(XPATH_RESULT_STRING);
        if (result)
            result->value.string_value = s;
        else
            free(s);
    }
    /* XQuery number spelling rides the result: NUMBER returns render
     * via the shortest round-trip E form in result_string (the
     * libxml2-parity XPath printer stays for the XPath surface). */
    if (result && result->type == XPATH_RESULT_NUMBER && !result->is_int)
        result->xq_spelling = 1;
    return xpath_result_publish(result);
}

/* ---- direct element constructors (TODO 11 slice B) ----
 *
 * Translated to the computed form before the XPath parser sees a
 * span: <n a="{E}">{C}</n> becomes
 * element n { attribute a { ...AVT... }, text { "..." }, (C) }.
 * Purely textual — balanced-tag scans that respect quotes. */

static void buf_put(Buf* b, const char* s, size_t n) {
    if (b->len + n + 1 > b->cap) {
        b->cap = b->cap ? b->cap * 2 : 64;
        while (b->len + n + 1 > b->cap) b->cap *= 2;
        b->s = (char*)realloc(b->s, b->cap);
    }
    if (!b->s) return;
    memcpy(b->s + b->len, s, n);
    b->len += n;
    b->s[b->len] = 0;
}

static void buf_str(Buf* b, const char* s) {
    buf_put(b, s, strlen(s));
}

/* Emit a text run as an XPath string literal (choosing the quote
 * character that does not occur in the run; both occurring is
 * split across a concat). */
static void buf_lit(Buf* b, const char* s, size_t n) {
    int sq = 0, dq = 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '\'') sq = 1;
        else if (s[i] == '"') dq = 1;
    }
    if (!sq) {
        buf_put(b, "'", 1);
        buf_put(b, s, n);
        buf_put(b, "'", 1);
    } else if (!dq) {
        buf_put(b, "\"", 1);
        buf_put(b, s, n);
        buf_put(b, "\"", 1);
    } else {
        buf_str(b, "concat(");
        for (size_t i = 0; i < n; i++) {
            if (i) buf_str(b, ", ");
            buf_put(b, s[i] == '\'' ? "\"" : "'", 1);
            buf_put(b, s + i, 1);
            buf_put(b, s[i] == '\'' ? "\"" : "'", 1);
        }
        buf_str(b, ")");
    }
}

static int xq_is_name_start(char c) {
    return isalpha((unsigned char)c) || c == '_' || c == ':';
}
static int xq_is_name_char(char c) {
    return isalnum((unsigned char)c) || c == '_' || c == '-' ||
           c == '.' || c == ':';
}

/* Emit an attribute value template: pre{E}post —> concat pieces. */
static void buf_avt(Buf* b, const char* s, size_t n) {
    int any = 0;
    int n_pieces = 0;
    Buf pieces = {0};
    size_t i = 0, lit = 0;
    while (i < n) {
        if (s[i] == '{') {
            if (i > lit) { buf_str(&pieces, any ? ", " : ""); buf_lit(&pieces, s + lit, i - lit); any = 1; }
            size_t j = i + 1;
            int depth = 1;
            while (j < n && depth) {
                if (s[j] == '{') depth++;
                else if (s[j] == '}') depth--;
                else if (s[j] == '\'' || s[j] == '"') {
                    char q = s[j++];
                    while (j < n && s[j] != q) j++;
                }
                if (depth) j++;
            }
            buf_str(&pieces, any ? ", " : "");
            buf_put(&pieces, "(", 1);
            buf_put(&pieces, s + i + 1, j > i + 1 ? j - (i + 1) : 0);
            buf_put(&pieces, ")", 1);
            any = 1;
            n_pieces++;
            i = j + 1;
            lit = i;
        } else i++;
    }
    if (lit < n) { buf_str(&pieces, any ? ", " : ""); buf_lit(&pieces, s + lit, n - lit); any = 1; n_pieces++; }
    if (!any) buf_str(b, "''");
    else if (n_pieces == 1) {
        buf_put(b, pieces.s, pieces.len);
    } else {
        /* concat needs >= 2 args (arity 2..n) */
        buf_str(b, "concat(");
        buf_put(b, pieces.s, pieces.len);
        buf_str(b, ", '')");
    }
    free(pieces.s);
}

static const char* xq_translate_element(const char* p, const char* e,
                                        Buf* out);

static void xq_translate_content(const char* s, const char* e, Buf* out);

static const char* xq_translate_element(const char* p, const char* e,
                                        Buf* out) {
    /* p at '<', tag name follows. */
    const char* tag = p + 1;
    const char* q = tag;
    while (q < e && xq_is_name_char(*q)) q++;
    size_t tnlen = (size_t)(q - tag);
    if (!tnlen) { buf_put(out, p, 1); return p + 1; }
    const char* gt = q;
    while (gt < e && *gt != '>') {
        if (*gt == '"' || *gt == '\'') {
            char qc = *gt++;
            while (gt < e && *gt != qc) gt++;
        }
        if (gt < e && *gt != '>') gt++;
    }
    if (gt >= e) { buf_put(out, p, (size_t)(e - p)); return e; }
    int self_closing = gt[-1] == '/';
    const char* attr_end = self_closing ? gt - 1 : gt;

    Buf ab = {0};
    const char* ap = q;
    while (ap < attr_end) {
        while (ap < attr_end && isspace((unsigned char)*ap)) ap++;
        if (ap >= attr_end) break;
        const char* an = ap;
        while (ap < attr_end && xq_is_name_char(*ap)) ap++;
        size_t anlen = (size_t)(ap - an);
        while (ap < attr_end && isspace((unsigned char)*ap)) ap++;
        if (ap >= attr_end) break;
        if (*ap != '=' || anlen == 0) { ap++; continue; }
        ap++;
        while (ap < attr_end && isspace((unsigned char)*ap)) ap++;
        if (ap >= attr_end) break;
        if (*ap != '"' && *ap != '\'') { ap++; continue; }
        char qc = *ap++;
        const char* av = ap;
        while (ap < attr_end && *ap != qc) ap++;
        if (ab.len) buf_str(&ab, ", ");
        buf_str(&ab, "attribute ");
        buf_put(&ab, an, anlen);
        buf_str(&ab, " { ");
        buf_avt(&ab, av, (size_t)(ap - av));
        buf_str(&ab, " }");
        ap++;
    }

    Buf cb = {0};
    const char* end;
    if (self_closing) {
        end = gt + 1;
    } else {
        const char* body = gt + 1;
        const char* close = body;
        int depth = 1;
        while (close < e) {
            if (*close == '<') {
                if (close + 1 < e && close[1] == '/' &&
                    (size_t)(e - close) > tnlen + 2 &&
                    strncmp(close + 2, tag, tnlen) == 0 &&
                    close[2 + tnlen] == '>') {
                    depth--;
                    if (!depth) break;
                } else if (close + 1 < e && xq_is_name_start(close[1])) {
                    const char* nq = close + 1;
                    while (nq < e && xq_is_name_char(*nq)) nq++;
                    if ((size_t)(nq - close - 1) == tnlen &&
                        strncmp(close + 1, tag, tnlen) == 0)
                        depth++;
                }
            } else if (*close == '"' || *close == '\'') {
                char qc = *close++;
                while (close < e && *close != qc) close++;
            }
            close++;
        }
        if (close >= e) {
            buf_put(out, p, (size_t)(e - p));
            free(ab.s);
            free(cb.s);
            return e;
        }
        xq_translate_content(body, close, &cb);
        end = close + 2 + tnlen + 1;   /* past </name> */
    }

    buf_str(out, "element ");
    buf_put(out, tag, tnlen);
    buf_str(out, " { ");
    if (ab.len) {
        buf_put(out, ab.s, ab.len);
        if (cb.len) buf_str(out, ", ");
    }
    if (cb.len) buf_put(out, cb.s, cb.len);
    buf_str(out, " }");
    free(ab.s);
    free(cb.s);
    return end;
}

/* Whitespace-only text strips in direct constructors (XQuery
 * default boundary-space handling). */
static int xq_ws_only(const char* s, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (!isspace((unsigned char)s[i])) return 0;
    return 1;
}

static void xq_translate_content(const char* s, const char* e, Buf* out) {
    const char* ts = s, *p = s;
    while (p < e) {
        if (*p == '{') {
            if (p > ts && !xq_ws_only(ts, (size_t)(p - ts))) {
                if (out->len) buf_str(out, ", ");
                buf_str(out, "text { ");
                buf_lit(out, ts, (size_t)(p - ts));
                buf_str(out, " }");
            }
            const char* j = p + 1;
            int depth = 1;
            while (j < e && depth) {
                if (*j == '{') depth++;
                else if (*j == '}') depth--;
                else if (*j == '\'' || *j == '"') {
                    char qc = *j++;
                    while (j < e && *j != qc) j++;
                } else if (*j == '<' && j + 1 < e &&
                           xq_is_name_start(j[1])) {
                    /* nested ctor: skip whole element so ctor-inner
                     * braces don't close the enclosing expr */
                    const char* ne = xq_elem_ctor_end(j, e);
                    if (!ne) break;
                    j = ne;
                    continue;
                }
                if (depth) j++;
            }
            if (out->len) buf_str(out, ", ");
            buf_put(out, "(", 1);
            {
                /* the enclosed expression may itself hold direct
                 * ctors (`<out>{ <g/> }</out>`) — splice recursively */
                char* spliced = xq_splice_ctors(p + 1, j);
                if (spliced) {
                    buf_str(out, spliced);
                    free(spliced);
                } else if (j > p + 1) {
                    buf_put(out, p + 1, (size_t)(j - (p + 1)));
                }
            }
            buf_put(out, ")", 1);
            p = j + 1;
            ts = p;
        } else if (*p == '<' && p + 1 < e &&
                   (p[1] == '!' || p[1] == '?') &&
                   xq_pi_comment_end(p, e)) {
            if (p > ts && !xq_ws_only(ts, (size_t)(p - ts))) {
                if (out->len) buf_str(out, ", ");
                buf_str(out, "text { ");
                buf_lit(out, ts, (size_t)(p - ts));
                buf_str(out, " }");
            }
            if (out->len) buf_str(out, ", ");
            xq_translate_pi_comment(p, e, out);
            p = xq_pi_comment_end(p, e);
            ts = p;
        } else if (*p == '<' && p + 1 < e && xq_is_name_start(p[1])) {
            if (p > ts && !xq_ws_only(ts, (size_t)(p - ts))) {
                if (out->len) buf_str(out, ", ");
                buf_str(out, "text { ");
                buf_lit(out, ts, (size_t)(p - ts));
                buf_str(out, " }");
            }
            if (out->len) buf_str(out, ", ");
            p = xq_translate_element(p, e, out);
            ts = p;
        } else if (xq_is_name_start(*p)) {
            /* Computed-ctor keyword followed by '{' (document {
             * ... }, text { ... }) or a name+'{' (element n { ... },
             * attribute n { ... }): pass the keyword verbatim and
             * recurse into the brace content so DIRECT constructors
             * inside it translate too (#684 — `document { <a/> }`
             * used to mangle into text). */
            const char* w = p;
            while (w < e && (xq_is_name_start(*w) ||
                             isalnum((unsigned char)*w) || *w == '-' ||
                             *w == '_' || *w == '.' || *w == ':'))
                w++;
            const char* gap = w;
            while (gap < e && isspace((unsigned char)*gap)) gap++;
            if (w < e && gap < e && *gap == '{' &&
                (((size_t)(w - p) == 8 &&
                  strncmp(p, "document", 8) == 0) ||
                 ((size_t)(w - p) == 4 &&
                  strncmp(p, "text", 4) == 0))) {
                if (p > ts && !xq_ws_only(ts, (size_t)(p - ts))) {
                    if (out->len) buf_str(out, ", ");
                    buf_str(out, "text { ");
                    buf_lit(out, ts, (size_t)(p - ts));
                    buf_str(out, " }");
                }
                if (out->len) buf_str(out, ", ");
                buf_put(out, p, (size_t)(w - p));
                buf_str(out, " { ");
                /* matching close brace, respecting nesting+quotes */
                const char* j = gap + 1;
                int depth = 1;
                while (j < e && depth) {
                    if (*j == '{') depth++;
                    else if (*j == '}') depth--;
                    else if (*j == '\'' || *j == '"') {
                        char qc = *j++;
                        while (j < e && *j != qc) j++;
                    }
                    if (depth) j++;
                }
                /* Fresh sub-buffer: the recursive translator emits
                 * its own leading separators against out->len. */
                Buf sub = {0};
                xq_translate_content(gap + 1, j, &sub);
                if (sub.len) buf_put(out, sub.s, sub.len);
                free(sub.s);
                buf_str(out, " }");
                p = (j < e) ? j + 1 : e;
                ts = p;
            } else if (w < e && gap < e && *gap == '{' &&
                       (((size_t)(w - p) == 7 &&
                             strncmp(p, "element", 7) == 0) ||
                        ((size_t)(w - p) == 9 &&
                         strncmp(p, "attribute", 9) == 0)) &&
                       gap != w /* a NAME must sit between */) {
                /* element NAME { ... } / attribute NAME { ... }:
                 * copy keyword+name, recurse the braces. */
                const char* nm = w;
                while (nm < e && (isalnum((unsigned char)*nm) ||
                                  *nm == '_' || *nm == '-' ||
                                  *nm == '.' || *nm == ':'))
                    nm++;
                const char* gap2 = nm;
                while (gap2 < e && isspace((unsigned char)*gap2)) gap2++;
                if (gap2 < e && *gap2 == '{' && nm > w) {
                    if (p > ts && !xq_ws_only(ts, (size_t)(p - ts))) {
                        if (out->len) buf_str(out, ", ");
                        buf_str(out, "text { ");
                        buf_lit(out, ts, (size_t)(p - ts));
                        buf_str(out, " }");
                    }
                    if (out->len) buf_str(out, ", ");
                    buf_put(out, p, (size_t)(nm - p));
                    buf_str(out, " { ");
                    const char* j = gap2 + 1;
                    int depth = 1;
                    while (j < e && depth) {
                        if (*j == '{') depth++;
                        else if (*j == '}') depth--;
                        else if (*j == '\'' || *j == '"') {
                            char qc = *j++;
                            while (j < e && *j != qc) j++;
                        }
                        if (depth) j++;
                    }
                    Buf sub = {0};
                    xq_translate_content(gap2 + 1, j, &sub);
                    if (sub.len) buf_put(out, sub.s, sub.len);
                    free(sub.s);
                    buf_str(out, " }");
                    p = (j < e) ? j + 1 : e;
                    ts = p;
                } else {
                    p++;
                }
            } else {
                p++;
            }
        } else {
            p++;
        }
    }
    if (e > ts && !xq_ws_only(ts, (size_t)(e - ts))) {
        if (out->len) buf_str(out, ", ");
        buf_str(out, "text { ");
        buf_lit(out, ts, (size_t)(e - ts));
        buf_str(out, " }");
    }
}
