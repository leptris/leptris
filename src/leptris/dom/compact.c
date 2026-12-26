/* lib/src/dom/compact.c - Compressed Pointer Implementation
 * Copyright (c) 2024, Ribose Inc.
 *
 * Implementation of int32 compact pointer encoding/decoding with
 * overflow table fallback. The 8-bit and 16-bit compact pointer
 * types (LeptrisCompactPtr8/16) have been removed — they were never
 * used outside this file. Only int32 offsets (used by element.h,
 * text.h, etc. for tree edges) remain.
 */

#include "compact.h"
#include "../leptris_internal.h"   /* struct leptris_document (overflow_entries) */
#include "mut_recycle.h"
#include "../common/port.h"
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <stdio.h>
#include <stdint.h>

/* ============================================================================
 * Hash Function for Overflow Table
 * ============================================================================ */

static inline size_t hash_pointer(const void* key, size_t bucket_count) {
    /* Multiply-shift pointer hash: 2 ops vs the old byte-wise FNV
     * (8 multiplies). Aligned pointers are well-distributed under
     * Fibonacci hashing; bucket_count is a power of two. */
    uintptr_t k = (uintptr_t)key;
    return (size_t)((k * 0x9E3779B97F4A7C15ULL) >> 32) & (bucket_count - 1);
}

/* ============================================================================
 * Overflow Hash Table Implementation
 * ============================================================================ */

LeptrisCompactOverflowTable* leptris_compact_overflow_table_create(size_t bucket_count) {
    if (bucket_count & (bucket_count - 1)) {
        bucket_count--;
        bucket_count |= bucket_count >> 1;
        bucket_count |= bucket_count >> 2;
        bucket_count |= bucket_count >> 4;
        bucket_count |= bucket_count >> 8;
        bucket_count |= bucket_count >> 16;
        bucket_count++;
    }

    LeptrisCompactOverflowTable* table = (LeptrisCompactOverflowTable*)malloc(sizeof(LeptrisCompactOverflowTable));
    if (!table) return NULL;

    table->buckets = (LeptrisCompactOverflowEntry**)calloc(bucket_count, sizeof(LeptrisCompactOverflowEntry*));
    if (!table->buckets) {
        free(table);
        return NULL;
    }

    table->bucket_count = bucket_count;
    table->entry_count = 0;
    table->slabs = NULL;
    table->slab_count = 0;
    table->slab_capacity = 0;
    table->slab_next = NULL;
    table->slab_remaining = 0;
    table->free_list = NULL;

    return table;
}

#define OVERFLOW_SLAB_ENTRIES 256

/* Carve an entry from the current slab, starting a new slab when
 * exhausted. ~1 malloc per 256 entries instead of one per entry.
 * Entries that leptris_compact_cleanup_document unlinked come back
 * from the free list first — the slab storage is never returned
 * until the table is destroyed, so a workload that registers and
 * unlinks per-document entries MUST reuse them (leptris-ruby#778). */
static LeptrisCompactOverflowEntry* overflow_entry_alloc(
    LeptrisCompactOverflowTable* table) {
    if (table->free_list) {
        LeptrisCompactOverflowEntry* reused = table->free_list;
        table->free_list = reused->next;
        return reused;
    }
    if (table->slab_remaining == 0) {
        if (table->slab_count == table->slab_capacity) {
            size_t new_cap = table->slab_capacity ? table->slab_capacity * 2 : 4;
            void** grown = (void**)realloc(table->slabs, new_cap * sizeof(void*));
            if (!grown) return NULL;
            table->slabs = grown;
            table->slab_capacity = new_cap;
        }
        char* slab = (char*)malloc(OVERFLOW_SLAB_ENTRIES *
                                   sizeof(LeptrisCompactOverflowEntry));
        if (!slab) return NULL;
        table->slabs[table->slab_count++] = slab;
        table->slab_next = (LeptrisCompactOverflowEntry*)slab;
        table->slab_remaining = OVERFLOW_SLAB_ENTRIES;
    }
    table->slab_remaining--;
    return table->slab_next++;
}

void leptris_compact_overflow_table_destroy(LeptrisCompactOverflowTable* table) {
    if (!table) return;

    /* Entries live in slabs — freeing the slabs frees them all. */
    for (size_t i = 0; i < table->slab_count; i++) {
        free(table->slabs[i]);
    }
    free(table->slabs);

    free(table->buckets);
    free(table);
}

/* Double the bucket array and rehash every entry. Mutation-created
 * trees store a parent-edge entry per node here (their elements sit
 * in different malloc regions than the parse arena, beyond the int32
 * compact field); with the fixed 256-bucket table those chains grew
 * linearly with tree size and every set/get walked them — the
 * measured rising append cost. Load-factor 1.0 growth keeps chains
 * O(1). Rehash iterates the OLD bucket chains (the authoritative
 * structure); slab storage is untouched. */
static int overflow_table_grow(LeptrisCompactOverflowTable* table) {
    size_t new_count = table->bucket_count * 2;
    LeptrisCompactOverflowEntry** nb = (LeptrisCompactOverflowEntry**)
        calloc(new_count, sizeof(LeptrisCompactOverflowEntry*));
    if (!nb) return -1;   /* stay at current size: correct, slower */
    for (size_t i = 0; i < table->bucket_count; i++) {
        LeptrisCompactOverflowEntry* e = table->buckets[i];
        while (e) {
            LeptrisCompactOverflowEntry* next = e->next;
            size_t idx = hash_pointer(e->key, new_count);
            e->next = nb[idx];
            nb[idx] = e;
            e = next;
        }
    }
    free(table->buckets);
    table->buckets = nb;
    table->bucket_count = new_count;
    return 0;
}

int leptris_compact_overflow_set(LeptrisCompactOverflowTable* table,
                                const void* key,
                                void* value,
                                struct leptris_document* doc) {
    if (!table || !key) return -1;

    size_t index = hash_pointer(key, table->bucket_count);

    LeptrisCompactOverflowEntry* entry = table->buckets[index];
    while (entry) {
        if (entry->key == key) {
            entry->value = value;
            entry->doc = doc;
            return 0;
        }
        entry = entry->next;
    }

    entry = overflow_entry_alloc(table);
    if (!entry) return -1;

    entry->key = key;
    entry->value = value;
    entry->doc = doc;
    entry->next = table->buckets[index];
    table->buckets[index] = entry;
    table->entry_count++;

    /* #682: parallel per-document chain — teardown walks exactly
     * this doc's entries instead of scanning the whole table. */
    if (doc) {
        entry->doc_next =
            (struct leptris_compact_overflow_entry*)doc->overflow_entries;
        doc->overflow_entries = entry;
    } else {
        /* A recycled entry must not drag its previous chain link. */
        entry->doc_next = NULL;
    }

    if (table->entry_count >= table->bucket_count) {
        overflow_table_grow(table);
    }

    return 0;
}

void* leptris_compact_overflow_get(LeptrisCompactOverflowTable* table,
                                  const void* key) {
    if (!table || !key) return NULL;

    size_t index = hash_pointer(key, table->bucket_count);
    LeptrisCompactOverflowEntry* entry = table->buckets[index];

    while (entry) {
        if (entry->key == key) {
            return entry->value;
        }
        entry = entry->next;
    }

    return NULL;
}

/* ============================================================================
 * Process-wide Overflow Table
 *
 * The table maps a compact field's address to the pointer its
 * sentinel value stands for. It used to be thread-local — but a
 * document is not thread-bound, for the same reason the root-doc map
 * is process-global (#321): binding finalizers free documents on
 * arbitrary threads, and Ruby Ractors / worker pools parse on one
 * thread and serialize on another. A sentinel written on the creating
 * thread was looked up in the reading thread's empty table, the
 * decode returned NULL, and the serializer dereferenced it
 * (leptris#2422). One table guarded by one mutex serves every
 * thread.
 * ============================================================================ */

static LeptrisCompactOverflowTable* g_overflow_table = NULL;
static leptris_mutex_t g_overflow_lock = LEPTRIS_MUTEX_INIT;

/* Lane-18 round 12: sentinel-path lookup, deliberately NOINLINE —
 * the cold branch cannot be speculated, so the hot inline decode
 * (a compare and a subtract) pays nothing for the lock below. */
static LEPTRIS_NOINLINE void* overflow_lookup(const void* field_addr, size_t size) {
    void* rv = NULL;
    (void)size;
    LEPTRIS_MUTEX_LOCK(&g_overflow_lock);
    if (g_overflow_table)
        rv = leptris_compact_overflow_get(g_overflow_table, field_addr);
    LEPTRIS_MUTEX_UNLOCK(&g_overflow_lock);
    return rv;
}

/* Register a spilled pointer under its field address (locked).
 * 0 = stored, -1 = the table could not allocate. */
static LEPTRIS_NOINLINE int overflow_register(const void* field_addr,
                                              void* target,
                                              struct leptris_document* doc) {
    int rc = -1;
    LEPTRIS_MUTEX_LOCK(&g_overflow_lock);
    if (!g_overflow_table)
        g_overflow_table = leptris_compact_overflow_table_create(256);
    if (g_overflow_table)
        rc = leptris_compact_overflow_set(g_overflow_table, field_addr,
                                          target, doc);
    LEPTRIS_MUTEX_UNLOCK(&g_overflow_lock);
    return rc;
}

void leptris_compact_cleanup(void) {
    LEPTRIS_MUTEX_LOCK(&g_overflow_lock);
    if (g_overflow_table) {
        leptris_compact_overflow_table_destroy(g_overflow_table);
        g_overflow_table = NULL;
    }
    LEPTRIS_MUTEX_UNLOCK(&g_overflow_lock);
    /* Drop this thread's parked mutation blocks too (mut_recycle);
     * leptris_explicit_cleanup is the LSan-clean escape hatch. */
    leptris_mut_recycle_drain();
}

void leptris_compact_cleanup_document(struct leptris_document* doc) {
    if (!doc) return;
    /* #2459: a document that registered no overflow edge (every
     * direct_parse document) pays no lock on free. The chain field is
     * this document's own — the binding never touches a freed document,
     * so no other thread mutates it concurrently (the root-doc map's
     * rule); the table pointer stays under the lock. */
    if (!doc->overflow_entries) return;

    LEPTRIS_MUTEX_LOCK(&g_overflow_lock);
    if (!g_overflow_table) {
        LEPTRIS_MUTEX_UNLOCK(&g_overflow_lock);
        return;
    }

    /* #682: walk THIS document's entry chain (linked at set time)
     * instead of scanning every bucket of the global table — the
     * old full-table sweep ran on every document free and dominated
     * apply-heavy XSLT profiles (result docs register thousands of
     * cross-block edge entries; the sampler pinned 35% of the
     * dispatch bench in this loop). */
    LeptrisCompactOverflowEntry* e =
        (LeptrisCompactOverflowEntry*)doc->overflow_entries;
    doc->overflow_entries = NULL;

    size_t removed_count = 0;
    while (e) {
        LeptrisCompactOverflowEntry* next = e->doc_next;
        if (e->doc == doc) {
            /* Stale chain links (entry re-registered under another
             * doc) are skipped — the ->doc check keeps them alive
             * for their true owner. */
            size_t index = hash_pointer(e->key,
                                        g_overflow_table->bucket_count);
            LeptrisCompactOverflowEntry** entry_ptr =
                &g_overflow_table->buckets[index];
            while (*entry_ptr) {
                if (*entry_ptr == e) {
                    /* Unlink only — entries live in SLABS owned by
                     * the table; free()ing them corrupted the heap
                     * (#450 sibling-edge follow-up). The slot goes on
                     * the table's free list so the next registration
                     * reuses it (leptris-ruby#778: without this the
                     * slabs only ever grew). */
                    *entry_ptr = e->next;
                    e->next = g_overflow_table->free_list;
                    g_overflow_table->free_list = e;
                    removed_count++;
                    break;
                }
                entry_ptr = &(*entry_ptr)->next;
            }
        }
        e = next;
    }

    g_overflow_table->entry_count -= removed_count;

    if (g_overflow_table->entry_count == 0) {
        leptris_compact_overflow_table_destroy(g_overflow_table);
        g_overflow_table = NULL;
    }
    LEPTRIS_MUTEX_UNLOCK(&g_overflow_lock);
}

int leptris_compact_overflow_stats(size_t* slots, size_t* free_slots) {
    int have = 0;
    LEPTRIS_MUTEX_LOCK(&g_overflow_lock);
    if (g_overflow_table) {
        if (slots)
            *slots = g_overflow_table->slab_count *
                     (size_t)OVERFLOW_SLAB_ENTRIES;
        if (free_slots) {
            size_t n = 0;
            for (LeptrisCompactOverflowEntry* e = g_overflow_table->free_list;
                 e; e = e->next)
                n++;
            *free_slots = n;
        }
        have = 1;
    } else {
        if (slots) *slots = 0;
        if (free_slots) *free_slots = 0;
    }
    LEPTRIS_MUTEX_UNLOCK(&g_overflow_lock);
    return have;
}

static LEPTRIS_THREAD_LOCAL struct leptris_document* g_current_document = NULL;

void leptris_compact_set_current_document(struct leptris_document* doc) {
    g_current_document = doc;
}

static struct leptris_document* get_current_document(void) {
    return g_current_document;
}

/* ============================================================================
 * int32 Compact Pointer with Overflow Fallback (TODO 121)
 *
 * Tree edges (parent, first/last/next sibling) stored as int32_t byte
 * offsets relative to the node's own address. On overflow (>2GB), the
 * (field address -> target) mapping is registered in the overflow table
 * and INT32_MIN is stored as a sentinel. NULL stays 0.
 * ============================================================================ */

#define LEPTRIS_INT32_OVERFLOW_SENTINEL INT32_MIN

/* Round-12 pattern, ENCODE side (#2132): the overflow branch stays
 * out of line so the hot encode path (a compare and a subtract) pays
 * nothing for the registration below. */
static LEPTRIS_NOINLINE int32_t int32_encode_overflow(
    const int32_t* field_addr, void* target) {
    if (overflow_register(field_addr, target, get_current_document()) == 0) {
        return LEPTRIS_INT32_OVERFLOW_SENTINEL;
    }
    return 0;
}

static LEPTRIS_NOINLINE int8_t ptr8_encode_overflow(
    const int8_t* field_addr, const void* target) {
    if (overflow_register(field_addr, (void*)target,
                          get_current_document()) == 0) {
        return LEPTRIS_COMPACT_PTR8_OVERFLOW;
    }
    return 0;
}

static LEPTRIS_NOINLINE int16_t ptr16_encode_overflow(
    const int16_t* field_addr, const void* target) {
    if (overflow_register(field_addr, (void*)target,
                          get_current_document()) == 0) {
        return LEPTRIS_COMPACT_PTR16_OVERFLOW;
    }
    return 0;
}

static LEPTRIS_NOINLINE int32_t int32_encode_doc_overflow(
    const int32_t* field_addr, void* target,
    struct leptris_document* doc) {
    if (overflow_register(field_addr, target, doc) == 0) {
        return LEPTRIS_INT32_OVERFLOW_SENTINEL;
    }
    return 0;
}

int32_t leptris_compact_int32_encode(void* base, void* target,
                                     const int32_t* field_addr) {
    if (!target) return 0;
    ptrdiff_t d = (char*)target - (char*)base;
    /* INT32_MAX is the EMPTY sentinel (compact.h) — spill exact
     * deltas there too so raw offsets never collide with it. The
     * low bound is inclusive: the raw delta INT32_MIN is the
     * overflow sentinel itself and must go through the table. */
    if (d <= INT32_MIN || d >= INT32_MAX) {
        return int32_encode_overflow(field_addr, target);
    }
    return (int32_t)d;
}

int32_t leptris_compact_int32_encode_doc(void* base, void* target,
                                         const int32_t* field_addr,
                                         struct leptris_document* doc) {
    if (!target) return 0;
    ptrdiff_t d = (char*)target - (char*)base;
    if (d <= INT32_MIN || d > INT32_MAX) {
        return int32_encode_doc_overflow(field_addr, target, doc);
    }
    return (int32_t)d;
}

void* leptris_compact_int32_decode(void* base, int32_t off,
                                   const int32_t* field_addr) {
    if (off == 0) return NULL;
    if (off == LEPTRIS_INT32_OVERFLOW_SENTINEL)
        return overflow_lookup(field_addr, sizeof(int32_t));
    return (char*)base + off;
}

/* ============================================================================
 * 1-byte and 2-byte Compact Pointers (TODO 178)
 *
 * Same overflow mechanism as int32, but tighter storage for nearby
 * tree edges (sibling chains, attribute lists). Offsets are scaled by
 * `1 << align_log2` before encoding, expanding the representable
 * range at the cost of an alignment requirement on base and target.
 * ============================================================================ */

int8_t leptris_compact_ptr8_encode(const void* base, const void* target,
                                   int align_log2,
                                   const int8_t* field_addr) {
    if (!target) return 0;
    ptrdiff_t d = (const char*)target - (const char*)base;
    ptrdiff_t align_mask = ((ptrdiff_t)1 << align_log2) - 1;
    if (d & align_mask) {
        /* Misaligned — can't represent, fall through to overflow. */
        return ptr8_encode_overflow(field_addr, target);
    }
    ptrdiff_t scaled = d >> align_log2;
    if (scaled <= INT8_MIN || scaled > INT8_MAX) {
        return ptr8_encode_overflow(field_addr, target);
    }
    return (int8_t)scaled;
}

void* leptris_compact_ptr8_decode(const void* base, int8_t off,
                                  int align_log2,
                                  const int8_t* field_addr) {
    if (off == 0) return NULL;
    if (off == LEPTRIS_COMPACT_PTR8_OVERFLOW)
        return overflow_lookup(field_addr, sizeof(int8_t));
    return (char*)base + ((ptrdiff_t)off << align_log2);
}

int16_t leptris_compact_ptr16_encode(const void* base, const void* target,
                                     int align_log2,
                                     const int16_t* field_addr) {
    if (!target) return 0;
    ptrdiff_t d = (const char*)target - (const char*)base;
    ptrdiff_t align_mask = ((ptrdiff_t)1 << align_log2) - 1;
    if (d & align_mask) {
        return ptr16_encode_overflow(field_addr, target);
    }
    ptrdiff_t scaled = d >> align_log2;
    if (scaled <= INT16_MIN || scaled > INT16_MAX) {
        return ptr16_encode_overflow(field_addr, target);
    }
    return (int16_t)scaled;
}

void* leptris_compact_ptr16_decode(const void* base, int16_t off,
                                   int align_log2,
                                   const int16_t* field_addr) {
    if (off == 0) return NULL;
    if (off == LEPTRIS_COMPACT_PTR16_OVERFLOW)
        return overflow_lookup(field_addr, sizeof(int16_t));
    return (char*)base + ((ptrdiff_t)off << align_log2);
}

/* ============================================================================
 * Compact Header Implementation
 * ============================================================================ */

void leptris_compact_header_init(LeptrisCompactHeader* header,
                                void* page_base,
                                uint8_t flags) {
    ptrdiff_t offset = (char*)header - (char*)page_base;
    assert(offset % LEPTRIS_COMPACT_ALIGNMENT == 0);
    assert(offset < (256 * LEPTRIS_COMPACT_ALIGNMENT));
    header->page_offset = (uint8_t)(offset >> LEPTRIS_COMPACT_ALIGNMENT_LOG2);
    header->flags = flags;
}

void* leptris_compact_header_get_page(const LeptrisCompactHeader* header,
                                     void* page_base) {
    ptrdiff_t offset = header->page_offset << LEPTRIS_COMPACT_ALIGNMENT_LOG2;
    return (char*)header - offset;
}
