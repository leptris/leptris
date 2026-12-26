/* lib/src/memory/arena.h — Contiguous per-document arena (TODO 183)
 * Copyright (c) 2024, Ribose Inc.
 *
 * One single contiguous allocation per document. All node/attr/string
 * storage for the document is bump-allocated inside it.
 *
 * WHY (the constraint that motivated this): the page-based pool
 * allocates 32 KB pages via independent mallocs that can land
 * megabytes apart on macOS ASLR / Linux glibc. Compact-pointer tree
 * edges (cp16, ±256 KB) that span pages silently truncate and corrupt
 * the tree — discovered while attempting TODO 180 Phase C (three
 * failing tests incl. a segfault). With one contiguous arena, every
 * two allocations are within `size` bytes of each other by
 * construction, so edge encodings are bounded by the arena size.
 *
 * THE CONTRACT — fail-fast, no silent fallback:
 *   leptris_arena_alloc returns NULL when the request does not fit in
 *   the remaining space. It never falls back to malloc. This is the
 *   load-bearing property: a returned pointer is guaranteed to lie
 *   within [base, base + size), so callers can encode cross pointers
 *   against `base` with a bound known up front. (pugixml behaves the
 *   same way — parse fails on allocator exhaustion.)
 *
 * Allocations are 8-byte aligned, matching the pool, so compact
 * pointers scaled by 8 (align_log2 = 3) remain valid.
 */
#ifndef LEPTRIS_MEMORY_ARENA_H
#define LEPTRIS_MEMORY_ARENA_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct leptris_arena {
    char* span;    /* The single backing block (header lives at its head) */
    char* base;    /* Bump region start = span + header (NULL when empty) */
    size_t size;   /* Bump-region capacity (span capacity minus header) */
    size_t used;   /* Bump pointer — bytes handed out so far */
    size_t failed; /* 1 once any request has been refused (sticky) */
    int direct;    /* 1 when the span is an anonymous mmap owned by the
                    * arena — destroy must munmap, not park or free */
    struct leptris_arena* next; /* pool growth-chain link (pool-owned) */
} LeptrisArena;

/* Create an arena of `size` bytes (one malloc). Returns NULL on
 * malloc failure or nonsensical size. The returned base pointer is
 * at least 8-byte aligned (malloc guarantees max_align_t). */
LeptrisArena* leptris_arena_create(size_t size);

/* Bump-reset for reuse (issue #563): returns every byte to the pool
 * of available space without freeing the allocation. Safe only when
 * nothing outside the arena still points into it — the caller owns
 * that lifetime (iterparse's subtree documents die as a unit). */
void leptris_arena_reset(LeptrisArena* arena);

/* Destroy the arena and the single backing allocation. NULL-safe.
 * All pointers handed out by the arena become invalid. */
void leptris_arena_destroy(LeptrisArena* arena);

/* Release retained arena blocks (leptris_thread_cleanup drain). */
void leptris_arena_retain_drain(void);

/* leptris-ruby#778: release the calling thread's parked DIRECT spans
 * (mmap'd pages — munmap, never free). Called by
 * leptris_arena_retain_drain; internal observability for specs, not
 * part of the public ABI. */
void leptris_arena_direct_park_drain(void);

/* #1947 lever 2: spans above the retain budget never park, so they
 * bypass the libc allocator — anonymous mmap on acquire, munmap on
 * destroy — and a dropped document's pages return to the OS
 * deterministically instead of lingering in allocator magazines.
 * Internal observability for specs; not part of the public ABI. */
int leptris_arena_has_direct_spans(void);
void leptris_arena_span_stats(size_t* direct_taken, size_t* direct_released);

/* Bump-allocate `size` bytes, 8-byte aligned. NOT zeroed.
 * Returns NULL when the request does not fit in remaining space —
 * no fallback allocation, ever (see the contract above). */
void* leptris_arena_alloc(LeptrisArena* arena, size_t size);

/* Like leptris_arena_alloc, but zeroes the returned block. */
void* leptris_arena_alloc_zeroed(LeptrisArena* arena, size_t size);

/* Allocate a node struct plus an associated content buffer in one
 * bump, contiguous (cache-friendly — same property the pool provides
 * via leptris_pool_alloc_node_with_content). Fails if the combined
 * size does not fit. */
void* leptris_arena_alloc_node_with_content(LeptrisArena* arena,
                                            size_t struct_size,
                                            size_t content_size,
                                            char** content_out);

/* Retained-buffer helpers: the same free-list the arena uses, for
 * other large per-document allocations (the parser's input copy).
 * Identical semantics to malloc/free — the memory is not zeroed;
 * freed buffers may be parked and handed back by a later call. */
char* leptris_arena_buffer_alloc(size_t size);
void leptris_arena_buffer_release(void* p, size_t size);

/* Capacity not yet handed out. */
size_t leptris_arena_remaining(const LeptrisArena* arena);

/* The base pointer for compact-pointer encoding. All allocations lie
 * within [base, base + size). */
void* leptris_arena_base(const LeptrisArena* arena);

#ifdef __cplusplus
}
#endif

#endif /* LEPTRIS_MEMORY_ARENA_H */
