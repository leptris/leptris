/* xpath/xpath_compiled.c — compiled XPath expressions
 * (TODO.bindings/03, issue #510 Tier 2).
 *
 * leptris_xpath_eval re-hashes the expression and re-checks the
 * process-wide AST/bytecode cache on every call. A compiled handle
 * pins its cache entry once and skips both steps — the hot-loop win
 * for bindings (issue #509's follow-up).
 *
 * Thread contract (mirrors the README Threading model): the pinned
 * entry is immutable; any number of threads may evaluate the same
 * handle concurrently against different documents. Free the handle
 * only after the last evaluation returns. */
#include "xpath_internal.h"
#include "../dom/document_node.h"
#include "parser.h"
#include "bytecode.h"
#include "evaluator_internal.h"
#include "xpath_variables.h"
#include "../leptris_internal.h"
#include "../../include/leptris.h"
#include <stdlib.h>
#include <string.h>

struct leptris_xpath_compiled {
    char* expr;
    size_t expr_len;
    XPathASTNode* ast;   /* canonical, pinned in the cache */
    /* #2460: the handle's OWN VM image, built lazily from `ast` — the
     * graph this handle pinned for its whole lifetime, so the image's
     * AST constants can never dangle. Published once (atomic CAS);
     * NULL until the first eval builds it. */
    LeptrisXPathBytecode* bc;
};

/* Portability per root_doc_map.h: __atomic on GCC/Clang, _Interlocked
 * on MSVC. The image is published ONCE, so ACQUIRE on the read pairs
 * with the publish's release and every reader either sees NULL (and
 * builds a private image) or a fully written image. */
#if defined(_MSC_VER)
#include <intrin.h>
static LeptrisXPathBytecode* compiled_bc_load(LeptrisXPathCompiled c) {
    return (LeptrisXPathBytecode*)_InterlockedCompareExchangePointer(
        (void* volatile*)&c->bc, NULL, NULL);
}
static LeptrisXPathBytecode* compiled_bc_publish(LeptrisXPathCompiled c,
                                                 LeptrisXPathBytecode* bc) {
    void* winner = _InterlockedCompareExchangePointer(
        (void* volatile*)&c->bc, bc, NULL);
    return winner ? (LeptrisXPathBytecode*)winner : bc;
}
#else
static LeptrisXPathBytecode* compiled_bc_load(LeptrisXPathCompiled c) {
    return __atomic_load_n(&c->bc, __ATOMIC_ACQUIRE);
}
/* Returns the image to run: ours, or a rival's that won the publish. */
static LeptrisXPathBytecode* compiled_bc_publish(LeptrisXPathCompiled c,
                                                 LeptrisXPathBytecode* bc) {
    LeptrisXPathBytecode* expected = NULL;
    if (__atomic_compare_exchange_n(&c->bc, &expected, bc, 0,
                                    __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
        return bc;
    return expected;
}
#endif

LEPTRIS_API LeptrisXPathCompiled leptris_xpath_compile(const char* expression) {
    if (!expression || !*expression) return NULL;
    size_t len = strlen(expression);

    /* #2572: an expression already in the process-wide AST cache
     * reuses the canonical AST — no re-parse, one pin. Stylesheet
     * compiles (and any repeated compile of the same select/AVT/test
     * expression) otherwise paid a full parse only to have
     * xpath_ast_cache_insert discard the twin afterwards. */
    {
        XPathCacheEntry cached;
        if (xpath_ast_cache_get(expression, len, &cached) && cached.ast) {
            struct leptris_xpath_compiled* hit =
                (struct leptris_xpath_compiled*)calloc(1, sizeof(*hit));
            if (!hit) {
                xpath_ast_cache_release(cached.ast);
                return NULL;
            }
            hit->expr_len = len;
            hit->expr = (char*)malloc(len + 1);
            if (!hit->expr) {
                xpath_ast_cache_release(cached.ast);
                free(hit);
                return NULL;
            }
            memcpy(hit->expr, expression, len);
            hit->expr[len] = '\0';
            hit->ast = cached.ast;
            return hit;
        }
    }

    struct leptris_xpath_compiled* c =
        (struct leptris_xpath_compiled*)calloc(1, sizeof(*c));
    if (!c) return NULL;
    c->expr_len = len;
    c->expr = (char*)malloc(len + 1);
    if (!c->expr) { free(c); return NULL; }
    memcpy(c->expr, expression, len);
    c->expr[len] = '\0';

    XPathParser* parser = xpath_parser_new(expression, len);
    if (!parser) { free(c->expr); free(c); return NULL; }
    XPathASTNode* ast = xpath_parse(parser);
    const char* parse_error = xpath_parser_error(parser);
    if (!ast || parse_error) {
        leptris_set_error(LEPTRIS_ERROR_XPATH_SYNTAX,
                          parse_error && parse_error[0]
                              ? parse_error : "XPath syntax error");
        xpath_parser_free(parser);
        free(c->expr); free(c);
        return NULL;
    }
    xpath_parser_free(parser);

    /* Insert returns the canonical (pinned) AST — a racing twin may
     * have won the slot; never keep using the private parse. */
    c->ast = xpath_ast_cache_insert(c->expr, len, ast);
    if (!c->ast) { free(c->expr); free(c); return NULL; }
    return c;
}

/* The handle-owned VM image (#2460). Before this, the bytecode lived
 * ONLY inside the process-wide 16-slot AST cache, and every eval had to
 * hash its expression, take the cache mutex and HIT a slot to get one.
 * A miss meant NO bytecode, and the caller fell back to the AST
 * interpreter — ~6x slower on transform workloads. Any process that
 * evaluated more than 16 distinct expressions in its lifetime
 * (serialbench's xml leg, a metanorma compile, any long-lived Nokogiri
 * session) therefore pushed every LATER transform permanently onto the
 * interpreter: the published "leptris 2.8x behind libxslt" xslt row
 * measured that cliff, not the engine.
 *
 * The image is built from THIS handle's pinned graph, so eviction from
 * the string cache now costs only the parse-sharing. The handle's own
 * pin (taken at insert, dropped in leptris_xpath_compiled_free) keeps
 * that graph alive for every image built from it — which also retires
 * the old cross-graph hazard the slot-shared image carried (the
 * bytecode's AST constants could belong to a graph the slot did not
 * own; see the finding-6 history in git). */
static struct leptris_xpath_result* compiled_eval_bc_pinned(
        LeptrisXPathCompiled compiled, XPathContext* xpath_ctx) {
    LeptrisXPathBytecode* bc = compiled_bc_load(compiled);
    if (!bc) {
        bc = leptris_xpath_compile_ast(compiled->ast);
        if (!bc) return NULL;   /* alloc/emit failure: interpreter */
        LeptrisXPathBytecode* image = compiled_bc_publish(compiled, bc);
        if (image != bc) leptris_xpath_bytecode_free(bc);  /* rival won */
        bc = image;
    }
    struct leptris_xpath_result* result =
        leptris_xpath_vm_run_bc(bc, xpath_ctx);
    if (!result) xpath_ctx->error_msg[0] = '\0';
    return result;
}

/* Run a compiled expression on a PREPARED context with the AST
 * INTERPRETER ONLY (no VM fast path) — for evaluation contexts the VM
 * does not know how to honour: the #2703 XSLT 2.0 xsl:function
 * absent-focus sentinel (context_node NULL / context_size 0) is
 * implemented by the interpreter paths (position()/last(), relative
 * paths), while the VM would silently answer from its defaults. */
struct leptris_xpath_result* leptris_xpath_compiled_eval_ast_in(
        LeptrisXPathCompiled compiled, XPathContext* xpath_ctx) {
    if (!compiled || !xpath_ctx || !xpath_ctx->document) return NULL;
    struct leptris_xpath_result* result =
        xpath_evaluate(xpath_ctx, compiled->ast);
    if (!result && xpath_ctx->error_msg[0]) {
        struct leptris_document* d = xpath_ctx->document;
        strncpy(d->last_error_message, xpath_ctx->error_msg,
                sizeof(d->last_error_message) - 1);
        d->last_error_message[sizeof(d->last_error_message) - 1] = '\0';
    }
    return result;
}

/* Run a compiled expression against a PREPARED context (the XSLT
 * bridge installs its own function registry + variable set before
 * calling this). VM fast path first; AST interpreter fallback. The
 * caller owns the context storage and is responsible for cleanup. */
struct leptris_xpath_result* leptris_xpath_compiled_eval_in(
        LeptrisXPathCompiled compiled, XPathContext* xpath_ctx) {
    if (!compiled || !xpath_ctx || !xpath_ctx->document) return NULL;
    struct leptris_xpath_result* result =
        compiled_eval_bc_pinned(compiled, xpath_ctx);
    if (!result) result = xpath_evaluate(xpath_ctx, compiled->ast);

    if (!result && xpath_ctx->error_msg[0]) {
        struct leptris_document* d = xpath_ctx->document;
        strncpy(d->last_error_message, xpath_ctx->error_msg,
                sizeof(d->last_error_message) - 1);
        d->last_error_message[sizeof(d->last_error_message) - 1] = '\0';
    }
    return result;
}

struct leptris_xpath_result* leptris_xpath_compiled_eval_plain(
        LeptrisXPathCompiled compiled, LeptrisDocument doc,
        LeptrisElement context) {
    if (!compiled || !doc) return NULL;

    LeptrisElement context_elem =
        context ? context : (LeptrisElement)leptris_document_get_node(doc);
    if (!context_elem) return NULL;

    XPathContext ctx_storage;
    XPathContext* xpath_ctx = &ctx_storage;
    xpath_context_init(xpath_ctx, doc, context_elem);
    if (!xpath_ctx->document) return NULL;

    struct leptris_xpath_result* result =
        leptris_xpath_compiled_eval_in(compiled, xpath_ctx);

    xpath_context_cleanup(xpath_ctx);
    return result;
}

LEPTRIS_API LeptrisXPathResult leptris_xpath_compiled_eval(
        LeptrisXPathCompiled compiled, LeptrisDocument doc,
        LeptrisElement context) {
    return xpath_result_publish(
        leptris_xpath_compiled_eval_plain(compiled, doc, context));
}

/* TODO.engine/02: the context-carrying variants. The ns/vars routes
 * run the direct evaluator (VM fast paths skip prefixed name tests),
 * so these evaluate the pinned AST with ns_set / variable_set
 * installed — the same semantics as leptris_xpath_eval_ns /
 * leptris_xpath_eval_with_vars_context, minus the re-parse. pos is
 * the caller's in-flight node-list position (§12.4 position()); the
 * wrappers pass 1 (the XPath default context position). */
static struct leptris_xpath_result* compiled_eval_context(
        LeptrisXPathCompiled compiled, LeptrisDocument doc,
        LeptrisElement context, struct leptris_xpath_ns_map* ns,
        XPathVariableSet* vars, size_t pos, size_t size) {
    if (!compiled || !doc) return NULL;

    LeptrisElement context_elem =
        context ? context : (LeptrisElement)leptris_document_get_node(doc);
    if (!context_elem) return NULL;

    XPathContext ctx_storage;
    XPathContext* xpath_ctx = &ctx_storage;
    xpath_context_init(xpath_ctx, doc, context_elem);
    if (!xpath_ctx->document) return NULL;

    xpath_ctx->ns_set = ns;
    xpath_ctx->variable_set = vars;
    xpath_ctx->context_position = pos;
    xpath_ctx->context_size = size ? size : 1;

    /* VM fast path first (issue #564): the VM's name matcher is
     * namespace-aware and the absolute folds lower prefixed tests
     * through the local-name bucket + URI verification, so ns-bound
     * expressions ride the same index-backed paths as plain ones.
     * The bytecode comes from the shared per-expression cache.
     *
     * Variable-bound expressions ride it too (#565): $var
     * references compile to BC_FALLBACK_EVAL subtrees that evaluate
     * with THIS context, so bindings resolve, and a fused
     * name[attr=$var] predicate runs on the index-backed opcode.
     * The earlier bug-76 divergence was the position-predicate
     * absolute tail — which never merged; position predicates on
     * absolute paths stay on the interpreter path. */
    struct leptris_xpath_result* result =
        compiled_eval_bc_pinned(compiled, xpath_ctx);
    if (!result)
        result = xpath_evaluate(xpath_ctx, compiled->ast);

    if (!result && xpath_ctx->error_msg[0]) {
        strncpy(doc->last_error_message, xpath_ctx->error_msg,
                sizeof(doc->last_error_message) - 1);
        doc->last_error_message[sizeof(doc->last_error_message) - 1] = '\0';
    }

    xpath_context_cleanup(xpath_ctx);
    return result;
}

LEPTRIS_API LeptrisXPathResult leptris_xpath_compiled_eval_ns(
        LeptrisXPathCompiled compiled, LeptrisDocument doc,
        LeptrisElement context, LeptrisXPathNsSet ns) {
    return xpath_result_publish(compiled_eval_context(
        compiled, doc, context, (struct leptris_xpath_ns_map*)ns, NULL,
        1, 1));
}

/* Combined ns + vars entry (public, issue 608): prefixed tests plus
 * $var references in one compiled call. */
LEPTRIS_API LeptrisXPathResult leptris_xpath_compiled_eval_ns_vars(
        LeptrisXPathCompiled compiled, LeptrisDocument doc,
        LeptrisElement context, LeptrisXPathNsSet ns,
        LeptrisXPathVariableSet variables) {
    return xpath_result_publish(compiled_eval_context(
        compiled, doc, context, (struct leptris_xpath_ns_map*)ns,
        (XPathVariableSet*)variables, 1, 1));
}

/* Full-context eval for the XSLT engine: the VM fast path when
 * neither ns nor vars are bound (identical semantics to
 * leptris_xpath_compiled_eval), the AST interpreter otherwise, and
 * the context position carries the in-flight node-list position so
 * position() (§12.4) reflects the for-each / apply-templates
 * iteration instead of the XPath default 1. */
struct leptris_xpath_result* leptris_xpath_compiled_eval_ctx(
        LeptrisXPathCompiled compiled, LeptrisDocument doc,
        LeptrisElement context, struct leptris_xpath_ns_map* ns,
        XPathVariableSet* vars, size_t pos, size_t size) {
    if (!compiled || !doc) return NULL;
    if (ns || vars)
        return compiled_eval_context(compiled, doc, context, ns, vars,
                                     pos, size);

    LeptrisElement context_elem =
        context ? context : (LeptrisElement)leptris_document_get_node(doc);
    if (!context_elem) return NULL;

    XPathContext ctx_storage;
    XPathContext* xpath_ctx = &ctx_storage;
    xpath_context_init(xpath_ctx, doc, context_elem);
    if (!xpath_ctx->document) return NULL;
    xpath_ctx->context_position = pos;
    xpath_ctx->context_size = size ? size : 1;

    struct leptris_xpath_result* result =
        leptris_xpath_compiled_eval_in(compiled, xpath_ctx);

    xpath_context_cleanup(xpath_ctx);
    return result;
}

LEPTRIS_API LeptrisXPathResult leptris_xpath_compiled_eval_vars(
        LeptrisXPathCompiled compiled, LeptrisDocument doc,
        LeptrisElement context, LeptrisXPathVariableSet variables) {
    return xpath_result_publish(compiled_eval_context(
        compiled, doc, context, NULL, (XPathVariableSet*)variables, 1, 1));
}

/* xslt_exec.c §11.4 global-variable dependency resolver: visit every
 * XPATH_AST_VARIABLE_REFERENCE name in the pinned AST. Read-only —
 * the AST is the canonical cache graph shared across handles. */
static int walk_ast_vars(const XPathASTNode* n,
                         int (*visit)(void* ud, const char* name),
                         void* ud) {
    if (!n) return 0;
    if (n->type == XPATH_AST_VARIABLE_REFERENCE && n->value) {
        int r = visit(ud, n->value);
        if (r) return r;
    }
    for (size_t i = 0; i < n->child_count; i++) {
        int r = walk_ast_vars(n->children[i], visit, ud);
        if (r) return r;
    }
    return 0;
}

int xpath_compiled_walk_vars(struct leptris_xpath_compiled* compiled,
                             int (*visit)(void* ud, const char* name),
                             void* ud) {
    if (!compiled || !compiled->ast || !visit) return 0;
    return walk_ast_vars(compiled->ast, visit, ud);
}

LEPTRIS_API const char* leptris_xpath_compiled_text(LeptrisXPathCompiled compiled) {
    return compiled ? compiled->expr : NULL;
}

LEPTRIS_API void leptris_xpath_compiled_free(LeptrisXPathCompiled compiled) {
    if (!compiled) return;
    /* The image's constants reference `ast`, so it dies first — the
     * pin below is what keeps that graph addressed. */
    if (compiled->bc) leptris_xpath_bytecode_free(compiled->bc);
    xpath_ast_cache_release(compiled->ast);
    free(compiled->expr);
    free(compiled);
}
