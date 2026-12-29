/* lib/src/dom/compact.h - Compressed Pointer Architecture
 * Copyright (c) 2024, Ribose Inc.
 *
 * Based on pugixml's compact mode design.
 * Enables 6x smaller element structures (32 bytes vs 192 bytes).
 *
 * Key innovations:
 * - 1-byte pointers instead of 8-byte pointers (for local references)
 * - 2-byte pointers for parent (which may be far)
 * - Inline string storage (1-3 bytes vs 8 bytes)
 * - Hash table fallback for large offsets
 *
 * This is the key to beating pugixml's performance!
 */

#ifndef LEPTRIS_DOM_COMPACT_H
#define LEPTRIS_DOM_COMPACT_H

#include <stddef.h>
#include <stdint.h>
#include <stddef.h>

/* ============================================================================
 * Constants
 * ============================================================================ */

/* Alignment for compact pointers (4 bytes, not 8!) */
#define LEPTRIS_COMPACT_ALIGNMENT 4
#define LEPTRIS_COMPACT_ALIGNMENT_LOG2 2

/* Special compact pointer values */
#define LEPTRIS_COMPACT_PTR_NULL       0    /* NULL pointer */

/* ============================================================================
 * Core Compact Types
 * ============================================================================ */

/**
 * Compact header (2 bytes)
 *
 * Stores page offset and node type flags.
 * All structures in compact mode must start with this header.
 */
typedef struct leptris_compact_header {
    uint8_t page_offset;   /* Offset from page_base in 4-byte units */
    uint8_t flags;         /* Node type flags (LEPTRIS_NODE_ELEMENT, etc.) */
} LeptrisCompactHeader;

/* ============================================================================
 * Overflow Hash Table
 * ============================================================================ */

/**
 * Overflow hash table entry
 *
 * Stores pointer values that don't fit in compact representation.
 */
typedef struct leptris_compact_overflow_entry {
    const void* key;              /* Pointer to compact field */
    void* value;                  /* Actual pointer value */
    struct leptris_document* doc;   /* Document that owns this entry */
    struct leptris_compact_overflow_entry* next;
    /* #682: per-document chain — teardown walks THIS doc's entries
     * instead of scanning every bucket of the global table. */
    struct leptris_compact_overflow_entry* doc_next;
} LeptrisCompactOverflowEntry;

/**
 * Overflow hash table
 *
 * Maps compact field pointers to actual pointer values.
 */
typedef struct leptris_compact_overflow_table {
    LeptrisCompactOverflowEntry** buckets;
    size_t bucket_count;
    size_t entry_count;
    /* Entry slabs (any-size robustness, TODO 195b): mutation-heavy
     * documents create one overflow entry per out-of-range edge —
     * malloc-per-entry dominated append time at scale. Entries are
     * now carved from slab allocations; destroy frees whole slabs. */
    void** slabs;
    size_t slab_count;
    size_t slab_capacity;
    LeptrisCompactOverflowEntry* slab_next;  /* carve cursor */
    size_t slab_remaining;
    /* leptris-ruby#778: entries unlinked by
     * leptris_compact_cleanup_document are recycled here instead of
     * being stranded in the slabs — a workload that registers
     * per-document entries (the interleaved lane's zero-copy name and
     * content views on a platform where the scratch and the arena sit
     * >2GB apart) otherwise consumed one slab per ~256 entries
     * FOREVER, since only the table destroy frees slab storage. */
    LeptrisCompactOverflowEntry* free_list;
} LeptrisCompactOverflowTable;

/* ============================================================================
 * Encoding/Decoding Functions
 * ============================================================================ */

/* TODO 121: int32 compact pointer encode/decode for tree edges.
 *
 * Used by element.h, text.h, comment.h, cdata.h, pi.h for parent/
 * first/last/next-sibling offsets.  On macOS, ASLR can place pool-
 * residential nodes > 2GB apart, overflowing int32_t.  The encode side
 * detects overflow and registers the mapping in the global overflow
 * table keyed on `field_addr` (the address of the int32_t field
 * itself), returning INT32_MIN as a sentinel.  Decode recognises the
 * sentinel and consults the table.
 *
 * The helpers are exposed because the call sites are inlined in
 * headers; they can't reach file-static helpers in compact.c. */
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
int32_t leptris_compact_int32_encode(void* base, void* target,
                                     const int32_t* field_addr);
void*   leptris_compact_int32_decode(void* base, int32_t off,
                                     const int32_t* field_addr);
/* #1320: same encoding, but the overflow-table entry is tagged with
 * the caller's explicit document instead of the thread-local
 * "current document" — for stamps made OUTSIDE a parse context
 * (public node creators), where the TLS slot holds the wrong doc or
 * NULL and a mis-tagged entry would outlive its document. */
struct leptris_document;
int32_t leptris_compact_int32_encode_doc(void* base, void* target,
                                         const int32_t* field_addr,
                                         struct leptris_document* doc);
#ifdef __cplusplus
}
#endif

/* int32 sentinel written when the delta overflows and lands in the
 * overflow table (compact.c keeps the authoritative definition; the
 * value is INT32_MIN). */
#define LEPTRIS_INT32_OVERFLOW_SENTINEL_H ((int32_t)(-2147483647 - 1))

/* int32 sentinel for a non-NULL static "" pointer (#1285 slice 4b).
 * Text content can be set to the empty string from far-away
 * read-only storage (xsl:strip-space field writes); encoding that
 * address would register one overflow-table entry per stripped
 * node. Decoding returns a shared "" instead. Collision-free: the
 * encode fast path below spills exact-INT32_MAX deltas to the
 * overflow table, so no raw offset ever equals this value. */
#define LEPTRIS_COMPACT_INT32_EMPTY ((int32_t)2147483647)

/* Inline fast paths (lane 18): the shared encode/decode live in
 * compact.c, so every tree-edge store or sibling/parent read paid an
 * out-of-line call — two per node in the parse loop and one per edge
 * in every mutation. The in-range case is a plain subtraction/add,
 * inlined here; only NULL, the sentinel, and out-of-range deltas
 * reach the shared functions (which keep the overflow-table and
 * current-document registration semantics). Semantics are identical
 * to the compact.c definitions — the asserts in test_compact guard
 * the pairing. */
static inline int32_t leptris_compact_int32_encode_inline(
    void* base, void* target, const int32_t* field_addr) {
    if (!target) return 0;
    ptrdiff_t d = (char*)target - (char*)base;
    /* INT32_MAX is the EMPTY sentinel — a real delta of exactly
     * that size spills to the overflow table (correct, just not
     * inline). INT32_MIN is the overflowing sentinel, so that exact
     * delta must spill too (raw would decode as a table miss). */
    if (d <= INT32_MIN || d >= INT32_MAX)
        return leptris_compact_int32_encode(base, target, field_addr);
    return (int32_t)d;
}

/* #2255 parse-family: inline fast path for the DOC-TAGGED encode —
 * the parse loop stamps owner_doc_off per carved text/comment/PI
 * node and every stamp paid the out-of-line compact.c call (a plain
 * subtraction + range check). Semantics identical to
 * leptris_compact_int32_encode_doc: the boundary uses `>` (not
 * `>=` — INT32_MAX is legal raw here, unlike the _inline form where
 * it collides with the EMPTY sentinel) and out-of-range deltas fall
 * back to the shared doc-tagged overflow registration. */
static inline int32_t leptris_compact_int32_encode_doc_inline(
    void* base, void* target, const int32_t* field_addr,
    struct leptris_document* doc) {
    if (!target) return 0;
    ptrdiff_t d = (char*)target - (char*)base;
    if (d <= INT32_MIN || d > INT32_MAX)
        return leptris_compact_int32_encode_doc(base, target, field_addr,
                                                doc);
    return (int32_t)d;
}

static inline void* leptris_compact_int32_decode_inline(
    void* base, int32_t off, const int32_t* field_addr) {
    /* #2485: a left-shifted word is zero for exactly the two reserved
     * encodings — 0 (none) and INT32_MIN (the overflow sentinel, whose
     * top bit shifts out) — so one test catches both and the in-range
     * fast path is a single branch instead of two compares. */
    if (((uint32_t)off << 1) == 0) {
        if (off == 0) return NULL;
        return leptris_compact_int32_decode(base, off, field_addr);
    }
    return (char*)base + off;
}

/* TODO 178: 1-byte and 2-byte compact pointer encoders.
 *
 * Same overflow-table mechanism as int32, but tighter encoding for
 * nearby-pointer cases common in tree edges (text/comment/cdata/pi
 * sibling chains, attribute lists). The byte offset between base and
 * target is scaled by `1 << align_log2` before storage, so the
 * representable range with N-byte signed storage becomes:
 *
 *   1-byte, align_log2=3: ±127 * 8  = ±1016 bytes (covers small pages)
 *   2-byte, align_log2=3: ±32767 * 8 = ±262 KB   (covers any doc)
 *
 * NULL is encoded as 0 (the field's natural zero-init state, so
 * calloc'd memory is correctly NULL). INT8_MIN / INT16_MIN are
 * reserved as overflow sentinels: when encode returns one, the
 * (field_addr -> target) mapping has been registered in the global
 * overflow table; decode recognises the sentinel and looks it up.
 *
 * The base pointer is the address of the struct containing the field
 * (e.g., for `text_node->next_sibling_cp`, base is `text_node`).
 * field_addr is `&text_node->next_sibling_cp` — used as the hash key
 * so distinct fields on the same struct don't collide. */
#define LEPTRIS_COMPACT_PTR8_OVERFLOW  INT8_MIN
#define LEPTRIS_COMPACT_PTR16_OVERFLOW INT16_MIN

#ifdef __cplusplus
extern "C" {
#endif
int8_t  leptris_compact_ptr8_encode(const void* base, const void* target,
                                    int align_log2,
                                    const int8_t* field_addr);
void*   leptris_compact_ptr8_decode(const void* base, int8_t off,
                                    int align_log2,
                                    const int8_t* field_addr);

int16_t leptris_compact_ptr16_encode(const void* base, const void* target,
                                     int align_log2,
                                     const int16_t* field_addr);
void*   leptris_compact_ptr16_decode(const void* base, int16_t off,
                                     int align_log2,
                                     const int16_t* field_addr);
#ifdef __cplusplus
}
#endif

/* #2274 set-attr: inline fast paths for the cp16 pair — the int32
 * pair's #2255 lever applied to the attribute list. Every attribute
 * link (leptris_attr_set_next) and every chain step (leptris_attr_next)
 * paid the out-of-line compact.c call for what is a shift and a range
 * check. Semantics are identical to the compact.c definitions: only
 * NULL, the overflow sentinel, misaligned and out-of-range deltas reach
 * the shared functions (which own the overflow-table semantics). */
static inline int16_t leptris_compact_ptr16_encode_inline(
    const void* base, const void* target, int align_log2,
    const int16_t* field_addr) {
    if (!target) return 0;
    ptrdiff_t d = (const char*)target - (const char*)base;
    if (d & (((ptrdiff_t)1 << align_log2) - 1))
        return leptris_compact_ptr16_encode(base, target, align_log2,
                                            field_addr);
    ptrdiff_t scaled = d >> align_log2;
    if (scaled <= INT16_MIN || scaled > INT16_MAX)
        return leptris_compact_ptr16_encode(base, target, align_log2,
                                            field_addr);
    return (int16_t)scaled;
}

static inline void* leptris_compact_ptr16_decode_inline(
    const void* base, int16_t off, int align_log2,
    const int16_t* field_addr) {
    if (off == 0) return NULL;
    if (off == LEPTRIS_COMPACT_PTR16_OVERFLOW)
        return leptris_compact_ptr16_decode(base, off, align_log2,
                                            field_addr);
    return (char*)base + ((ptrdiff_t)off << align_log2);
}

/* ============================================================================
 * Overflow Hash Table Functions
 * ============================================================================ */

/**
 * Create overflow hash table
 *
 * @param bucket_count Number of buckets (must be power of 2)
 * @return New table, or NULL on failure
 */
LeptrisCompactOverflowTable* leptris_compact_overflow_table_create(size_t bucket_count);

/**
 * Destroy overflow hash table
 *
 * @param table Table to destroy
 */
void leptris_compact_overflow_table_destroy(LeptrisCompactOverflowTable* table);

/**
 * Store pointer in overflow table
 *
 * @param table  Overflow table
 * @param key    Pointer to compact field
 * @param value  Actual pointer value
 * @param doc    Document that owns this entry (required)
 * @return 0 on success, -1 on failure
 */
int leptris_compact_overflow_set(LeptrisCompactOverflowTable* table,
                                const void* key,
                                void* value,
                                struct leptris_document* doc);

/**
 * Cleanup all overflow entries for a specific document
 *
 * This removes all overflow table entries that were created for this document,
 * preventing stale pointers when the document's memory is freed.
 *
 * @param doc  Document whose overflow entries should be removed
 */
void leptris_compact_cleanup_document(struct leptris_document* doc);

/**
 * Load pointer from overflow table
 *
 * @param table  Overflow table
 * @param key    Pointer to compact field
 * @return Stored pointer value, or NULL if not found
 */
void* leptris_compact_overflow_get(LeptrisCompactOverflowTable* table,
                                  const void* key);

/**
 * Cleanup thread-local overflow table
 *
 * This function destroys the global thread-local overflow table.
 */
void leptris_compact_cleanup(void);

/**
 * Cleanup all overflow entries for a specific document
 *
 * This removes all overflow table entries that were created for this document,
 * preventing stale pointers when the document's memory is freed.
 * Must be called BEFORE the document's memory pool is destroyed.
 *
 * @param doc  Document whose overflow entries should be removed
 */
void leptris_compact_cleanup_document(struct leptris_document* doc);

/**
 * leptris-ruby#778: internal observability for specs — the process
 * overflow table's slab SLOT capacity (slab_count * 256) and how many
 * of its entries are sitting on the reuse free list. Returns 1 when a
 * table exists, 0 when none does (outputs zeroed). Not part of the
 * public ABI.
 */
int leptris_compact_overflow_stats(size_t* slots, size_t* free_slots);

/**
 * Increment overflow table reference count
 *
 * Call this when creating a new document that might use compact pointers.
 * The overflow table will be destroyed when the reference count reaches 0.
 */
void leptris_compact_table_addref(void);

/**
 * Decrement overflow table reference count
 *
 * Call this when freeing a document. If the reference count reaches 0,
 * the overflow table will be destroyed.
 */
void leptris_compact_table_release(void);

/**
 * Set current document for overflow tracking during encoding
 *
 * @param doc  Document to set as current (NULL to clear)
 */
void leptris_compact_set_current_document(struct leptris_document* doc);

/* ============================================================================
 * Compact Header Functions
 * ============================================================================ */

/**
 * Get memory page from compact header
 *
 * @param header    Compact header
 * @param page_base Base pointer for page offset calculation
 * @return          Pointer to memory page
 */
void* leptris_compact_header_get_page(const LeptrisCompactHeader* header,
                                     void* page_base);

/**
 * Initialize compact header
 *
 * @param header    Compact header to initialize
 * @param page_base Base pointer for offset calculation
 * @param flags     Node type flags
 */
void leptris_compact_header_init(LeptrisCompactHeader* header,
                                void* page_base,
                                uint8_t flags);

#endif /* LEPTRIS_DOM_COMPACT_H */
