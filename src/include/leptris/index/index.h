/**
 * @file index.h
 * @brief Structural index — a flat, DOM-free array view of a document
 *
 * The structural index is a parse mode that scans a whole document once
 * and writes flat arrays instead of allocating DOM nodes: one 16-byte
 * record per element ("tag"), a flat attribute table, a text-run table,
 * a misc-markup table (comments, PIs, DOCTYPE, XML declaration), and an
 * interned name table. Every string view is a byte range into one
 * parser-owned copy of the input (no per-node pointers, no per-node
 * headers, no per-node allocations).
 *
 * Coverage is the full XML 1.0 document grammar: XML declaration,
 * elements, attributes, character data, CDATA sections, comments,
 * processing instructions, DOCTYPE declarations (including an internal
 * subset), and entity/character references (stored raw in text and
 * attribute values; decoded on demand by leptris_index_string_value).
 * Namespaces are not resolved — names are the qualified names as
 * written. Malformed input is rejected with LEPTRIS_ERROR_PARSE.
 *
 * The element records are in document (pre-order) order and their
 * open_off values are strictly increasing, which is what lets the
 * derived relations work without storing more per tag:
 *   - subtree of tag i = tags i .. subtree_end(i)-1 where subtree_end
 *     is the first tag j with open_off[j] >= end_off[i] (binary search);
 *   - first child of i = i + 1 when parent[i + 1] == i;
 *   - next sibling of i = subtree_end(i) when that tag shares parent[i]
 *     (leptris_index_next_sibling);
 *   - depth of i = the length of the parent chain (leptris_index_depth).
 *
 * Memory layout (per tag, the "core"): LeptrisIndexTag = 16 bytes.
 * Side tables: attributes 24 bytes each, text runs 16 bytes each, misc
 * nodes 16 bytes each, names 8 bytes per DISTINCT element name. The
 * input buffer is one more len+1 bytes in the default (copied) mode;
 * LEPTRIS_INDEX_BORROW_INPUT borrows the caller's bytes instead.
 *
 * Inputs above 4 GiB - 256 bytes (the uint32 offset ceiling) are parsed
 * into a SEGMENTED index: the document is cut at canonical
 * markup-token boundaries into segments each below the 32-bit ceiling
 * (256 MiB targets, up to 255 segments / about 1 TiB), every table
 * offset is kept segment-relative in the same 16-byte/24-byte/16-byte
 * records (so the core stays 16 B/tag), and per-entry segment bytes plus
 * a segment base table resolve absolute offsets. The
 * leptris_index_is_segmented / leptris_index_segment_* and
 * leptris_index_*_offset accessors work for both layouts and return
 * absolute byte offsets into the backing buffer. Inputs within the
 * 32-bit ceiling are never segmented and their tables are unchanged
 * (absolute offsets, no side tables).
 *
 * Parse modes: leptris_index_parse (single-thread, copied or borrowed
 * input), leptris_index_parse_parallel (chunked at markup-token
 * boundaries across threads with inherited-stack merge; result
 * identical to the single-thread index), and leptris_index_stream_eval
 * (one-scan scalar pushdown with no tables).
 *
 * Query facade: leptris_index_eval evaluates a small, documented
 * XPath 1.0 subset directly over the index (no DOM): "//name" (and the
 * any-element wildcard, "//" followed by "*"),
 * "count(//name)", "string(//name[1])" and
 * "contains(string(//name[1]), 'lit')". It is the first query surface
 * over the index; a full evaluator over index-backed nodes is future
 * work. leptris_index_count_name / leptris_index_find_name give the
 * direct name-scan entry points.
 */

#ifndef LEPTRIS_INDEX_H
#define LEPTRIS_INDEX_H

#include <stddef.h>
#include <stdint.h>
#include "../types.h"

/* Export macro — mirrors sax.h so this header is standalone-includable
 * (leptris.h is not required). See TODO 80 / TODO 122. */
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

#ifdef __cplusplus
extern "C" {
#endif

/** "No such tag / name id / owner" sentinel (uint32_t). */
#define LEPTRIS_INDEX_NONE 0xFFFFFFFFu

/**
 * leptris_index_parse flag (bit 1024u, beyond the LEPTRIS_PARSE_* bits
 * the index entry accepts for uniformity): do NOT copy the input — the
 * index borrows the caller's buffer. The caller must keep the bytes
 * alive and unmodified until leptris_index_free; every view (buffer,
 * name strings, attribute/text ranges) points into it, and the buffer
 * is not NUL-terminated by the library (ranges carry their lengths; a
 * name is followed by its markup delimiter in valid input).
 */
#define LEPTRIS_INDEX_BORROW_INPUT 1024u

/* ------------------------------------------------------------------ */
/* Records                                                             */
/* ------------------------------------------------------------------ */

/**
 * One element. 16 bytes — the core of the index. Pre-order (document
 * order); open_off strictly increasing.
 *
 * The element's start tag begins at open_off (the '<'); its end tag (or
 * self-closing "/>") ends at end_off (the byte just past the closing
 * '>'). Attributes are in the attribute table (owner == tag index);
 * direct text runs are in the text-run table (owner == tag index).
 */
typedef struct LeptrisIndexTag {
    uint32_t name_id;    /* interned name-table index (leptris_index_name_str) */
    uint32_t parent;     /* parent tag index; LEPTRIS_INDEX_NONE for the document element */
    uint32_t open_off;   /* byte offset of the '<' opening the start tag */
    uint32_t end_off;    /* byte offset just past the element's closing '>' */
} LeptrisIndexTag;

/** Attribute flags (LeptrisIndexAttr.flags). */
#define LEPTRIS_INDEX_ATTR_HAS_ENTITY 0x1u  /* '&' present: value holds a reference */
#define LEPTRIS_INDEX_ATTR_HAS_WS     0x2u  /* literal \t \n \r present (3.3.3 normalization) */

/**
 * One attribute — side table, in document order (owner is ascending,
 * several entries per element share one owner).
 */
typedef struct LeptrisIndexAttr {
    uint32_t owner;      /* owning element tag index */
    uint32_t name_off;   /* qualified attribute name, range in the index buffer */
    uint32_t name_len;
    uint32_t value_off;  /* raw value bytes (references NOT expanded) */
    uint32_t value_len;
    uint32_t flags;      /* LEPTRIS_INDEX_ATTR_* */
} LeptrisIndexAttr;

/** Text-run kinds (LeptrisIndexText.kind). */
#define LEPTRIS_INDEX_TEXT_CHARACTER 0u  /* character data (references raw) */
#define LEPTRIS_INDEX_TEXT_CDATA     1u  /* CDATA section content (literal) */

/**
 * One text run — side table, in document order. Character data between
 * markup and the content of CDATA sections (the delimiters themselves
 * are not part of the range).
 */
typedef struct LeptrisIndexText {
    uint32_t owner;     /* enclosing element tag index; LEPTRIS_INDEX_NONE outside the root */
    uint32_t off;       /* content bytes, range in the index buffer */
    uint32_t len;
    uint32_t kind;      /* LEPTRIS_INDEX_TEXT_* */
} LeptrisIndexText;

/** Misc-markup kinds (LeptrisIndexMisc.kind). */
#define LEPTRIS_INDEX_MISC_XML_DECL 0u  /* <?xml ...?> — off/len = whole declaration */
#define LEPTRIS_INDEX_MISC_COMMENT  1u  /* <!-- ... --> — off/len = content only */
#define LEPTRIS_INDEX_MISC_PI       2u  /* <?target data?> — off/len = target+data (between <? and ?>) */
#define LEPTRIS_INDEX_MISC_DOCTYPE  3u  /* <!DOCTYPE ...> — off/len = whole declaration */

/**
 * One non-element markup node (XML declaration, comment, processing
 * instruction, DOCTYPE) — side table, in document order.
 */
typedef struct LeptrisIndexMisc {
    uint32_t kind;      /* LEPTRIS_INDEX_MISC_* */
    uint32_t owner;     /* enclosing element tag index; LEPTRIS_INDEX_NONE in prolog/epilog */
    uint32_t off;       /* byte range, see the kind notes above */
    uint32_t len;
} LeptrisIndexMisc;

/** One distinct element qualified name, interned once. */
typedef struct LeptrisIndexName {
    uint32_t off;       /* qname bytes, range in the index buffer */
    uint32_t len;
} LeptrisIndexName;

/* ------------------------------------------------------------------ */
/* Query-facade values                                                 */
/* ------------------------------------------------------------------ */

/** Result kinds of leptris_index_eval (LeptrisIndexValue.type). */
typedef enum {
    LEPTRIS_INDEX_VALUE_NODESET = 0,  /* matching tag indices written to out_tags */
    LEPTRIS_INDEX_VALUE_NUMBER   = 1, /* out->number */
    LEPTRIS_INDEX_VALUE_STRING   = 2, /* out->string (allocated) / out->string_len */
    LEPTRIS_INDEX_VALUE_BOOLEAN  = 3  /* out->boolean */
} LeptrisIndexValueType;

typedef struct LeptrisIndexValue {
    LeptrisIndexValueType type;
    double number;
    int boolean;
    char* string;       /* LEPTRIS_INDEX_VALUE_STRING: allocate + leptris_free_string */
    size_t string_len;
    size_t count;       /* NODESET: total number of matching tags */
    size_t written;     /* NODESET: tag indices actually stored in out_tags */
} LeptrisIndexValue;

/* ------------------------------------------------------------------ */
/* Parse / free                                                        */
/* ------------------------------------------------------------------ */

/**
 * Parse a whole document into a structural index (ONE pass, no DOM).
 *
 * Accepts the full XML 1.0 document grammar (see the file comment).
 * By default the input is copied into a parser-owned buffer; with
 * LEPTRIS_INDEX_BORROW_INPUT in flags the caller's buffer is borrowed
 * instead (see that flag). Every view in the index is a range into that
 * buffer and stays valid until leptris_index_free. Inputs up to
 * 0xFFFFFF00 bytes (4 GiB - 256) use absolute uint32_t offsets and are
 * unchanged; larger inputs are parsed into a segmented index (see the
 * file comment and leptris_index_is_segmented). Inputs above the
 * segmented maximum (255 segments, about 1 TiB), inputs whose single
 * markup token/text run exceeds a segment limit, and any input above the
 * ceiling on a 32-bit build are rejected with
 * LEPTRIS_ERROR_NOT_SUPPORTED.
 *
 * @param xml   Input bytes (need not be NUL-terminated)
 * @param len   Input length in bytes
 * @param flags Reserved; pass 0 (the two LEPTRIS_PARSE_SKIP_* bits are
 *              accepted as no-ops for flag uniformity, and
 *              LEPTRIS_INDEX_BORROW_INPUT selects the borrowed-buffer
 *              mode; unknown bits are LEPTRIS_ERROR_INVALID_ARG)
 * @param out   Receives the index; set to NULL on failure
 * @return LEPTRIS_OK, LEPTRIS_ERROR_NULL_ARG, LEPTRIS_ERROR_INVALID_ARG,
 *         LEPTRIS_ERROR_PARSE, LEPTRIS_ERROR_NOT_SUPPORTED,
 *         LEPTRIS_ERROR_MEMORY
 *
 * Memory: free with leptris_index_free.
 */
LEPTRIS_API LeptrisStatus leptris_index_parse(const char* xml, size_t len,
                                              unsigned flags,
                                              LeptrisIndex** out);

/**
 * Parse with up to n_threads worker threads (leptris/leptris#2611
 * phase 3, phase 10 fragment design): the input is split at up to
 * n_threads-1 even-ish byte targets, each snapped to the next genuine
 * markup-token boundary (no pre-scan pass); the chunks are scanned in
 * parallel without knowing the open-element context at their start
 * (references to elements opened in an earlier chunk are resolved from
 * a global stack replay during the merge), then the tables are merged
 * into flat exact-size arrays in parallel. Any mismatch — malformed
 * input, an unlucky boundary — makes the call fall back to the exact
 * single-thread scanner, so the result is IDENTICAL to
 * leptris_index_parse (same tag order, name ids, parents,
 * attribute/text/misc tables, root) whatever the thread count: same
 * flags semantics (including LEPTRIS_INDEX_BORROW_INPUT). Documents
 * below ~64 KiB, or with no usable token boundary, fall back to the
 * single-thread scan internally. n_threads <= 1 is the single-thread
 * path; n_threads is clamped to 16. Inputs above the 32-bit offset
 * ceiling are parsed into a segmented index (canonical segments fixed
 * by the document length alone, scanned in parallel across up to
 * n_threads workers), so the tables are byte-identical to
 * leptris_index_parse for every thread count.
 *
 * Memory: free with leptris_index_free.
 */
LEPTRIS_API LeptrisStatus leptris_index_parse_parallel(const char* xml,
                                                       size_t len,
                                                       unsigned flags,
                                                       unsigned n_threads,
                                                       LeptrisIndex** out);

/** Free an index and every view into it (NULL is a no-op). */
LEPTRIS_API void leptris_index_free(LeptrisIndex* idx);

/* ------------------------------------------------------------------ */
/* Accessors                                                           */
/* ------------------------------------------------------------------ */

/** Number of element (tag) records. */
LEPTRIS_API size_t leptris_index_tag_count(const LeptrisIndex* idx);

/** Root (document element) tag index, or LEPTRIS_INDEX_NONE. */
LEPTRIS_API uint32_t leptris_index_root(const LeptrisIndex* idx);

/** The 16-byte element record array (tag_count entries; document order). */
LEPTRIS_API const LeptrisIndexTag* leptris_index_tags(const LeptrisIndex* idx);

/** Attribute table (count via out_count). */
LEPTRIS_API const LeptrisIndexAttr* leptris_index_attrs(const LeptrisIndex* idx,
                                                        size_t* out_count);

/** Text-run table (count via out_count). */
LEPTRIS_API const LeptrisIndexText* leptris_index_texts(const LeptrisIndex* idx,
                                                        size_t* out_count);

/** Misc-markup table (count via out_count). */
LEPTRIS_API const LeptrisIndexMisc* leptris_index_miscs(const LeptrisIndex* idx,
                                                        size_t* out_count);

/** Name table (count via out_count). */
LEPTRIS_API const LeptrisIndexName* leptris_index_names(const LeptrisIndex* idx,
                                                        size_t* out_count);

/** The backing copy: every off/len in the tables indexes into this buffer. */
LEPTRIS_API const char* leptris_index_buffer(const LeptrisIndex* idx);

/** Bytes of the interned name (NUL-terminated in the buffer) + length. */
LEPTRIS_API const char* leptris_index_name_str(const LeptrisIndex* idx,
                                               uint32_t name_id,
                                               size_t* out_len);

/** Name-table id for a qualified name, or LEPTRIS_INDEX_NONE if absent. */
LEPTRIS_API uint32_t leptris_index_name_id(const LeptrisIndex* idx,
                                           const char* qname);

/** The attributes of one element (contiguous slice of the attr table), or
 * NULL when the element has none. */
LEPTRIS_API const LeptrisIndexAttr* leptris_index_element_attrs(
    const LeptrisIndex* idx, uint32_t tag, size_t* out_count);

/** Element depth: 0 for the document element, +1 per parent level. */
LEPTRIS_API uint32_t leptris_index_depth(const LeptrisIndex* idx, uint32_t tag);

/** Next sibling element of tag, or LEPTRIS_INDEX_NONE. */
LEPTRIS_API uint32_t leptris_index_next_sibling(const LeptrisIndex* idx,
                                                uint32_t tag);

/** Total bytes owned by the index: tables + name hash + input copy
 * (the copy is counted only in the default copied mode; a borrowed-input
 * index adds 0 for the buffer). */
LEPTRIS_API size_t leptris_index_memory_bytes(const LeptrisIndex* idx);

/* ------------------------------------------------------------------ */
/* Segmented (> 4 GiB) index layout                                    */
/* ------------------------------------------------------------------ */

/**
 * Non-zero when the index was built from an input above the 32-bit
 * offset ceiling and uses the segmented layout. In a segmented index
 * the raw uint32_t offset fields of the table records (open_off,
 * end_off, name_off, value_off, off) are relative to the segment that
 * contains the bytes; the leptris_index_*_offset accessors below return
 * the absolute byte offset for both segmented and non-segmented indexes
 * and should be preferred for any offset arithmetic. Non-offset fields
 * (name_id, parent, owner, lengths, kinds, flags) are unchanged, and
 * indexes at or below the 32-bit ceiling are never segmented.
 */
LEPTRIS_API int leptris_index_is_segmented(const LeptrisIndex* idx);

/**
 * Number of segments: 1 for a non-segmented index (or NULL), otherwise
 * the canonical segment count (<= 255). Segments are fixed by the input
 * length and snapped to markup-token boundaries, so they are identical
 * for single- and multi-thread parses of the same bytes.
 */
LEPTRIS_API size_t leptris_index_segment_count(const LeptrisIndex* idx);

/**
 * Absolute byte offset of the start of segment seg (0 for seg == 0, and
 * 0 for every seg of a non-segmented index). Returns 0 for an invalid
 * seg.
 */
LEPTRIS_API uint64_t leptris_index_segment_base(const LeptrisIndex* idx,
                                                size_t seg);

/** Absolute byte offset of the '<' opening a tag's start tag. */
LEPTRIS_API uint64_t leptris_index_tag_open_offset(const LeptrisIndex* idx,
                                                   uint32_t tag);

/** Absolute byte offset just past a tag's closing '>' (or "/>"). */
LEPTRIS_API uint64_t leptris_index_tag_end_offset(const LeptrisIndex* idx,
                                                  uint32_t tag);

/** Absolute byte offset of an attribute's qualified name (attr table
 * index, as returned by leptris_index_attrs/element_attrs). */
LEPTRIS_API uint64_t leptris_index_attr_name_offset(const LeptrisIndex* idx,
                                                    size_t attr_index);

/** Absolute byte offset of an attribute's raw value bytes. */
LEPTRIS_API uint64_t leptris_index_attr_value_offset(const LeptrisIndex* idx,
                                                     size_t attr_index);

/** Absolute byte offset of a text run's content bytes. */
LEPTRIS_API uint64_t leptris_index_text_offset(const LeptrisIndex* idx,
                                               size_t text_index);

/** Absolute byte offset of a misc node's bytes (see LeptrisIndexMisc). */
LEPTRIS_API uint64_t leptris_index_misc_offset(const LeptrisIndex* idx,
                                               size_t misc_index);

/** Absolute byte offset of an interned name's qualified-name bytes. */
LEPTRIS_API uint64_t leptris_index_name_offset(const LeptrisIndex* idx,
                                               uint32_t name_id);

/* ------------------------------------------------------------------ */
/* Text                                                                */
/* ------------------------------------------------------------------ */

/**
 * XPath string-value of an element: every text and CDATA run owned by
 * the element or a descendant, in document order, with the five
 * predefined entities and numeric character references decoded.
 *
 * @param out_len Receives the byte length (may be NULL)
 * @return Malloc'd NUL-terminated string ("" when the element has no
 *         text); NULL on allocation failure or invalid tag
 *
 * Memory: caller-owned; release with leptris_free_string.
 */
LEPTRIS_API char* leptris_index_string_value(const LeptrisIndex* idx,
                                             uint32_t tag,
                                             size_t* out_len);

/* ------------------------------------------------------------------ */
/* Query facade                                                        */
/* ------------------------------------------------------------------ */

/**
 * Count the elements whose qualified name equals qname, anywhere in the
 * document (the "//qname" result size). Linear scan over the tag
 * records.
 */
LEPTRIS_API size_t leptris_index_count_name(const LeptrisIndex* idx,
                                            const char* qname);

/**
 * Collect the tag indices of every element whose qualified name equals
 * qname, in document order (the "//qname" node-set). Writes at most cap
 * indices to out_tags; returns the TOTAL match count.
 */
LEPTRIS_API size_t leptris_index_find_name(const LeptrisIndex* idx,
                                           const char* qname,
                                           uint32_t* out_tags,
                                           size_t cap);

/**
 * Evaluate a small, documented XPath 1.0 subset directly over the index:
 *
 *   "//name"                          -> NODESET (tag indices)
 *   "//" followed by "*"              -> NODESET (all tags)
 *   "count(//name)"                   -> NUMBER
 *   "string(//name)" / "string(//name[N])" -> STRING (Nth match, 1-based; "" if none)
 *   "contains(string(//name[1]), 'lit')"   -> BOOLEAN
 *
 * (single- or double-quoted literal; no escapes). Nodesets are written
 * to out_tags (up to out_cap entries; out_tags may be NULL with
 * out_cap 0 to count only); out->count carries the total.
 *
 * @return LEPTRIS_OK; LEPTRIS_ERROR_NULL_ARG for NULL idx/xpath/out;
 *         LEPTRIS_ERROR_NOT_SUPPORTED when the expression is outside the
 *         subset (a STRING result is still delivered in out->string on
 *         success — free with leptris_free_string).
 */
LEPTRIS_API LeptrisStatus leptris_index_eval(const LeptrisIndex* idx,
                                             const char* xpath,
                                             uint32_t* out_tags,
                                             size_t out_cap,
                                             LeptrisIndexValue* out);

/**
 * Streaming scalar query pushdown (leptris/leptris#2611 phase 3): one
 * scan over the input, NO index tables allocated.
 *
 * Supports the scalar subset of leptris_index_eval:
 *   "count(//name)"                                  -> NUMBER
 *     (name may be the any-element wildcard instead)
 *   "string(//name)" / "string(//name[N])"           -> STRING
 *   "contains(string(//name[N]), 'lit')"             -> BOOLEAN
 * (single- or double-quoted literal, no escapes).
 *
 * count() validates the whole document. string() / contains() collect
 * the Nth match's string-value (references decoded, CDATA literal) and
 * stop scanning at the close of that subtree — the remainder of the
 * input is not validated. No match: "" / false (the document is then
 * validated to EOF). Anything outside the subset returns
 * LEPTRIS_ERROR_NOT_SUPPORTED; malformed input returns
 * LEPTRIS_ERROR_PARSE. A STRING result is delivered in out->string
 * (free with leptris_free_string).
 */
LEPTRIS_API LeptrisStatus leptris_index_stream_eval(const char* xml,
                                                    size_t len,
                                                    const char* xpath,
                                                    LeptrisIndexValue* out);

#ifdef __cplusplus
}
#endif

#endif /* LEPTRIS_INDEX_H */
