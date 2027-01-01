/* evaluator.h - XPath evaluator API
 * Copyright (c) 2024, Ribose Inc.
 *
 * Pure C implementation of XPath 1.0 evaluator.
 * Provides evaluation of XPath expressions against DOM trees.
 */

#ifndef XPATH_EVALUATOR_H
#define XPATH_EVALUATOR_H

#include "../leptris_internal.h"
#include "parser.h"

/* If no public leptris/types.h was included earlier in this TU,
 * provide the public opaque-typedef set under the canonical guard
 * (matches leptris.h / dom/element.h).  Including the public header
 * later is then a no-op rather than a C99 typedef-redefinition. */
#ifndef LEPTRIS_INTERNAL_TYPES_DEFINED
#define LEPTRIS_INTERNAL_TYPES_DEFINED
typedef struct leptris_node*            LeptrisNodeRef;
typedef struct leptris_document*        LeptrisDocument;
typedef struct leptris_element*         LeptrisElement;
typedef struct leptris_attribute*       LeptrisAttribute;
typedef struct leptris_doctype*         LeptrisDoctype;
typedef const char*                    LeptrisNamespace;
typedef struct leptris_xpath_result*    LeptrisXPathResult;
typedef struct leptris_relaxng* LeptrisRelaxNG;
typedef struct leptris_xsd_schema* LeptrisXsdSchema;
#endif

/* ============================================================================
 * Types from leptris_internal.h
 * ============================================================================ */

/* XPathContext, XPathNodeSet, XPathResult are defined in leptris_internal.h */

/* ============================================================================
 * Context Management
 * ============================================================================ */

/**
 * Create new XPath evaluation context
 *
 * @param document Document to evaluate against
 * @param context_node Current context node
 * @return New context, or NULL on error
 */
XPathContext* xpath_context_new(struct leptris_document* document,
                                LeptrisElement context_node);

/* Resolve an EXPRESSION name-test prefix to a namespace URI:
 * explicit bindings first; then the libxml2/nokogiri quirk — the
 * reserved xmlns: prefix resolves to the in-scope DEFAULT
 * namespace of the evaluation context (leptris-ruby#469). Safe to
 * hijack: no valid document carries an element literally prefixed
 * xmlns:, so a conformant query can never need it for anything
 * else. NULL when the prefix is unbound and not xmlns:. */
const char* xpath_expr_prefix_uri(XPathContext* ctx,
                                  const char* prefix,
                                  size_t prefix_len);

/**
 * Free XPath context
 *
 * @param context Context to free
 */
void xpath_context_free(XPathContext* context);

/* TODO 163: stack-allocatable init/cleanup pair. Use these when
 * the caller holds the context for the duration of one eval and
 * can place the struct on the stack — eliminates one malloc/free
 * pair per leptris_xpath_eval. Storage must outlive any pointers
 * derived from `context` until cleanup is called. */
void xpath_context_init(XPathContext* storage,
                        struct leptris_document* document,
                        LeptrisElement context_node);
void xpath_context_cleanup(XPathContext* context);

/**
 * Get error message from context
 *
 * @param context Context to query
 * @return Error message, or NULL if no error
 */
const char* xpath_context_error(XPathContext* context);

/* ============================================================================
 * NodeSet Management
 * ============================================================================ */

/**
 * Create new nodeset
 *
 * @return New nodeset, or NULL on error
 */
XPathNodeSet* xpath_nodeset_new(void);

/**
 * Create new nodeset with pre-allocated capacity
 *
 * @param capacity Initial capacity
 * @return New nodeset, or NULL on error
 */
XPathNodeSet* xpath_nodeset_new_with_capacity(size_t capacity);

/**
 * Free nodeset
 *
 * @param nodeset Nodeset to free
 */
void xpath_nodeset_free(XPathNodeSet* nodeset);
void xpath_nodeset_dispose_node(void* node);

/**
 * Get nodeset count
 *
 * @param nodeset Nodeset to query
 * @return Number of nodes in set
 */
size_t xpath_nodeset_count(XPathNodeSet* nodeset);

/**
 * Get node from nodeset (returns typed node pointer)
 *
 * @param nodeset Nodeset to query
 * @param index Index of node (0-based)
 * @return Typed node pointer (void*), or NULL if out of bounds
 * @note Cast to appropriate type using XPATH_NODE_TYPE macro
 */
void* xpath_nodeset_get(XPathNodeSet* nodeset, size_t index);

/**
 * Add typed node to nodeset
 *
 * @param nodeset Nodeset to add to
 * @param node Typed node pointer to add (element or attribute)
 */
void xpath_nodeset_add(XPathNodeSet* nodeset, void* node);

/**
 * Detach a nodeset from a shared (copy-on-write) item array.
 * #2475: xpath_nodeset_deep_copy shares the heap item array in O(1);
 * a mutating operation materializes a private array here first.
 *
 * @param nodeset Nodeset to unshare
 * @return 1 when the set owns a private array (or was already
 *         private), 0 on allocation failure
 */
int xpath_nodeset_unshare(XPathNodeSet* nodeset);

/**
 * Ensure room for at least `need` members (bulk sequence append).
 * Detaches from a shared array first if needed.
 *
 * @param nodeset Nodeset to grow
 * @param need Minimum capacity required
 * @return 1 on success, 0 on allocation failure / size guard
 */
int xpath_nodeset_reserve(XPathNodeSet* nodeset, size_t need);

/**
 * Append a member to an append-only sequence under construction
 * (#2475). When the set is a copy-on-write tail whose shared block
 * owns synthetic text and has not yet claimed the slot (count ==
 * block used), the pointer is written in place — amortized O(1) over a
 * growing sequence (a capacity doubling copies the prefix once).
 * Otherwise it falls back to xpath_nodeset_add (unshare + append).
 * The caller must keep ownership flags consistent (owns_synthetic_text
 * already set on the set/block for an owned synthetic member).
 *
 * @param nodeset Sequence nodeset to append to
 * @param node Typed node pointer to append
 */
void xpath_nodeset_append_tail(XPathNodeSet* nodeset, void* node);

/* ============================================================================
 * Result Management
 * ============================================================================ */

/**
 * Create new XPath result
 *
 * @param type Result type
 * @return New result, or NULL on error
 */
struct leptris_xpath_result* xpath_result_new(XPathResultType type);

/**
 * Free XPath result
 *
 * @param result Result to free
 */
void xpath_result_free(struct leptris_xpath_result* result);

/**
 * Hand a result to a caller: a nodeset that owns synthetic members and
 * also carries document nodes lists its owned members explicitly and
 * drops the per-kind flags, so releasing it never reads a member.
 *
 * @param result Result about to leave the engine
 * @return The same result
 */
struct leptris_xpath_result* xpath_result_publish(
    struct leptris_xpath_result* result);

/* ============================================================================
 * Type Conversions (XPath 1.0 spec section 4)
 * ============================================================================ */

/**
 * Convert result to boolean
 *
 * @param result Result to convert
 * @return Boolean value (0 or 1)
 */
int xpath_to_boolean(struct leptris_xpath_result* result);

/**
 * Convert result to number
 *
 * @param result Result to convert
 * @return Number value (NAN if conversion fails)
 */
double xpath_to_number(struct leptris_xpath_result* result);

/**
 * Convert result to string
 *
 * @param result Result to convert
 * @return String value (caller must free), or NULL on error
 */
char* xpath_to_string(struct leptris_xpath_result* result);

/* ============================================================================
 * Evaluation
 * ============================================================================ */

/**
 * Evaluate XPath expression
 *
 * @param context Evaluation context
 * @param ast Parsed AST to evaluate
 * @return Result of evaluation, or NULL on error
 */
struct leptris_xpath_result* xpath_evaluate(XPathContext* context,
                                           XPathASTNode* ast);

/* ---- intra-library: the static function-resolution law ------------
 * The compile-time XPST0017 sweep (#2184 d4_3_15si04 — an assert
 * test naming an unknown function fails the SCHEMA) resolves names
 * through the SAME rules the evaluator applies at call time: the
 * standard registry (functions + xs: constructors), the prebound
 * prefixes (fn/xs/math/map/array/err), and any prefix bound to a
 * function namespace. These two accessors expose the evaluator's
 * tables so the sweep never drifts from call-time resolution. */

/* The namespace URI a prebound prefix designates (fn, xs, math,
 * map, array, err), or NULL when the prefix is not prebound. */
const char* xpath_function_ns_for_prefix(const char* prefix);

/* Whether a namespace URI's local names resolve through the
 * standard registry when a prefix binds them (the fn/xs/math/map/
 * array/err families plus the XSLT/EXSLT extension namespaces). */
int xpath_uri_is_function_ns(const char* uri);

/* The canonical registry prefix for a known extension-function
 * namespace (e.g. http://exslt.org/strings -> "str",
 * http://xml.apache.org/xalan -> "xalan"), or NULL when the URI is not
 * a registered extension namespace (#2693). */
const char* xpath_function_ns_canonical_prefix(const char* uri);

#endif /* XPATH_EVALUATOR_H */