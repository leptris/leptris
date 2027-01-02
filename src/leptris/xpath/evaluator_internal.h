/* evaluator_internal.h - Internal declarations for XPath evaluator
 * Copyright (c) 2024, Ribose Inc.
 *
 * Shared declarations between evaluator implementation files.
 */

#ifndef XPATH_EVALUATOR_INTERNAL_H
#define XPATH_EVALUATOR_INTERNAL_H

#include "evaluator.h"
#include "parser.h"
#include "xpath_variables.h"
#include "../dom/node.h"  /* LeptrisNode for matches_node_test (TODO 109) */

/* Cache-line phase pinning for the evaluator hot set (#2194).
 *
 * The PGO row gate (pgo.yml) compares USE against OFF per row. The
 * functions/axes rows spend ~2/3 of their time in a handful of
 * functions here (matches_node_test, evaluate_step, xpath_nodeset_add,
 * apply_axis + callees — callgrind, Ir shares 8-12% each). These are
 * byte-identical between the two builds; only their absolute .so
 * placement moves. GCC's per-TU codegen sizes upstream of this block
 * (parser.c, xsd/compile.c grew in #2200) shift every downstream
 * object, and a shift that is not a multiple of the cache line
 * re-rolls where each hot loop starts inside a line — measured as a
 * swing between -0.1% and +8% on the SAME hardware between two
 * independent trainings (#2201's proof vs flip-check tables).
 *
 * Pinning the entry of each dominant hot function to a line boundary
 * freezes its intra-line phase in EVERY build (OFF included), so
 * USE-vs-OFF measures the profile-guided code transform alone
 * (callgrind: USE executes 7.45% fewer instructions on the functions
 * row) instead of an alignment lottery. Padding cost: <=63 bytes per
 * pinned function. */
#if defined(__GNUC__) || defined(__clang__)
#define LEPTRIS_CACHELINE_ALIGNED __attribute__((aligned(64)))
#else
#define LEPTRIS_CACHELINE_ALIGNED
#endif

/* Forward declarations for internal functions */

/* From evaluator_types.c */
int xpath_to_boolean(struct leptris_xpath_result* result);
double xpath_to_number(struct leptris_xpath_result* result);
char* xpath_to_string(struct leptris_xpath_result* result);
char* get_node_text(void* node);
/* #2463: read-only string-value — NULL when it would have to be built. */
const char* xpath_node_text_borrowed(void* node);
char* xpath_number_to_string(double number);
char* xpath_number_to_string_xq(double number);
char* xpath_number_to_string_xq_typed(double number, int float_prec);
char* xpath_int_to_string(long long v);

/* From evaluator_types.c — true when the numeric atom is xs:float
 * (scalar typed-atom tag or the single synthetic \x03F member).
 * Numeric functions copy this onto their results so the final
 * spelling renders at float precision. */
int xpath_result_is_float(const struct leptris_xpath_result* r);

/* From evaluator_operators.c — synthetic sequence members and the
 * storage-independent nodeset copy (let unwind safety). */
XPathTextNode* xpath_synth_text(const char* content, size_t len);
/* One-item atomic carrier: wrap a scalar result as the synthetic
 * \x03-marked text node the sequence folds use, so a filter
 * expression over a single atomic item (`1[. = 1]`) gives the
 * predicate focus `.` the atom itself. NULL for non-atomic results. */
XPathTextNode* xpath_atomic_carrier(XPathContext* ctx,
                                    const struct leptris_xpath_result* r);
/* From evaluator_path.c — evaluate one predicate for one candidate
 * item (exported for the atomic-sequence filter path). */
int xpath_eval_predicate_for_node(XPathContext* ctx, void* node,
                                  XPathASTNode* predicate,
                                  size_t proximity_position,
                                  size_t context_size);
XPathNodeSet* xpath_nodeset_deep_copy(const XPathNodeSet* src);
XPathNodeSet* xpath_map_fn_over(XPathContext* ctx, XPathNodeSet* ns,
                                XPathASTNode* fc);
/* Item-preserving simple map (`!`): the RHS evaluates per member
 * with the focus bound and ALL result members append in order —
 * nodes stay nodes (unlike the fn-step string map). */
XPathNodeSet* xpath_map_items_over(XPathContext* ctx, XPathNodeSet* ns,
                                   XPathASTNode* expr);

/* Fast inline nodeset_add (TODO 135). Internal-only; callers must
 * guarantee well-formed nodeset. See evaluator.c for the contract. */
void xpath_nodeset_add_fast(struct xpath_nodeset* nodeset, void* node);

/* #2486: cached-TLS free-list entry points (evaluator.c). Callers
 * with an XPathContext pass ctx->tls — the block address was resolved
 * once at context init, so alloc/free skip the per-access
 * tlv_get_addr thunk. Bare (context-less) callers keep the
 * xpath_nodeset_new/free, xpath_result_new/free exports. */
XPathNodeSet* xpath_nodeset_new_with_capacity_tls(XPathTlsBlock* tls,
                                                  size_t capacity);
void xpath_nodeset_free_tls(XPathTlsBlock* tls, XPathNodeSet* nodeset);
void xpath_nodeset_dispose_node_tls(XPathTlsBlock* tls, void* node);
struct leptris_xpath_result* xpath_result_new_tls(XPathTlsBlock* tls,
                                                  XPathResultType type);
void xpath_result_free_tls(XPathTlsBlock* tls,
                           struct leptris_xpath_result* result);

static inline XPathTlsBlock* xpath_ctx_tls(XPathContext* ctx) {
    return (ctx && ctx->tls) ? ctx->tls : xpath_tls_block();
}
static inline XPathNodeSet* xpath_nodeset_new_ctx(XPathContext* ctx) {
    return xpath_nodeset_new_with_capacity_tls(xpath_ctx_tls(ctx),
                                               XPATH_NODESET_INLINE_CAPACITY);
}
static inline void xpath_nodeset_free_ctx(XPathContext* ctx,
                                          XPathNodeSet* ns) {
    xpath_nodeset_free_tls(xpath_ctx_tls(ctx), ns);
}
static inline void xpath_nodeset_dispose_node_ctx(XPathContext* ctx,
                                                  void* node) {
    xpath_nodeset_dispose_node_tls(xpath_ctx_tls(ctx), node);
}
static inline struct leptris_xpath_result* xpath_result_new_ctx(
        XPathContext* ctx, XPathResultType type) {
    return xpath_result_new_tls(xpath_ctx_tls(ctx), type);
}
static inline void xpath_result_free_ctx(XPathContext* ctx,
                                         struct leptris_xpath_result* r) {
    xpath_result_free_tls(xpath_ctx_tls(ctx), r);
}

/* #2486: 1 when a synthetic attribute node may borrow its strings from
 * the document owning `owner` — 0 when that document is eval-owned
 * (ctx->owned_docs, freed by xpath_context_cleanup) and the borrow
 * could outlive it. Callers fall back to owned copies on 0. */
int xpath_attr_borrow_allowed(XPathContext* ctx, LeptrisElement owner);

/* From evaluator_axes.c */
XPathNodeSet* apply_axis(XPathContext* ctx, LeptrisNode* node,
                         XPathAxisType axis_id, XPathASTNode* test);
XPathAxisType xpath_axis_from_name(const char* name);

/* From xpath_public.c: expression-prefix -> URI lookup in the
 * external namespace bindings (NULL when unbound). */
struct leptris_xpath_ns_map;
const char* leptris_xpath_ns_lookup(const struct leptris_xpath_ns_map* m,
                                    const char* prefix, size_t prefix_len);

/* From evaluator_operators.c */
struct leptris_xpath_result* evaluate_operator(XPathContext* ctx,
                                              XPathASTNode* ast);
/* Sort a nodeset into true document order (descending if reverse).
 * Issue #485. Defined in evaluator_path.c. */
int xpath_nodeset_sort_doc_order(XPathContext* ctx, XPathNodeSet* ns,
                                 int reverse);
/* #1842 Track C: parse-time byte-offset doc-order key — valid ONLY
 * while the document is unmutated (mutation_version == 0). The
 * fused union merge (vm.c) merges its two doc-ordered runs with it,
 * no sort. Defined in evaluator_path.c. */
int xpath_doc_order_offset_key(void* node, uint64_t* out);

/* From evaluator_path.c */
struct leptris_xpath_result* evaluate_location_path(XPathContext* ctx,
                                                   XPathASTNode* path);
struct leptris_xpath_result* evaluate_step(XPathContext* ctx,
                                          XPathASTNode* step,
                                          XPathNodeSet* input);
int matches_node_test(XPathContext* ctx, LeptrisNode* node,
                     XPathASTNode* test);
/* #2685 S4: schema-attribute(QName) node test against a synthetic
 * attribute node — QName match + an assessed attribute type in the
 * schema-aware type map. */
int xpath_schema_attr_matches(XPathContext* ctx, void* node,
                              XPathASTNode* test);
/* #2784: attribute Test matcher shared by the synthetic attribute
 * node test and the attribute axis (name + optional assessed type). */
int xpath_attr_kind_test_matches(XPathContext* ctx, const void* owner,
                                 const char* alocal, size_t alocal_len,
                                 const char* ans,
                                 const char* afull, size_t afull_len,
                                 XPathASTNode* test);
XPathNodeSet* apply_predicates(XPathContext* ctx, XPathNodeSet* nodes,
                               XPathASTNode** predicates, size_t pred_count);

/* Main expression evaluator (in evaluator.c) */
struct leptris_xpath_result* evaluate_expr(XPathContext* ctx, XPathASTNode* ast);

/* Marker-aware atomic eq over raw item strings (evaluator_operators.c). */
int leptris_atom_seq_eq_n(const char* a, const char* b, int nan_equal);

/* Exact XPath 4.0 numeric comparison across decimal/integer and
 * double/float operands: the floating operand is converted to a
 * decimal without loss of precision (XPath 4.0 §3.4 coercion rules /
 * §4.11.1 value comparisons). kind: 'D' decimal/integer (lex may be
 * NULL, then dval is used), 'O' double, 'F' float. Defined in
 * functions_ext31.c. Returns -2 when either operand is NaN
 * (unordered), otherwise -1/0/1. */
int xpath_num40_cmp(double a, const char* alex, char akind,
                    double b, const char* blex, char bkind);

/* Typed-scalar carrier conversion for predicates (evaluator_path.c):
 * takes ownership; single numeric-marker carriers become NUMBER. */
struct leptris_xpath_result* leptris_pred_scalar_convert(
    struct leptris_xpath_result* r);

/* xs:time lexical -> timezone-normalized seconds (cycle = mod 86400
 * for equality; linear = unbounded for ordering); either out may be
 * NULL. Returns 0 when s is not a time lexical. */
int leptris_time_norm_seconds(const char* s, double* cycle,
                              double* linear);

/* Direct function-call entry for the VM (TODO 120 Phase F).
 * Identical semantics to invoking evaluate_expr on a FUNCTION_CALL
 * AST, but skips the AST-type switch in evaluate_expr. The handler
 * evaluates arguments itself via evaluate_expr, so callers must not
 * pre-evaluate args. */
struct leptris_xpath_result* evaluate_function_call_inline(XPathContext* ctx,
                                                           XPathASTNode* ast);

/* Bytecode VM entry point (TODO 120 Phase D — in vm.c).
 * Compiles the AST to bytecode and runs the VM interpreter.
 * For literals, avoids the AST dispatch overhead.
 * For complex expressions, delegates to evaluate_expr via
 * BC_FALLBACK_EVAL. */
struct leptris_xpath_result* leptris_xpath_vm_eval(XPathASTNode* ast,
                                                  XPathContext* ctx);

/* Run an already-compiled bytecode (TODO 120 Phase F). Avoids the
 * compile cost when the caller has cached the bytecode (typically
 * via xpath_ast_cache_get_bc / xpath_ast_cache_store_bc). */
struct LeptrisXPathBytecode;  /* forward; full definition in bytecode.h */
struct leptris_xpath_result* leptris_xpath_vm_run_bc(struct LeptrisXPathBytecode* bc,
                                                    XPathContext* ctx);

/* Run a compiled expression against a PREPARED context (the XSLT
 * bridge installs its own function registry + variable set before
 * calling this). VM fast path first; AST interpreter fallback. The
 * caller owns the context storage and is responsible for cleanup. */
struct leptris_xpath_result* leptris_xpath_compiled_eval_in(
    LeptrisXPathCompiled compiled, XPathContext* ctx);

/* AST-interpreter-only evaluation on a PREPARED context (#2703: the
 * XSLT 2.0 xsl:function absent-focus sentinel — context_node NULL,
 * context_size 0 — is honoured by the interpreter paths, not the VM
 * fast path). Same error bookkeeping as eval_in. */
struct leptris_xpath_result* leptris_xpath_compiled_eval_ast_in(
    LeptrisXPathCompiled compiled, XPathContext* ctx);

/* Combined ns + vars eval is PUBLIC now (issue 608):
 * leptris_xpath_compiled_eval_ns_vars in leptris.h. */

/* Full-context eval (xslt_eval): VM fast path when neither ns nor
 * vars are bound; pos is the caller's in-flight node-list position
 * (§12.4 position() — for-each / apply-templates iteration). */
struct leptris_xpath_result* leptris_xpath_compiled_eval_ctx(
    LeptrisXPathCompiled compiled, LeptrisDocument doc,
    LeptrisElement context, struct leptris_xpath_ns_map* ns,
    XPathVariableSet* vars, size_t pos, size_t size);

/* The plain compiled eval, unpublished (leptris-ruby#702): the result
 * keeps its nodeset's per-kind ownership flags, which the
 * batch-context lane transfers into its merged set. Only entry points
 * that hand a result to a library client publish. */
struct leptris_xpath_result* leptris_xpath_compiled_eval_plain(
    LeptrisXPathCompiled compiled, LeptrisDocument doc,
    LeptrisElement context);

/* Namespace support (in evaluator.c) */
const char* xpath_context_resolve_prefix(XPathContext* context,
                                         const char* prefix);

#endif /* XPATH_EVALUATOR_INTERNAL_H */