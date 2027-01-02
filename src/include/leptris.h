/* libleptris - Pure C XML/XPath library
 * Copyright (c) 2024, Ribose Inc.
 * All rights reserved.
 *
 * Public API header - No Ruby dependencies
 */

#ifndef LIBLEPTRIS_H
#define LIBLEPTRIS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Export macro for Windows DLL support and binding generators.
 *
 * On Unix the build sets default symbol visibility to hidden
 * (CMAKE_C_VISIBILITY_PRESET=hidden in CMakeLists.txt); LEPTRIS_API
 * opts back into default visibility for the public surface.
 * Internal helpers stay hidden and never appear in the .so export
 * table. See TODO 80.
 *
 * When LEPTRIS_FOR_BINDGEN is defined (by bindgen/cffi/ctypes),
 * the macro expands to nothing so the header parses cleanly.
 * See TODO 84. */
#ifdef LEPTRIS_FOR_BINDGEN
#define LEPTRIS_API
#else
#ifndef LEPTRIS_API
#  ifdef _WIN32
#    ifdef LEPTRIS_BUILD_SHARED
#      define LEPTRIS_API __declspec(dllexport)
#    elif defined(LEPTRIS_BUILDING_DLL)
       /* CMake defines LEPTRIS_BUILDING_DLL (not LEPTRIS_BUILD_SHARED)
        * on the leptris_shared target — accept both so the DLL
        * actually exports its symbols (issue #278). */
#      define LEPTRIS_API __declspec(dllexport)
#    elif defined(LEPTRIS_USE_SHARED)
#      define LEPTRIS_API __declspec(dllimport)
#    else
#      define LEPTRIS_API
#    endif
#  else
     /* GCC LTO internalizes even visibility("default") symbols with
      * no in-library caller (#1154/#1196/#1204 class: the CLI under
      * -flto, ppc64le shared builds). `externally_visible` is the
      * GCC-side partner of `used`; clang accepts and ignores it, so
      * it is scoped to GCC to keep -Wall clean elsewhere. */
#    if defined(__GNUC__) && !defined(__clang__)
#      define LEPTRIS_API __attribute__((visibility("default"), used, \
                                            externally_visible))
#    else
#      define LEPTRIS_API __attribute__((visibility("default"), used))
#    endif
#  endif
#endif
#endif  /* LEPTRIS_FOR_BINDGEN */

/* ============================================================================
 * Public types — single canonical source in leptris/types.h.
 *
 * leptris.h is the "full API" header; leptris/types.h is the lightweight
 * types-only header.  All shared typedefs, enums, and option structs
 * live in types.h.  See TODO 99.
 * ============================================================================ */
#include "leptris/types.h"

/* ABI sanity asserts — catches accidental struct-field exposure
 * that would change opaque-handle sizes.  See TODO 84.
 * Uses _Static_assert (works on GCC/Clang as extension in C99,
 * standard in C11, and in C++ via static_assert). MSVC supports
 * static_assert as a C keyword too — preferred over _Static_assert
 * which only became a keyword in /std:c11 mode. */
#ifndef LEPTRIS_STATIC_ASSERT
#  ifdef __cplusplus
#    define LEPTRIS_STATIC_ASSERT(cond, msg) static_assert(cond, msg)
#  elif defined(_MSC_VER)
#    define LEPTRIS_STATIC_ASSERT(cond, msg) static_assert(cond, msg)
#  else
#    define LEPTRIS_STATIC_ASSERT(cond, msg) _Static_assert(cond, msg)
#  endif
#endif

LEPTRIS_STATIC_ASSERT(sizeof(LeptrisDocument)  == sizeof(void*), "ABI");
LEPTRIS_STATIC_ASSERT(sizeof(LeptrisElement)   == sizeof(void*), "ABI");
LEPTRIS_STATIC_ASSERT(sizeof(LeptrisAttribute) == sizeof(void*), "ABI");
LEPTRIS_STATIC_ASSERT(sizeof(LeptrisXPathResult) == sizeof(void*), "ABI");

/* ============================================================================
 * Node Operations
 * ============================================================================ */

/**
 * Get node type
 *
 * @param node Node handle
 * @return Node type code (0=Element, 1=Text, 2=Comment, 3=CDATA, 4=PI, 5=DOCTYPE, 6=Attribute)
 */
LEPTRIS_API int leptris_node_get_type(LeptrisNodeRef node);

/**
 * Get the 1-based source line of a node (issue #510)
 *
 * Derived on demand from the node's text anchor (element name,
 * text/comment/CDATA content, PI target) inside the document's
 * input buffer — nodes carry no line field (96-byte budget). Cost
 * is proportional to the bytes before the node; fine for tooling,
 * avoid in hot loops.
 *
 * @param node Any node handle (cast elements with
 *             leptris_element_as_node)
 * @return 1-based line, or 0 when unknown: mutated/created nodes
 *         (pool-owned strings), detached nodes, or NULL
 */
LEPTRIS_API int leptris_node_line(LeptrisNodeRef node);
/**
 * Get the node's byte offset within the source document (0-based;
 * the '<' of the node's markup). Returns 0 when unknown (mutation-
 * created nodes, or documents >= 2 GiB whose offsets do not fit).
 * Parse-created nodes store byteOffset+1 internally (the issue #223
 * lazy line scheme) — this accessor surfaces the raw byte position
 * for descriptor materialization (#1039).
 */
LEPTRIS_API size_t leptris_node_byte_offset(LeptrisNodeRef node);


/**
 * Get first child node (any type)
 *
 * @param node Parent node
 * @return First child node (element, text, comment, CDATA, or PI), or NULL if no children
 *
 * Memory: Node is owned by document. Do not free.
 */
LEPTRIS_API LeptrisNodeRef leptris_node_first_child(LeptrisNodeRef node);

/**
 * Get last child node (any type)
 *
 * @param node Parent node
 * @return Last child node, or NULL if no children
 *
 * Memory: Node is owned by document. Do not free.
 */
LEPTRIS_API LeptrisNodeRef leptris_node_last_child(LeptrisNodeRef node);

/**
 * Get next sibling node (any type)
 *
 * @param node Current node
 * @return Next sibling node, or NULL if node is last child
 *
 * Memory: Node is owned by document. Do not free.
 */
LEPTRIS_API LeptrisNodeRef leptris_node_next_sibling(LeptrisNodeRef node);

/**
 * Get previous sibling node (any type)
 *
 * @param node Current node
 * @return Previous sibling node, or NULL if node is first child
 *
 * Memory: Node is owned by document. Do not free.
 */
LEPTRIS_API LeptrisNodeRef leptris_node_previous_sibling(LeptrisNodeRef node);

/**
 * Get child ELEMENT count (issue #910: the count covers elements
 * only; the mixed-kind child chain — text, comments, CDATA, PIs —
 * is walked via leptris_node_first_child/next_sibling, or sized
 * and copied in one call by leptris_node_children(parent, NULL, 0)
 * followed by the copy call).
 *
 * @param node Parent node
 * @return Number of child elements (0 for non-element nodes)
 */
LEPTRIS_API size_t leptris_node_child_count(LeptrisNodeRef node);

/* On-demand Merkle digest of a subtree's CONTENT (issue #869):
 * a stable, content-defined hash — element name/prefix/resolved
 * namespace URI, attributes sorted by (namespace URI, local name)
 * and deduplicated first-wins, children hashed recursively in
 * document order; text/CDATA/comment/PI hash their content (target
 * included for PIs). No pointers or addresses participate, so the
 * value is stable across processes. Equality implies subtree
 * equivalence under the flag semantics; inequality implies nothing
 * (descend and decide). Zero cost when never called.
 *
 * @param node Subtree root (any node type; NULL hashes to 0)
 * @param flags LEPTRIS_DIGEST_DROP_WS_TEXT skips whitespace-only
 *              text nodes; LEPTRIS_DIGEST_ATTR_ORDER makes attribute
 *              ORDER identity (no sort)
 * @return 64-bit content digest
 *
 * Environment opt-in (#1297): setting LEPTRIS_DIGEST_ATTR_ORDER=1 in
 * the process environment ORs LEPTRIS_DIGEST_ATTR_ORDER into every
 * call — the carrier for hosts whose binding exposes no flags
 * parameter. "0" or an empty value leaves the passed flags alone. */
LEPTRIS_API uint64_t leptris_node_digest(LeptrisNodeRef node,
                                         LeptrisDigestFlags flags);

/* ============================================================================
 * Schematron (lane 16) — the third validation pillar
 * ========================================================================== */

typedef struct leptris_schematron* LeptrisSchematron;

/**
 * Parse a Schematron schema (ISO/2025 vocabulary: schema/pattern/
 * rule/assert/report with @context/@test; queryBinding xslt).
 *
 * @param schema Schema text
 * @param len Length
 * @param status Optional status out-param
 * @return Schema handle, or NULL on error (detail via
 *         leptris_schematron_error / leptris_last_error)
 * Memory: Caller owns (leptris_schematron_free).
 */
LEPTRIS_API LeptrisSchematron leptris_schematron_parse(
    const char* schema, size_t len, LeptrisStatus* status);

/** Parse a Schematron schema from a file path. */
LEPTRIS_API LeptrisSchematron leptris_schematron_parse_file(
    const char* path, LeptrisStatus* status);

/**
 * Parse a Schematron schema selecting a PHASE (@p phase_id): only
 * the patterns the phase activates are evaluated. NULL or "" for
 * @p phase_id keeps every pattern (the default).
 */
LEPTRIS_API LeptrisSchematron leptris_schematron_parse_phase(
    const char* schema, size_t len, const char* phase_id,
    LeptrisStatus* status);

/** Free a schema handle. */
LEPTRIS_API void leptris_schematron_free(LeptrisSchematron sch);

/**
 * Validate an instance document. Validity = zero failed asserts
 * (successful-report entries do not invalidate).
 *
 * @return 1 valid, 0 invalid (or bad args)
 */
LEPTRIS_API int leptris_schematron_valid(LeptrisSchematron sch,
                                         LeptrisDocument doc);

/**
 * Validate and return the SVRL report document (svrl:
 * schematron-output with failed-assert / successful-report
 * entries carrying @test, @location and svrl:text).
 *
 * @return SVRL document (caller frees), or NULL on error
 */
LEPTRIS_API LeptrisDocument leptris_schematron_validate(
    LeptrisSchematron sch, LeptrisDocument doc);

/** Last schema-level error message, or NULL. */
LEPTRIS_API const char* leptris_schematron_error(
    LeptrisSchematron sch);

/* ============================================================================
 * XML Diff (lane 17) — digest-pruned ordered edit script
 * ========================================================================== */

typedef struct leptris_diff* LeptrisDiff;

/**
 * Compute a tree diff between two documents.
 *
 * Equal subtrees (by the #869 content-defined Merkle digest)
 * prune in O(1); diverging regions align via an LCS on child
 * digests, then same-named elements recurse. Attribute add and
 * remove are UPDATE_ATTR ops with an empty side.
 *
 * @param a First document (the "before")
 * @param b Second document (the "after")
 * @param flags LEPTRIS_DIFF_DEFAULT or LEPTRIS_DIFF_IGNORE_WS_TEXT
 * @param status Optional status out-param
 * @return Opaque diff handle, or NULL on error
 * Memory: Caller owns the handle (leptris_diff_free).
 */
LEPTRIS_API LeptrisDiff leptris_diff(LeptrisDocument a,
                                     LeptrisDocument b,
                                     LeptrisDiffFlags flags,
                                     LeptrisStatus* status);

/** Free a diff handle (all op strings are owned by it). */
LEPTRIS_API void leptris_diff_free(LeptrisDiff diff);

/** Number of ops in the edit script. */
LEPTRIS_API size_t leptris_diff_op_count(LeptrisDiff diff);

/** Op kind at @p index (0-based; out of range -> 0). */
LEPTRIS_API LeptrisDiffOpType leptris_diff_op_type(LeptrisDiff diff,
                                                   size_t index);

/**
 * Op path at @p index: root-relative, e.g. "/r/i[2]". Children
 * named uniquely carry no suffix; INSERT/DELETE paths always
 * carry the 1-based same-name position. Document-owned.
 */
LEPTRIS_API const char* leptris_diff_op_path(LeptrisDiff diff,
                                             size_t index);

/**
 * Op name at @p index: the attribute name for UPDATE_ATTR, the
 * element name for INSERT/DELETE, "" for UPDATE_TEXT.
 * Document-owned.
 */
LEPTRIS_API const char* leptris_diff_op_name(LeptrisDiff diff,
                                             size_t index);

/** Before payload (attribute value / text), "" when none.
 * Document-owned. */
LEPTRIS_API const char* leptris_diff_op_before(LeptrisDiff diff,
                                               size_t index);

/** After payload (attribute value / text), "" when none.
 * Document-owned. */
LEPTRIS_API const char* leptris_diff_op_after(LeptrisDiff diff,
                                              size_t index);

/**
 * Serialize the edit script to a line-per-op text form:
 *   '- <path> @<attr> "<before>" -> "<after>"'  (UPDATE_ATTR)
 *   '~ <path> "<before>" -> "<after>"'          (UPDATE_TEXT)
 *   '+ <path> <<name>>'                          (INSERT)
 *   'x <path> <<name>>'                          (DELETE)
 *
 * @return Malloc'd string (free with leptris_free_string)
 */
LEPTRIS_API char* leptris_diff_serialize(LeptrisDiff diff);


/**
 * Copy child node handles of ANY kind into a caller array (issue #535)
 *
 * One call instead of first_child + N next_sibling round-trips —
 * elements, text, comments, CDATA and PIs alike. Same shape as
 * leptris_xpath_result_get_nodes_ex.
 *
 * @param parent Parent node (any type that can hold children)
 * @param out_nodes Output array of child node handles, or NULL for
 *                  a count-only query
 * @param max_count Capacity of out_nodes
 * @return With out_nodes NULL: the TOTAL child count across every
 *         kind (leptris_node_child_count counts elements only, so
 *         it cannot size a mixed array). With out_nodes non-NULL:
 *         the number of handles copied, min(total, max_count).
 *
 * Memory: Nodes are owned by the document. Do not free separately.
 */
LEPTRIS_API size_t leptris_node_children(LeptrisNodeRef parent,
                                         LeptrisNodeRef* out_nodes,
                                         size_t max_count);

/**
 * Batch child handles WITH each child's kind (issue #617)
 *
 * leptris_node_children's shape plus out_kinds: the kind rides the
 * batch, so a binding's child walk skips the per-node get_type
 * dispatch entirely (the same shape as the XPath batch accessors).
 *
 * @param parent Parent node (any type that can hold children)
 * @param out_nodes Output array of child node handles, or NULL for
 *                  a count-only query
 * @param out_kinds Output array receiving each child's LeptrisNodeKind
 *                  in lockstep with out_nodes; NULL to skip
 * @param max_count Capacity of out_nodes/out_kinds
 * @return Identical contract to leptris_node_children: with
 *         out_nodes NULL the total child count; otherwise the number
 *         copied, min(total, max_count).
 *
 * Memory: Nodes are owned by the document. Do not free separately.
 */
LEPTRIS_API size_t leptris_node_children_ex(LeptrisNodeRef parent,
                                            LeptrisNodeRef* out_nodes,
                                            LeptrisNodeKind* out_kinds,
                                            size_t max_count);
/**
 * Raw attribute view including xmlns declarations, source order
 * (issue #635)
 *
 * The attribute chain and the namespace-declaration accessors store
 * the two separately; this returns the MIXED qname-ordered list the
 * streaming transports deliver - declarations interleaved among the
 * attributes at their byte positions. Names and values are as
 * written (qnames like "xmlns" / "xmlns:prefix" / "a:attr").
 *
 * @param elem Element (any; elements without attributes or
 *             declarations report 0)
 * @param out_qnames Output array of qualified-name strings, or NULL
 *                   for a count-only query
 * @param out_values Output array of value strings (parallel), or
 *                   NULL for a count-only query
 * @param max_count Capacity of the output arrays
 * @return With both outputs NULL: the total entry count. Otherwise
 *         the number copied, min(total, max_count).
 *
 * Memory: Strings are owned by the element. Do not free separately.
 */
LEPTRIS_API size_t leptris_element_attributes_raw(
    LeptrisElement elem, const char** out_qnames, const char** out_values,
    size_t max_count);

/**
 * Cast node to element (if node is an element)
 *
 * @param node Node handle
 * @return Element handle, or NULL if node is not an element
 *
 * Memory: Element is owned by document. Do not free.
 */
LEPTRIS_API LeptrisElement leptris_node_as_element(LeptrisNodeRef node);

/**
 * Cast element to its base node handle (for traversal with the
 * leptris_node_* family of operations).
 *
 * Every element IS-A node (the element struct begins with a LeptrisNode
 * header), so this cast is always safe.  The reverse direction is
 * leptris_node_as_element(), which returns NULL for non-element nodes.
 *
 * @param elem Element handle
 * @return Node handle, or NULL if elem is NULL
  *
 * Memory: Handle is owned by the document. Do not free.
 */
LEPTRIS_API LeptrisNodeRef leptris_element_as_node(LeptrisElement elem);

/**
 * Get text content from text node
 *
 * @param node Node handle (must be LEPTRIS_NODE_TYPE_TEXT or LEPTRIS_NODE_TYPE_CDATA)
 * @return Text content, or NULL if node is not a text/CDATA node
 *
 * Memory: String is owned by node. Do not free or modify.
 */
LEPTRIS_API const char* leptris_text_node_get_content(LeptrisNodeRef node);

/**
 * Create a new Text node owned by the given document (issue #167).
 *
 * @param doc Document that will own the new node
 * @param content Text content (NUL-terminated). May be empty ("").
 * @return New node handle, or NULL on allocation failure
 *
 * Memory: Node is owned by doc; released by leptris_document_free.
 *         content is pool-copied.
 */
LEPTRIS_API LeptrisNodeRef leptris_text_node_create(LeptrisDocument doc,
                                                  const char* content);

/**
 * Create a new Comment node owned by the given document (issue #167).
 *
 * @param doc Owning document
 * @param content Comment body (NUL-terminated)
 * @return New node handle, or NULL on allocation failure
  *
 * Memory: Node is owned by doc; released by leptris_document_free.
 */
LEPTRIS_API LeptrisNodeRef leptris_comment_node_create(LeptrisDocument doc,
                                                     const char* content);

/**
 * Create a new CDATA node owned by the given document (issue #167).
 *
 * @param doc Owning document
 * @param content CDATA section content (NUL-terminated)
 * @return New node handle, or NULL on allocation failure
  *
 * Memory: Node is owned by doc; released by leptris_document_free.
 */
LEPTRIS_API LeptrisNodeRef leptris_cdata_node_create(LeptrisDocument doc,
                                                   const char* content);

/**
 * Create a new Processing Instruction node (issue #167).
 *
 * @param doc Owning document
 * @param target PI target (e.g. "xml-stylesheet")
 * @param data PI data (may be NULL or empty)
 * @return New node handle, or NULL on allocation failure
  *
 * Memory: Node is owned by doc; released by leptris_document_free.
 */
LEPTRIS_API LeptrisNodeRef leptris_pi_node_create(LeptrisDocument doc,
                                                const char* target,
                                                const char* data);

/**
 * Create a new Entity Reference node (&name;) owned by the given
 * document (#1094).
 *
 * The node serializes back as "&name;" and text-content reads
 * resolve it against the predefined entities and the document's
 * DTD entity table.
 *
 * @param doc Owning document
 * @param name Entity name (e.g. "foo" for &foo;). Must be a
 *             non-empty NUL-terminated string.
 * @return New node handle, or NULL on error
 *
 * Memory: Node is owned by doc; released by leptris_document_free.
 *         name is pool-copied.
 */
LEPTRIS_API LeptrisNodeRef leptris_entity_ref_node_create(LeptrisDocument doc,
                                                          const char* name);

/**
 * Read an entity-reference node's name (#1094).
 *
 * @return The entity name (e.g. "foo" for &foo;), or NULL when
 *         node is NULL or not an entity-reference node.
 */
LEPTRIS_API const char* leptris_entity_ref_node_name(LeptrisNodeRef node);

/**
 * Replace a Text node's content (issue #167).
 *
 * @param node Node handle (must be TEXT or CDATA)
 * @param content New content (NUL-terminated, pool-copied)
 * @return LEPTRIS_OK on success, LEPTRIS_ERROR_NULL_ARG or
 *         LEPTRIS_ERROR_INVALID_ARG on bad input
 */
LEPTRIS_API LeptrisStatus leptris_text_node_set_content(LeptrisNodeRef node,
                                                      const char* content);

/**
 * Replace a Comment node's content (issue #167).
 */
LEPTRIS_API LeptrisStatus leptris_comment_node_set_content(LeptrisNodeRef node,
                                                         const char* content);

/**
 * Replace a CDATA node's content (issue #167).
 */
LEPTRIS_API LeptrisStatus leptris_cdata_node_set_content(LeptrisNodeRef node,
                                                       const char* content);

/**
 * Replace a PI node's target (issue #167).
 */
LEPTRIS_API LeptrisStatus leptris_pi_node_set_target(LeptrisNodeRef node,
                                                   const char* target);

/**
 * Replace a PI node's data (issue #167).
 */
LEPTRIS_API LeptrisStatus leptris_pi_node_set_data(LeptrisNodeRef node,
                                                 const char* data);

/**
 * Get the parent of any node type (issue #168). Works on Text, Comment,
 * CDATA, PI, and Element nodes. Returns NULL if node is detached or is
 * the document root.
 *
 * @param node Node handle
 * @return Parent element, or NULL if no parent
  *
 * Memory: Handle is owned by the document. Do not free.
 */
LEPTRIS_API LeptrisElement leptris_node_parent(LeptrisNodeRef node);

/**
 * Detach a node from its parent (issue #168). The node remains owned
 * by its document and can be re-attached via leptris_element_append_child.
 *
 * @param node Node to unlink
 * @return LEPTRIS_OK on success,
 *         LEPTRIS_ERROR_NULL_ARG if node is NULL,
 *         LEPTRIS_ERROR_NOT_FOUND if node has no parent
 */
LEPTRIS_API LeptrisStatus leptris_node_unlink(LeptrisNodeRef node);

/**
 * Get the source line number where the node's opening token appeared
 * (issue #172). Returns 0 if the node was created programmatically
 * (no source info) or the parser did not record line numbers.
 */
LEPTRIS_API int leptris_node_line(LeptrisNodeRef node);

/** Parser-recorded source position for an element node (#1124). */
typedef struct {
    int line;       /* 1-based line, 0 when unknown */
    int col_start;  /* 1-based column after the start tag's '>' */
    int col_end;    /* 1-based column after the element's final '>' */
} LeptrisSourcePosition;

/**
 * Get full parser-recorded source position for an element node.
 *
 * The parser records exact byte offsets while it scans tags. The
 * columns follow Jing's diagnostic convention: col_start points to
 * the byte after the start-tag '>'; col_end points to the byte after
 * the element's final '>'. Programmatically-created nodes return
 * zeros. Non-element parsed nodes currently return line with zero
 * columns.
 */
LEPTRIS_API void leptris_node_source_position(LeptrisNodeRef node,
                                              LeptrisSourcePosition* out);

/**
 * One RELAX NG validation error, in the structured report shape.
 * Returned as a whole-list report via leptris_rng_error_report() -
 * no per-index accessor stitching. All strings are handle-owned
 * and live until the next validate call or leptris_rng_free.
 */
typedef struct {
    const char* kind;     /* failure class, stable name:
                           * "not-allowed-anywhere", "not-allowed-here",
                           * "not-allowed-yet", "incomplete",
                           * "missing-required-attr", "attr-not-allowed",
                           * "attr-value-invalid", "char-content-invalid" */
    const char* message;  /* Jing-parity rendered message */
    const char* offender; /* offending element/attribute name, or NULL */
    unsigned line;        /* 1-based source line, 0 when unknown */
    unsigned column;      /* 1-based Jing-convention column */
} LeptrisRngErrorRecord;

/**
 * Get the full RELAX NG validation error report in one call.
 *
 * @param rng  compiled schema handle after a leptris_rng_validate call
 * @param out  receives the handle-owned record array (may be NULL when
 *             the count is 0; left untouched on a NULL rng)
 * @return     record count; 0 for a valid document
 */
LEPTRIS_API size_t leptris_rng_error_report(
    LeptrisRelaxNG rng, const LeptrisRngErrorRecord** out);

/**
 * Get the binding wrapper pointer cached on this node (#262).
 *
 * Language bindings (Ruby FFI, Python ctypes, etc.) set this on
 * first node wrap so subsequent traversals find the cached wrapper
 * without per-node FFI call overhead. Returns NULL when no binding
 * is attached.
 *
 * Memory: The pointer is owned by the binding. libleptris never
 * dereferences or frees it. Cleared to NULL on node creation.
 */
LEPTRIS_API void* leptris_node_get_binding_wrapper(LeptrisNodeRef node);

/**
 * Set the binding wrapper pointer on this node (#262).
 *
 * The binding must ensure the wrapper object outlives the document
 * (or clear the pointer before the document is freed). libleptris
 * treats this as opaque — it never reads or frees the value.
 */
LEPTRIS_API void leptris_node_set_binding_wrapper(LeptrisNodeRef node, void* wrapper);

/**
 * Document-order comparison (issue #172).
 *
 * @return -1 if a precedes b, 0 if equal, 1 if a follows b.
 *         Returns 0 if either is NULL or they are in different documents.
 */
LEPTRIS_API int leptris_node_compare(LeptrisNodeRef a, LeptrisNodeRef b);

/**
 * Build a canonical unique XPath string identifying `node` within
 * its document (TODO 148 Phase 3).
 *
 * Format matches Nokogiri's `Node#path`:
 *   - Element: `/{qname}[N]` where N is 1-based position among
 *     same-named element siblings. If the qname is unique among
 *     siblings, `[N]` is omitted.
 *   - Text / CDATA: `/text()`
 *   - Comment: `/comment()`
 *   - Processing Instruction: `/processing-instruction()`
 *   - Root: `/` (a single slash)
 *
 * @param node Node to identify (must not be NULL)
 * @return Newly allocated NUL-terminated string. Caller frees via
 *         `leptris_free_string`. Returns NULL on NULL node or
 *         allocation failure.
 *
 * Memory: Caller-owned; release with `leptris_free_string`.
 */
LEPTRIS_API char* leptris_node_get_xpath(LeptrisNodeRef node);

/* Traversal order for leptris_node_traverse. */
typedef enum {
    LEPTRIS_TRAVERSE_PRE_ORDER = 0,   /* Parent before children */
    LEPTRIS_TRAVERSE_POST_ORDER = 1  /* Children before parent */
} LeptrisTraverseOrder;

/**
 * Traverse all descendant nodes of `root` in the specified order,
 * invoking `callback` once per node.
 *
 * Crossing the FFI boundary once per traversal (not once per node)
 * eliminates per-node call overhead — the main bottleneck for
 * language bindings implementing Node#traverse, Node#each, etc.
 *
 * @param root     Starting node (included in traversal)
 * @param order    LEPTRIS_TRAVERSE_PRE_ORDER or POST_ORDER
 * @param callback Called once per node. Return 0 to continue,
 *                 non-zero to stop early.
 * @param user_data Opaque pointer passed to callback (may be NULL)
 *
 * @return Number of nodes visited, or -1 on error.
 *
 * Memory: Node handles passed to callback are document-owned.
 */
LEPTRIS_API int leptris_node_traverse(LeptrisNodeRef root,
                                     LeptrisTraverseOrder order,
                                     int (*callback)(LeptrisNodeRef node,
                                                     void* user_data),
                                     void* user_data);

/**
 * Get comment content
 *
 * @param node Node handle (must be LEPTRIS_NODE_TYPE_COMMENT)
 * @return Comment content, or NULL if node is not a comment
 *
 * Memory: String is owned by node. Do not free or modify.
 */
LEPTRIS_API const char* leptris_comment_node_get_content(LeptrisNodeRef node);

/**
 * Get CDATA content
 *
 * @param node Node handle (must be LEPTRIS_NODE_TYPE_CDATA)
 * @return CDATA content, or NULL if node is not a CDATA node
 *
 * Memory: String is owned by node. Do not free or modify.
 */
LEPTRIS_API const char* leptris_cdata_node_get_content(LeptrisNodeRef node);

/**
 * Get processing instruction target
 *
 * @param node Node handle (must be LEPTRIS_NODE_TYPE_PI)
 * @return PI target, or NULL if node is not a PI
 *
 * Memory: String is owned by node. Do not free or modify.
 */
LEPTRIS_API const char* leptris_pi_node_get_target(LeptrisNodeRef node);

/**
 * Get processing instruction data
 *
 * @param node Node handle (must be LEPTRIS_NODE_TYPE_PI)
 * @return PI data, or NULL if node is not a PI or has no data
 *
 * Memory: String is owned by node. Do not free or modify.
 */
LEPTRIS_API const char* leptris_pi_node_get_data(LeptrisNodeRef node);

/* ============================================================================
 * Document Operations
 * ============================================================================ */

/**
 * Create an empty document with its own memory pool
 *
 * Complements the parse entry points: until now documents could only
 * be obtained by parsing. Programmatic construction (bindings that
 * build trees bottom-up) needs a document handle first so elements
 * can be created against its pool via leptris_element_create().
 *
 * The document has no root element; attach one with
 * leptris_document_set_root(). Serializing a rootless document
 * returns NULL (there is nothing to write).
 *
 * @return Document handle or NULL on allocation failure
 *
 * Memory: Caller must call leptris_document_free() when done
 * Thread safety: Not thread-safe. One document per thread.
 */
LEPTRIS_API LeptrisDocument leptris_document_create(void);

/**
 * Create an empty HTML-mode document (#1309)
 *
 * Identical to leptris_document_create except the document carries
 * html_mode: the default serializer emits §16.2 HTML output (void
 * elements unclosed, raw-text script/style, HTML attribute
 * escaping). Build with the regular element APIs.
 *
 * @return New empty HTML document, or NULL on failure
 * Memory: free with leptris_document_free.
 */
LEPTRIS_API LeptrisDocument leptris_document_create_html(void);

/**
 * Attach an element as the document's root element
 *
 * The element must have been created against @p doc (via
 * leptris_element_create) and must not be attached to a parent.
 * Replaces any existing root; the previous root is not freed — it
 * remains a pool-owned, detached element.
 *
 * A foreign element (owned by another document) is ADOPTED by copy
 * (leptris-ruby #371): nodes are pool-owned by their document, so a
 * move would dangle after the source document's free. The subtree is
 * deep-copied into @p doc's pool, the source document loses the
 * element (if it was its root, the source becomes rootless), and the
 * installed element is a NEW handle — see leptris_document_set_root_ex
 * to receive it.
 *
 * @param doc Document handle
 * @param root Element to attach as root
 * @return LEPTRIS_OK on success, LEPTRIS_ERROR_NULL_ARG on NULL
 *         inputs, or LEPTRIS_ERROR_INVALID_ARG when the element
 *         already has a parent
 */
LEPTRIS_API LeptrisStatus leptris_document_set_root(LeptrisDocument doc,
                                                    LeptrisElement root);

/**
 * Attach an element as root, reporting the INSTALLED element
 *
 * Same contract as leptris_document_set_root. @p out_installed
 * receives the element that is now @p doc's root — always distinct
 * from @p root for foreign (adopted-by-copy) elements, identical to
 * @p root otherwise. Bindings must wrap this handle, never the
 * borrowed source pointer.
 *
 * @param doc Document handle
 * @param root Element to attach as root
 * @param out_installed Out-param for the installed root (may be NULL)
 * @return As leptris_document_set_root; LEPTRIS_ERROR_MEMORY when the
 *         adoption copy cannot be allocated
 */
LEPTRIS_API LeptrisStatus leptris_document_set_root_ex(
    LeptrisDocument doc, LeptrisElement root,
    LeptrisElement* out_installed);

/**
 * Parse XML string into document
 *
 * Encoding: the input must be valid in its effective encoding. With
 * no XML declaration (or a UTF-8/US-ASCII one) that is UTF-8 (XML
 * 1.0 §4.3.3) and invalid byte sequences are a fatal load error. A
 * declared legacy encoding is transcoded to UTF-8 before parsing.
 *
 * @param xml XML string (must be valid UTF-8)
 * @param length Length of XML string in bytes
 * @param status Output status code (can be NULL)
 * @return Document handle or NULL on error
 *
 * Memory: Caller must call leptris_document_free() when done
 * Thread safety: Not thread-safe. One document per thread.
 */
LEPTRIS_API LeptrisDocument leptris_parse_string(const char* xml, size_t length, LeptrisStatus* status);

#include "leptris/html.h"
#include "leptris/dom/build.h"
#include "leptris/dom/serialize.h"

/* ---- RELAX NG (#878) ------------------------------------------------
 * Phase 1: parse a RELAX NG XML-syntax schema into the compiled
 * pattern representation. Validation arrives in phase 2.
 *
 * @param schema RELAX NG XML-syntax schema text
 * @param len    schema byte length
 * @param status LEPTRIS_OK, or LEPTRIS_ERROR_PARSE on a schema
 *               error (wrong root namespace, unknown pattern
 *               element, missing @name, unsupported construct)
 * @return compiled schema, or NULL (status says why)
 *
 * Memory: free with leptris_rng_free.
 */
LEPTRIS_API LeptrisRelaxNG leptris_rng_parse(const char* schema,
                                              size_t len,
                                              LeptrisStatus* status);

/* Parse a RELAX NG schema from a file. <include href="..."> resolves
 * relative to the file's directory; a <start>/<define> nested inside
 * an <include> replaces the included grammar's matching declaration
 * (which must exist). Include cycles are detected and rejected.
 *
 * @param path   schema file path
 * @param status LEPTRIS_OK, or LEPTRIS_ERROR_PARSE (missing file,
 *               not well-formed, schema error, bad include)
 * @return compiled schema, or NULL (status says why)
 *
 * Memory: free with leptris_rng_free.
 */
LEPTRIS_API LeptrisRelaxNG leptris_rng_parse_file(const char* path,
                                                  LeptrisStatus* status);
LEPTRIS_API void leptris_rng_free(LeptrisRelaxNG rng);

/* ============================================================================
 * XSD (W3C XML Schema) — #1075 tier 1, slice 1: compilation.
 *
 * leptris_xsd_compile parses schema text and builds the top-level
 * declaration model (xs:element / xs:attribute / xs:simpleType /
 * xs:complexType / xs:group / xs:attributeGroup / xs:notation).
 * Slices that follow add the datatype/facet machinery, content
 * models, identity constraints, and instance validation.
 *
 * @param xsd_text schema bytes (UTF-8)
 * @param len      byte length
 * @param status   LEPTRIS_OK, or LEPTRIS_ERROR_PARSE (not
 *                 well-formed, not an xs:schema document, or no
 *                 recognized XML Schema namespace spelling)
 * @return compiled schema; on failure an error-carrying handle
 *         (leptris_xsd_error says why — free it the same way)
 */
/* Compile a schema from a file: relative xs:include/xs:import/
 * xs:redefine schemaLocations resolve against the schema's own
 * directory. Returns NULL only when the file cannot be read; a
 * malformed schema yields an error-carrying handle, exactly like
 * leptris_xsd_compile. (Memory: free with leptris_xsd_free.) */
LEPTRIS_API LeptrisXsdSchema leptris_xsd_compile_file(const char* path,
                                                     LeptrisStatus* status);

/* leptris#1881: compile a schema SET — every listed document's
 * declarations merge into ONE schema, in order, with the shared
 * visited-set closing include/import cycles across members. A head
 * document cannot see substitution-group members declared in
 * schemas that import it (nothing loads those from the head alone);
 * a set compilation does. Per-unit target namespaces are honored
 * during each document's capture; the FIRST document's
 * targetNamespace remains the schema's. Relative schemaLocations
 * resolve against each document's own directory. NULL paths or
 * count 0 return NULL; an unreadable or malformed member yields an
 * error-carrying handle like leptris_xsd_compile_file.
 * (Memory: free with leptris_xsd_free.) */
LEPTRIS_API LeptrisXsdSchema leptris_xsd_compile_set(
    const char* const* paths, size_t count, LeptrisStatus* status);

LEPTRIS_API LeptrisXsdSchema leptris_xsd_compile(const char* xsd_text,
                                                 size_t len,
                                                 LeptrisStatus* status);
LEPTRIS_API void leptris_xsd_free(LeptrisXsdSchema schema);
/* Number of top-level schema declarations compiled (0 is valid). */
LEPTRIS_API size_t leptris_xsd_declaration_count(LeptrisXsdSchema schema);
/* Last compile error detail (NULL when the handle is valid).
 * Schema-owned; lives until leptris_xsd_free. */
LEPTRIS_API const char* leptris_xsd_error(LeptrisXsdSchema schema);

/* Slice 2 — lexical validation. Built-ins take the "xs:NAME"
 * reference spelling; -1 = not in the tier-1 table. */
LEPTRIS_API int leptris_xsd_builtin_valid(const char* builtin,
                                          const char* lexical);
/* A user simpleType compiled into the schema, by local name:
 * 1 valid, 0 invalid, -1 unknown type. Restriction chains (local
 * bases) validate every hop's facets, cycle-guarded. */
LEPTRIS_API int leptris_xsd_simple_valid(LeptrisXsdSchema schema,
                                         const char* type_name,
                                         const char* lexical);
/* Slice 3 — content models. Validates a child sequence against the
 * compiled content model of a top-level element declaration (its
 * type's sequence/choice/all with occurrence bounds and xs:any
 * wildcards). 1 valid, 0 invalid, -1 unknown element. child_ns may
 * be NULL (all children unqualified). */
LEPTRIS_API int leptris_xsd_content_valid(
    LeptrisXsdSchema schema, const char* element_name,
    const char* const* child_names, const char* const* child_ns,
    size_t child_count);
/* Slice 4 — instance validation. Walks the document against the
 * compiled schema: element declarations by name, attribute rows
 * (required use + typed values, lenient qualified spellings),
 * text lexical checks for simple-typed elements, child content
 * models (slice 3). Returns 1 valid, 0 invalid, -1 bad args.
 * Errors accumulate — leptris_xsd_error_count/_at enumerate them
 * (schema-owned; the next validate run replaces them; freed with
 * the schema). */
LEPTRIS_API int leptris_xsd_validate(LeptrisXsdSchema schema,
                                     LeptrisDocument doc);
/**
 * Select the PROCESSOR dialect a schema validates under (#2249).
 *
 * The engine's default posture follows the schema's own version
 * markers: an unmarked schema validates under the 1.0 rules — the
 * 1.0 corpus's attZ014a/b pins (one ID-typed attribute per
 * element). A 1.1 PROCESSOR validating the same unmarked schemas
 * applies the 1.1 rules instead: the XSD 1.1 §C.4 multiple-ID
 * posture (wildcard-admitted attributes whose global declaration is
 * ID-typed join the ID bookkeeping; the 1.0 one-ID-per-element
 * gate stands down). This is the only posture the dial changes.
 *
 * A schema the author explicitly pinned to 1.0 (@version="1.0" or
 * vc:maxVersion="1.0") keeps the 1.0 gate under the 1.1 dial — the
 * author's versioning contract wins over the caller's choice.
 *
 * @param schema     schema handle from a compile call
 * @param dialect_11 nonzero = the 1.1 processor posture; 0 restores
 *                   the default (schema-marker-driven) posture
 * @return 0 on success, -1 for a NULL schema. Affects subsequent
 *         leptris_xsd_validate runs on this schema.
 */
LEPTRIS_API int leptris_xsd_set_processor_dialect(
    LeptrisXsdSchema schema, int dialect_11);
/**
 * Effective XSD version of a compiled schema ("1.1" or "1.0").
 *
 * "1.1" when the schema root carries @version="1.1" — the engine
 * then applies 1.1 semantics (xs:alternative conditional type
 * assignment, xs:assert evaluation). Any other root version, or no
 * version attribute, is "1.0". The returned string is static and
 * schema-independent; NULL for a NULL schema (moxml#460).
 */
LEPTRIS_API const char* leptris_xsd_version(LeptrisXsdSchema schema);
LEPTRIS_API size_t leptris_xsd_error_count(LeptrisXsdSchema schema);
LEPTRIS_API const char* leptris_xsd_error_at(LeptrisXsdSchema schema,
                                             size_t i);

/**
 * One XSD validation finding, in the structured report shape
 * (#1841 — mirrors LeptrisRngErrorRecord). Returned as a
 * whole-list report via leptris_xsd_error_report(); no
 * per-index stitching. All strings are schema-owned and live
 * until the next validate call or leptris_xsd_free.
 */
typedef struct {
    const char* kind;     /* failure class, stable name:
                           * "element-decl", "attribute-use",
                           * "content-model", "simpleType-facet",
                           * "type-resolution", "assertion",
                           * "identity-constraint" */
    const char* component; /* declaring schema component's name
                            * (qualified where namespaced), or NULL */
    unsigned line;        /* instance source line, 0 when unknown */
    unsigned column;      /* instance source column, 0 when unknown */
    const char* message;  /* unchanged leptris_xsd_error_at text */
} LeptrisXsdErrorRecord;

/**
 * Get the full XSD validation report in one call (#1841).
 *
 * @param schema  schema handle after a leptris_xsd_validate call
 * @param out     receives the schema-owned record array (NULL when
 *                the count is 0; left untouched on a NULL schema)
 * @return        record count; 0 for a valid document
 */
LEPTRIS_API size_t leptris_xsd_error_report(
    LeptrisXsdSchema schema, const LeptrisXsdErrorRecord** out);
/* Validate an instance document against the parsed schema
 * (phase-2 core subset: element/attribute/text/data/value/
 * choice/group/interleave/repeats/ref). Returns 1 valid; on 0,
 * every failure is appended to a per-validate list (Jing parity
 * — the engine used to stop at the first). leptris_rng_error
 * keeps returning the FIRST message (back-compat); the per-error
 * accessors below enumerate every entry. */
LEPTRIS_API int leptris_rng_validate(LeptrisRelaxNG rng,
                                     LeptrisDocument doc);
/* Last parse error detail (NULL when the handle is valid).
 * For validation: returns the FIRST validation error in
 * "line:column: error: message" shape, with parser-recorded
 * Jing-compatible positions. */
LEPTRIS_API const char* leptris_rng_error(LeptrisRelaxNG rng);
/* Number of accumulated validation errors from the last
 * leptris_rng_validate call. Reset to 0 at the start of every
 * validate call. */
LEPTRIS_API size_t leptris_rng_error_count(LeptrisRelaxNG rng);
/* Nth accumulated error's message (NULL when i is out of
 * range). The string is schema/instance-owned and lives until
 * the next validate call or leptris_rng_free. */
LEPTRIS_API const char* leptris_rng_error_message(LeptrisRelaxNG rng,
                                                  size_t i);
/* Nth accumulated error's parse line (1-based, 0 unknown). */
LEPTRIS_API int leptris_rng_error_line(LeptrisRelaxNG rng, size_t i);
/* Nth accumulated error's parser-recorded column (1-based). */
LEPTRIS_API int leptris_rng_error_column(LeptrisRelaxNG rng, size_t i);


/* Parse with explicit flags. Strict (non-RECOVER) parses validate
 * the input against its effective encoding (see leptris_parse_string);
 * RECOVER keeps the best-effort #1660 contract and skips the fatal
 * encoding check. A declared non-UTF-8 encoding is exempt from UTF-8
 * validation and passes through raw in this lane. */
LEPTRIS_API LeptrisDocument leptris_parse_string_flags(const char* xml,
                                                    size_t length,
                                                    LeptrisParseFlags flags,
                                                    LeptrisStatus* status);

/**
 * Parse with per-call options (TODO.bindings/05)
 *
 * Scoped alternative to the thread-global leptris_set_strict_mode /
 * leptris_set_max_depth: the options apply to THIS parse only; the
 * thread defaults are restored on return. Invalid input fails with
 * LEPTRIS_ERROR_PARSE (message + position via leptris_last_error /
 * leptris_last_error_position).
 *
 * Not reentrant: do not parse from inside allocators invoked by
 * this call (options are applied via thread-local state).
 *
 * @param xml Input
 * @param length Input length in bytes
 * @param options Options (NULL = defaults, same as parse_string)
 * @param status Optional status out-param
 * @return Document, or NULL on failure
 */
LEPTRIS_API LeptrisDocument leptris_parse_string_ex(const char* xml,
                                                    size_t length,
                                                    const LeptrisParseOptions* options,
                                                    LeptrisStatus* status);

/**
 * Parse XML string into document with zero-copy optimization
 *
 * This function modifies the input buffer in-place by NULL-terminating strings.
 * The document retains a reference to the input buffer, which must remain valid
 * for the lifetime of the document.
 *
 * @param xml Writable XML string (must be valid UTF-8, will be modified)
 * @param length Length of XML string in bytes
 * @param status Output status code (can be NULL)
 * @return Document handle or NULL on error
 *
 * Memory:
 * - Caller must call leptris_document_free() when done
 * - Caller must keep xml buffer alive until document is freed
 * - xml buffer will be modified (NULL terminators inserted)
 *
 * Performance: 3-5x faster than leptris_parse_string() due to zero allocations
 * Thread safety: Not thread-safe. One document per thread.
 */
LEPTRIS_API LeptrisDocument leptris_parse_string_inplace(char* xml, size_t length, LeptrisStatus* status);

/**
 * Parse an XML fragment (multiple top-level children allowed) into
 * a synthetic container element owned by `dest_doc` (TODO 148
 * Phase 4).
 *
 * @param xml Fragment source (NUL-terminated not required; length used)
 * @param length Byte length of `xml`
 * @param dest_doc Document that will own the synthetic container
 *                 and its children. May NOT be NULL.
 * @param status Output status (may be NULL)
 * @return Newly created synthetic element named `#document-fragment`,
 *         or NULL on error. The synthetic has no parent reference;
 *         caller may attach or discard it.
 *
 * The synthetic container's children are the parsed top-level
 * nodes. Fragment parsing differs from full-document parsing in
 * that multiple top-level elements are allowed (e.g. `"<a/><b/>"`),
 * and it ALWAYS recovers (libxml2 xmlParseInNodeContext semantics):
 * a malformed fragment yields a best-effort tree — a bare `&` or
 * stray `<` in text is dropped, an unclosed tag is closed at EOF, a
 * mismatched close closes the innermost open element, content after
 * a stray close is dropped — never a NULL. NULL is reserved for
 * NULL arguments, out-of-memory and a fragment with no recoverable
 * shape (e.g. an encoding failure).
 *
 * Backs `Document#fragment` and `Node#fragment` in the Ruby
 * binding. Caller moves children via `leptris_element_append_child`
 * (which unlinks from the synthetic, see #217).
 *
 * Memory: Synthetic + children are owned by `dest_doc`; released
 *         by `leptris_document_free`.
 */
LEPTRIS_API LeptrisElement leptris_parse_fragment(const char* xml,
                                                size_t length,
                                                LeptrisDocument dest_doc,
                                                LeptrisStatus* status);

/**
 * Parse XML string with automatic encoding detection and conversion
 *
 * This function automatically detects the encoding from:
 * 1. XML declaration encoding="..." attribute
 * 2. Byte Order Mark (BOM) if present
 * 3. Heuristic detection (UTF-8, UTF-16, ISO-8859-1, etc.)
 *
 * If the encoding is not UTF-8, the input is converted to UTF-8 before parsing.
 * Requires iconv support (enabled by default via vcpkg).
 *
 * @param xml XML string (any encoding)
 * @param length Length of XML string in bytes
 * @param status Output status code (can be NULL)
 * @return Document handle or NULL on error
 *
 * Supported encodings:
 * - UTF-8, UTF-16LE, UTF-16BE, UTF-32LE, UTF-32BE
 * - ISO-8859-1, ISO-8859-2, ISO-8859-15
 * - Windows-1252
 * - Shift_JIS, EUC-JP, GB18030
 *
 * Memory: Caller must call leptris_document_free() when done
 * Thread safety: Not thread-safe. One document per thread.
 */
LEPTRIS_API LeptrisDocument leptris_parse_string_with_encoding(const char* xml, size_t length, LeptrisStatus* status);

/**
 * Load file into memory buffer
 *
 * Reads entire file into a newly allocated buffer. Caller must free the buffer.
 *
 * @param filepath Path to file to load
 * @param out_size Output parameter for file size (can be NULL)
 * @return Newly allocated buffer containing file contents, or NULL on error
 *
 * Memory: Caller must free the returned buffer with LEPTRIS_FREE()
 * Thread safety: Thread-safe (multiple threads can load different files)
 */
LEPTRIS_API char* leptris_load_file(const char* filepath, size_t* out_size);

/**
 * Parse XML file directly
 *
 * Convenience function that loads a file and parses it as XML.
 * The resolved path (absolute, lexically normalized) is recorded as
 * the document URI (#2278) — read back with leptris_document_uri();
 * it is what fn:base-uri()/fn:document-uri()/fn:static-base-uri()
 * answer for the document's nodes.
 *
 * @param filepath Path to XML file to parse
 * @param status Output status code (can be NULL)
 * @return Document handle or NULL on error
 *
 * Memory: Caller must call leptris_document_free() when done
 * Thread safety: Not thread-safe. One document per thread.
 */
LEPTRIS_API LeptrisDocument leptris_parse_file(const char* filepath, LeptrisStatus* status);

/**
 * Free document and all its elements
 *
 * @param doc Document to free (can be NULL)
 */
LEPTRIS_API void leptris_document_free(LeptrisDocument doc);

/**
 * Adopt a child document into the parent's lifecycle.
 *
 * TODO 117: used by xi:include parse="xml" to transfer ownership
 * of a freshly-parsed included document so its pool (which now
 * owns nodes spliced into the parent tree) survives until the
 * parent is freed.  Sets `child->child_docs` to NULL so the child
 * doesn't recursively carry its own adopted docs.
 *
 * @param parent Owning document (must outlive child)
 * @param child  Adopted document (its pool is kept alive by `parent`)
 */
LEPTRIS_API void leptris_document_adopt_child(LeptrisDocument parent,
                                           LeptrisDocument child);

/**
 * Absorb a DOOMED source document into the destination: the source's
 * node pool is released with the destination, so cross-document
 * splices from source to destination move nodes by reference instead
 * of deep-copying (#1548 — the #1528 adoption copy doubled the live
 * set on scratch-document splice flows).
 *
 * After a successful absorb the caller must treat `src` as consumed:
 * its tree may be spliced into `dst` (zero-copy), and the caller's
 * leptris_document_free(src) releases only the handle — the memory
 * dies with `dst`. Splicing an absorbed document's nodes into any
 * OTHER document still deep-copies (#1528 semantics).
 *
 * @param dst Destination document (survives; owns src's pool)
 * @param src Doomed source document (handle consumed)
 * @return LEPTRIS_OK; LEPTRIS_ERROR_NULL_ARG on NULL arguments;
 *         LEPTRIS_ERROR_INVALID_ARG when src == dst or src is
 *         already absorbed (chaining is not supported).
 *
 * Memory: src's pool ownership transfers to dst. The caller's src
 * handle becomes handle-only.
 */
LEPTRIS_API LeptrisStatus leptris_document_absorb(LeptrisDocument dst,
                                               LeptrisDocument src);

/**
 * Release an absorb link when nothing is borrowed (leptris-ruby#784).
 *
 * leptris_document_absorb transfers a DOOMED source's pool
 * ownership to its absorber. While any node carved from the source's
 * document memory (its pool or its mutation blocks) is reachable
 * from an absorber's tree (a #1548 splice move), that memory MUST
 * outlive the tree — that guarantee is unchanged and this call
 * refuses to break it. The probe walks the WHOLE absorb chain: the
 * source's nodes can move by reference into its direct absorber's
 * tree, which is itself absorbed upward when that absorber is
 * absorbed (its tree moved into ITS absorber, its own root
 * detached) — the source's node then lives in the upper absorber's
 * tree, not the direct absorber's.
 *
 * A source that only ever DONATED COPIES — its nodes were adopted by
 * copy into other documents (or none were spliced at all), so no
 * node in any absorber tree lives in its memory — has nothing
 * borrowing its storage. This call detaches it from the absorber's
 * ownership chain: its own leptris_document_free then performs the
 * real release, bounding the retention to the source's lifetime.
 *
 * @param src A document previously absorbed via
 *            leptris_document_absorb (caller handle outstanding).
 * @return LEPTRIS_OK when src is not absorbed (no-op), the absorber
 *         already deferred its release to this handle (#1557 — the
 *         free is already the real one), or the link was released
 *         (no borrowed node remains);
 *         LEPTRIS_ERROR_INVALID_ARG when any node carved from src's
 *         document memory (its pool OR its mutation blocks — the
 *         storage leptris_element_create carves) is still reachable
 *         from any absorber tree in the chain (the borrow guarantee —
 *         nothing changes); LEPTRIS_ERROR_NULL_ARG on NULL src.
 *
 * Memory: on LEPTRIS_OK the next leptris_document_free(src)
 * releases src's pool (and any documents it anchors). On
 * LEPTRIS_ERROR_INVALID_ARG nothing changes: src stays owned by
 * its absorber exactly as after leptris_document_absorb.
 *
 * Cost: the check walks every tree in the absorber chain once
 * (explicit release call only). The trees are untouched.
 *
 * Ordering contract: a node detached by leptris_document_adopt_move's
 * absorbed-identity branch (returned as `moved_out`, not yet spliced
 * into the absorber's tree) is reachable from NO tree and therefore
 * invisible to the borrow check — do not call this between that move
 * and the splice. Once spliced, the check sees it and refuses.
 */
LEPTRIS_API LeptrisStatus leptris_document_unabsorb(LeptrisDocument src);

/**
 * Move (steal) a subtree from a source document into the destination
 * (#1548). The subtree's storage is re-homed into `src`'s neighbor
 * document `dest_doc` in one pass — element/attribute struct images
 * transfer with their bytes, element names intern into the
 * destination's name table, and every document backreference
 * re-stamps to `dest_doc` — so nothing in the destination references
 * the source afterward.
 *
 * DESIGN LAW (owner directive): adoption/transfer paths are MOVE or
 * COPY-ON-WRITE — never eager deep copy. A recursive per-node copy
 * that doubles the live set is a design defect. This face is the
 * move half of that law (absorb is the share half; the #1529 deep
 * copy remains only as the fallback for sources that are neither
 * doomed nor movable).
 *
 * On success `element`'s subtree is detached from the source tree
 * (the source document stays valid minus that subtree) and
 * `*moved_out` receives the destination-resident handle. The caller
 * then splices with the ordinary same-document mutators — the
 * append is zero-copy. On failure the source is untouched
 * (build-then-detach) and `*moved_out` is NULL.
 *
 * A source absorbed into `dest_doc` (leptris_document_absorb) moves
 * by identity: `*moved_out == element` (the storage already lives
 * with the destination). A source absorbed into any OTHER document
 * is anchored there and cannot move.
 *
 * @param dest_doc Destination document (receives the storage)
 * @param src_doc  Source document (loses the subtree; stays valid)
 * @param element  Subtree root, owned by src_doc (element-typed;
 *                 may be src_doc's root — the source then becomes
 *                 rootless)
 * @param moved_out Required out-param: the moved subtree's new
 *                 handle (destination-owned lifetime)
 * @return LEPTRIS_OK; LEPTRIS_ERROR_NULL_ARG on NULL arguments;
 *         LEPTRIS_ERROR_INVALID_ARG when the element does not
 *         belong to src_doc (third document, dst-resident alias,
 *         non-element node), src_doc == dest_doc, the source is
 *         absorbed elsewhere, or moved_out is NULL;
 *         LEPTRIS_ERROR_MEMORY when the destination allocation
 *         fails (source untouched).
 *
 * Memory: the moved subtree is owned by dest_doc (released with
 * leptris_document_free(dest_doc)). After a successful move the
 * CALLER's `element` handle is void — it names bytes that no longer
 * belong to any live tree; free(src_doc) in either order is safe.
 * Fidelity notes: source line/byte-offset info resets (0 = unknown,
 * same as the deep copy), the raw-attribute source-order view is
 * not transferred (same as the deep copy), and text nodes keep
 * their verbatim-serialize flag. */
LEPTRIS_API LeptrisStatus leptris_document_adopt_move(
    LeptrisDocument dest_doc, LeptrisDocument src_doc,
    LeptrisElement element, LeptrisElement* moved_out);

/**
 * Get root element of document
 *
 * @param doc Document
 * @return Root element or NULL if document is NULL or empty
 *
 * Memory: Element is owned by document. Do not free separately.
 */
LEPTRIS_API LeptrisElement leptris_document_root(LeptrisDocument doc);

/* #580 document-children chain: [prolog nodes..., root, epilog
 * nodes...]. Chain-less documents fall back to the root element.
 * Walk with leptris_node_next_sibling.
 * Memory: node is owned by the document. */
LEPTRIS_API LeptrisNodeRef leptris_document_first_child(
    LeptrisDocument doc);

/**
 * Get document encoding string
 *
 * @param doc Document
 * @return Encoding string (e.g. "UTF-8") or NULL if not set
 *
 * Memory: String is owned by document. Do not free.
 */
LEPTRIS_API const char* leptris_document_encoding(LeptrisDocument doc);

/**
 * XML declaration surface (#1094). Getters read the parsed or
 * previously-set values; the setters pool-copy and mark the
 * document as declaration-bearing so serialization emits
 * <?xml ...?> in document position.
 *
 * standalone: -1 = not set, 0 = "no", 1 = "yes".
 */
LEPTRIS_API const char* leptris_document_version(LeptrisDocument doc);
LEPTRIS_API int leptris_document_standalone(LeptrisDocument doc);
LEPTRIS_API LeptrisStatus leptris_document_set_version(
    LeptrisDocument doc, const char* version);
LEPTRIS_API LeptrisStatus leptris_document_set_encoding(
    LeptrisDocument doc, const char* encoding);
LEPTRIS_API LeptrisStatus leptris_document_set_standalone(
    LeptrisDocument doc, int standalone);

/**
 * Document URI (#2278) — the document's base/document URI.
 *
 * leptris_parse_file() records the resolved path (absolute,
 * lexically normalized) as the document URI; an in-memory parse
 * (leptris_parse_string and friends) carries NONE until the caller
 * sets one with leptris_document_set_uri() — the libxml2
 * xmlReadMemory(buf, size, url, ...) / Nokogiri Document.parse(
 * string, url) shape. Plain path/URL form, exactly as supplied.
 *
 * This is the document-uri property fn:document-uri() answers and
 * the root fn:base-uri() resolves xml:base against; it is also the
 * standalone XPath engine's static base URI.
 *
 * @param doc Document
 * @return The URI string, or NULL when the document has none
 *
 * Memory: String is owned by the document (lives until
 *         leptris_document_free). Do not free.
 */
LEPTRIS_API const char* leptris_document_uri(LeptrisDocument doc);

/**
 * Set the document URI (#2278) — see leptris_document_uri().
 *
 * @param doc Document
 * @param uri  The URI as supplied (copied); NULL or "" CLEARS it
 * @return LEPTRIS_OK, LEPTRIS_ERROR_NULL_ARG, or LEPTRIS_ERROR_MEMORY
 *
 * Memory: The string is copied; the caller keeps its own.
 */
LEPTRIS_API LeptrisStatus leptris_document_set_uri(
    LeptrisDocument doc, const char* uri);

/**
 * Un-set the XML declaration (#1229): the document stops being
 * declaration-bearing and serialization emits none — exactly as if
 * the input had none. Clears the version/encoding strings and the
 * standalone marker. Idempotent.
 *
 * @param doc Document handle
 * @return LEPTRIS_OK, or LEPTRIS_ERROR_NULL_ARG
 */
LEPTRIS_API LeptrisStatus leptris_document_clear_declaration(
    LeptrisDocument doc);

/**
 * Programmatic DOCTYPE (#1094): create and set the document's
 * DOCTYPE (root name + optional PUBLIC/SYSTEM external
 * identifiers). Serializes in document position once set; read
 * back with the leptris_doctype_* getters on the returned node.
 *
 * Memory: The node is owned by the document; the input strings are
 * pool-copied.
 */
LEPTRIS_API LeptrisDoctype leptris_document_set_doctype(
    LeptrisDocument doc, const char* name,
    const char* public_id, const char* system_id);

/**
 * Un-set the document's DOCTYPE (#1229). The LeptrisDoctype node
 * stays pool-owned and readable until leptris_document_free; it
 * simply leaves the document children chain and the serializer's
 * view. leptris_document_internal_subset returns NULL afterwards.
 *
 * @param doc Document handle
 * @return LEPTRIS_OK; LEPTRIS_ERROR_NOT_FOUND when no DOCTYPE is
 *         set; LEPTRIS_ERROR_NULL_ARG for a NULL document.
 */
LEPTRIS_API LeptrisStatus leptris_document_remove_doctype(
    LeptrisDocument doc);

/**
 * Get the document's internal DTD subset — the DOCTYPE declaration
 * (TODO 148 Phase 2).
 *
 * @param doc Document handle
 * @return Opaque `LeptrisDoctype` handle, or NULL if the document
 *         has no DOCTYPE.
 *
 * Use the `leptris_doctype_*` accessors below to read the name,
 * public identifier, system identifier, and internal subset.
 *
 * Memory: Handle is owned by the document; released by
 *         `leptris_document_free`.
 */
LEPTRIS_API LeptrisDoctype leptris_document_internal_subset(LeptrisDocument doc);

/* ============================================================================
 * Document-level processing instructions (issue #526)
 * ============================================================================ */

/**
 * The document node — XPath/XSLT root (issue #580)
 *
 * Navigation head for the document's children: prolog comments/PIs,
 * the root element, then epilog comments/PIs, in document order.
 * Standard node APIs (leptris_node_first_child, next_sibling,
 * get_type, leptris_node_children) walk that chain; document-level
 * nodes are visible to leptris_xpath_eval (/processing-instruction(),
 * /comment(), //comment()).
 *
 * The handle is a stable, document-owned singleton.
 *
 * @param doc Document
 * @return The document node, or NULL for NULL
 */
LEPTRIS_API LeptrisNodeRef leptris_document_node(LeptrisDocument doc);

/**
 * Visit callback for leptris_node_visit (issue #645a): node pointer
 * with enter/leave (elements) and depth from the walk's root.
 */
typedef void (*LeptrisNodeVisitor)(void* user_data, LeptrisNodeRef node,
                                   int entering, int depth);

/**
 * Wrap-free subtree visitation (issue #645a)
 *
 * Walks a subtree in document order with ONE C call, handing the
 * host every node pointer through a callback — bindings wrap nodes
 * lazily instead of materializing per-level NodeSet/Array
 * allocations (the per-node allocation floor of the walk).
 *
 * Elements are visited TWICE: entering=1 before their children,
 * entering=0 after the subtree completes. Every other node kind
 * (text, CDATA, comment, PI) is visited once with entering=1.
 * `depth` is 0 at the walk's root and increments per element level.
 *
 * Passing the DOCUMENT node walks the document child chain (the
 * root element and any document-level nodes); the document node
 * itself is the container, not a visited node.
 *
 * The walk is read-only; mutating the tree from the callback
 * (unlinking, moving) is not supported.
 *
 * @param root Subtree root (any node kind, or a document node)
 * @param visitor Callback per node (may be NULL — no-op)
 * @param user_data Opaque context for the callback
 */
LEPTRIS_API void leptris_node_visit(LeptrisNodeRef root,
                                    LeptrisNodeVisitor visitor,
                                    void* user_data);

/**
 * Entering-only subtree visitation (issue #1332)
 *
 * Same walk as leptris_node_visit — document order, same depths —
 * but the callback fires ONCE per node, on entering. Elements are
 * not re-visited after their subtree. Halves the C-callback
 * invocations for consumers that only act on entering=1 (the lazy
 * family-walk shape).
 *
 * @param root Subtree root (any node kind, or a document node)
 * @param visitor Callback per node (may be NULL — no-op)
 * @param user_data Opaque context for the callback
 */
LEPTRIS_API void leptris_node_visit_entering(LeptrisNodeRef root,
                                             LeptrisNodeVisitor visitor,
                                             void* user_data);

/**
 * Count the document's top-level processing instructions
 *
 * Parsed `<?target data?>` items outside the root element (and ones
 * added via leptris_document_add_pi). The XML declaration is not a PI.
 *
 * @param doc Document
 * @return PI count, or 0 for NULL
 */
LEPTRIS_API size_t leptris_document_pi_count(LeptrisDocument doc);

/**
 * Get a document-level PI's target by index
 *
 * @param doc Document
 * @param index 0-based, < leptris_document_pi_count
 * @return Target string (document-owned, lives until
 *         leptris_document_free), or NULL when out of range
 */
LEPTRIS_API const char* leptris_document_pi_target(LeptrisDocument doc,
                                                   size_t index);

/**
 * Get a document-level PI's data by index
 *
 * @param doc Document
 * @param index 0-based, < leptris_document_pi_count
 * @return Data string, "" when the PI has none (document-owned), or
 *         NULL when out of range
 */
LEPTRIS_API const char* leptris_document_pi_data(LeptrisDocument doc,
                                                 size_t index);

/* ============================================================================
 * Document-level comments (issue #578)
 * ============================================================================ */

/**
 * Count the document's top-level comments
 *
 * Parsed `<!-- ... -->` items outside the root element, in document
 * order (prolog comments first, then epilog comments).
 *
 * @param doc Document
 * @return Comment count, or 0 for NULL
 */
LEPTRIS_API size_t leptris_document_comment_count(LeptrisDocument doc);

/**
 * Get a document-level comment's content by index
 *
 * @param doc Document
 * @param index 0-based, < leptris_document_comment_count
 * @return Content between the markers (document-owned, lives until
 *         leptris_document_free), or NULL when out of range
 */
LEPTRIS_API const char* leptris_document_comment_content(LeptrisDocument doc,
                                                         size_t index);

/**
 * Append a document-level processing instruction
 *
 * The PI is appended after any existing document PIs (serialized
 * after the XML declaration, before the root element).
 *
 * @param doc Document (must exist)
 * @param target PI target (copied)
 * @param data PI data (copied; may be NULL or empty)
 * @return Opaque non-NULL witness on success (enumerate via the
 *         accessors above; do NOT pass it to node APIs — document
 *         PIs are not tree nodes), or NULL on invalid input / OOM
 */
/**
 * Remove a document-level processing instruction (issue #612)
 *
 * Identifies the PI by target (first match in document order), or
 * by index among the document's PIs when target is NULL. The node
 * is unlinked from the document's child chain and returned — it is
 * pool-owned and remains valid until leptris_document_free (this
 * API does not free it).
 *
 * @param doc Document
 * @param target PI target to match, or NULL to use index
 * @param index 0-based index among the document's PIs (target=NULL)
 * @return the removed node, or NULL when not found
 */
LEPTRIS_API LeptrisNodeRef leptris_document_remove_pi(LeptrisDocument doc,
                                                      const char* target,
                                                      size_t index);

LEPTRIS_API LeptrisNodeRef leptris_document_add_pi(LeptrisDocument doc,
                                                   const char* target,
                                                   const char* data);

/**
 * Append a document-level PI at the END of the document-children
 * chain (epilog — after the root element), #1094. Node identity,
 * prolog/epilog anchoring and removal are the document-children
 * chain: walk with leptris_document_first_child +
 * leptris_node_get_next_sibling; remove with
 * leptris_document_remove_child.
 */
LEPTRIS_API LeptrisNodeRef leptris_document_append_pi(LeptrisDocument doc,
                                                      const char* target,
                                                      const char* data);

/**
 * Remove a document-level PI or comment node from the document
 * children chain (#1094). The node itself stays document-owned.
 *
 * @return LEPTRIS_OK, or LEPTRIS_ERROR_NOT_FOUND when the node is
 *         not in the chain.
 */
LEPTRIS_API LeptrisStatus leptris_document_remove_child(
    LeptrisDocument doc, LeptrisNodeRef node);

/**
 * Append a document-level comment (epilog position: after the root
 * element). The writer twin of leptris_document_comment_count /
 * leptris_document_comment_content (#578 readers) and the
 * leptris_document_add_pi shape (#1032).
 *
 * @param doc Document
 * @param content Comment content (no `<!--` `-->`; NULL = empty)
 * @return the new comment node, or NULL on invalid args / allocation
 *         failure
 */
LEPTRIS_API LeptrisNodeRef leptris_document_add_comment(
    LeptrisDocument doc, const char* content);

/**
 * Insert a document-level comment at the END of the PROLOG (before
 * the root element) — the prolog twin of leptris_document_add_pi
 * and leptris_document_add_comment (#2387). On a rootless document
 * this appends to the chain, the same as add_pi.
 *
 * @param doc Document
 * @param content Comment content (no `<!--` `-->`; NULL = empty)
 * @return the new comment node, or NULL on invalid args / allocation
 *         failure
 */
LEPTRIS_API LeptrisNodeRef leptris_document_add_comment_before_root(
    LeptrisDocument doc, const char* content);

/**
 * Get the DOCTYPE's root element name (the name following
 * `<!DOCTYPE`).
 *
 * For `<!DOCTYPE html ...>`, returns `"html"`.
 *
 * @param dt DOCTYPE handle (must not be NULL)
 * @return Root element name, or NULL if `dt` is NULL
 *
 * Memory: String is owned by the document; do not free.
 */
LEPTRIS_API const char* leptris_doctype_get_name(LeptrisDoctype dt);

/**
 * Get the DOCTYPE's root element name (alias matching the libxml2
 * / Nokogiri `DocType#name` convention).
 *
 * @param dt DOCTYPE handle
 * @return Same value as `leptris_doctype_get_name`
  *
 * Memory: String is owned by the document. Do not free.
 */
LEPTRIS_API const char* leptris_doctype_get_root_name(LeptrisDoctype dt);

/**
 * Get the DOCTYPE's PUBLIC identifier.
 *
 * For `<!DOCTYPE html PUBLIC "-//W3C//DTD XHTML 1.0//EN" "...">`
 * returns `"-//W3C//DTD XHTML 1.0//EN"`. Returns NULL for SYSTEM
 * declarations and bare `<!DOCTYPE html>` declarations.
 *
 * @param dt DOCTYPE handle
 * @return Public identifier, or NULL if not declared
  *
 * Memory: String is owned by the document. Do not free.
 */
LEPTRIS_API const char* leptris_doctype_get_public_id(LeptrisDoctype dt);

/**
 * Get the DOCTYPE's SYSTEM identifier.
 *
 * For `<!DOCTYPE html SYSTEM "html.dtd">` returns `"html.dtd"`.
 * Returns NULL if not declared.
 *
 * @param dt DOCTYPE handle
 * @return System identifier, or NULL if not declared
  *
 * Memory: String is owned by the document. Do not free.
 */
LEPTRIS_API const char* leptris_doctype_get_system_id(LeptrisDoctype dt);

/**
 * Get the DOCTYPE's internal DTD subset — the contents of the
 * `[...]` block following the name and external identifiers.
 *
 * For `<!DOCTYPE root [<!ENTITY foo "bar">]>` returns
 * `<!ENTITY foo "bar">`. Returns NULL if no internal subset.
 *
 * @param dt DOCTYPE handle
 * @return Internal subset source, or NULL if empty
  *
 * Memory: String is owned by the document. Do not free.
 */
LEPTRIS_API const char* leptris_doctype_get_internal_subset(LeptrisDoctype dt);

/**
 * Eagerly convert all StringViews to NULL-terminated strings
 *
 * PERFORMANCE OPTIMIZATION: Call this after parsing to optimize for
 * query-heavy workloads. Eliminates lazy conversion overhead during
 * attribute/element access.
 *
 * For parse-once-serialize workflows, this can be skipped to avoid
 * unnecessary string conversions.
 *
 * @param doc Document to finalize strings for
 * @return 0 on success, -1 on failure
 *
 * Thread safety: Not thread-safe if document is shared between threads.
 * Memory: Strings are allocated from document's memory pool.
 */
LEPTRIS_API int leptris_document_finalize_strings(LeptrisDocument doc);

/**
 * Set strict parsing mode
 *
 * Controls whether the parser should be strict or lenient when parsing XML.
 * In strict mode, the parser will reject malformed XML and return errors.
 * In lenient mode, the parser may attempt to recover from certain errors.
 *
 * @param strict 1 for strict mode, 0 for lenient mode
 *
 * Thread safety: __thread (TODO 27 phase 1) — each thread has its
 * own default.  Documents created after this call inherit the value
 * at creation time.  Per-document override: leptris_document_set_strict.
 */
LEPTRIS_API void leptris_set_strict_mode(int strict);

/**
 * Set strict mode on a specific document (TODO 38).
 *
 * Overrides the thread-default for this document only.  Useful when
 * an application wants to mix strict and lenient parsing in the same
 * thread.
 *
 * @param doc Document to modify.
 * @param strict 1 for strict mode, 0 for lenient mode.
 * @return LEPTRIS_OK on success, LEPTRIS_ERROR_NULL_ARG if doc is NULL.
 *
 * Memory: No allocation.
 */
LEPTRIS_API LeptrisStatus leptris_document_set_strict(LeptrisDocument doc, int strict);

/**
 * Get strict mode for a specific document.
 *
 * Returns the per-document setting (set via leptris_document_set_strict)
 * or the thread-default if never explicitly set.
 *
 * @param doc Document to query.
 * @return 1 if strict, 0 if lenient, 0 if doc is NULL.
 */
LEPTRIS_API int leptris_document_get_strict(LeptrisDocument doc);

/**
 * Get the thread-default strict mode.
 *
 * Documents inherit this value at creation time unless
 * leptris_document_set_strict overrides it.
 *
 * @return 1 if strict default, 0 if lenient.
 */
LEPTRIS_API int leptris_get_strict_mode(void);

/* ============================================================================
 * Document Freeze API (TODO 88)
 *
 * A frozen document is marked immutable. Mutation functions SHOULD
 * check the frozen flag and refuse to modify a frozen document.
 * (Currently the flag is advisory — mutation functions do not yet
 * enforce it. COW deep-copy on mutation is a future enhancement.)
 * ============================================================================ */

/**
 * Freeze a document, marking all its nodes as immutable.
 *
 * The freeze flag is **advisory only** — it does not cause mutation
 * functions (set_attribute, append_child, etc.) to return an error.
 * Callers who want to honor the freeze should check
 * `leptris_document_is_frozen` before mutating.
 *
 * Rationale: the alternative ("freeze = read-only, mutations reject")
 * breaks the common pattern of parse-then-modify, since every
 * freshly-parsed document is auto-frozen by the parser.  Users who
 * want true immutability should keep the document pointer private
 * and check `is_frozen` at their own API boundaries.
 *
 * @param doc Document to freeze. Must not be NULL.
 * @return LEPTRIS_OK on success, LEPTRIS_ERROR_NULL_ARG if doc is NULL.
 */
LEPTRIS_API LeptrisStatus leptris_document_freeze(LeptrisDocument doc);

/**
 * Check if a document has been frozen (advisory — see
 * leptris_document_freeze for the full contract).
 *
 * @param doc Document to query. NULL returns 0.
 * @return 1 if frozen, 0 if mutable.
 */
LEPTRIS_API int leptris_document_is_frozen(LeptrisDocument doc);

/**
 * Set the thread-default maximum element-nesting depth.
 *
 * Documents deeper than this are rejected with LEPTRIS_ERROR_PARSE to
 * prevent stack-overflow crashes.  Default: 256 (matches libxml2).
 *
 * Set to 0 to restore the default.
 *
 * @param max_depth Maximum depth, or 0 for default.
 *
 * Thread safety: __thread — each thread has its own default.
 */
LEPTRIS_API void leptris_set_max_depth(int max_depth);

/**
 * Get the thread-default maximum element-nesting depth.
 *
 * @return The effective depth (always > 0; returns the default if unset).
 */
LEPTRIS_API int leptris_get_max_depth(void);

/* ============================================================================
 * Element Operations
 * ============================================================================ */

/**
 * Get element name
 *
 * @param elem Element
 * @return Element name or NULL if elem is NULL
 *
 * Memory: String is owned by element. Do not free or modify.
 */
LEPTRIS_API const char* leptris_element_name(LeptrisElement elem);

/**
 * Read an element's expanded name in one call — the local name,
 * its prefix, and the resolved namespace URI. Equivalent to
 * leptris_element_name() + leptris_element_prefix() +
 * leptris_element_namespace()/leptris_namespace_uri(), but one
 * call for FFI adapters that fan out per-element reads.
 *
 * Each out-param may be NULL (that value is skipped). Contracts
 * match the individual accessors exactly: local_name is never
 * NULL ("" for nameless); prefix and namespace_uri are NULL when
 * absent.
 *
 * Memory: all returned strings are document-owned and live until
 * leptris_document_free().
 */
LEPTRIS_API void leptris_element_expanded_name(LeptrisElement elem,
                                               const char** local_name,
                                               const char** prefix,
                                               const char** namespace_uri);

/**
 * Get element text content (concatenation of all text nodes)
 *
 * @param elem Element
 * @return Text content, or "" if elem is NULL or has no text
 *
 * Memory: String is owned by the document. Do not free or modify. It stays
 * valid until leptris_document_free(). When the element's only child is a text
 * or CDATA node the node's own storage is returned; mixed content is
 * concatenated into the document pool.
 */
LEPTRIS_API const char* leptris_element_text(LeptrisElement elem);

/**
 * Get element text content as integer
 *
 * @param elem Element
 * @param default_value Value to return if element is NULL, has no text, or text is not a valid integer
 * @return Text content as integer, or default_value
 *
 * Converts element text content to int using strtol(). Supports decimal and hexadecimal (0x) formats.
 * Returns default_value if element is NULL, has no text, or text cannot be parsed.
 */
LEPTRIS_API int leptris_element_text_int(LeptrisElement elem, int default_value);

/**
 * Get element text content as unsigned integer
 *
 * @param elem Element
 * @param default_value Value to return if element is NULL, has no text, or text is not a valid integer
 * @return Text content as unsigned integer, or default_value
 *
 * Converts element text content to unsigned int using strtoul(). Supports decimal and hexadecimal (0x) formats.
 * Returns default_value if element is NULL, has no text, or text cannot be parsed.
 */
LEPTRIS_API unsigned int leptris_element_text_uint(LeptrisElement elem, unsigned int default_value);

/**
 * Get element text content as double
 *
 * @param elem Element
 * @param default_value Value to return if element is NULL, has no text, or text is not a valid number
 * @return Text content as double, or default_value
 *
 * Converts element text content to double using strtod().
 * Returns default_value if element is NULL, has no text, or text cannot be parsed.
 */
LEPTRIS_API double leptris_element_text_double(LeptrisElement elem, double default_value);

/**
 * Get element text content as float
 *
 * @param elem Element
 * @param default_value Value to return if element is NULL, has no text, or text is not a valid number
 * @return Text content as float, or default_value
 *
 * Converts element text content to float using strtof().
 * Returns default_value if element is NULL, has no text, or text cannot be parsed.
 */
LEPTRIS_API float leptris_element_text_float(LeptrisElement elem, float default_value);

/**
 * Get element text content as boolean
 *
 * @param elem Element
 * @param default_value Value to return if element is NULL, has no text, or text is not a valid boolean
 * @return Text content as boolean (1 for true, 0 for false), or default_value
 *
 * Parses text content as boolean. Accepts: "true", "1" (case-insensitive) for true;
 * "false", "0" (case-insensitive) for false.
 * Returns default_value if element is NULL, has no text, or text cannot be parsed.
 */
LEPTRIS_API int leptris_element_text_bool(LeptrisElement elem, int default_value);

/**
 * Get attribute value by name
 *
 * @param elem Element
 * @param name Attribute name
 * @return Attribute value or NULL if not found
 *
 * Memory: String is owned by element. Do not free or modify.
 */
LEPTRIS_API const char* leptris_element_attribute(LeptrisElement elem, const char* name);

/**
 * Test whether an attribute is present on this element.
 *
 * @param elem Element
 * @param name Attribute name
 * @return 1 if the attribute exists, 0 otherwise
 *
 * Memory: None. Convenient alternative to
 * `leptris_element_attribute(elem, name) != NULL` for callers that
 * only need the boolean answer (issue #166-class visibility gap
 * reported in the v0.5.13 audit).
 */
LEPTRIS_API int leptris_element_has_attribute(LeptrisElement elem, const char* name);

/**
 * Get attribute value by EXPANDED name (issue #542)
 *
 * XML Namespaces 1.0 semantics: uri NULL or "" matches only the
 * no-namespace attribute; otherwise the value is returned when the
 * attribute's prefix resolves to `uri` through the owning element's
 * in-scope declarations (the written prefix itself never matters).
 * xmlns declarations are not attributes and never match.
 *
 * @param elem Element
 * @param uri Namespace URI (NULL/"" for no namespace)
 * @param local Local name
 * @return Attribute value (document-owned), or NULL
 */
LEPTRIS_API const char* leptris_element_attribute_ns(LeptrisElement elem,
                                                     const char* uri,
                                                     const char* local);

/**
 * Test attribute presence by EXPANDED name (issue #542)
 *
 * Same semantics as leptris_element_attribute_ns.
 */
LEPTRIS_API int leptris_element_has_attribute_ns(LeptrisElement elem,
                                                 const char* uri,
                                                 const char* local);

/**
 * Get an attribute's namespace prefix (issue #542)
 *
 * The prefix as written in the qualified name (the bytes before the
 * colon), or NULL for a no-namespace attribute. Name-derived and
 * immutable; does not consult declarations.
 *
 * Memory: String is document-owned. Do not free.
 */
LEPTRIS_API const char* leptris_attribute_prefix(LeptrisAttribute attr);

/**
 * Get an attribute's namespace URI (issue #542)
 *
 * Resolved through the OWNING element's in-scope declarations at
 * read time (the xml prefix is prebound to
 * http://www.w3.org/XML/1998/namespace). NULL for a no-namespace
 * attribute or an undeclared prefix.
 *
 * Memory: String is document-owned. Do not free.
 */
LEPTRIS_API const char* leptris_attribute_namespace_uri(LeptrisAttribute attr);

/**
 * Get attribute value as integer
 *
 * @param elem Element
 * @param name Attribute name
 * @param default_value Value to return if attribute not found
 * @return Attribute value as integer, or default_value if not found
 *
 * Converts attribute value to int using atoi(). Returns default_value
 * if attribute doesn't exist or value is empty.
 */
LEPTRIS_API int leptris_element_attribute_int(LeptrisElement elem, const char* name, int default_value);

/**
 * Get attribute value as double
 *
 * @param elem Element
 * @param name Attribute name
 * @param default_value Value to return if attribute not found
 * @return Attribute value as double, or default_value if not found
 *
 * Converts attribute value to double using atof(). Returns default_value
 * if attribute doesn't exist or value is empty.
 */
LEPTRIS_API double leptris_element_attribute_double(LeptrisElement elem, const char* name, double default_value);

/**
 * Get attribute value as boolean
 *
 * @param elem Element
 * @param name Attribute name
 * @param default_value Value to return if attribute not found
 * @return Attribute value as boolean, or default_value if not found
 *
 * Returns true if attribute exists and value is "true" or "1" (case-insensitive).
 * Returns false if attribute exists and value is "false" or "0" (case-insensitive).
 * Returns default_value if attribute doesn't exist.
 */
LEPTRIS_API int leptris_element_attribute_bool(LeptrisElement elem, const char* name, int default_value);

/**
 * Get attribute value as unsigned integer
 *
 * @param elem Element
 * @param name Attribute name
 * @param default_value Value to return if attribute not found
 * @return Attribute value as unsigned int, or default_value if not found
 *
 * Converts attribute value to unsigned int using strtoul(). Returns default_value
 * if attribute doesn't exist or value is empty/invalid.
 */
LEPTRIS_API unsigned int leptris_element_attribute_uint(LeptrisElement elem, const char* name, unsigned int default_value);

/**
 * Get attribute value as float
 *
 * @param elem Element
 * @param name Attribute name
 * @param default_value Value to return if attribute not found
 * @return Attribute value as float, or default_value if not found
 *
 * Converts attribute value to float using strtof(). Returns default_value
 * if attribute doesn't exist or value is empty/invalid.
 */
LEPTRIS_API float leptris_element_attribute_float(LeptrisElement elem, const char* name, float default_value);

/**
 * Get attribute value as string with default
 *
 * @param elem Element
 * @param name Attribute name
 * @param default_value Value to return if attribute not found
 * @return Attribute value, or default_value if not found
 *
 * Memory: String is owned by element. Do not free or modify.
 * The default_value string must remain valid for the duration of use.
 */
LEPTRIS_API const char* leptris_element_attribute_string(LeptrisElement elem, const char* name, const char* default_value);

/**
 * Get number of attributes on an element
 *
 * The exact linked-list length — elements with 255 or more attributes
 * (the compact internal count saturates at 255, #2394) are counted by
 * walking the list. Size the attributes_snapshot offset arrays at
 * attribute_count + 1.
 *
 * @param elem Element
 * @return Attribute count or 0 if elem is NULL
 */
LEPTRIS_API size_t leptris_element_attribute_count(LeptrisElement elem);

/**
 * ALL attribute names, values, and namespace data in ONE crossing
 * (leptris#1689 — the element-face sibling of the #1670 plan-value
 * snapshot; two-phase capacity/retry contract).
 *
 * Phase 1 (sizing): pass NULL for the names and values blobs — the
 * return value is the maximum byte capacity any single lane
 * requires (names, values, and, when requested, the ns lanes; every
 * lane sized to the returned capacity is always sufficient).
 * Buffers are untouched.
 *
 * Phase 2 (read): pass buffers of at least the returned capacity.
 * Returns 0 on success; (size_t)-1 when any PROVIDED buffer is
 * smaller than its lane requires (retry at the phase-1 capacity —
 * (size_t)-1 on an element whose attributes were mutated between
 * calls).
 *
 * Each lane is a NUL-terminated string blob with a parallel offset
 * array of attribute_count+1 entries: entry i is the byte offset of
 * attribute i's string, entry [attribute_count] is that lane's total
 * byte length. A lane is written only when its blob is non-NULL
 * (the ns lanes are optional — bindings that only need names/values
 * pass NULL for all four ns arguments).
 *
 * Namespace lanes: a no-namespace attribute records SIZE_MAX in its
 * prefix/uri offset slot and writes nothing to the blob. Prefixed
 * attributes carry the prefix as spelled and the URI resolved
 * through the element's in-scope declarations (the same semantics
 * as leptris_attribute_namespace_uri, #1664/#542).
 *
 * Names/values are the element's own strings (document-lifetime);
 * the snapshot copies them into the caller's buffers.
 *
 * @param elem Element (NULL returns 0)
 * @return 0 on success, required capacity when sizing, (size_t)-1
 *         when a provided buffer is too small
 */
LEPTRIS_API size_t leptris_element_attributes_snapshot(
    LeptrisElement elem,
    char* names, size_t names_cap, size_t* name_offsets,
    char* values, size_t values_cap, size_t* value_offsets,
    char* ns_prefixes, size_t prefixes_cap, size_t* prefix_offsets,
    char* ns_uris, size_t uris_cap, size_t* uri_offsets);

/* leptris#1855 (ask 1): batched child materialization under the
 * #408 address-Integer law — one crossing per PARENT returns every
 * child's address and node kind, replacing the binding's per-child
 * FFI walk. Returns the element's child count; the (addr, kind)
 * pairs are written in document order only when cap >= count —
 * otherwise nothing is written and the count comes back so the
 * caller sizes and retries. A 0 address reads as "no children". */
LEPTRIS_API size_t leptris_element_children_batch(
    uintptr_t elem_addr,
    uintptr_t* child_addrs, uint8_t* child_kinds, size_t cap);

/* leptris#1855 (ask 2): engine-side name comparison — strcmp
 * semantics (-1/0/1) between the node's name and the caller's
 * (name, len) lens, with no String constructed on either side.
 * Element nodes compare their name; non-element nodes compare as
 * the empty string. A 0 address is an error lane: -2. */
LEPTRIS_API int leptris_node_name_compare(uintptr_t node_addr,
                                          const char* name, size_t len);

/* leptris#1874: bulk namespace-declaration snapshot — the whole
 * subtree's declared namespaces in ONE crossing (the binding's
 * collect_native_namespaces walk paid one namespace_definitions FFI
 * round trip per node). Pre-order DFS under `elem`; one row per
 * (element carrying declarations, declaration) in document order,
 * exactly the rows the binding's per-node namespace_definitions
 * union produces.
 *
 * Each row carries the element's path depth (0 = `elem` itself, 1 =
 * a child, ...) and blob offsets: the path names (depth NUL-
 * terminated components in ancestor-first order, `names_off`), the
 * prefix (`prefix_off`/`prefix_len`, NUL-terminated in the blob;
 * 0xFFFFFFFFu off = a default-namespace declaration, no prefix),
 * and the URI (`href_off`/`href_len`, NUL-terminated in the blob;
 * len 0 = an xmlns="" undeclaration). Legacy xmlns:* attributes
 * added through the attribute API are included (same union as
 * leptris_element_namespace_count).
 *
 * Contract (the attributes_snapshot discipline): with `rows == NULL`
 * returns 0 and writes the required row count to *out_row_count and
 * the required blob bytes to *blob_used (either pointer may be
 * NULL); with non-NULL buffers smaller than required returns
 * (size_t)-1 and writes nothing; on success returns 0 and writes
 * the used blob bytes to *blob_used when non-NULL.
 *
 * Memory: the snapshot copies strings into the caller's blob;
 * nothing borrows the document.
 */
typedef struct {
    uint32_t depth;       /* 0 = elem itself, 1 = child, ... */
    uint32_t name_count;  /* == depth */
    uint32_t names_off;   /* blob offset of the first path name */
    uint32_t prefix_off;  /* 0xFFFFFFFFu = default-ns declaration */
    uint32_t prefix_len;
    uint32_t href_off;
    uint32_t href_len;
} leptris_ns_decl_row;

LEPTRIS_API size_t leptris_element_namespace_declarations_snapshot(
    LeptrisElement elem,
    leptris_ns_decl_row* rows, size_t rows_cap, size_t* out_row_count,
    char* blob, size_t blob_cap, size_t* blob_used);

/**
 * Get name of attribute by index
 *
 * @param elem Element
 * @param index Attribute index (0-based)
 * @return Attribute name or NULL if index out of range
 *
 * Memory: String is owned by element. Do not free.
 */
LEPTRIS_API const char* leptris_element_attribute_name_at(LeptrisElement elem, size_t index);

/**
 * Get value of attribute by index
 *
 * @param elem Element
 * @param index Attribute index (0-based)
 * @return Attribute value or NULL if index out of range
 *
 * Memory: String is owned by element. Do not free.
 */
LEPTRIS_API const char* leptris_element_attribute_value_at(LeptrisElement elem, size_t index);

/**
 * Attribute iteration — first attribute of an element
 *
 * Handle-based iteration for bindings and C callers that want to
 * walk attributes as objects rather than by index (each _at call
 * re-walks the list from the head, making index iteration O(n^2);
 * handle iteration is O(n) total).
 *
 * for (LeptrisAttribute a = leptris_element_first_attribute(e); a;
 *      a = leptris_attribute_next(a)) { ... }
 *
 * @param elem Element
 * @return First attribute handle, or NULL if the element has none
 *
 * Memory: Handles are owned by the document; do not free. Valid
 * until the attribute is removed or the document is freed.
 */
LEPTRIS_API LeptrisAttribute leptris_element_first_attribute(LeptrisElement elem);

/**
 * Attribute iteration — next attribute
 *
 * @param attr Current attribute handle
 * @return Next attribute handle, or NULL at the end of the list
 *
 * Memory: Same ownership as the incoming handle.
 */
LEPTRIS_API LeptrisAttribute leptris_attribute_next(LeptrisAttribute attr);

/**
 * Get an attribute's name from its handle
 *
 * @param attr Attribute handle
 * @return Attribute name (empty string for a NULL handle)
 *
 * Memory: String is owned by the document. Do not free.
 */
LEPTRIS_API const char* leptris_attribute_get_name(LeptrisAttribute attr);

/**
 * Get an attribute's value from its handle
 *
 * Expands entity references on first access (same contract as
 * leptris_element_attribute). The element argument supplies the
 * document pool for expansion — attr must belong to elem.
 *
 * @param elem Owning element
 * @param attr Attribute handle (must belong to elem)
 * @return Attribute value with entities expanded (empty string for
 *         a NULL handle)
 *
 * Memory: String is owned by the document. Do not free.
 */
LEPTRIS_API const char* leptris_attribute_get_value(LeptrisElement elem, LeptrisAttribute attr);

/**
 * Bulk attribute read face (#1254): one C pass per element returns
 * names, values, AND attribute handles in parallel — the shape
 * bindings need to replace the 4-calls-per-attribute chain
 * (first / get_name / get_value / next) with a single dispatch.
 *
 * Names and values are the element's canonical attribute list in
 * source order (xmlns declarations excluded — they live in the
 * separate namespace channel, matching
 * leptris_element_first_attribute). Handles let mutation-capable
 * consumers keep native attribute references; pass NULL for any
 * column to skip it.
 *
 * @param elem Element
 * @param out_names Output array of name strings, or NULL to skip
 * @param out_values Output array of value strings (parallel), or
 *                   NULL to skip
 * @param out_attrs Output array of attribute handles (parallel), or
 *                  NULL to skip
 * @param max_count Capacity of the non-NULL output arrays
 * @return The total attribute count (min(total, max_count) copied)
 *
 * Memory: Strings and handles are owned by the element/document.
 * Do not free separately. Handles stay valid until the attribute
 * is removed or the document is freed.
 */
LEPTRIS_API size_t leptris_element_attribute_pairs(
    LeptrisElement elem, const char** out_names, const char** out_values,
    LeptrisAttribute* out_attrs, size_t max_count);

/**
 * Get number of child elements
 *
 * @param elem Element
 * @return Number of children or 0 if elem is NULL
 */
LEPTRIS_API size_t leptris_element_child_count(LeptrisElement elem);

/**
 * Get child element by index
 *
 * @param elem Element
 * @param index Child index (0-based)
 * @return Child element or NULL if index out of bounds
 *
 * Memory: Element is owned by document. Do not free separately.
 *
 * Performance: **O(index)**.  Walks the linked-list of children from
 * `first_child` to reach the requested index.  The legacy index-cache
 * (`children_array`) was removed in TODO 90 Phase 1 to shrink the
 * element struct; sequential iteration via
 * `leptris_element_first_child_any` + `next_sibling_any` is O(1) per
 * step and is the recommended pattern when iterating all children.
 */
LEPTRIS_API LeptrisElement leptris_element_child(LeptrisElement elem, size_t index);

/**
 * Get parent element
 *
 * @param elem Element
 * @return Parent element or NULL if elem is root or NULL
 *
 * Memory: Element is owned by document. Do not free separately.
 */
LEPTRIS_API LeptrisElement leptris_element_parent(LeptrisElement elem);

/**
 * Get root element from any element in the document
 *
 * @param elem Any element in the document
 * @return Root element of the document, or NULL if elem is NULL or not in a document
 *
 * Memory: Element is owned by document. Do not free separately.
 */
LEPTRIS_API LeptrisElement leptris_element_root(LeptrisElement elem);

/**
 * Get hash value of element for comparison
 *
 * @param elem Element
 * @return Hash value based on element name and attributes
 *
 * Computes a hash value for the element based on its name and attributes.
 * This can be used for quick comparison between elements.
 * Returns 0 if elem is NULL.
 */
LEPTRIS_API size_t leptris_element_hash_value(LeptrisElement elem);

/* ============================================================================
 * Element Modification Operations
 * ============================================================================ */

/**
 * Create new element in document
 *
 * @param doc Document that will own the element
 * @param name Element name (without namespace prefix)
 * @return New element or NULL on error
 *
 * Memory: Element owned by document, freed when document freed
 */
LEPTRIS_API LeptrisElement leptris_element_create(LeptrisDocument doc, const char* name);

/**
 * Create a new element with attributes set in one call (#1344)
 *
 * The fused twin of create + N x set_attribute: one crossing
 * builds the element with every attribute attached — the
 * builder-shape answer for programmatic document construction.
 * Attribute semantics are identical to leptris_element_set_attribute
 * per pair (same name handling, same value copy); a duplicate name
 * replaces, last wins.
 *
 * @param doc Document that will own the element
 * @param name Element name (QName prefixes handled like
 *             leptris_element_create)
 * @param attr_names Attribute names; may be NULL when attr_count
 *                   is 0. A NULL element or NULL name string fails
 *                   the call.
 * @param attr_values Attribute values; a NULL entry stores the
 *                    empty string
 * @param attr_count Number of name/value pairs
 * @return New element or NULL on error
 *
 * Memory: Element owned by document, freed when document freed
 */
LEPTRIS_API LeptrisElement leptris_element_new_with_attributes(
    LeptrisDocument doc, const char* name, const char** attr_names,
    const char** attr_values, size_t attr_count);

/**
 * Set element name (rename element tag)
 *
 * @param elem Element to rename
 * @param new_name New element name (will be copied)
 * @return LEPTRIS_OK on success, error code otherwise
 *
 * Example:
 *   // Change &lt;old&gt; to &lt;new&gt;
 *   leptris_element_set_name(elem, "new");
 *
 * Memory: Name is copied (pooled for pool documents)
 */
LEPTRIS_API LeptrisStatus leptris_element_set_name(LeptrisElement elem, const char* new_name);

/**
 * Append child element
 *
 * @param parent Parent element
 * @param child Child element to append
 * @return LEPTRIS_OK on success, error code otherwise
 */
/* #408: address-based attach — bindings pass raw addresses and
 * skip the per-node FFI pointer-wrapper mint. Same semantics and
 * status contract as leptris_element_append_child. */
LEPTRIS_API LeptrisStatus leptris_element_add_child_addr(uintptr_t parent_addr,
                                                        uintptr_t child_addr);

/* #1636: add_child_addr twin returning the EFFECTIVE installed
 * child address. A same-document attach installs the argument —
 * installed_addr receives it unchanged; a foreign node is adopted
 * by copy (#1528) and installed_addr receives the copy's address,
 * which the caller must use for every later handle. installed_addr
 * may be NULL (status-only). Same status contract as
 * add_child_addr.
 * Memory: the installed node is owned by parent's document. */
LEPTRIS_API LeptrisStatus leptris_element_add_child_addr_installed(
    uintptr_t parent_addr, uintptr_t child_addr,
    uintptr_t* installed_addr);
LEPTRIS_API LeptrisStatus leptris_element_append_child(LeptrisElement parent, LeptrisElement child);

/**
 * Create a new element and append it to parent in one call.
 *
 * The fused twin of create + append_child: one document resolution,
 * one public entry — the builder-shape answer to single-call DOM
 * construction APIs. Identical tree semantics to the two-call pair
 * (same name handling incl. QName splits, same append rules).
 *
 * Memory: the element is owned by parent's document; freed via
 * leptris_document_free. Returns NULL on invalid args or allocation
 * failure (nothing is attached in that case).
 */
LEPTRIS_API LeptrisElement leptris_element_create_child(LeptrisElement parent, const char* name);

/**
 * Prepend child element at the beginning
 *
 * @param parent Parent element
 * @param child Child element to prepend
 * @return LEPTRIS_OK on success, error code otherwise
 */
LEPTRIS_API LeptrisStatus leptris_element_prepend_child(LeptrisElement parent, LeptrisElement child);

/**
 * Insert new node before a sibling
 *
 * @param sibling Sibling element to insert before
 * @param new_node New element to insert
 * @return LEPTRIS_OK on success, error code otherwise
 */
LEPTRIS_API LeptrisStatus leptris_element_insert_before(LeptrisElement sibling, LeptrisElement new_node);

/**
 * Insert new node after a sibling
 *
 * @param sibling Sibling element to insert after
 * @param new_node New element to insert
 * @return LEPTRIS_OK on success, error code otherwise
 */
LEPTRIS_API LeptrisStatus leptris_element_insert_after(LeptrisElement sibling, LeptrisElement new_node);

/**
 * Remove child element
 *
 * @param parent Parent element
 * @param child Child element to remove
 * @return LEPTRIS_OK on success, error code otherwise
 */
LEPTRIS_API LeptrisStatus leptris_element_remove_child(LeptrisElement parent, LeptrisElement child);

/**
 * Remove all children from element
 *
 * @param elem Element to remove children from
 * @return LEPTRIS_OK on success, error code otherwise
 *
 * Removes all child nodes from the element, making it empty.
 * The removed nodes are freed and should not be accessed afterwards.
 */
LEPTRIS_API LeptrisStatus leptris_element_remove_children(LeptrisElement elem);

/**
 * Set element text content
 *
 * @param elem Element
 * @param text New text content (will be copied)
 * @return LEPTRIS_OK on success, error code otherwise
 */
LEPTRIS_API LeptrisStatus leptris_element_set_text(LeptrisElement elem, const char* text);

/**
 * Set attribute value (creates if doesn't exist, updates if exists)
 *
 * @param elem Element
 * @param name Attribute name
 * @param value Attribute value (will be copied)
 * @return LEPTRIS_OK on success, error code otherwise
 */
LEPTRIS_API LeptrisStatus leptris_element_set_attribute(LeptrisElement elem,
                                                       const char* name,
                                                       const char* value);

/**
 * Set attribute value as double (converts to string)
 *
 * @param elem Element
 * @param name Attribute name
 * @param value Numeric value to set
 * @return LEPTRIS_OK on success, error code otherwise
 *
 * Converts the double value to a string and sets it as an attribute.
 */
LEPTRIS_API LeptrisStatus leptris_element_set_attribute_double(LeptrisElement elem,
                                                             const char* name,
                                                             double value);

/**
 * Set attribute value as float (converts to string)
 *
 * @param elem Element
 * @param name Attribute name
 * @param value Numeric value to set
 * @return LEPTRIS_OK on success, error code otherwise
 *
 * Converts the float value to a string and sets it as an attribute.
 */
LEPTRIS_API LeptrisStatus leptris_element_set_attribute_float(LeptrisElement elem,
                                                            const char* name,
                                                            float value);

/**
 * Set attribute value as boolean (converts to string)
 *
 * @param elem Element
 * @param name Attribute name
 * @param value Boolean value to set
 * @return LEPTRIS_OK on success, error code otherwise
 *
 * Converts the boolean value to "true" or "false" and sets it as an attribute.
 */
LEPTRIS_API LeptrisStatus leptris_element_set_attribute_bool(LeptrisElement elem,
                                                           const char* name,
                                                           int value);

/**
 * Set attribute value as integer (converts to string)
 *
 * @param elem Element
 * @param name Attribute name
 * @param value Integer value to set
 * @return LEPTRIS_OK on success, error code otherwise
 *
 * Converts the integer value to a string and sets it as an attribute.
 */
LEPTRIS_API LeptrisStatus leptris_element_set_attribute_int(LeptrisElement elem,
                                                         const char* name,
                                                         int value);

/**
 * Set attribute value as unsigned integer (converts to string)
 *
 * @param elem Element
 * @param name Attribute name
 * @param value Unsigned integer value to set
 * @return LEPTRIS_OK on success, error code otherwise
 *
 * Converts the unsigned integer value to a string and sets it as an attribute.
 */
LEPTRIS_API LeptrisStatus leptris_element_set_attribute_uint(LeptrisElement elem,
                                                          const char* name,
                                                          unsigned int value);

/**
 * Remove attribute
 *
 * @param elem Element
 * @param name Attribute name
 * @return LEPTRIS_OK on success, LEPTRIS_ERROR_NOT_FOUND if attribute doesn't exist
 */
LEPTRIS_API LeptrisStatus leptris_element_remove_attribute(LeptrisElement elem, const char* name);

/**
 * Remove all attributes from element
 *
 * @param elem Element
 * @return LEPTRIS_OK on success
 */
LEPTRIS_API LeptrisStatus leptris_element_remove_all_attributes(LeptrisElement elem);

/**
 * Find first child element with given tag name
 *
 * @param elem Element to search in
 * @param name Tag name to find
 * @return First matching child element or NULL if not found
 *
 * Memory: Element is owned by document. Do not free separately.
 */
LEPTRIS_API LeptrisElement leptris_element_find_child(LeptrisElement elem, const char* name);

/**
 * Find first child with given name and attribute value
 *
 * @param elem Element to search in
 * @param child_name Child tag name (NULL to match any tag)
 * @param attr_name Attribute name to check
 * @param attr_value Attribute value to match
 * @return First matching child element or NULL if not found
 *
 * Memory: Element is owned by document. Do not free separately.
 */
LEPTRIS_API LeptrisElement leptris_element_find_child_by_attr(LeptrisElement elem,
                                                             const char* child_name,
                                                             const char* attr_name,
                                                             const char* attr_value);

/**
 * Get next sibling element with specified name
 *
 * @param elem Element to start from
 * @param name Element name to find (NULL to get next sibling regardless of name)
 * @return Next sibling with matching name, or NULL if not found
 *
 * Memory: Element is owned by document. Do not free separately.
 */
LEPTRIS_API LeptrisElement leptris_element_next_sibling(LeptrisElement elem, const char* name);

/**
 * Get previous sibling element with specified name
 *
 * @param elem Element to start from
 * @param name Element name to find (NULL to get previous sibling regardless of name)
 * @return Previous sibling with matching name, or NULL if not found
 *
 * Memory: Element is owned by document. Do not free separately.
 */
LEPTRIS_API LeptrisElement leptris_element_previous_sibling(LeptrisElement elem, const char* name);

/**
 * Get first child element with specified name
 *
 * @param elem Element to search in
 * @param name Element name to find (NULL to get first child regardless of name)
 * @return First child with matching name, or NULL if not found
 *
 * Memory: Element is owned by document. Do not free separately.
 */
LEPTRIS_API LeptrisElement leptris_element_first_child(LeptrisElement elem, const char* name);

/**
 * Get last child element with specified name
 *
 * @param elem Element to search in
 * @param name Element name to find (NULL to get last child regardless of name)
 * @return Last child with matching name, or NULL if not found
 *
 * Memory: Element is owned by document. Do not free separately.
 */
LEPTRIS_API LeptrisElement leptris_element_last_child(LeptrisElement elem, const char* name);

/**
 * Get first child element regardless of name
 *
 * @param elem Element to search in
 * @return First child element or NULL if elem has no children
 *
 * Convenience function that returns the first child element
 * regardless of its name. Same as leptris_element_first_child(elem, NULL).
 *
 * Memory: Element is owned by document. Do not free separately.
 */
LEPTRIS_API LeptrisElement leptris_element_first_child_any(LeptrisElement elem);

/**
 * Get last child element regardless of name
 *
 * @param elem Parent element
 * @return Last child element or NULL if elem has no children
 *
 * Convenience function that returns the last child element
 * regardless of its name.
 *
 * Memory: Element is owned by document. Do not free separately.
 */
LEPTRIS_API LeptrisElement leptris_element_last_child_any(LeptrisElement elem);

/**
 * Get next sibling element regardless of name
 *
 * @param elem Element to start from
 * @return Next sibling element or NULL if elem is last child
 *
 * Convenience function that returns the next sibling element
 * regardless of its name. Same as leptris_element_next_sibling(elem, NULL).
 *
 * Memory: Element is owned by document. Do not free separately.
 */
LEPTRIS_API LeptrisElement leptris_element_next_sibling_any(LeptrisElement elem);

/**
 * Get child elements in bulk
 *
 * Fills out_children with up to max_count element children in
 * document order, skipping interleaved text/comment/CDATA nodes.
 * Size the array from leptris_element_child_count.
 */
LEPTRIS_API size_t leptris_element_children(
    LeptrisElement elem, LeptrisElement* out_children, size_t max_count);

/**
 * Get previous sibling element regardless of name
 *
 * @param elem Current element
 * @return Previous sibling element, or NULL if not found
 *
 * Convenience function that returns the previous sibling element
 * regardless of its name. Same as leptris_element_previous_sibling(elem, NULL).
 *
 * Memory: Element is owned by document. Do not free separately.
 */
LEPTRIS_API LeptrisElement leptris_element_previous_sibling_any(LeptrisElement elem);

/**
 * Get child element text content
 *
 * @param elem Parent element
 * @return Text content of first child text node, or NULL if not found
 *
 * Returns the text content of the first text node child.
 * This is a convenience function for accessing element text.
 *
 * Memory: String is owned by element. Do not free or modify.
 */
LEPTRIS_API const char* leptris_element_child_value(LeptrisElement elem);

/**
 * Deep copy element into a destination document (detached).
 *
 * @param src Element to copy (subtree copied recursively)
 * @param dest_doc Document that will own the copy. May be the same
 *                 document or a different one (cross-document copy).
 * @return Newly created copy detached from any parent, or NULL on
 *         error (bad args or pool allocation failure).
 *
 * Issue #148 Phase 1: backs `Node#dup` / `#clone` in the Ruby
 * binding. The copy carries no parent reference and the caller
 * owns attaching it via `leptris_element_append_child`.
 *
 * Memory: Copy is owned by `dest_doc`; released by
 *         `leptris_document_free`.
 */
LEPTRIS_API LeptrisElement leptris_element_copy(LeptrisElement src,
                                              LeptrisDocument dest_doc);

/**
 * Deep copy an entire document.
 *
 * @param src Source document
 * @return Newly created document, or NULL on error
 *
 * Copies the tree (root element + all descendants), the XML
 * declaration (version/encoding/standalone), document-level
 * processing instructions, and (if present) the DOCTYPE.
 *
 * Memory: Caller owns the result; release with
 *         `leptris_document_free`.
 */
LEPTRIS_API LeptrisDocument leptris_document_copy(LeptrisDocument src);

/**
 * Deep copy element and append to parent
 *
 * @param parent Parent element to append to
 * @param source Element to copy (can be from different document)
 * @return Newly created copy, or NULL on error
 *
 * Creates a deep copy including all children and attributes.
 * The copy belongs to parent's document.
 *
 * Memory: Copy is owned by parent's document
 */
LEPTRIS_API LeptrisElement leptris_element_append_copy(LeptrisElement parent, LeptrisElement source);

/**
 * Deep copy element and prepend to parent
 *
 * @param parent Parent element to prepend to
 * @param source Element to copy (can be from different document)
 * @return Newly created copy, or NULL on error
 *
 * Creates a deep copy and inserts at the beginning of parent's children.
 * The copy belongs to parent's document.
 *
 * Memory: Copy is owned by parent's document
 */
LEPTRIS_API LeptrisElement leptris_element_prepend_copy(LeptrisElement parent, LeptrisElement source);

/**
 * Deep copy element and insert before sibling
 *
 * @param sibling Sibling element to insert before
 * @param source Element to copy (can be from different document)
 * @return Newly created copy, or NULL on error
 *
 * Creates a deep copy and inserts it before the sibling.
 * The copy belongs to sibling's document.
 *
 * Memory: Copy is owned by sibling's document
 */
LEPTRIS_API LeptrisElement leptris_element_insert_copy_before(LeptrisElement sibling, LeptrisElement source);

/**
 * Deep copy element and insert after sibling
 *
 * @param sibling Sibling element to insert after
 * @param source Element to copy (can be from different document)
 * @return Newly created copy, or NULL on error
 *
 * Creates a deep copy and inserts it after the sibling.
 * The copy belongs to sibling's document.
 *
 * Memory: Copy is owned by sibling's document
 */
LEPTRIS_API LeptrisElement leptris_element_insert_copy_after(LeptrisElement sibling, LeptrisElement source);

/* ============================================================================
 * Serialization Operations
 * ============================================================================ */

/**
 * Options for XML serialization
 *
 * Definition lives in leptris/types.h.
 */

/**
 * Serialize document to XML string
 *
 * @param doc Document to serialize
 * @param options Serialization options (NULL for defaults: compact, no declaration)
 * @return XML string or NULL on error (caller must free with leptris_free_string)
 *
 * Example (compact):
 *   char* xml = leptris_document_serialize(doc, NULL);
 *   printf("%s\n", xml);
 *   leptris_free_string(xml);
 *
 * Example (pretty-print with declaration):
 *   LeptrisSerializeOptions opts = { .indent = 2, .xml_declaration = 1, .encoding = "UTF-8" };
 *   char* xml = leptris_document_serialize(doc, &opts);
 *   printf("%s\n", xml);
 *   leptris_free_string(xml);
 *
 * Memory: Caller must free returned string with leptris_free_string()
 */
LEPTRIS_API char* leptris_document_serialize(LeptrisDocument doc,
                                             const LeptrisSerializeOptions* options);

/**
 * Serialize a document into a caller-provided buffer (issue #535)
 *
 * One call, zero library-side allocations for the result: the
 * common FFI pattern (serialize + read_string + free_string)
 * collapses, and bindings can write into MemoryPointer-backed
 * storage directly.
 *
 * @param doc Document
 * @param buf Output buffer, or NULL to just query the size
 * @param capacity Capacity of buf in bytes
 * @param out_len Out: written length WITHOUT the NUL (may be NULL)
 * @return Bytes needed INCLUDING the NUL terminator. Copy happens
 *         only when buf is non-NULL and capacity >= return value.
 *         0 on failure.
 */
LEPTRIS_API char* leptris_document_serialize_ext(LeptrisDocument doc,
    const LeptrisSerializeOptions* options,
    const LeptrisSerializeExtOptions* ext);

/**
 * Size-aware leptris_document_serialize_ext (issue #644): the ext
 * struct may GROW, and FFI/binding callers allocate only the fields
 * they know. Pass your compile-time sizeof(LeptrisSerializeExtOptions)
 * — every field beyond your buffer stays at its zero default instead
 * of being read out of bounds. leptris_document_serialize_ext is
 * this entry with the full size.
 *
 * @param doc Document
 * @param options Serialization options, or NULL for defaults
 * @param ext Extended options, or NULL
 * @param ext_size sizeof of the caller's ext-struct allocation
 * @return Serialized XML string (caller frees with
 *         leptris_free_string), or NULL
 */
LEPTRIS_API char* leptris_document_serialize_ext_sized(LeptrisDocument doc,
    const LeptrisSerializeOptions* options,
    const LeptrisSerializeExtOptions* ext,
    size_t ext_size);

/**
 * Serialize a document with the §16.2 HTML method (#1309)
 *
 * Forces the HTML serialization rules (void elements unclosed,
 * raw-text script/style, HTML attribute escaping) regardless of the
 * document's mode — the XSLT method="html" semantic, public.
 * HTML-parsed and create_html documents get this behavior by
 * default; this entry forces it on any document.
 *
 * @param doc Document
 * @param options Frozen serialize options (NULL = defaults)
 * @return Serialized HTML string
 * Memory: Caller must call leptris_free_string() when done.
 */
LEPTRIS_API char* leptris_document_serialize_html(
    LeptrisDocument doc, const LeptrisSerializeOptions* options);

/**
 * Save a document as HTML to a file (#1309)
 *
 * @param doc Document
 * @param filepath Destination path
 * @param options Frozen serialize options (NULL = defaults)
 * @return LEPTRIS_OK (0), or a negative LeptrisStatus on failure
 */
LEPTRIS_API int leptris_document_save_html(LeptrisDocument doc,
                                           const char* filepath,
                                           const LeptrisSerializeOptions* options);

/**
 * Extended element serialization (issue #882): the same option
 * surface as leptris_document_serialize_ext — indent_text,
 * indent_unit, expand_empty — at element level.
 *
 * @param elem Element subtree to serialize
 * @param options Serialization options, or NULL for defaults
 * @param ext Extended options, or NULL
 * @return Serialized XML string (caller frees with
 *         leptris_free_string), or NULL
 */
LEPTRIS_API char* leptris_element_serialize_ext(LeptrisElement elem,
    const LeptrisSerializeOptions* options,
    const LeptrisSerializeExtOptions* ext);

/* Size-aware twin (issue #644 pattern). */
LEPTRIS_API char* leptris_element_serialize_ext_sized(LeptrisElement elem,
    const LeptrisSerializeOptions* options,
    const LeptrisSerializeExtOptions* ext,
    size_t ext_size);

LEPTRIS_API size_t leptris_document_serialize_into(LeptrisDocument doc,
                                                   char* buf,
                                                   size_t capacity,
                                                   size_t* out_len,
                                                   const LeptrisSerializeOptions* options);

/**
 * Serialize document with automatic options (legacy alias)
 *
 * Equivalent to leptris_document_serialize with options chosen from
 * the document's own properties (XML declaration included when the
 * source had one). Kept because it was exported before options
 * existed; prefer leptris_document_serialize for new code.
 *
 * Declared here retroactively (2026-08-22): the symbol was
 * implemented, exported, and used by bindings, but never declared
 * in any public header — invisible to header-derived cdef/bindgen
 * mirrors and to export audits.
 *
 * DEPRECATED: prefer leptris_document_serialize in new code; this
 * alias will not gain options or fixes beyond ABI stability.
 *
 * @param doc Document
 * @return XML string or NULL on error
 *
 * Memory: Caller must free returned string with leptris_free_string()
 */
LEPTRIS_API char* leptris_serialize_document(LeptrisDocument doc);

/**
 * Serialize element subtree to XML string
 *
 * @param elem Element to serialize
 * @param options Serialization options (NULL for defaults)
 * @return XML string or NULL on error (caller must free with leptris_free_string)
 *
 * Memory: Caller must free returned string with leptris_free_string()
 */
LEPTRIS_API char* leptris_element_serialize(LeptrisElement elem,
                                            const LeptrisSerializeOptions* options);

/**
 * Serialize an element subtree into a caller-provided buffer
 * (issue #535) — same contract as leptris_document_serialize_into.
 */
LEPTRIS_API size_t leptris_element_serialize_into(LeptrisElement elem,
                                                  char* buf,
                                                  size_t capacity,
                                                  size_t* out_len,
                                                  const LeptrisSerializeOptions* options);

/**
 * Save document to file
 *
 * @param doc Document to save
 * @param filepath Path to output file
 * @param options Serialization options (NULL for defaults: compact, no declaration)
 * @return LEPTRIS_OK on success, error code on failure
 *
 * Thread safety: Thread-safe (multiple threads can save different files)
 *
 * Example:
 *   LeptrisStatus status = leptris_document_save_file(doc, "output.xml", NULL);
 *   if (status != LEPTRIS_OK) {
 *       printf("Failed to save: %d\n", status);
 *   }
 */
LEPTRIS_API LeptrisStatus leptris_document_save_file(LeptrisDocument doc,
                                                  const char* filepath,
                                                  const LeptrisSerializeOptions* options);

/* ============================================================================
 * Canonical XML (C14N) Operations
 * ============================================================================ */

/**
 * Canonicalize document to C14N format
 *
 * C14N generates a canonical form of an XML document for:
 * - Digital signatures
 * - Cryptographic hashing
 * - Semantic XML comparison
 *
 * Key C14N rules applied:
 * 1. UTF-8 encoding
 * 2. Normalized line endings (\n)
 * 3. Lexicographic attribute ordering
 * 4. Namespace declaration ordering
 * 5. Empty element normalization (&lt;tag&gt;&lt;/tag&gt; not &lt;tag/&gt;)
 * 6. Entity/character reference expansion
 * 7. Attribute value quoting with double quotes
 *
 * @param doc Document to canonicalize
 * @param version C14N version (LEPTRIS_C14N_1_0 or LEPTRIS_C14N_1_1).
 *        C14N 1.1 (REC-xml-c14n11) adds the document-subset apex rules:
 *        xml:lang/xml:space are inherited from omitted ancestors
 *        (xml:id is not), and xml:base is fixed up with
 *        join-URI-References. Whole-document output is identical to
 *        1.0 (there are no omitted ancestors).
 * @param flags Reserved for future use (pass 0)
 * @return Canonicalized XML string (caller must free with leptris_free_string())
 *
 * Memory: Caller must free returned string with leptris_free_string()
 */
LEPTRIS_API char* leptris_c14n_canonicalize(struct leptris_document* doc,
                                          int version,
                                          int flags);

/**
 * Canonicalize a subtree rooted at the given element (issue #169).
 * Same algorithm as leptris_c14n_canonicalize but limited to elem
 * and its descendants. Pairs of PIs and the document's XML
 * declaration are NOT included (subtree C14N is element-scoped).
 *
 * The subtree root is the apex of the document subset: its ancestors
 * are omitted, so in-scope namespace declarations from those ancestors
 * are rendered on it, and under LEPTRIS_C14N_1_1 the apex rules apply
 * (xml:lang/xml:space inheritance and xml:base fixup).
 *
 * @param elem Subtree root
 * @param version C14N version (LEPTRIS_C14N_1_0 or LEPTRIS_C14N_1_1)
 * @param flags Reserved for future use (pass 0)
 * @return Canonicalized XML string (caller must free with
 *         leptris_free_string), or NULL on error
  *
 * Memory: Caller must free the returned string (free() or leptris_free_string).
 */
LEPTRIS_API char* leptris_c14n_canonicalize_subtree(LeptrisElement elem,
                                                   int version,
                                                   int flags);

/**
 * Extended canonicalization with mode, inclusive namespaces, and
 * comments toggle (issue #183).
 *
 * @param doc Document
 * @param version LEPTRIS_C14N_1_0 or LEPTRIS_C14N_1_1
 * @param mode LEPTRIS_C14N_MODE_CANONICAL or LEPTRIS_C14N_MODE_EXCLUSIVE
 * @param inclusive_ns_prefixes NULL or NULL-terminated array of
 *        namespace prefixes to include even under EXCLUSIVE mode.
 *        Pass NULL when not needed.
 * @param with_comments 0 to strip comments, 1 to preserve
 * @return Canonicalized XML string (caller frees with
 *         leptris_free_string), or NULL on error
  *
 * Memory: Caller must free the returned string (free() or leptris_free_string).
 */
LEPTRIS_API char* leptris_c14n_canonicalize_ex(
    struct leptris_document* doc,
    int version,
    LeptrisC14NMode mode,
    const char** inclusive_ns_prefixes,
    int with_comments);

/**
 * Extended subtree canonicalization (issue #183). Same parameters
 * as leptris_c14n_canonicalize_ex but limited to elem + descendants.
 *
 * The version affects inclusive (CANONICAL) mode only: under
 * LEPTRIS_C14N_1_1 the subtree root receives the C14N 1.1 apex rules
 * (xml:lang/xml:space inheritance, xml:base fixup). Exclusive mode is
 * xml-exc-c14n 1.0, which has no 1.1 revision, so its output is the
 * same for both versions.
  *
 * Memory: Caller must free the returned string (free() or leptris_free_string).
 */
LEPTRIS_API char* leptris_c14n_canonicalize_subtree_ex(
    LeptrisElement elem,
    int version,
    LeptrisC14NMode mode,
    const char** inclusive_ns_prefixes,
    int with_comments);

/**
 * Canonicalize a document subset selected by a visibility callback
 * (exclusive C14N node-set entry, issue #2499).
 *
 * `visible` is invoked for every node the canonicalizer considers —
 * elements, attributes, text/CDATA, comments, processing
 * instructions, and in-scope namespace nodes — and returns non-zero
 * to include the node in the document subset. A NULL callback selects
 * the whole document. Elements excluded from the subset still have
 * their visible descendants rendered (orphan/apex semantics: the
 * nearest output ancestor carries the exclusive namespace state), so
 * a caller-side predicate over the callback reproduces the W3C
 * selection idiom `(//. | //@* | //namespace::*)[predicate]`.
 *
 * Mode: LEPTRIS_C14N_MODE_EXCLUSIVE (W3C REC xml-exc-c14n). The
 * InclusiveNamespaces PrefixList semantics match the `_ex` entries.
 * LEPTRIS_C14N_MODE_CANONICAL node-set selection is not supported by
 * this entry yet (returns NULL).
 *
 * Namespace nodes: the callback is asked for every candidate prefix
 * (visibly utilized or PrefixList) in scope on an included element;
 * returning 0 omits that declaration and descendants keep the
 * previous output binding. The in-scope default namespace node is
 * reported with namespace_prefix == NULL. The xmlns="" undeclaration
 * is not a namespace node in the XPath data model and follows the
 * exclusive rules without a callback. Node-set subsets that select
 * namespace nodes without their owner elements are not supported
 * (REC xml-exc-c14n §3.1 constrained implementation).
 *
 * @param doc Document
 * @param version LEPTRIS_C14N_1_0 or LEPTRIS_C14N_1_1
 * @param mode LEPTRIS_C14N_MODE_EXCLUSIVE
 * @param inclusive_ns_prefixes NULL or NULL-terminated PrefixList
 * @param with_comments 0 to strip comments, non-zero to preserve
 * @param visible Node visibility callback, or NULL for the whole
 *        document
 * @param user_data Opaque callback context pointer
 * @return Canonicalized XML string (caller frees with
 *         leptris_free_string), or NULL on error/invalid arguments
 *
 * Memory: Caller must free the returned string (leptris_free_string).
 */
LEPTRIS_API char *
leptris_c14n_canonicalize_nodeset(struct leptris_document *doc, int version, LeptrisC14NMode mode,
                                  const char **inclusive_ns_prefixes, int with_comments,
                                  LeptrisC14nNodeFilterFn visible, void *user_data);

/* ============================================================================
 * Namespace Operations
 * ============================================================================ */

/**
 * Get element's active namespace
 *
 * @param elem Element
 * @return Namespace or NULL if elem has no namespace
 *
 * Memory: Namespace is owned by element. Do not free separately.
 */
LEPTRIS_API LeptrisNamespace leptris_element_namespace(LeptrisElement elem);

/**
 * Set (or detach) an element's namespace (issue #817)
 *
 * The setter counterpart of leptris_element_namespace, matching
 * Nokogiri's node.namespace= semantics:
 * - NULL (or "") DETACHES: the resolved namespace link and the
 *   name's prefix clear, and an xmlns="" undeclaration is added so
 *   an in-scope default namespace cannot capture the now
 *   unqualified name. The detach is PERSISTENT (#2294): an element
 *   detached while no default namespace is in scope keeps that
 *   intent when it is later attached under a default-namespaced
 *   parent — serialization emits the xmlns="" reset there, and
 *   leptris_element_namespace reports NULL. Setting a namespace
 *   again (this call with a URI, add_namespace_definition with a
 *   non-empty default, or leptris_element_set_namespace_uri)
 *   supersedes it.
 * - A non-empty URI REBINDS to an IN-SCOPE declaration carrying
 *   that URI (its prefix is adopted). A URI with no in-scope
 *   declaration returns LEPTRIS_ERROR_NOT_FOUND — this API does
 *   not invent declarations; call
 *   leptris_element_add_namespace_definition first.
 *
 * @param elem Element
 * @param uri Namespace URI, or NULL to detach
 * @return LEPTRIS_OK, or an error status
 */
LEPTRIS_API LeptrisStatus leptris_element_set_namespace(
    LeptrisElement elem, const char* uri);

/**
 * Get an element's own namespace prefix
 *
 * The prefix of the element's qualified name (e.g. "foo" in
 * &lt;foo:child/&gt;), or NULL when the element has none.
 *
 * @param elem Element
 * @return Prefix string or NULL
 *
 * Memory: String is owned by element. Do not free or modify.
 */
LEPTRIS_API const char* leptris_element_prefix(LeptrisElement elem);

/**
 * Get namespace URI
 *
 * @param ns Namespace
 * @return URI string or NULL if ns is NULL
 *
 * Memory: String is owned by namespace. Do not free or modify.
 */
LEPTRIS_API const char* leptris_namespace_uri(LeptrisNamespace ns);

/**
 * Get namespace prefix
 *
 * @param ns Namespace
 * @return Prefix string or NULL if default namespace or ns is NULL
 *
 * Memory: String is owned by namespace. Do not free or modify.
 */
LEPTRIS_API const char* leptris_namespace_prefix(LeptrisNamespace ns);

/**
 * Resolve namespace prefix (with inheritance)
 *
 * @param elem Element to start search from
 * @param prefix Prefix to resolve (NULL for default namespace)
 * @return Namespace URI or NULL if not found
 *
 * Memory: String is owned by element. Do not free or modify.
 */
LEPTRIS_API const char* leptris_element_namespace_for_prefix(LeptrisElement elem, const char* prefix);

/**
 * Get number of namespaces declared on an element
 *
 * Counts xmlns and xmlns:* attributes. O(n) over the attribute list.
 *
 * @param elem Element
 * @return Namespace count or 0 if elem is NULL
 */
LEPTRIS_API size_t leptris_element_namespace_count(LeptrisElement elem);

/**
 * Get the prefix of the namespace declaration at the given index
 * (issue #171). Use with leptris_element_namespace_count to enumerate
 * all declarations on an element.
 *
 * @param elem Element
 * @param index 0-based index, must be < namespace_count
 * @return Prefix string (NULL for the default namespace),
 *         or NULL if index is out of range
 *
 * Memory: String is owned by the element. Do not free or modify.
 */
LEPTRIS_API const char* leptris_element_namespace_decl_prefix(LeptrisElement elem,
                                                              size_t index);

/**
 * Get the URI of the namespace declaration at the given index
 * (issue #171). Pairs with leptris_element_namespace_decl_prefix.
 *
 * @param elem Element
 * @param index 0-based index
 * @return URI string, or NULL if index is out of range
 */
LEPTRIS_API const char* leptris_element_namespace_decl_uri(LeptrisElement elem,
                                                          size_t index);

/**
 * Add a namespace declaration to an element (issue #186).
 *
 * @param elem Element to receive the declaration
 * @param prefix Namespace prefix. NULL or "" means default namespace.
 * @param href Namespace URI (required)
 * @return LEPTRIS_OK on success,
 *         LEPTRIS_ERROR_NULL_ARG if elem or href is NULL,
 *         LEPTRIS_ERROR_MEMORY on allocation failure
 *
 * Memory: prefix and href are pool-copied; caller may free or
 * modify the inputs immediately.
 */
LEPTRIS_API LeptrisStatus leptris_element_add_namespace_definition(
    LeptrisElement elem, const char* prefix, const char* href);

/**
 * Set the default namespace on an element (issue #186).
 * Equivalent to add_namespace_definition(elem, NULL, href).
 */
LEPTRIS_API LeptrisStatus leptris_element_set_default_namespace(
    LeptrisElement elem, const char* href);

/**
 * Remove the namespace declaration matching prefix (issue #186).
 *
 * @param elem Element
 * @param prefix Prefix to match. NULL means default namespace.
 * @return LEPTRIS_OK on success,
 *         LEPTRIS_ERROR_NULL_ARG if elem is NULL,
 *         LEPTRIS_ERROR_NOT_FOUND if no matching declaration exists
 */
LEPTRIS_API LeptrisStatus leptris_element_remove_namespace_definition(
    LeptrisElement elem, const char* prefix);

/**
 * Convert status code to human-readable string
 *
 * The CANONICAL status->message function (leptris_error_message in
 * error.h is a deprecated alias with identical output —
 * TODO.concurrency/04).
 *
 * @param status Status code from leptris_parse_string or other API
 * @return Static string (never NULL, never freed)
  *
 * Memory: Static string. Do not free.
 */
LEPTRIS_API const char* leptris_status_string(LeptrisStatus status);

/* ============================================================================
 * XPath Operations
 * ============================================================================ */

/**
 * Evaluate XPath expression
 *
 * @param doc Document (required)
 * @param context Context element (NULL = the document node —
 *        relative paths then resolve against the document's
 *        children, i.e. the root element matches by name, matching
 *        libxml2/Nokogiri document-level query semantics)
 * @param expression XPath expression string
 * @return XPath result or NULL on error
 *
 * Memory: Caller must call leptris_xpath_result_free() when done
 * Thread safety: Not thread-safe. One evaluation per thread.
 *
 * XPath 1.0 compliance: Full XPath 1.0 specification
 * - All 13 axes: child, descendant, parent, ancestor, sibling, etc.
 * - All 27 functions: string(), count(), position(), etc.
 * - All operators: =, !=, <, <=, >, >=, +, -, *, div, mod, |, and, or
 * - Predicates: [1], [\@attr], [position() > 2], etc.
 */
/* ============================================================================
 * Batch-context evaluation (issue #560)
 * ============================================================================ */

/**
 * Evaluate one expression against N context nodes in a single call
 *
 * Union semantics (NodeSet#xpath): each context element evaluates
 * the expression independently; the results merge into ONE
 * de-duplicated nodeset in document order — the same-node match from
 * several contexts is kept once, and the C side does the work that
 * bindings previously paid N dispatches for.
 *
 * @param doc Document
 * @param contexts Caller array of context elements (all non-NULL)
 * @param count Number of contexts
 * @param expression XPath 1.0 expression
 * @return De-duplicated, document-ordered nodeset, or NULL on
 *         NULL/empty inputs or evaluation failure
 *
 * Memory: free with leptris_xpath_result_free.
 */
LEPTRIS_API LeptrisXPathResult leptris_xpath_eval_nodeset(
    LeptrisDocument doc, LeptrisElement* contexts, size_t count,
    const char* expression);

/** Compiled-expression variant of leptris_xpath_eval_nodeset. */
LEPTRIS_API LeptrisXPathResult leptris_xpath_compiled_eval_nodeset(
    LeptrisDocument doc, LeptrisElement* contexts, size_t count,
    LeptrisXPathCompiled compiled);

LEPTRIS_API LeptrisXPathResult leptris_xpath_eval(
    LeptrisDocument doc,
    LeptrisElement context,
    const char* expression
);

/**
 * Evaluate an XPath expression under a pinned language version
 * (lane 15). The grammar gate rejects constructs above the pinned
 * level with LEPTRIS_ERROR_INVALID_ARG:
 * - LEPTRIS_XPATH_10: strict XPath 1.0 (2.0+ surface rejected —
 *   let, arrow/bang/lookup, inline functions, string templates,
 *   map/array constructors, dynamic calls, named references, errors);
 * - LEPTRIS_XPATH_20: XPath 2.0 (3.0+ surface rejected — inline/focus
 *   functions, named function references, simple map !, string concat
 *   ||, dynamic function calls; 3.1 constructors/lookup/arrow too);
 * - LEPTRIS_XPATH_30: XPath 3.0 (3.1+ surface rejected — map/array
 *   constructors incl. square arrays, lookup ?, arrow =>, 4.0 string
 *   templates);
 * - LEPTRIS_XPATH_31: the full grammar (identical to leptris_xpath_eval).
 *
 * @param doc Document to evaluate against
 * @param context Context element (NULL = the document node)
 * @param expression Expression text
 * @param version LEPTRIS_XPATH_10 / _20 / _30 / _31
 * @param status Optional status out-param
 * @return Result handle, or NULL on error
 * Memory: Caller owns the result (leptris_xpath_result_free).
 */
LEPTRIS_API LeptrisXPathResult leptris_xpath_eval_versioned(
    LeptrisDocument doc,
    LeptrisElement context,
    const char* expression,
    LeptrisXPathVersion version,
    LeptrisStatus* status
);

/**
 * Evaluate an XPath expression with variables, namespaces, a pinned
 * language version and evaluation options (injected clock/timezone).
 *
 * `variables` and `namespaces` may be NULL. `version` is one of
 * LEPTRIS_XPATH_10, LEPTRIS_XPATH_20, LEPTRIS_XPATH_30 or
 * LEPTRIS_XPATH_31 (same grammar gate as leptris_xpath_eval_versioned).
 * `options` (may be NULL) carries the injected evaluation clock
 * (moxml #136): current-dateTime(), current-date(), current-time()
 * and fn:implicit-timezone() then read the supplied instant/offset
 * instead of the system clock.
 *
 * @param doc Document to evaluate against
 * @param context Context node (NULL = document root)
 * @param expression Expression text
 * @param variables Variable set (can be NULL)
 * @param namespaces Namespace set (can be NULL)
 * @param version LEPTRIS_XPATH_10 / _20 / _30 / _31
 * @param options Evaluation options (can be NULL)
 * @param status Optional status out-param
 * @return Result handle, or NULL on error (free with
 *         leptris_xpath_result_free)
 * Memory: Caller owns the result.
 */
LEPTRIS_API LeptrisXPathResult leptris_xpath_eval_with_options(
    LeptrisDocument doc,
    LeptrisElement context,
    const char* expression,
    LeptrisXPathVariableSet variables,
    LeptrisXPathNsSet namespaces,
    LeptrisXPathVersion version,
    const LeptrisXPathEvalOptions* options,
    LeptrisStatus* status
);

/**
 * Compile an XPath expression once, evaluate many times
 *
 * Skips the per-call expression hash + cache probe that
 * leptris_xpath_eval pays — the hot-loop win for bindings
 * (TODO.bindings/03, issue #510 Tier 2).
 *
 * Thread contract: the compiled handle is immutable — any number of
 * threads may evaluate it concurrently (against their own
 * documents). Free only after the last evaluation returns.
 *
 * @param expression XPath 1.0 expression
 * @return Compiled handle, or NULL on syntax error (message via
 *         leptris_last_error)
 *
 * Memory: free with leptris_xpath_compiled_free.
 */
LEPTRIS_API LeptrisXPathCompiled leptris_xpath_compile(const char* expression);

/**
 * Evaluate a compiled expression against a document
 *
 * Same evaluation semantics as leptris_xpath_eval (VM path with the
 * direct-AST fallback); failures snapshot into the document's error
 * slot (leptris_document_last_error).
 *
 * @param compiled Handle from leptris_xpath_compile
 * @param doc Document to evaluate against
 * @param context Context element, or NULL for the document root
 * @return Result (free with leptris_xpath_result_free), or NULL
 */
LEPTRIS_API LeptrisXPathResult leptris_xpath_compiled_eval(
    LeptrisXPathCompiled compiled, LeptrisDocument doc,
    LeptrisElement context);

/**
 * Free a compiled expression handle
 *
 * Must not race with in-flight evaluations of the same handle.
 */
/* Source text of a compiled expression (owned by the handle).
 * Memory: valid until leptris_xpath_compiled_free. */
LEPTRIS_API const char* leptris_xpath_compiled_text(
        LeptrisXPathCompiled compiled);

LEPTRIS_API void leptris_xpath_compiled_free(LeptrisXPathCompiled compiled);

/**
 * Evaluate a compiled expression with external namespace bindings
 *
 * Compiled-handle counterpart of leptris_xpath_eval_ns
 * (TODO.engine/02): prefixed name tests resolve through the binding
 * set, same semantics, minus the per-call parse.
 */
LEPTRIS_API LeptrisXPathResult leptris_xpath_compiled_eval_ns(
    LeptrisXPathCompiled compiled, LeptrisDocument doc,
    LeptrisElement context, LeptrisXPathNsSet ns);

/**
 * Evaluate a compiled expression with external variables
 *
 * Compiled-handle counterpart of leptris_xpath_eval_with_vars_context
 * (TODO.engine/02): $var references resolve through the variable
 * set, same semantics, minus the per-call parse.
 */
LEPTRIS_API LeptrisXPathResult leptris_xpath_compiled_eval_vars(
    LeptrisXPathCompiled compiled, LeptrisDocument doc,
    LeptrisElement context, LeptrisXPathVariableSet variables);

/**
 * Evaluate a compiled expression with namespaces AND variables
 *
 * The combined form (issue #608): prefixed name tests resolve
 * through the binding set and $var references through the variable
 * set in one compiled call — bindings no longer fall back to
 * uncompiled evaluation for expressions like count(//x:b[@id=$id]).
 * Either argument may be NULL for the single-set behavior.
 */
LEPTRIS_API LeptrisXPathResult leptris_xpath_compiled_eval_ns_vars(
    LeptrisXPathCompiled compiled, LeptrisDocument doc,
    LeptrisElement context, LeptrisXPathNsSet ns,
    LeptrisXPathVariableSet variables);

/**
 * Compile an XSLT 1.0 stylesheet (TODO.transform)
 *
 * The stylesheet is compiled ONCE into an immutable instruction
 * forest: patterns compile to XPath ASTs, select/test expressions go
 * through leptris_xpath_compile, and literal result elements are
 * stored verbatim. The handle can then be applied to any number of
 * documents with no re-parsing.
 *
 * @param stylesheet_xml The stylesheet document (UTF-8)
 * @param len Byte length of stylesheet_xml
 * @return Compiled stylesheet, or NULL on syntax error (message via
 *         leptris_last_error)
 *
 * Memory: free with leptris_xslt_free.
 */
LEPTRIS_API LeptrisXslt leptris_xslt_parse(const char* stylesheet_xml,
                                            size_t len);

/**
 * Compile a stylesheet from a file
 *
 * Reads `path` (UTF-8) and compiles via leptris_xslt_parse. Also
 * resolves §2.7 embedded stylesheets (xml-stylesheet PI with an
 * href="#id" fragment) when the document root is not a stylesheet.
 */
LEPTRIS_API LeptrisXslt leptris_xslt_parse_file(const char* path);

/**
 * Schema resolver callback for xsl:import-schema (leptris#2685).
 *
 * Called to fetch a schema document named by
 * <xsl:import-schema schema-location="...">: `location` is the
 * attribute value as written, `base_uri` the stylesheet base URI
 * (NULL when unknown). Return 1 and store a newly-allocated buffer
 * (freed by the engine with free()) in *out_bytes / *out_len; return
 * 0 on failure (the stylesheet compile then fails with XTSE0215).
 */
typedef int (*LeptrisSchemaResolver)(void* user_data,
                                     const char* location,
                                     const char* base_uri,
                                     char** out_bytes, size_t* out_len);

/**
 * Compile options for leptris_xslt_parse_ex / _parse_file_ex
 * (leptris#2685). Append-only ABI: pass struct_size = sizeof(struct).
 */
typedef struct LeptrisXsltCompileOptions {
    size_t struct_size;             /* sizeof(LeptrisXsltCompileOptions) */
    const char* base_uri;           /* stylesheet base URI for relative
                                       schema-location resolution */
    LeptrisSchemaResolver resolve_schema; /* optional schema fetcher */
    void* schema_user_data;         /* passed to resolve_schema */
    unsigned flags;                 /* bit0 (0x1): XSD 1.1 dialect for
                                       imported schemas */
} LeptrisXsltCompileOptions;

/**
 * Compile a stylesheet with compile options (schema-aware XSLT).
 *
 * Identical to leptris_xslt_parse, plus `xsl:import-schema` support:
 * imported schemas are compiled with the XSD engine and attached to
 * the stylesheet. Relative schema-locations resolve against
 * opts->base_uri, through opts->resolve_schema when supplied, else
 * read from the filesystem. A schema that cannot be retrieved or
 * compiled fails the compile with XTSE0215 (leptris_last_error).
 *
 * @param opts compile options, or NULL for the default behaviour
 * @return compiled stylesheet, or NULL on error
 *
 * Memory: free with leptris_xslt_free.
 */
LEPTRIS_API LeptrisXslt leptris_xslt_parse_ex(
    const char* stylesheet_xml, size_t len,
    const LeptrisXsltCompileOptions* opts);

/**
 * Compile a stylesheet from a file with compile options.
 *
 * The stylesheet's path is the default base_uri for relative
 * schema-location resolution when opts->base_uri is NULL.
 */
LEPTRIS_API LeptrisXslt leptris_xslt_parse_file_ex(
    const char* path, const LeptrisXsltCompileOptions* opts);

/**
 * True when a compiled stylesheet is schema-aware: it imported at
 * least one schema with xsl:import-schema or declared
 * xsl:mode typed="yes".
 */
LEPTRIS_API int leptris_xslt_is_schema_aware(LeptrisXslt xslt);

/**
 * Validate a source document against a schema-aware stylesheet's
 * imported schema(s) and annotate its nodes with the assessed types
 * for the duration of the call (PSVI-lite). Returns 1 when valid,
 * 0 when invalid (message via errbuf), -1 on bad arguments; a
 * stylesheet without imported schemas returns -1 with
 * "no imported schema".
 *
 * @param xslt Compiled stylesheet (from leptris_xslt_parse_ex)
 * @param doc Source document
 * @param validation_mode 0 = strict (a document whose element
 *        namespace matches no imported schema is rejected), 1 = lax
 *        (untyped nodes allowed: an unmatched root is accepted)
 * @param errbuf optional error message buffer (may be NULL)
 * @param errcap size of errbuf
 */
LEPTRIS_API LeptrisStatus leptris_xslt_validate_source(
    LeptrisXslt xslt, LeptrisDocument doc, unsigned validation_mode,
    char* errbuf, size_t errcap);

/**
 * Free a compiled stylesheet handle
 *
 * Must not race with in-flight leptris_xslt_apply calls on the same
 * handle.
 */
LEPTRIS_API void leptris_xslt_free(LeptrisXslt xslt);

/**
 * Check whether a compiled stylesheet is streamable (XSLT 3.0 §19)
 *
 * Runs the static grounded-expression check (#2684) over every
 * template rule in a mode declared `streamable="yes"` and the global
 * variables. A stylesheet with no streamable mode declarations always
 * passes. On a violation `errbuf` receives a diagnostic of the form
 * "XTSE3430: <reason> at xsl:<instruction>/@<attr> (<expr>)".
 *
 * @param xslt Compiled stylesheet
 * @param errbuf Optional diagnostic buffer (may be NULL)
 * @param errcap Capacity of errbuf in bytes
 * @return LEPTRIS_OK when streamable, LEPTRIS_ERROR_XPATH when a
 *         grounded-expression violation (XTSE3430) is found,
 *         LEPTRIS_ERROR_NULL_ARG when xslt is NULL
 */
LEPTRIS_API LeptrisStatus leptris_xslt_check_streamable(
    LeptrisXslt xslt, char* errbuf, size_t errcap);

/**
 * Streaming XSLT 3.0 output sink (leptris#2684)
 *
 * Called with consecutive chunks of the serialized result. Returns
 * the number of bytes consumed; a short return aborts the transform
 * with LEPTRIS_ERROR_IO.
 */
typedef size_t (*LeptrisXsltSinkWrite)(void* user_data,
                                       const char* data, size_t len);

/**
 * Streaming XSLT 3.0 output stream (leptris#2684)
 *
 * `write` is required; `user_data` is passed through unchanged.
 */
typedef struct LeptrisXsltOutputStream {
    LeptrisXsltSinkWrite write;
    void* user_data;
} LeptrisXsltOutputStream;

/**
 * Options for leptris_xslt_apply_stream / _apply_stream_file
 * (leptris#2684). Append-only ABI: pass struct_size = sizeof(struct).
 */
typedef struct LeptrisXsltStreamOptions {
    size_t struct_size;        /* sizeof(LeptrisXsltStreamOptions) */
    unsigned flags;            /* bit0 (0x1): require_streamable — fail
                                  with XTSE3430 unless some xsl:mode
                                  declares streamable="yes" */
    size_t output_chunk;       /* sink flush threshold; 0 = 64 KiB */
    size_t capture_limit;      /* max materialized subtree bytes for a
                                  grounded expression on a streamed
                                  node; 0 = 1 MiB */
} LeptrisXsltStreamOptions;

/**
 * Apply a compiled stylesheet in streaming mode to XML held in memory
 *
 * The source is consumed as a pull-parser event stream: the walker
 * dispatches template rules per mode against shallow DOM windows and
 * emits the serialized result to `out->write` in chunks. Serialization
 * honors xsl:output (leptris#2684 S5): method xml (declaration,
 * omit-xml-declaration, standalone, encoding declaration, doctypes,
 * indent), method html (void/rawtext elements, attribute escaping and
 * URI percent-encoding, meta charset injection, HTML PI form, HTML5
 * doctype), method text, chunked encoding transcoding (us-ascii
 * numeric character references, legacy encodings via iconv),
 * cdata-section-elements and use-character-maps. Streaming layout
 * notes: html output is compact (no formatter newlines), and
 * indent="yes" (xml) is adaptive — an element is indented until its
 * first text/CDATA child marks it mixed, after which it and its
 * descendants render inline. Only the streamable
 * instruction set is supported (literal result elements + AVTs,
 * xsl:text/value-of/sequence, xsl:if/choose, grounded xsl:variable,
 * xsl:copy/copy-of, comment/PI, xsl:apply-templates/xsl:for-each on
 * child-axis paths, xsl:call-template, xsl:message).
 *
 * @param xslt Compiled stylesheet
 * @param xml Source XML bytes (UTF-8)
 * @param len Length of xml
 * @param out Output sink (write callback required)
 * @param opts Stream options, or NULL for the defaults
 * @param errbuf Optional diagnostic buffer (may be NULL)
 * @param errcap Capacity of errbuf in bytes
 * @return LEPTRIS_OK, LEPTRIS_ERROR_PARSE for malformed source XML,
 *         LEPTRIS_ERROR_XPATH for streamability/evaluation errors
 *         (XTSE3430 / XTDE0500), LEPTRIS_ERROR_IO for sink errors,
 *         LEPTRIS_ERROR_NOT_SUPPORTED when the capture limit is hit
 */
LEPTRIS_API LeptrisStatus leptris_xslt_apply_stream(
    LeptrisXslt xslt, const char* xml, size_t len,
    const LeptrisXsltOutputStream* out,
    const LeptrisXsltStreamOptions* opts,
    char* errbuf, size_t errcap);

/**
 * Apply a compiled stylesheet in streaming mode to an XML file
 *
 * Same as leptris_xslt_apply_stream, reading the source from disk in
 * bounded parser slices.
 */
LEPTRIS_API LeptrisStatus leptris_xslt_apply_stream_file(
    LeptrisXslt xslt, const char* path,
    const LeptrisXsltOutputStream* out,
    const LeptrisXsltStreamOptions* opts,
    char* errbuf, size_t errcap);

/**
 * Apply a compiled stylesheet to a document
 *
 * @param xslt Compiled stylesheet (from leptris_xslt_parse)
 * @param doc Source document (not modified)
 * @return Result tree (free with leptris_document_free), or NULL on
 *         error (message via leptris_document_last_error)
 */
LEPTRIS_API LeptrisDocument leptris_xslt_apply(LeptrisXslt xslt,
                                                LeptrisDocument doc);
/**
 * Apply a compiled stylesheet and serialize the result
 *
 * Convenience wrapper: leptris_xslt_apply + serialize, including
 * top-level text nodes and result fragments that the tree API would
 * flatten.
 *
 * @param xslt Compiled stylesheet
 * @param doc Source document
 * @return Serialized result (free with leptris_free_string), or NULL
 */
LEPTRIS_API char* leptris_xslt_apply_string(LeptrisXslt xslt,
                                             LeptrisDocument doc);

/**
 * Apply a compiled stylesheet with caller-supplied top-level params
 *
 * Binds the given xsl:param values BEFORE the stylesheet's globals
 * run (XSLT §11.4): a caller value replaces the declared default,
 * unspecified params keep their defaults, and the value expressions
 * may reference the source document and earlier pairs.
 *
 * pairs is a flat name/value array — [name0, value0, name1,
 * value1, ...] — and count is the number of PAIRS (the array holds
 * 2*count entries). Each value is an XPath EXPRESSION evaluated
 * with the source document node as context; callers pre-quote
 * string literals ("'text'"), matching the libxslt convention.
 *
 * @param xslt Compiled stylesheet
 * @param doc Source document (not modified)
 * @param pairs Flat name/expression array, or NULL with count 0
 * @param count Number of name/expression pairs
 * @return Result tree (free with leptris_document_free), or NULL on
 *         error — including a value expression that fails to
 *         compile (message via leptris_document_last_error)
 */
LEPTRIS_API LeptrisDocument leptris_xslt_apply_params(
    LeptrisXslt xslt, LeptrisDocument doc,
    const char* const* pairs, size_t count);

/**
 * Apply with caller-supplied top-level params and serialize
 *
 * leptris_xslt_apply_params + the leptris_xslt_apply_string
 * serialization contract (top-level text nodes and fragments
 * preserved).
 *
 * @param xslt Compiled stylesheet
 * @param doc Source document
 * @param pairs Flat name/expression array (see
 *        leptris_xslt_apply_params), or NULL with count 0
 * @param count Number of name/expression pairs
 * @return Serialized result (free with leptris_free_string), or NULL
 */
LEPTRIS_API char* leptris_xslt_apply_string_params(
    LeptrisXslt xslt, LeptrisDocument doc,
    const char* const* pairs, size_t count);

/* ============================================================================
 * XSLT-scoped extension functions (leptris#2686)
 * ============================================================================
 *
 * Extension functions registered on a COMPILED STYLESHEET handle
 * (leptris_xslt_register_function*) exist only for transforms applied
 * with THAT handle (isolated from other stylesheets and from the
 * document-scoped leptris_xpath_register_function registry). They are
 * callable from template select/match expressions, XPath predicates,
 * attribute value templates ({...}), xsl:value-of and xsl:if/when tests.
 *
 * Resolution is by namespace URI + local name:
 *   - a prefixed call `prefix:local(...)` resolves `prefix` through
 *     the in-scope stylesheet namespace bindings of the calling
 *     instruction (then the pre-bound fn/xs/math/map/array/err
 *     prefixes) to its URI, and matches (URI, local) against this
 *     stylesheet's registrations;
 *   - an unprefixed call `local(...)` matches a registration with an
 *     empty/NULL namespace URI.
 * The per-transform registry is consulted BEFORE the built-in /
 * document-scoped registry (a registered function wins over a built-in
 * of the same expanded name). Unprefixed built-ins that the bytecode
 * VM inlines (count, position, concat, ...) cannot be shadowed — use a
 * namespace for those.
 *
 * A registration replaces any earlier registration for the same
 * (ns_uri, local_name) on the handle. Register/unregister before
 * applying the handle; concurrent transforms of one handle are safe
 * (callbacks must be reentrant unless the per-transform state hooks of
 * leptris_xslt_register_function_ex are used).
 *
 * Memory: registrations live on the LeptrisXslt handle and are released
 * by leptris_xslt_free (or leptris_xslt_unregister_function). The
 * callback's `user_data` is owned by the caller unless a
 * free_user_data hook is supplied.
 */

/** Argument kinds reported by leptris_xslt_fn_arg_kind(). */
typedef enum {
    LEPTRIS_XSLT_FN_ARG_STRING = 0,    /* string / untyped atomic value */
    LEPTRIS_XSLT_FN_ARG_NUMBER = 1,    /* XPath number (double) */
    LEPTRIS_XSLT_FN_ARG_BOOLEAN = 2,   /* XPath boolean */
    LEPTRIS_XSLT_FN_ARG_NODESET = 3,   /* XPath node-set */
    LEPTRIS_XSLT_FN_ARG_SEQUENCE = 4,  /* XPath 2.0+/3.1 sequence value */
    LEPTRIS_XSLT_FN_ARG_OTHER = 5      /* map / array / opaque carrier */
} LeptrisXsltFnArgKind;

/**
 * XSLT-scoped extension function callback.
 *
 * `call` is a per-invocation view: typed arguments
 * (leptris_xslt_fn_arg_*), the XPath focus (context node, position,
 * size), the stylesheet namespace bindings
 * (leptris_xslt_fn_namespace_uri), the registration's user_data and
 * the per-transform state (leptris_xslt_fn_state — equals user_data
 * unless the registration supplied init_state). `call` is valid only
 * for the duration of the callback; do not retain it.
 *
 * Return 0 on success and set the result with one of the
 * leptris_xslt_fn_return_* functions (no return call = empty string).
 * Return non-zero (or call leptris_xslt_fn_fail) to abort the
 * transform; the code/message passed to leptris_xslt_fn_fail is
 * recorded on the XPath error channel.
 */
typedef int (*LeptrisXsltFnCallback)(LeptrisXsltFnCall call,
                                     void* user_data);

/** Release hook for an owned user_data (leptris_xslt_register_function_ex). */
typedef void (*LeptrisXsltFnFreeUserData)(void* user_data);
/** Per-transform state initializer — called once per apply of the stylesheet. */
typedef void* (*LeptrisXsltFnInitState)(void* user_data);
/** Per-transform state releaser — called when the transform ends. */
typedef void (*LeptrisXsltFnFreeState)(void* state, void* user_data);

/**
 * Optional hooks for leptris_xslt_register_function_ex().
 * Zero-initialise (struct_size = sizeof(LeptrisXsltFnHooks)).
 */
typedef struct LeptrisXsltFnHooks {
    size_t struct_size;                        /* sizeof(LeptrisXsltFnHooks) */
    LeptrisXsltFnFreeUserData free_user_data;  /* on unregister / xslt free; NULL = caller-owned */
    LeptrisXsltFnInitState init_state;          /* per-apply state factory; NULL = state is user_data */
    LeptrisXsltFnFreeState free_state;          /* per-apply state release; NULL = none */
    unsigned flags;                             /* reserved: 0 */
} LeptrisXsltFnHooks;

/**
 * Register a per-stylesheet extension function.
 *
 * @param xslt Compiled stylesheet handle (from leptris_xslt_parse)
 * @param ns_uri Namespace URI ("" or NULL = no namespace)
 * @param local_name Local name of the function
 * @param min_args Minimum arity accepted (>= 0)
 * @param max_args Maximum arity accepted (-1 = unlimited)
 * @param callback Handler (must not be NULL)
 * @param user_data Opaque pointer passed back to callback/hooks
 * @return LEPTRIS_OK; LEPTRIS_ERROR_NULL_ARG for NULL
 *         xslt/local_name/callback; LEPTRIS_ERROR_INVALID_ARG for a
 *         bad arity range; LEPTRIS_ERROR_MEMORY on allocation failure.
 */
LEPTRIS_API LeptrisStatus leptris_xslt_register_function(
    LeptrisXslt xslt, const char* ns_uri, const char* local_name,
    int min_args, int max_args,
    LeptrisXsltFnCallback callback, void* user_data);

/**
 * Register a per-stylesheet extension function with ownership/state
 * hooks. See leptris_xslt_register_function; `hooks` may be NULL.
 */
LEPTRIS_API LeptrisStatus leptris_xslt_register_function_ex(
    LeptrisXslt xslt, const char* ns_uri, const char* local_name,
    int min_args, int max_args,
    LeptrisXsltFnCallback callback, void* user_data,
    const LeptrisXsltFnHooks* hooks);

/**
 * Remove a per-stylesheet extension function registration.
 *
 * Runs the registration's free_user_data hook (when set).
 * @return LEPTRIS_OK; LEPTRIS_ERROR_NULL_ARG for NULL
 *         xslt/local_name; LEPTRIS_ERROR_NOT_FOUND when no such
 *         registration exists on the handle.
 */
LEPTRIS_API LeptrisStatus leptris_xslt_unregister_function(
    LeptrisXslt xslt, const char* ns_uri, const char* local_name);

/* ---- Invocation view accessors (valid only inside the callback) ---- */

/** Number of arguments passed to the call. */
LEPTRIS_API size_t leptris_xslt_fn_arg_count(LeptrisXsltFnCall call);

/** Kind of argument `index` (LEPTRIS_XSLT_FN_ARG_OTHER for out-of-range). */
LEPTRIS_API LeptrisXsltFnArgKind leptris_xslt_fn_arg_kind(
    LeptrisXsltFnCall call, size_t index);

/**
 * String value of argument `index` (XPath string conversion: strings
 * are returned directly; numbers/booleans/node-sets are converted).
 * Valid until the callback returns. NULL for an out-of-range index.
 */
LEPTRIS_API const char* leptris_xslt_fn_arg_string(
    LeptrisXsltFnCall call, size_t index);

/**
 * Numeric value of argument `index` (XPath number conversion:
 * numbers are exact; strings/node-sets convert per XPath rules).
 * @return 1 when `out` was set, 0 for a NULL call/out or out-of-range index.
 */
LEPTRIS_API int leptris_xslt_fn_arg_number(
    LeptrisXsltFnCall call, size_t index, double* out);

/**
 * Boolean value of argument `index` (XPath boolean conversion).
 * @return 1 when `out` was set, 0 for a NULL call/out or out-of-range index.
 */
LEPTRIS_API int leptris_xslt_fn_arg_boolean(
    LeptrisXsltFnCall call, size_t index, int* out);

/** Atomic type name of argument `index` (e.g. "xs:untypedAtomic",
 *  "xs:date"), or NULL when untyped / not applicable. */
LEPTRIS_API const char* leptris_xslt_fn_arg_type_name(
    LeptrisXsltFnCall call, size_t index);

/** Node count of a node-set argument (0 for any other kind). */
LEPTRIS_API size_t leptris_xslt_fn_arg_node_count(
    LeptrisXsltFnCall call, size_t index);

/** Node `node_index` of a node-set argument (borrowed node handle —
 *  an element, attribute, text, comment, PI or document node; the
 *  pointer stays valid while the transform runs). */
LEPTRIS_API LeptrisNodeRef leptris_xslt_fn_arg_node(
    LeptrisXsltFnCall call, size_t index, size_t node_index);

/** Item count of argument `index` (1 for an atomic scalar, node count
 *  for a node-set, member count for a sequence, 0 for an empty value). */
LEPTRIS_API size_t leptris_xslt_fn_arg_item_count(
    LeptrisXsltFnCall call, size_t index);

/** String value of item `item_index` of argument `index` (valid until
 *  the callback returns; NULL for out-of-range). */
LEPTRIS_API const char* leptris_xslt_fn_arg_item_string(
    LeptrisXsltFnCall call, size_t index, size_t item_index);

/** The XPath focus's context item (node handle; may be an element,
 *  attribute or document node — check leptris_node_get_type). NULL
 *  when the focus item is not a node. */
LEPTRIS_API LeptrisNodeRef leptris_xslt_fn_context_node(
    LeptrisXsltFnCall call);

/** XSLT current() node of the template/for-each in flight (NULL outside). */
LEPTRIS_API LeptrisNodeRef leptris_xslt_fn_current_node(
    LeptrisXsltFnCall call);

/** XPath focus position (1-based) of the call site. */
LEPTRIS_API double leptris_xslt_fn_context_position(
    LeptrisXsltFnCall call);

/** XPath focus size of the call site. */
LEPTRIS_API double leptris_xslt_fn_context_size(
    LeptrisXsltFnCall call);

/** Resolve a namespace prefix in the calling instruction's in-scope
 *  stylesheet bindings (then the pre-bound fn/xs/math/map/array/err
 *  prefixes, then the context node's in-scope declarations). Prefix
 *  NULL or "" resolves the default namespace. Returns the URI (owned
 *  by the engine, valid for the transform) or NULL when unbound. */
LEPTRIS_API const char* leptris_xslt_fn_namespace_uri(
    LeptrisXsltFnCall call, const char* prefix);

/** The registration's user_data. */
LEPTRIS_API void* leptris_xslt_fn_user_data(LeptrisXsltFnCall call);

/** The per-transform state (init_state(user_data) when registered with
 *  an init_state hook, else user_data). */
LEPTRIS_API void* leptris_xslt_fn_state(LeptrisXsltFnCall call);

/** Fail the call: records `code` (e.g. "FOER0000"; NULL/"" = none) and
 *  `message` on the XPath error channel and aborts the transform. The
 *  callback should return non-zero afterwards. */
LEPTRIS_API void leptris_xslt_fn_fail(LeptrisXsltFnCall call,
                                       const char* code,
                                       const char* message);

/** Set the call's result to a string (copied). */
LEPTRIS_API void leptris_xslt_fn_return_string(LeptrisXsltFnCall call,
                                               const char* value);

/** Set the call's result to a number. */
LEPTRIS_API void leptris_xslt_fn_return_number(LeptrisXsltFnCall call,
                                               double value);

/** Set the call's result to a boolean. */
LEPTRIS_API void leptris_xslt_fn_return_boolean(LeptrisXsltFnCall call,
                                                int value);

/** Set the call's result to a node-set of `count` borrowed node
 *  handles (pointer array copied; nodes must remain alive for the
 *  transform — source/result document nodes do). */
LEPTRIS_API void leptris_xslt_fn_return_nodes(LeptrisXsltFnCall call,
                                              const LeptrisNodeRef* nodes,
                                              size_t count);

/* ============================================================================
 * XSLT extension instructions and output sinks (leptris#2693)
 * ============================================================================
 *
 * Extension instructions: elements in a namespace named by the
 * stylesheet's `extension-element-prefixes` that are not xsl:
 * instructions. The engine compiles such an element with its
 * attributes and body content. When the instruction executes, a handler
 * registered for its expanded name (namespace URI + local name) on the
 * stylesheet handle is invoked. Without a registered handler the
 * standard §15 fallback runs: the element's xsl:fallback children are
 * executed, and without them the instruction is a no-op.
 *
 * Output sinks: serialized-output destinations registered on the
 * stylesheet handle by destination prefix (scheme), e.g. "memory:" or
 * "file:". An extension-instruction callback writes content to a
 * destination with leptris_xslt_ext_instr_write_output(); the
 * registered sink whose scheme is the longest prefix of the
 * destination receives the bytes. A close-destination hook lets a sink
 * finalize one output document (e.g. per redirect:write).
 *
 * Both registries live on the LeptrisXslt handle (isolated between
 * stylesheets), are freed by leptris_xslt_free (or the matching
 * unregister call), and are read-only while a transform is in flight.
 * Register/unregister before applying the handle.
 */

/** Opaque per-invocation view passed to an extension-instruction handler. */
typedef struct leptris_xslt_ext_instr_call* LeptrisXsltExtInstrCall;

/**
 * Extension-instruction callback. Return 0 on success; return non-zero
 * (or call leptris_xslt_ext_instr_fail) to abort the transform with the
 * XPath error channel (catchable by xsl:try). `call` is valid only for
 * the duration of the callback.
 */
typedef int (*LeptrisXsltExtInstrCallback)(LeptrisXsltExtInstrCall call,
                                           void* user_data);

/** Optional hooks for leptris_xslt_register_extension_instruction_ex. */
typedef struct LeptrisXsltExtInstrHooks {
    size_t struct_size;                        /* sizeof(LeptrisXsltExtInstrHooks) */
    LeptrisXsltFnFreeUserData free_user_data;  /* on unregister / xslt free; NULL = caller-owned */
    unsigned flags;                             /* reserved: 0 */
} LeptrisXsltExtInstrHooks;

/** Register an extension-instruction handler for (ns_uri, local_name)
 *  on the stylesheet handle. Returns LEPTRIS_OK, NULL_ARG for a NULL
 *  xslt/local_name/callback, or MEMORY. */
LEPTRIS_API LeptrisStatus leptris_xslt_register_extension_instruction(
    LeptrisXslt xslt, const char* ns_uri, const char* local_name,
    LeptrisXsltExtInstrCallback callback, void* user_data);

/** As leptris_xslt_register_extension_instruction with ownership hooks
 *  (`hooks` may be NULL). */
LEPTRIS_API LeptrisStatus leptris_xslt_register_extension_instruction_ex(
    LeptrisXslt xslt, const char* ns_uri, const char* local_name,
    LeptrisXsltExtInstrCallback callback, void* user_data,
    const LeptrisXsltExtInstrHooks* hooks);

/** Remove an extension-instruction registration (runs free_user_data).
 *  Returns NOT_FOUND when none is registered. */
LEPTRIS_API LeptrisStatus leptris_xslt_unregister_extension_instruction(
    LeptrisXslt xslt, const char* ns_uri, const char* local_name);

/* ---- Extension-instruction call accessors --------------------------- */

/** Namespace URI of the instruction element ("" for none). */
LEPTRIS_API const char* leptris_xslt_ext_instr_namespace_uri(
    LeptrisXsltExtInstrCall call);

/** Local name of the instruction element. */
LEPTRIS_API const char* leptris_xslt_ext_instr_local_name(
    LeptrisXsltExtInstrCall call);

/** Number of attributes on the instruction element (xmlns excluded). */
LEPTRIS_API size_t leptris_xslt_ext_instr_attribute_count(
    LeptrisXsltExtInstrCall call);

/** Attribute name at `index` (as written in the stylesheet), or NULL. */
LEPTRIS_API const char* leptris_xslt_ext_instr_attribute_name(
    LeptrisXsltExtInstrCall call, size_t index);

/** Raw attribute value at `index` (not AVT-expanded), or NULL. */
LEPTRIS_API const char* leptris_xslt_ext_instr_attribute_value(
    LeptrisXsltExtInstrCall call, size_t index);

/** Raw value of the attribute named `qname`, or NULL when absent. */
LEPTRIS_API const char* leptris_xslt_ext_instr_attribute(
    LeptrisXsltExtInstrCall call, const char* qname);

/**
 * AVT-expanded value of the attribute named `qname` ("{expr}" templates
 * evaluated in the instruction's context; "{{"/"}}" unescaped). Returns
 * a callback-owned string valid until the callback returns, or NULL when
 * the attribute is absent or the expression fails.
 */
LEPTRIS_API const char* leptris_xslt_ext_instr_attribute_avt(
    LeptrisXsltExtInstrCall call, const char* qname);

/**
 * Serialized result of the instruction's body content (its child
 * instructions, xsl:fallback excluded), evaluated in the instruction's
 * context into a scratch result tree. Returns a callback-owned string
 * valid until the callback returns; NULL on evaluation failure (the
 * transform fails).
 */
LEPTRIS_API const char* leptris_xslt_ext_instr_content(
    LeptrisXsltExtInstrCall call);

/**
 * Write `len` bytes to the output sink whose registered scheme is the
 * longest prefix of `destination`. Returns LEPTRIS_OK when the sink
 * consumed every byte, LEPTRIS_ERROR_NOT_FOUND when no sink matches,
 * LEPTRIS_ERROR_IO for a short write, or NULL_ARG for invalid args.
 */
LEPTRIS_API LeptrisStatus leptris_xslt_ext_instr_write_output(
    LeptrisXsltExtInstrCall call, const char* destination,
    const char* data, size_t len);

/**
 * Signal that the output document destined for `destination` is
 * complete: invokes the matching sink's close_destination hook when
 * registered. Returns LEPTRIS_OK or NOT_FOUND.
 */
LEPTRIS_API LeptrisStatus leptris_xslt_ext_instr_close_output(
    LeptrisXsltExtInstrCall call, const char* destination);

/** Abort the transform with `code` + `message` on the XPath error
 *  channel (catchable by xsl:try). */
LEPTRIS_API void leptris_xslt_ext_instr_fail(
    LeptrisXsltExtInstrCall call, const char* code, const char* message);

/* ---- Output-sink registry ------------------------------------------- */

/**
 * Output-sink write callback. Receives serialized output destined for
 * `destination` (the value supplied by the extension instruction).
 * Return the number of bytes consumed; a short return aborts the
 * output write with LEPTRIS_ERROR_IO.
 */
typedef size_t (*LeptrisXsltOutputSinkWrite)(void* user_data,
                                             const char* destination,
                                             const char* data, size_t len);

/** Optional destination-finished callback (one output document done). */
typedef void (*LeptrisXsltOutputSinkClose)(void* user_data,
                                            const char* destination);

/** Optional hooks for leptris_xslt_register_output_sink_ex. */
typedef struct LeptrisXsltOutputSinkHooks {
    size_t struct_size;                        /* sizeof(LeptrisXsltOutputSinkHooks) */
    LeptrisXsltFnFreeUserData free_user_data;  /* on unregister / xslt free; NULL = caller-owned */
    LeptrisXsltOutputSinkClose close_destination; /* NULL = none */
    unsigned flags;                             /* reserved: 0 */
} LeptrisXsltOutputSinkHooks;

/** Register an output sink for destinations starting with `scheme`
 *  (e.g. "memory:" or "" for a catch-all). A later registration for
 *  the same scheme replaces the earlier one (its hooks release the old
 *  user_data). Returns LEPTRIS_OK, NULL_ARG or MEMORY. */
LEPTRIS_API LeptrisStatus leptris_xslt_register_output_sink(
    LeptrisXslt xslt, const char* scheme,
    LeptrisXsltOutputSinkWrite write, void* user_data);

/** As leptris_xslt_register_output_sink with hooks (`hooks` may be NULL). */
LEPTRIS_API LeptrisStatus leptris_xslt_register_output_sink_ex(
    LeptrisXslt xslt, const char* scheme,
    LeptrisXsltOutputSinkWrite write, void* user_data,
    const LeptrisXsltOutputSinkHooks* hooks);

/** Remove an output sink registration (runs free_user_data). Returns
 *  NOT_FOUND when no sink is registered for `scheme`. */
LEPTRIS_API LeptrisStatus leptris_xslt_unregister_output_sink(
    LeptrisXslt xslt, const char* scheme);

/**
 * Custom XPath function handler (string-valued).
 *
 * The handler receives the string representations of each XPath
 * argument (XPath node-sets are flattened to concatenated text
 * content; numbers and booleans are stringified). It returns a
 * newly-allocated NUL-terminated string, or NULL on error.
 *
 * The caller (libleptris) frees the returned string. The `args`
 * array is owned by libleptris; do not free or modify.
 *
 * Use this with `leptris_xpath_register_function` to expose Ruby
 * callbacks via `Searchable#xpath(expr, ..., handler)` in the
 * Nokogiri-compatible API.
 */
typedef char* (*LeptrisXPathFn)(const char* const* args,
                                int argc,
                                void* user_data);

/**
 * Register a custom XPath function on a document.
 *
 * @param doc Document that will own the registration
 * @param name Function name as it appears in XPath expressions.
 *             Must not conflict with the standard XPath 1.0
 *             function names (count, position, last, etc.) — the
 *             standard library wins ties.
 * @param fn Handler. Must not be NULL.
 * @param user_data Opaque pointer passed back to `fn` on each
 *                  call. May be NULL.
 * @return LEPTRIS_OK on success, LEPTRIS_ERROR_NULL_ARG on NULL
 *         doc/name/fn.
 *
 * Registered functions are scoped to `doc`; they live for the
 * document's lifetime and are released by
 * `leptris_document_free`. Within an XPath expression they are
 * callable by name — no namespace prefix needed. The handler
 * runs only when the function is invoked during
 * `leptris_xpath_eval` against this document.
 *
 * Memory: the document owns the registration; user_data is owned
 *         by the caller.
 */
LEPTRIS_API LeptrisStatus leptris_xpath_register_function(
    LeptrisDocument doc,
    const char* name,
    LeptrisXPathFn fn,
    void* user_data
);
/**
 * Check whether an XPath function name is supported
 *
 * Covers the standard XPath 1.0 library. Custom functions
 * registered on a document report 0 here (they are per-document).
 *
 * @param function_name Function name (e.g. "count")
 * @return 1 supported, 0 unknown/NULL
 */
LEPTRIS_API int leptris_xpath_function_supported(const char* function_name);

/**
 * List the supported XPath function names
 *
 * @return NULL-terminated static array of names (do not free);
 *         valid for the library's lifetime
 */
LEPTRIS_API const char** leptris_xpath_supported_functions(void);
/**
 * Enable the first-party EXSLT-style extension pack for a document
 *
 * Registers str:/set:/math: prefixed functions (replace, tokenize,
 * split, concat, padding; distinct, intersection, difference,
 * leading, trailing; max, min, abs, sqrt, power) as native handlers
 * on this document — one C implementation shared by every binding
 * instead of per-language reimplementations (TODO.concurrency/06).
 * Prefixed names never collide with the XPath 1.0 core.
 *
 * @param doc Document that will own the registration
 * @return LEPTRIS_OK, or NULL_ARG
 */
LEPTRIS_API LeptrisStatus leptris_exslt_enable(LeptrisDocument doc);



/**
 * Get XPath result type
 *
 * @param result XPath result
 * @return Result type or -1 if result is NULL
 */
LEPTRIS_API LeptrisXPathResultType leptris_xpath_result_type(LeptrisXPathResult result);

/**
 * Get nodeset size (for NODESET results)
 *
 * @param result XPath result
 * @return Number of nodes or 0 if not a nodeset or result is NULL
 */
LEPTRIS_API size_t leptris_xpath_result_count(LeptrisXPathResult result);

/**
 * Get node from nodeset by index
 *
 * @param result XPath result
 * @param index Node index (0-based)
 * @return Element or NULL if index out of bounds or not a nodeset
 *
 * Memory: Element is owned by document. Do not free separately.
 */
LEPTRIS_API LeptrisElement leptris_xpath_result_get(LeptrisXPathResult result, size_t index);

/**
 * Batch-copy all nodes from a nodeset result into a caller-provided array.
 *
 * Eliminates per-node FFI call overhead for bindings that iterate
 * large nodesets (e.g., //book returning 100+ nodes). One call
 * instead of N calls (#262).
 *
 * @param result XPath result (must be NODESET type)
 * ELEMENTS ONLY: mixed nodesets (from //node(), text(), unions)
 * copy just their element entries here — use
 * leptris_xpath_result_get_nodes_ex for every kind
 * (TODO.concurrency/03).
 *
 * @param out_nodes Caller-allocated array of LeptrisElement
 * @param max_count Capacity of out_nodes
 * @return Number of ELEMENT entries copied (not the result count
 *         when the nodeset is mixed)
 *
 * Memory: Elements are owned by document. Do not free separately.
 */
LEPTRIS_API size_t leptris_xpath_result_get_nodes(
    LeptrisXPathResult result, LeptrisElement* out_nodes, size_t max_count);
/**
 * Copy every node of a mixed nodeset result with its kind
 *
 * Unlike leptris_xpath_result_get_nodes (which copies ELEMENT
 * entries only), this copies every entry — elements, text, comment,
 * CDATA, attribute, namespace — writing the node handle to
 * out_nodes[i] and its kind to out_kinds[i]. Inspect handles via
 * leptris_node_get_type / leptris_node_first_child; attribute-kind
 * entries are synthetic nodes understood by the mixed-nodeset
 * accessors (TODO.concurrency/03).
 *
 * @param result XPath result (NODESET type)
 * @param out_nodes Output array (may be NULL when only counting)
 * @param out_kinds Output kind array (may be NULL)
 * @param max_count Capacity of both arrays
 * @return Number of entries copied (min(result count, max_count))
 */
LEPTRIS_API size_t leptris_xpath_result_get_nodes_ex(
    LeptrisXPathResult result,
    LeptrisNodeRef* out_nodes,
    LeptrisXPathNodeKind* out_kinds,
    size_t max_count);


/**
 * Get the kind of a node in a mixed nodeset result
 *
 * Nodesets contain element nodes AND synthetic attribute nodes (from
 * \@attr / attribute:: axes). This reports which. String results of
 * any kind are read via leptris_xpath_result_string.
 *
 * @param result XPath result (NODESET type)
 * @param index Node index (0-based, < leptris_xpath_result_count)
 * @return Node kind, or LEPTRIS_XPATH_NODE_OTHER on error/out of range
 */
LEPTRIS_API LeptrisXPathNodeKind leptris_xpath_result_node_kind(
    LeptrisXPathResult result, size_t index);

/**
 * Get any node from a mixed nodeset result
 *
 * Unlike leptris_xpath_result_get (elements only), this returns the
 * node whatever its kind. For LEPTRIS_XPATH_NODE_ELEMENT results the
 * handle casts to LeptrisElement (leptris_node_as_element); attribute
 * and text nodes are opaque handles read via node_name/node_value.
 *
 * @param result XPath result (NODESET type)
 * @param index Node index (0-based)
 * @return Node handle, or NULL on error/out of range
 *
 * Memory: Node is owned by the result/document. Do not free.
 */
LEPTRIS_API LeptrisNodeRef leptris_xpath_result_get_node(
    LeptrisXPathResult result, size_t index);

/**
 * Get the name of a node in a nodeset result
 *
 * @param result XPath result (NODESET type)
 * @param index Node index (0-based)
 * @return Element name for element nodes; attribute name for
 *         attribute nodes; NULL for text/comment/other nodes
 *
 * Memory: String is owned by the result or the document. Do not free.
 */
LEPTRIS_API const char* leptris_xpath_result_node_name(
    LeptrisXPathResult result, size_t index);

/**
 * Get the string value of a non-element node in a nodeset result
 *
 * Attribute nodes: the attribute value. Text nodes: the content.
 *
 * @param result XPath result (NODESET type)
 * @param index Node index (0-based)
 * @return Value string, or NULL for element/other nodes
 *
 * Memory: String is owned by the result. Do not free.
 */
LEPTRIS_API const char* leptris_xpath_result_node_value(
    LeptrisXPathResult result, size_t index);

/**
 * Get the owning element of a synthetic attribute or namespace node
 * in a nodeset result
 *
 * @param result XPath result (NODESET type)
 * @param index Node index (0-based)
 * @return Owning element handle for attribute and namespace nodes;
 *         NULL for element/text/comment/other nodes or out-of-range index
 *
 * Memory: Handle is document-owned and remains valid until
 *         leptris_document_free() (outlives the XPath result). Do not free.
 */
LEPTRIS_API LeptrisElement leptris_xpath_result_node_owner(
    LeptrisXPathResult result, size_t index);

/* ---- Typed result view (XPath 2.0/3.1/4.0 typed atoms) ------------ */

/**
 * Typed-atom type name of a single-atomic result.
 *
 * Returns the engine's interned type name ("xs:date", "xs:dateTime",
 * "xs:time", "xs:duration", "xs:decimal", "xs:QName", ...) when the
 * result carries a typed atom, or NULL for untyped/string-class
 * atoms and non-scalar results.
 *
 * Memory: Static string. Do not free.
 */
LEPTRIS_API const char* leptris_xpath_result_atomic_type(
    LeptrisXPathResult result);

/**
 * True when a NUMBER result carries an exact int64 value (xs:integer
 * fidelity). Use leptris_xpath_result_int_value for the value.
 */
LEPTRIS_API int leptris_xpath_result_is_int(LeptrisXPathResult result);

/**
 * Exact int64 value of an integer-fidelity NUMBER result (0 otherwise).
 * Valid when leptris_xpath_result_is_int() returns 1.
 */
LEPTRIS_API long long leptris_xpath_result_int_value(
    LeptrisXPathResult result);

/**
 * Canonical lexical form carried by a single-atomic result: the
 * canonical xs:decimal spelling for decimals, the resolved
 * "{uri}local" expanded name for xs:QName, NULL otherwise.
 *
 * Memory: Owned by the result; valid until leptris_xpath_result_free.
 */
LEPTRIS_API const char* leptris_xpath_result_decimal_lex(
    LeptrisXPathResult result);

/**
 * Number of items in the typed result view: the nodeset member count
 * for a nodeset (0 for the empty sequence), 1 for a scalar
 * BOOLEAN/NUMBER/STRING or function-item result.
 */
LEPTRIS_API size_t leptris_xpath_result_item_count(
    LeptrisXPathResult result);

/**
 * Kind of item `index` in the typed result view.
 *
 * Nodeset members: real DOM nodes and synthetic attribute/namespace
 * nodes report LEPTRIS_XPATH_ITEM_NODE; synthetic sequence members
 * report ATOMIC / MAP / ARRAY / FUNCTION by their carrier.
 *
 * @return Item kind; LEPTRIS_XPATH_ITEM_NODE for a NULL result or an
 *         out-of-range index.
 */
LEPTRIS_API LeptrisXPathItemKind leptris_xpath_result_item_kind(
    LeptrisXPathResult result, size_t index);

/**
 * Atomic type name of item `index` ("xs:integer", "xs:date",
 * "xs:boolean", "xs:untypedAtomic", "xs:QName", ...), or NULL for
 * nodes, maps, arrays and function items. Unmarked string atoms
 * report "xs:string".
 *
 * Memory: Static string. Do not free.
 */
LEPTRIS_API const char* leptris_xpath_result_item_atomic_type(
    LeptrisXPathResult result, size_t index);

/**
 * Lexical string value of item `index`, with the internal type
 * marker stripped (QName atoms return their lexical name).
 *
 * Memory: Caller must call leptris_free_string() when done. Returns
 * NULL for maps, arrays, function items and out-of-range indexes.
 */
LEPTRIS_API char* leptris_xpath_result_item_string(
    LeptrisXPathResult result, size_t index);

/**
 * Raw carrier bytes of a synthetic sequence member (including its
 * leading type marker), or NULL for a real DOM node or non-nodeset
 * result.
 *
 * Memory: Owned by the result; valid until leptris_xpath_result_free.
 */
LEPTRIS_API const char* leptris_xpath_result_item_raw(
    LeptrisXPathResult result, size_t index);

/* ---- Function-item introspection ----------------------------------- */

/**
 * Kind of a single function-item result (leptris_xpath_result_type
 * reports LEPTRIS_XPATH_FUNCTION for named references, inline
 * functions, partial applications and builtin closures). Returns
 * LEPTRIS_XPATH_FN_NAMED for a non-function or NULL result.
 */
LEPTRIS_API LeptrisXPathFunctionKind leptris_xpath_function_kind(
    LeptrisXPathResult result);

/**
 * Lexical name of a named function reference ("upper-case" from
 * upper-case#1), or NULL for other kinds.
 *
 * Memory: Caller must call leptris_free_string() when done.
 */
LEPTRIS_API char* leptris_xpath_function_name(LeptrisXPathResult result);

/**
 * Arity of a function item (0 for a non-function or NULL result).
 */
LEPTRIS_API int leptris_xpath_function_arity(LeptrisXPathResult result);

/**
 * Number of declared parameters of an inline function (0 for named
 * references, partial applications and builtin closures).
 */
LEPTRIS_API size_t leptris_xpath_function_param_count(
    LeptrisXPathResult result);

/**
 * Parameter name at `index` of an inline function.
 *
 * Memory: Caller must call leptris_free_string() when done. Returns
 * NULL out of range, for the implicit focus parameter (`fn { ... }`),
 * or for non-inline kinds.
 */
LEPTRIS_API char* leptris_xpath_function_param_name(
    LeptrisXPathResult result, size_t index);

/**
 * Declared `as` sequence type of parameter `index` of an inline
 * function, or NULL when unannotated / out of range / non-inline.
 *
 * Memory: Caller must call leptris_free_string() when done.
 */
LEPTRIS_API char* leptris_xpath_function_param_type(
    LeptrisXPathResult result, size_t index);

/**
 * Declared `as` return sequence type of an inline function, or NULL
 * when unannotated / non-inline.
 *
 * Memory: Caller must call leptris_free_string() when done.
 */
LEPTRIS_API char* leptris_xpath_function_return_type(
    LeptrisXPathResult result);

/**
 * Number of bound arguments of a partial application (0 otherwise).
 */
LEPTRIS_API size_t leptris_xpath_function_bound_count(
    LeptrisXPathResult result);

/**
 * 1-based parameter position bound by partial application `index`
 * (0 out of range).
 */
LEPTRIS_API int leptris_xpath_function_bound_position(
    LeptrisXPathResult result, size_t index);

/**
 * Bound argument value of partial application `index`.
 *
 * Memory: Caller must call leptris_free_string() when done. Returns
 * NULL out of range.
 */
LEPTRIS_API char* leptris_xpath_function_bound_value(
    LeptrisXPathResult result, size_t bound_index);

/**
 * Get boolean value (for BOOLEAN results or type conversion)
 *
 * @param result XPath result
 * @return Boolean value (1 = true, 0 = false)
 *
 * Type conversion rules:
 * - BOOLEAN: Direct value
 * - NUMBER: true if non-zero and not NaN
 * - STRING: true if non-empty
 * - NODESET: true if non-empty
 */
LEPTRIS_API int leptris_xpath_result_boolean(LeptrisXPathResult result);

/**
 * Get number value (for NUMBER results or type conversion)
 *
 * @param result XPath result
 * @return Number value (NaN if conversion fails)
 *
 * Type conversion rules:
 * - NUMBER: Direct value
 * - BOOLEAN: 1.0 or 0.0
 * - STRING: Parsed as number (NaN if invalid)
 * - NODESET: First node's string value converted to number
 */
LEPTRIS_API double leptris_xpath_result_number(LeptrisXPathResult result);

/**
 * Get string value (for STRING results or type conversion)
 *
 * @param result XPath result
 * @return String value or NULL if result is NULL
 *
 * Memory: Caller must call leptris_free_string() when done
 *
 * Type conversion rules:
 * - STRING: Direct value
 * - BOOLEAN: "true" or "false"
 * - NUMBER: String representation of number
 * - NODESET: String value of first node (recursive text concatenation)
 */
LEPTRIS_API char* leptris_xpath_result_string(LeptrisXPathResult result);

/**
 * Free XPath result
 *
 * @param result Result to free (can be NULL)
 */
LEPTRIS_API void leptris_xpath_result_free(LeptrisXPathResult result);

/* ============================================================================
 * XPath Variables (XPath 1.0)
 * ============================================================================ */

/**
 * XPath variable value types
 *
 * Definition lives in leptris/types.h.
 */

/**
 * Opaque variable set type — defined in leptris/types.h.
 */

/**
 * Create a new variable set
 *
 * @return New variable set, or NULL on error
 *
 * Memory: Caller must call leptris_xpath_variable_set_free() when done
 */
LEPTRIS_API LeptrisXPathVariableSet leptris_xpath_variable_set_new(void);

/**
 * Free a variable set
 *
 * @param set Variable set to free (can be NULL)
 */
LEPTRIS_API void leptris_xpath_variable_set_free(LeptrisXPathVariableSet set);

/**
 * Add a boolean variable to the set
 *
 * @param set Variable set
 * @param name Variable name (must be valid XPath identifier)
 * @param value Boolean value
 * @return LEPTRIS_OK on success, error code on failure
 */
LEPTRIS_API LeptrisStatus leptris_xpath_variable_set_boolean(LeptrisXPathVariableSet set, const char* name, int value);

/**
 * Add a number variable to the set
 *
 * @param set Variable set
 * @param name Variable name (must be valid XPath identifier)
 * @param value Number value
 * @return LEPTRIS_OK on success, error code on failure
 */
LEPTRIS_API LeptrisStatus leptris_xpath_variable_set_number(LeptrisXPathVariableSet set, const char* name, double value);

/**
 * Add a string variable to the set
 *
 * @param set Variable set
 * @param name Variable name (must be valid XPath identifier)
 * @param value String value
 * @return LEPTRIS_OK on success, error code on failure
 */
LEPTRIS_API LeptrisStatus leptris_xpath_variable_set_string(LeptrisXPathVariableSet set, const char* name, const char* value);

/* ---- Sequence-valued external variables (#136) -------------------- */

/**
 * Create an empty item-sequence builder for an external XPath
 * variable (XPath 2.0/3.1 sequences, typed atoms, maps, arrays,
 * function items and node references).
 *
 * Memory: free with leptris_xpath_seq_free.
 */
LEPTRIS_API LeptrisXPathSeq leptris_xpath_seq_new(void);

/** Free a sequence builder (can be NULL). */
LEPTRIS_API void leptris_xpath_seq_free(LeptrisXPathSeq seq);

/** Number of items appended to the sequence builder. */
LEPTRIS_API size_t leptris_xpath_seq_count(const LeptrisXPathSeq seq);

/** Append an untyped string item (xs:string). */
LEPTRIS_API LeptrisStatus leptris_xpath_seq_add_string(
    LeptrisXPathSeq seq, const char* value);

/**
 * Append a typed atomic item with an XSD type name ("xs:date",
 * "xs:dateTime", "xs:time", "xs:duration", "xs:decimal",
 * "xs:integer", "xs:boolean", "xs:QName", "xs:untypedAtomic",
 * "xs:double", "xs:float", "xs:hexBinary", "xs:base64Binary", the
 * Gregorian family, ...) and its lexical form. An xs:string-family
 * name appends an untyped string item.
 */
LEPTRIS_API LeptrisStatus leptris_xpath_seq_add_typed_string(
    LeptrisXPathSeq seq, const char* type_name, const char* lexical);

/** Append an xs:boolean item. */
LEPTRIS_API LeptrisStatus leptris_xpath_seq_add_boolean(
    LeptrisXPathSeq seq, int value);

/** Append an xs:integer item. */
LEPTRIS_API LeptrisStatus leptris_xpath_seq_add_int(
    LeptrisXPathSeq seq, long long value);

/** Append an xs:double item. */
LEPTRIS_API LeptrisStatus leptris_xpath_seq_add_number(
    LeptrisXPathSeq seq, double value);

/**
 * Append a document node reference (the node must outlive every
 * evaluation that reads the variable; the sequence builder does not
 * take ownership).
 */
LEPTRIS_API LeptrisStatus leptris_xpath_seq_add_node(
    LeptrisXPathSeq seq, LeptrisNodeRef node);

/**
 * Append an item in the engine's raw carrier encoding — the bytes
 * returned by leptris_xpath_result_item_raw (maps, arrays, function
 * items, typed atoms, or a pointer carrier "\x03P<16 hex>" for a
 * node). A plain untyped string is also accepted.
 */
LEPTRIS_API LeptrisStatus leptris_xpath_seq_add_raw(
    LeptrisXPathSeq seq, const char* raw);

/**
 * Bind the built sequence to `name` in `set` as an external variable
 * (replacing any previous binding of that name). The sequence is
 * copied; the builder may be freed afterwards.
 *
 * @param set Variable set
 * @param name Variable name
 * @param seq Sequence builder
 * @return LEPTRIS_OK or an error status
 */
LEPTRIS_API LeptrisStatus leptris_xpath_variable_set_sequence(
    LeptrisXPathVariableSet set, const char* name,
    const LeptrisXPathSeq seq);

/**
 * Evaluate XPath expression with variables
 *
 * @param doc Document to evaluate against
 * @param expression XPath expression string
 * @param variables Variable set (can be NULL)
 * @return XPath result or NULL on error
 *
 * Memory: Caller must call leptris_xpath_result_free() when done
 *
 * XPath 1.0 compliance: Full XPath 1.0 specification
 *
 * Variables are referenced in expressions using $name syntax:
 *   leptris_xpath_variable_set_number(vars, "x", 42);
 *   leptris_xpath_eval(doc, "//item[@id = $x]", vars);
 */
LEPTRIS_API LeptrisXPathResult leptris_xpath_eval_with_vars(
    LeptrisDocument doc,
    const char* expression,
    LeptrisXPathVariableSet variables
);

/**
 * Evaluate an XPath expression with both a context node and a variable
 * set (issue #170). Use this when the receiver is not the document
 * root (e.g. relative paths like ".//item[@id = $x]").
 *
 * @param doc Document
 * @param context Context element (NULL = the document node)
 * @param expression XPath expression
 * @param variables Variable set (may be NULL)
 * @return XPath result (caller frees with leptris_xpath_result_free)
  *
 * Memory: Result is owned by the caller; free with leptris_xpath_result_free.
 */
LEPTRIS_API LeptrisXPathResult leptris_xpath_eval_with_vars_context(
    LeptrisDocument doc,
    LeptrisElement context,
    const char* expression,
    LeptrisXPathVariableSet variables
);

/* ============================================================================
 * External Namespace Bindings
 * ============================================================================ */

/**
 * Create an empty namespace-binding set for XPath evaluation
 *
 * Bindings map expression prefixes to namespace URIs, so a prefixed
 * name test (p:title) matches elements in that namespace regardless
 * of the literal prefix the document uses (XPointer xmlns() is the
 * canonical use). Without bindings, prefixed name tests compare
 * prefixes literally (historic behavior, unchanged).
 *
 * @return New empty set (caller frees with leptris_xpath_ns_set_free)
 *
 * Memory: Set and its copies of prefix/URI strings are owned by the
 * caller; free with leptris_xpath_ns_set_free.
 */
LEPTRIS_API LeptrisXPathNsSet leptris_xpath_ns_set_new(void);

/**
 * Free a namespace-binding set (NULL-safe)
 */
LEPTRIS_API void leptris_xpath_ns_set_free(LeptrisXPathNsSet set);

/**
 * Bind an expression prefix to a namespace URI
 *
 * Re-binding an existing prefix replaces the URI. A NULL/empty
 * prefix is invalid (use unprefixed tests for no-namespace).
 *
 * @param set Binding set
 * @param prefix Prefix used in the expression (copied)
 * @param uri Namespace URI (copied)
 * @return LEPTRIS_OK, or NULL_ARG / MEMORY
 */
LEPTRIS_API LeptrisStatus leptris_xpath_ns_set_add(
    LeptrisXPathNsSet set, const char* prefix, const char* uri);
/**
 * Build a namespace-binding set from a flat array of pairs
 *
 * One FFI call instead of new + N x add (TODO.concurrency/07).
 * The array layout matches the c14n inclusive-namespaces argument
 * (flat [p1, u1, p2, u2, ...]) so bindings share one adapter.
 * Invalid entries (NULL/empty prefix or URI) fail the whole call.
 *
 * @param flat Array of 2*pair_count strings (prefix, URI alternating)
 * @param pair_count Number of pairs
 * @return New set (caller frees with leptris_xpath_ns_set_free),
 *         or NULL on NULL/invalid input
 *
 * Memory: Set and its copies of the strings are owned by the
 * caller; free with leptris_xpath_ns_set_free.
 */
LEPTRIS_API LeptrisXPathNsSet leptris_xpath_ns_set_new_from_pairs(
    const char* const* flat,
    size_t pair_count);


/**
 * Evaluate an XPath expression with external namespace bindings
 *
 * Same as leptris_xpath_eval_with_vars_context, plus prefix->URI
 * resolution for prefixed name tests (p:title matches any element
 * named title in the bound namespace, whatever prefix the document
 * declared it with).
 *
 * @param doc Document
 * @param context Context element (NULL = the document node)
 * @param expression XPath expression
 * @param ns Namespace bindings (may be NULL; then behavior equals
 *        leptris_xpath_eval_with_vars_context)
 * @return XPath result (caller frees with leptris_xpath_result_free)
 *
 * Memory: Result is owned by the caller; free with leptris_xpath_result_free.
 */
LEPTRIS_API LeptrisXPathResult leptris_xpath_eval_ns(
    LeptrisDocument doc,
    LeptrisElement context,
    const char* expression,
    LeptrisXPathNsSet ns
);

/* ============================================================================
 * Memory Management Helpers
 * ============================================================================ */

/**
 * Free string returned by libleptris
 *
 * @param str String to free (can be NULL)
 *
 * Use this to free strings returned by:
 * - leptris_xpath_result_string()
 */
LEPTRIS_API void leptris_free_string(char* str);

/**
 * Pre-scan predicate: does the buffer contain a named entity
 * reference that is NOT one of the five predefined XML entities
 * (amp, lt, gt, quot, apos) or a numeric character reference?
 *
 * Downstream adapters (e.g. moxml) preprocess XML so non-standard
 * named entities round-trip; for the overwhelmingly common case —
 * all entities predefined or numeric — no rewrite is needed. This
 * one-pass C check replaces a whole-buffer regex scan on the
 * caller's side (issue #745: +61% parse overhead down to ~+2%).
 *
 * A bare '&' with no terminating ';' is not an entity reference
 * and is left to the parser's error reporting.
 *
 * @param s Buffer to scan (can be NULL)
 * @param len Buffer length in bytes
 * @return 1 if a non-standard named entity reference is present,
 *         0 otherwise
 */
LEPTRIS_API int leptris_str_has_nonstandard_entity(const char* s,
                                                   size_t len);

/**
 * Cleanup function to free internal memory structures (for testing)
 *
 * This function cleans up the compact pointer overflow table and other
 * thread-local structures that may accumulate stale entries across
 * multiple document operations.
 *
 * IMPORTANT: This should ONLY be called between test runs or when
 * you're certain no documents are active. Calling this while documents
 * are active will cause crashes.
 *
 * This function is primarily intended for test suites to prevent
 * state accumulation between tests.
 */
LEPTRIS_API void leptris_explicit_cleanup(void);

/* ============================================================================
 * Memory Allocation Hooks (for testing and custom allocators)
 *
 * The leptris_allocation_function / leptris_deallocation_function typedefs
 * come from leptris/types.h (included above).  Only the API entry points
 * live here.
 * ============================================================================ */

/**
 * Set custom memory management functions for all allocations
 *
 * By default, Leptris uses malloc/free. This function allows you to
 * specify custom allocation functions for testing (memory leak detection)
 * or custom memory management.
 *
 * WARNING: This function affects ALL Leptris operations globally.
 * Set custom functions BEFORE any parsing operations and restore
 * to defaults before program exit.
 *
 * @param alloc_function Function to use for memory allocation (NULL = use malloc)
 * @param dealloc_function Function to use for memory deallocation (NULL = use free)
 *
 * Example:
 *   void* my_alloc(size_t size) { return calloc(1, size); }
 *   void my_free(void* ptr) { free(ptr); }
 *   leptris_set_memory_management_functions(my_alloc, my_free);
 */
LEPTRIS_API void leptris_set_memory_management_functions(leptris_allocation_function alloc_function,
                                                         leptris_deallocation_function dealloc_function);

/**
 * Get current memory allocation function
 *
 * @return Current allocation function (NULL if using default malloc)
 */
LEPTRIS_API leptris_allocation_function leptris_get_memory_allocation_function(void);

/**
 * Get current memory deallocation function
 *
 * @return Current deallocation function (NULL if using default free)
 */
LEPTRIS_API leptris_deallocation_function leptris_get_memory_deallocation_function(void);

/**
 * Allocate a buffer from the engine's heap (#1219).
 *
 * FFI callers that must hand the engine a buffer it later frees —
 * notably DTD parameter-entity loaders (leptris_dtd_set_pe_loader)
 * — allocate through this entry so allocator/CRT mismatches cannot
 * corrupt the heap (the engine DLL may link a different CRT than
 * the host language runtime). Routes through the custom allocator
 * when one is installed (leptris_set_memory_management_functions),
 * malloc otherwise; the engine releases loader buffers through the
 * matching deallocation path.
 *
 * @param len Bytes to allocate
 * @return Buffer from the engine's heap (release with
 *         `leptris_free_string`), or NULL when len is 0 or the
 *         allocation fails
 *
 * Memory: Caller-owned unless handed to the engine (PE-loader
 *         buffers are consumed and freed by the parser).
 */
LEPTRIS_API char* leptris_alloc_buffer(size_t len);

/* ============================================================================
 * Per-Document Allocator Hooks (TODO 74)
 *
 * Set allocator hooks on a specific document before parsing it.  Useful
 * when an app needs different allocators for different documents in
 * the same thread.
 *
 * Must be called BEFORE leptris_parse_string.  Changes after parse
 * have no effect on already-allocated memory.
 *
 * To set thread-default hooks (applies to all documents in the
 * current thread), use leptris_set_memory_management_functions().
 * ============================================================================ */

LEPTRIS_API LeptrisStatus leptris_document_set_allocators(
    LeptrisDocument doc,
    leptris_allocation_function alloc,
    leptris_deallocation_function dealloc);

/* ============================================================================
 * XInclude 1.0 / 1.1 Support
 * ============================================================================ */

/**
 * Process XInclude elements in document
 *
 * Replaces all <xi:include> elements with their included content.
 * Follows W3C XInclude 1.0 (https://www.w3.org/TR/xinclude/) and the
 * XInclude 1.1 additions: fragid (an XPointer for XML processing, an
 * RFC 5147 fragment identifier for text processing), set-xml-id,
 * accept / accept-language validation, and attribute copying (§4.3:
 * xila-namespace attributes copy without their namespace, other
 * namespaced attributes copy with it; no-namespace and xml: attributes
 * are not copied). href absent/empty is treated as a resource error
 * (§4.1 permits this; no same-document source snapshot is kept), so
 * xi:fallback answers for it.
 *
 * @param doc Document to process
 * @param base_url Base URL for resolving relative hrefs; NULL or ""
 *        falls back to the document URI (leptris_document_uri) when
 *        one is set
 * @return LEPTRIS_OK on success, error code on failure
 *
 * Relative hrefs resolve through the XML Base chain (nearest
 * xml:base ancestor merged over the document base), nested includes
 * resolve against the included document's own URI, and included
 * elements keep their base URI per XInclude 1.0 §4.5.5 (an xml:base
 * attribute is added or rewritten when needed). Remote schemes are
 * refused (no_network = 1); see leptris_xinclude_process_opts for the
 * resolver/catalog policy.
 *
 * XInclude namespace: http://www.w3.org/2001/XInclude
 *
 * Example:
 *   &lt;root xmlns:xi="http://www.w3.org/2001/XInclude"&gt;
 *     <xi:include href="chapter1.xml"/>
 *   &lt;/root&gt;
 */
LEPTRIS_API LeptrisStatus leptris_xinclude_process(LeptrisDocument doc, const char* base_url);

/**
 * Resource fetch hook for xi:include (TODO.assemble 04).
 *
 * Return 1 and fill out_content/out_len to serve the resource yourself;
 * the engine takes ownership of the buffer and releases it with
 * free() — allocate it with malloc() (or an allocator compatible
 * with it).
 * Return 0 to fall through to the default file loader. Return -1 to
 * force a resource error (the xi:fallback applies).
 *
 * The uri is the resolved include target (no fragment), after any
 * XML Catalog rewrite. It is never a network scheme while no_network
 * is set (the default). Remote schemes reach this hook only when the
 * caller sets no_network = 0 — the engine ships no network stack, so
 * the resolver is the network face.
 */
typedef int (*leptris_xinclude_resolver_fn)(const char* uri, void* user,
                                            char** out_content,
                                            size_t* out_len);

/**
 * Per-call options for XInclude processing (TODO.assemble 03/04).
 * Pass NULL to leptris_xinclude_process_opts for the defaults: no
 * resolver, no catalog, no_network = 1 (remote schemes refuse with a
 * resource error). A zero-initialized struct has no_network = 0 —
 * set it to 1 for the SSRF-safe posture unless the resolver is
 * meant to receive remote-scheme URIs.
 *
 * Memory: the strings and the resolver are borrowed for the duration
 * of the call; nothing here is freed by the engine.
 */
typedef struct leptris_xinclude_opts {
    leptris_xinclude_resolver_fn resolver; /**< NULL = file loader only */
    void* resolver_user;                   /**< passed to the resolver   */
    const char* catalog_path;              /**< XML catalog file or NULL */
    int no_network;                        /**< 1 = refuse remote schemes */
} leptris_xinclude_opts;

/**
 * Process XInclude with explicit resolver policy.
 *
 * Extends leptris_xinclude_process with:
 *   - xml:base inheritance: relative hrefs resolve against the
 *     nearest xml:base ancestor (RFC 3986 merge), and nested
 *     includes inside an included document resolve against that
 *     document's own URI;
 *   - XInclude 1.0 §4.5.5 base URI fixup: a top-level included
 *     element whose base URI differs from its include parent's gets
 *     an xml:base attribute carrying its source base URI (an existing
 *     attribute is rewritten when keeping it would change the base
 *     URI); an xpointer() fragment carries the xml:base chain of its
 *     source ancestors;
 *   - an optional resolver hook (see leptris_xinclude_resolver_fn);
 *   - an optional OASIS XML Catalog file: exact
 *     <uri name="..." uri="..."/> and
 *     <system systemId="..." uri="..."/> mappings, with relative
 *     targets resolved against the catalog's own directory; catalog
 *     lookups rewrite the URI before the resolver/loader runs;
 *   - the network policy: with no_network = 1, hrefs whose resolved
 *     URI carries http/https/ftp(s) schemes or a remote file://
 *     authority are resource errors (xi:fallback applies). Local
 *     file:/// paths and plain filesystem paths load from disk. There
 *     is no built-in network stack: with no_network = 0, remote
 *     schemes are handed to the resolver hook, and without a resolver
 *     they remain resource errors.
 *
 * Memory: opts is borrowed for the call; pass NULL for the defaults.
 */
LEPTRIS_API LeptrisStatus leptris_xinclude_process_opts(
    LeptrisDocument doc, const char* base_url,
    const leptris_xinclude_opts* opts);

/**
 * Check if element is an XInclude include element
 *
 * @param elem Element to check
 * @return 1 if element is <xi:include>, 0 otherwise
 */
LEPTRIS_API int leptris_xinclude_is_include_element(LeptrisElement elem);

/**
 * Check if element is an XInclude fallback element
 *
 * @param elem Element to check
 * @return 1 if element is <xi:fallback>, 0 otherwise
 */
LEPTRIS_API int leptris_xinclude_is_fallback_element(LeptrisElement elem);

/**
 * Get href attribute value from include element
 *
 * @param include_elem Include element
 * @return href value or NULL if not found
  *
 * Memory: String is owned by the element. Do not free.
 */
LEPTRIS_API const char* leptris_xinclude_get_href(LeptrisElement include_elem);

/**
 * Get parse attribute value from include element
 *
 * @param include_elem Include element
 * @return "xml" or "text" (defaults to "xml" if not specified)
  *
 * Memory: String is owned by the element. Do not free.
 */
LEPTRIS_API const char* leptris_xinclude_get_parse(LeptrisElement include_elem);

/**
 * Get xpointer attribute value from include element
 *
 * @param include_elem Include element
 * @return xpointer value or NULL if not specified
  *
 * Memory: String is owned by the element. Do not free.
 */
LEPTRIS_API const char* leptris_xinclude_get_xpointer(LeptrisElement include_elem);

/**
 * Get encoding attribute value from include element (for parse="text")
 *
 * @param include_elem Include element
 * @return encoding value or NULL if not specified
  *
 * Memory: String is owned by the element. Do not free.
 */
LEPTRIS_API const char* leptris_xinclude_get_encoding(LeptrisElement include_elem);

/* ============================================================================
 * SAX (Simple API for XML) - Event-based Parsing
 * ============================================================================ */

/**
 * Include SAX parser support
 *
 * SAX provides event-driven XML parsing without building a DOM tree.
 * Useful for streaming large XML files or when only specific data is needed.
 *
 * Include <leptris/sax.h> for SAX parser API.
 */

/* ============================================================================
 * Version Information
 * ============================================================================ */

/* Keep in sync with project(VERSION) in the root CMakeLists.txt —
 * CI's export-surface gate diffs the header against the binary. */
#define LIBLEPTRIS_VERSION_MAJOR 1
#define LIBLEPTRIS_VERSION_MINOR 10
#define LIBLEPTRIS_VERSION_PATCH 44
#define LIBLEPTRIS_VERSION_STRING "1.10.44"

/**
 * Get libleptris version string
 *
 * @return Version string (e.g., "0.2.0")
  *
 * Memory: Static string. Do not free.
 */
LEPTRIS_API const char* leptris_version(void);

/**
 * Get the library version as numeric components
 *
 * @param major Out: major version (may be NULL)
 * @param minor Out: minor version (may be NULL)
 * @param patch Out: patch version (may be NULL)
 *
 * Memory: Writes through the out-pointers only.
 */
LEPTRIS_API void leptris_version_components(int* major, int* minor, int* patch);

/* leptris#1905: the capability descriptor — what this installed
 * engine serves, as a versioned bitset (LEPTRIS_CAP_*). Query once
 * at attach; new capabilities append bits (the descriptor version
 * gates shape changes). Thread-safe: pure, allocation-free. */
LEPTRIS_API LeptrisCapabilities leptris_capabilities(void);

/**
 * Release this thread's libleptris caches
 *
 * libleptris keeps small per-thread caches (XPath result/nodeset
 * free lists, the root-element map free list) for performance.
 * C99 has no portable thread-exit hook, so a thread that used
 * libleptris and then exits keeps those entries allocated. Call
 * this from each worker thread just before it exits — after the
 * last leptris_document_free — to release them (TODO.concurrency/08).
 *
 * Optional: long-lived threads and pooled bindings never need it.
 * Do not call while another operation is in flight on this thread.
 */
LEPTRIS_API void leptris_thread_cleanup(void);

#ifdef __cplusplus
}
#endif

#endif /* LIBLEPTRIS_H */