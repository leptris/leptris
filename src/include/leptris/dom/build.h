/* libleptris - Batch subtree / tree construction (issue #2609)
 * Copyright (c) 2024, Ribose Inc.
 * All rights reserved.
 *
 * Hosts that build many nodes (moxml document builders, text/HTML
 * writers, test generators) used to cross the binding boundary per
 * node: create_element -> set_attribute x N -> append_child, or
 * create_child + set_text. This header is the batch-create face: a
 * flat PREORDER row table (or its packed-blob twin) that a host
 * hands over in ONE call, which the engine materializes in one
 * native pass into the same node pool, through the same creation
 * core (name interning, QName splitting, attribute index, tail
 * hints) as the per-node public API.
 *
 * Shape
 * -----
 * Rows are in document (preorder) order. A row's depth is 0 for a
 * direct child of the API's parent (the given element for
 * leptris_build_subtree*, the document node for
 * leptris_document_build*). The parent of a row at depth d > 0 is
 * the nearest preceding ELEMENT row at depth d - 1 (the engine keeps
 * the open-element stack). Consecutive rows at the same depth are
 * siblings. A non-element row (TEXT / CDATA / COMMENT / PI) is a
 * leaf: the next row may not be deeper than it. No depth jumps.
 *
 * Validation is up-front and ATOMIC: every row shape, depth,
 * QName/Name spelling, attribute-name uniqueness and embedded-NUL
 * check runs before any node is attached to the caller's tree. On
 * any validation failure the call returns NULL with
 * LEPTRIS_ERROR_INVALID_ARG (or LEPTRIS_ERROR_NULL_ARG for NULL
 * arguments) and leaves the tree untouched. Strings are COPIED into
 * the document during the call; the row table / blob need not
 * outlive it.
 *
 * ABI discipline (descriptor.h style): the header is the contract.
 * Enum values append only; struct fields never renumber. Structs
 * are trailing-additive: future fields append after the current
 * ones (zero values preserve the v1 behavior) and the accessors
 * below report the engine's compiled sizes so bindings can detect a
 * stride mismatch at load. LEPTRIS_BUILD_ABI_VERSION bumps only on
 * a breaking change.
 */

#ifndef LEPTRIS_DOM_BUILD_H
#define LEPTRIS_DOM_BUILD_H

#include <stddef.h>
#include <stdint.h>

#include "../types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Export macro for Windows DLL support — mirrors dom/document.h. */
#ifndef LEPTRIS_API
#  ifdef LEPTRIS_FOR_BINDGEN
#    define LEPTRIS_API
#  elif defined(_WIN32)
#    ifdef LEPTRIS_BUILD_SHARED
#      define LEPTRIS_API __declspec(dllexport)
#    elif defined(LEPTRIS_BUILDING_DLL)
#      define LEPTRIS_API __declspec(dllexport)
#    elif defined(LEPTRIS_USE_SHARED)
#      define LEPTRIS_API __declspec(dllimport)
#    else
#      define LEPTRIS_API
#    endif
#  else
#    if defined(__GNUC__) && !defined(__clang__)
#      define LEPTRIS_API __attribute__((visibility("default"), used, \
                                            externally_visible))
#    else
#      define LEPTRIS_API __attribute__((visibility("default"), used))
#    endif
#  endif
#endif

#define LEPTRIS_BUILD_ABI_VERSION 1u

/* Row kinds. Append-only. */
typedef enum {
    /* element: name = QName; attrs = attribute pairs; children follow
     * as rows at depth + 1. text / text_len must be NULL / 0. */
    LEPTRIS_BUILD_ROW_ELEMENT = 0,
    /* character data text node: text / text_len = content. */
    LEPTRIS_BUILD_ROW_TEXT = 1,
    /* CDATA section: text / text_len = content. */
    LEPTRIS_BUILD_ROW_CDATA = 2,
    /* comment: text / text_len = content. */
    LEPTRIS_BUILD_ROW_COMMENT = 3,
    /* processing instruction: name = target (XML Name, not "xml"),
     * text = data (may be NULL / 0). */
    LEPTRIS_BUILD_ROW_PI = 4
} LeptrisBuildRowKind;

/* One attribute of an ELEMENT row. name is a QName; value may be
 * NULL only when value_len == 0 (empty string). Both are byte spans
 * copied into the document; neither needs to be NUL-terminated.
 * Duplicate attribute names within one row are rejected. */
typedef struct {
    const char* name;
    size_t name_len;
    const char* value;
    size_t value_len;
} LeptrisBuildAttr;

/* One row of the flat preorder row table. `reserved` must be 0.
 * Every length must fit in uint32_t (the packed-blob twin's width).
 * A NULL text with text_len == 0 is the empty content. */
typedef struct {
    uint32_t kind;                 /* LeptrisBuildRowKind */
    uint32_t depth;                /* 0 = direct child of the API parent */
    const char* name;              /* ELEMENT: QName; PI: target; else NULL */
    size_t name_len;
    const char* text;              /* TEXT/CDATA/COMMENT: content; PI: data */
    size_t text_len;
    const LeptrisBuildAttr* attrs; /* ELEMENT only; NULL when attr_count == 0 */
    uint32_t attr_count;
    uint32_t reserved;             /* must be 0 */
} LeptrisBuildRow;

/* Options block (trailing-additive: check struct_size). Pass NULL for
 * the defaults. A non-NULL opts must carry
 * struct_size >= sizeof(LeptrisBuildOptions) (a caller compiled
 * against a larger future struct may pass its own size); flags must
 * be 0 in v1. */
typedef struct {
    size_t struct_size; /* sizeof(LeptrisBuildOptions) as compiled by caller */
    uint32_t flags;     /* reserved; must be 0 */
    uint32_t reserved;  /* must be 0 */
} LeptrisBuildOptions;

/* ABI / stride accessors for bindings (see the file header). */
LEPTRIS_API uint32_t leptris_build_abi_version(void);
LEPTRIS_API size_t leptris_build_row_struct_size(void);
LEPTRIS_API size_t leptris_build_attr_struct_size(void);
LEPTRIS_API size_t leptris_build_options_struct_size(void);

/**
 * Build a subtree from a flat preorder row table and append it to
 * @p parent.
 *
 * Rows describe the nodes appended under @p parent: rows at depth 0
 * become direct children of @p parent (in order), deeper rows hang
 * under the open ELEMENT row at depth - 1. The FIRST row must be an
 * ELEMENT row at depth 0; its element is returned.
 *
 * Everything is built detached first and attached to @p parent only
 * after the whole table materialized, so a failure (validation or
 * allocation) leaves @p parent unchanged (the detached nodes, if
 * any, stay document-owned and are freed with the document).
 *
 * @param parent    Existing element of @p doc to append to. Must be
 *                  in a document with a live pool.
 * @param rows      Row table (preorder); must be non-NULL when
 *                  row_count > 0.
 * @param row_count Number of rows; 0 is rejected (INVALID_ARG).
 * @param opts      Optional options (NULL = defaults).
 * @param status    Optional status out-param.
 * @return The first row's element, or NULL on error.
 *
 * Memory: returned element and all created nodes are owned by
 * parent's document (freed by leptris_document_free).
 */
LEPTRIS_API LeptrisElement leptris_build_subtree(
    LeptrisElement parent, const LeptrisBuildRow* rows, size_t row_count,
    const LeptrisBuildOptions* opts, LeptrisStatus* status);

/**
 * Packed-blob twin of leptris_build_subtree: identical row
 * validation, tree construction and failure contract, with the row
 * table encoded in ONE byte stream so a binding can marshal a whole
 * tree in one crossing without writing per-row host structs.
 *
 * Blob layout (native byte order, no alignment padding, uint32
 * lengths < 4 GiB). A blob is a sequence of row records; the blob
 * must end exactly at the end of the last row record:
 *
 *   row record:
 *     uint32 kind          LeptrisBuildRowKind
 *     uint32 depth
 *     uint32 attr_count
 *     uint32 name_len      bytes, excluding the trailing NUL
 *     uint32 text_len
 *     uint32 reserved      must be 0
 *     name_len bytes, then ONE NUL byte (present only when name_len > 0)
 *     text_len bytes (present only when text_len > 0)
 *     attr_count x attribute record:
 *       uint32 aname_len
 *       uint32 aval_len
 *       aname_len bytes, then ONE NUL byte (when aname_len > 0)
 *       aval_len bytes (when aval_len > 0)
 *
 * A zero length omits its bytes. Bounds are checked on every field;
 * a truncated blob, a missing name terminator or trailing bytes fail
 * INVALID_ARG.
 *
 * @param parent    Existing element to append to.
 * @param blob      Packed row stream.
 * @param blob_len  Byte length of @p blob.
 * @param opts      Optional options (NULL = defaults).
 * @param status    Optional status out-param.
 * @return The first row's element, or NULL on error.
 *
 * Memory: blob is only read during the call; all created nodes are
 * owned by parent's document.
 */
LEPTRIS_API LeptrisElement leptris_build_subtree_packed(
    LeptrisElement parent, const void* blob, size_t blob_len,
    const LeptrisBuildOptions* opts, LeptrisStatus* status);

/**
 * Build a whole document from a flat preorder row table.
 *
 * Depth-0 rows are the DOCUMENT's children: exactly one ELEMENT row
 * (the root element) is required; COMMENT and PI rows are allowed
 * before (prolog) and after (epilog) it in row order; TEXT and CDATA
 * at depth 0 are rejected. Deeper rows build the root's subtree as
 * in leptris_build_subtree. All validation is up-front: on failure
 * no document is created and NULL is returned.
 *
 * @param rows      Row table (preorder).
 * @param row_count Number of rows; 0 is rejected.
 * @param opts      Optional options (NULL = defaults).
 * @param status    Optional status out-param.
 * @return The new document (root via leptris_document_root), or
 *         NULL on error. Free with leptris_document_free.
 */
LEPTRIS_API LeptrisDocument leptris_document_build(
    const LeptrisBuildRow* rows, size_t row_count,
    const LeptrisBuildOptions* opts, LeptrisStatus* status);

/**
 * Packed-blob twin of leptris_document_build (same blob layout and
 * contract as leptris_build_subtree_packed).
 *
 * @param blob     Packed row stream.
 * @param blob_len Byte length of @p blob.
 * @param opts     Optional options (NULL = defaults).
 * @param status   Optional status out-param.
 * @return New document, or NULL on error.
 */
LEPTRIS_API LeptrisDocument leptris_document_build_packed(
    const void* blob, size_t blob_len,
    const LeptrisBuildOptions* opts, LeptrisStatus* status);

#ifdef __cplusplus
}
#endif

#endif /* LEPTRIS_DOM_BUILD_H */
