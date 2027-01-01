/* xpath_ast_cache.c — process-wide cache of parsed XPath expressions.
 *
 * Per TODO 113 perf audit: parsing the expression accounts for a
 * large fraction of leptris_xpath_eval time. For workloads that
 * evaluate the same expression repeatedly (very common), caching the
 * parsed AST eliminates the parse cost on every call after the first.
 *
 * TODO 120 Phase F: the cache also holds the compiled bytecode
 * alongside the AST. The bytecode is compiled lazily on first VM eval
 * and reused thereafter, so repeated evals skip both the parse and the
 * compile phase.
 *
 * #2476: this used to be a FIXED 16-slot open-addressed table. A
 * working set with more than 16 distinct expressions (any process that
 * builds queries dynamically — the CLI, bindings' ad-hoc xpath with a
 * computed expression, application code) thrashed it: every eval
 * missed, re-parsed and re-compiled, and each insert clobbered an
 * unrelated slot. Per leptris_xpath_eval that measured 0.13 us with an
 * 8-expression working set against 1.22 us with 40 (9.4x).
 *
 * It is now a chained hash table whose bucket count grows with the
 * live entry count, capped at XPATH_AST_CACHE_MAX_ENTRIES with
 * least-recently-used eviction. Eviction is explicit: the LRU entry
 * leaves the live table, and only parks in the graveyard while a
 * borrower still pins it — no unrelated probe chain is disturbed and
 * no tombstone is needed. Every entry owns its AST and bytecode, so a
 * hit runs the VM instead of the interpreter (the #2474 handle
 * contract, applied to the string path).
 *
 * Guarded by a process-global mutex (TODO.concurrency/08).
 *
 * Tradeoff: entries live until evicted (LRU) or process exit.
 * Acceptable for a bounded cache of small (~100 byte) ASTs and ~1 KB
 * bytecodes. */

#include "xpath_internal.h"
#include "../common/port.h"  /* LEPTRIS_MUTEX */
#include "parser.h"  /* ast_node_free */
#include "bytecode.h"  /* leptris_xpath_bytecode_free */
#include "../leptris_internal.h"
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

/* The LRU cap. 1024 distinct expressions cover a stylesheet, a
 * bindings session and the CLI's dynamic queries with two orders of
 * magnitude of headroom over the old 16 slots, at ~1 MB worst case. */
#define XPATH_AST_CACHE_MAX_ENTRIES 1024u
#define XPATH_AST_CACHE_INITIAL_BUCKETS 64u

typedef struct xpath_ast_cache_entry {
    unsigned hash;        /* FNV-1a hash of the expression; never 0 */
    char* expr_copy;      /* Owned string copy (for re-lookup verification) */
    size_t expr_len;
    XPathASTNode* ast;    /* Owned AST */
    LeptrisXPathBytecode* bc;  /* Owned bytecode (lazy; NULL until first VM eval) */
    int pins;             /* In-flight borrows (TODO.concurrency/08) */
    int evicted;          /* 1 = parked in the graveyard, waiting for pins */
    struct xpath_ast_cache_entry* expr_next;  /* live hash bucket chain */
    struct xpath_ast_cache_entry* ptr_next;   /* AST-pointer bucket chain */
    struct xpath_ast_cache_entry* lru_prev;   /* more recently used */
    struct xpath_ast_cache_entry* lru_next;   /* less recently used */
    struct xpath_ast_cache_entry* gray_next;
} xpath_ast_cache_entry;

/* Bucket counts are powers of two; both arrays are allocated together
 * on first use and grow with the live entry count. The expression
 * table is keyed by the expression hash, the pointer table by the AST
 * address (xpath_ast_cache_release only receives the AST). */
static xpath_ast_cache_entry** g_buckets;
static xpath_ast_cache_entry** g_ptr_buckets;
static size_t g_bucket_count;

static size_t g_entry_count;      /* live entries (graveyard excluded) */
static xpath_ast_cache_entry* g_lru_mru;
static xpath_ast_cache_entry* g_lru_lru;

/* TODO.concurrency/08: an evicted entry with pins > 0 moves here
 * until its last borrower releases. AST/bytecode pointers escape
 * the mutex for the duration of one evaluate — eviction may not
 * free them underneath a running thread. */
static xpath_ast_cache_entry* g_graveyard;  /* guarded by g_cache_mutex */

/* TODO.concurrency/08: the process-wide cache is mutex-guarded, not
 * thread-local — a per-thread cache would leak its ASTs on thread
 * exit (no portable TLS destructors in C99), and bindings evaluate
 * from pooled threads. Uncontended lock/unlock is ~20 ns; the
 * parse-once reuse win is preserved across threads.
 *
 * leptris-ruby#757: there is NO per-thread owner fast path. An XSLT
 * transform used to claim the cache for its thread and skip this
 * mutex (xpath_ast_cache_owner_begin, #682 Phase 2); that is only
 * sound with ONE transform thread. Parallel Ractor workers (metanorma:
 * XSLT + relaton document order) all ran owner-mode and raced on
 * the slots and the graveyard — the crash surfaced in
 * leptris_xpath_compiled_eval. Every access locks. */
static leptris_mutex_t g_cache_mutex = LEPTRIS_MUTEX_INIT;

/* #2604: per-thread last-expression slot. A warm expression hit used to
 * take the process mutex, FNV-hash the expression, probe the bucket and
 * memcmp it on every eval (xpath_ast_cache_get + lock/unlock measured
 * ~7.5% of the serialbench-c small xpath row). The slot memoizes the
 * entry for the most recently fetched expression and owns its own pin
 * on that entry (so eviction parks it in the graveyard instead of
 * freeing it while this thread still points at it). Caller pins are
 * counted atomically: a fast hit pins without the lock, and a release
 * whose pin reaches zero only takes the lock when the entry may have
 * been parked by an eviction. The slot itself is drained by
 * leptris_thread_cleanup (xpath_ast_cache_tls_drain). */
#define XCACHE_TLS_EXPR_MAX 191
#define XCACHE_TLS_SLOTS 4
typedef struct {
    xpath_ast_cache_entry* e;   /* slot owns one pin on this entry */
    size_t len;
    char expr[XCACHE_TLS_EXPR_MAX + 1];
} XcacheTlsSlot;
/* One slot thrashed when a caller round-robins a few expressions (the
 * serialbench xpath row evaluates 3 queries per fresh document), so
 * the memo is a small direct-mapped set with round-robin eviction. */
static LEPTRIS_THREAD_LOCAL XcacheTlsSlot g_tls_slot[XCACHE_TLS_SLOTS];
static LEPTRIS_THREAD_LOCAL unsigned g_tls_next;

#if defined(_MSC_VER)
#include <intrin.h>
static int xcache_pin_inc(int* p) {
    return (int)_InterlockedIncrement((volatile long*)p);
}
static int xcache_pin_dec(int* p) {
    return (int)_InterlockedDecrement((volatile long*)p);
}
static int xcache_pin_load(const int* p) {
    return (int)_InterlockedCompareExchange((volatile long*)p, 0, 0);
}
#else
static int xcache_pin_inc(int* p) {
    return __atomic_add_fetch(p, 1, __ATOMIC_ACQ_REL);
}
static int xcache_pin_dec(int* p) {
    return __atomic_sub_fetch(p, 1, __ATOMIC_ACQ_REL);
}
static int xcache_pin_load(const int* p) {
    return __atomic_load_n(p, __ATOMIC_ACQUIRE);
}
#endif

/* The evicted flag is written under the cache mutex by the LRU
 * eviction and read lock-free by the TLS fast path — an evicted entry
 * must not keep answering as a cache hit (a caller that borrows a pin
 * and then overflows the cache expects the evicted expression to
 * miss). */
static int xcache_evicted_load(const int* p) {
#if defined(_MSC_VER)
    return (int)_InterlockedCompareExchange((volatile long*)p, 0, 0);
#else
    return __atomic_load_n(p, __ATOMIC_ACQUIRE);
#endif
}
static void xcache_evicted_store(int* p, int v) {
#if defined(_MSC_VER)
    _InterlockedExchange((volatile long*)p, (long)v);
#else
    __atomic_store_n(p, v, __ATOMIC_RELEASE);
#endif
}

/* Bytecode pointer: written once under the cache mutex by
 * cache_store_bc_locked, read lock-free by the TLS fast path — atomic
 * acquire/release keeps the fast-path read race-free. */
static LeptrisXPathBytecode* xcache_bc_load(
        LeptrisXPathBytecode* const* p) {
#if defined(_MSC_VER)
    return (LeptrisXPathBytecode*)_InterlockedCompareExchangePointer(
        (void* volatile*)p, NULL, NULL);
#else
    return __atomic_load_n(p, __ATOMIC_ACQUIRE);
#endif
}
static void xcache_bc_store(LeptrisXPathBytecode** p,
                            LeptrisXPathBytecode* bc) {
#if defined(_MSC_VER)
    _InterlockedExchangePointer((void* volatile*)p, (void*)bc);
#else
    __atomic_store_n(p, bc, __ATOMIC_RELEASE);
#endif
}

/* hardening C1 finding 6: the FN-carrier adoption registry. A closure
 * body adopted by xpath_ast_cache_adopt is flagged `adopted` (its
 * subtree skips ast_node_free) and listed here for the PROCESS
 * lifetime — the carrier embedding its address may be invoked at
 * any point later, so the body cannot be reclaimed. Bounded by the
 * distinct closure bodies the process synthesizes. */
typedef struct adopted_body {
    struct adopted_body* next;
    XPathASTNode* body;
} adopted_body;
static adopted_body* g_adopted;

/* FNV-1a 32-bit hash. */
static unsigned xpath_hash(const char* s, size_t len) {
    unsigned h = 2166136261u;
    for (size_t i = 0; i < len; i++) {
        h ^= (unsigned char)s[i];
        h *= 16777619u;
    }
    /* Avoid the sentinel value of 0 (= empty slot). */
    return h == 0 ? 1 : h;
}

/* Pointer-keyed bucket index for the AST-owning entry. Nodes are
 * pool-allocated with pointer alignment, so the low bits carry no
 * entropy — fold the whole address before masking. */
static size_t ast_ptr_index(const XPathASTNode* ast, size_t bucket_count) {
    uintptr_t v = (uintptr_t)ast;
    v ^= v >> 16;
    v *= (uintptr_t)2654435761u;
    v ^= v >> 16;
    return (size_t)v & (bucket_count - 1);
}

static int cache_ensure_tables_locked(void) {
    if (g_buckets) return 1;
    xpath_ast_cache_entry** expr_buckets =
        (xpath_ast_cache_entry**)calloc(XPATH_AST_CACHE_INITIAL_BUCKETS,
                                        sizeof(*expr_buckets));
    xpath_ast_cache_entry** ptr_buckets =
        (xpath_ast_cache_entry**)calloc(XPATH_AST_CACHE_INITIAL_BUCKETS,
                                        sizeof(*ptr_buckets));
    if (!expr_buckets || !ptr_buckets) {
        free(expr_buckets);
        free(ptr_buckets);
        return 0;
    }
    g_buckets = expr_buckets;
    g_ptr_buckets = ptr_buckets;
    g_bucket_count = XPATH_AST_CACHE_INITIAL_BUCKETS;
    return 1;
}

/* Keep the load factor at or below 0.75. Both tables are rehashed;
 * graveyard entries are only in the pointer table, so only that chain
 * moves for them. A failed allocation simply keeps the old (denser)
 * buckets — chains stay correct, only lookups slow down. */
static void cache_maybe_grow_locked(void) {
    if ((g_entry_count + 1) * 4 <= g_bucket_count * 3) return;
    size_t new_count = g_bucket_count * 2;
    xpath_ast_cache_entry** expr_buckets =
        (xpath_ast_cache_entry**)calloc(new_count, sizeof(*expr_buckets));
    xpath_ast_cache_entry** ptr_buckets =
        (xpath_ast_cache_entry**)calloc(new_count, sizeof(*ptr_buckets));
    if (!expr_buckets || !ptr_buckets) {
        free(expr_buckets);
        free(ptr_buckets);
        return;
    }
    for (xpath_ast_cache_entry* e = g_lru_mru; e; e = e->lru_next) {
        size_t b = (size_t)e->hash & (new_count - 1);
        e->expr_next = expr_buckets[b];
        expr_buckets[b] = e;
        size_t p = ast_ptr_index(e->ast, new_count);
        e->ptr_next = ptr_buckets[p];
        ptr_buckets[p] = e;
    }
    for (xpath_ast_cache_entry* e = g_graveyard; e; e = e->gray_next) {
        size_t p = ast_ptr_index(e->ast, new_count);
        e->ptr_next = ptr_buckets[p];
        ptr_buckets[p] = e;
    }
    free(g_buckets);
    free(g_ptr_buckets);
    g_buckets = expr_buckets;
    g_ptr_buckets = ptr_buckets;
    g_bucket_count = new_count;
}

static xpath_ast_cache_entry* cache_find_locked(const char* expr,
                                                 size_t expr_len,
                                                 unsigned h) {
    if (!g_buckets) return NULL;
    size_t b = (size_t)h & (g_bucket_count - 1);
    for (xpath_ast_cache_entry* e = g_buckets[b]; e; e = e->expr_next) {
        if (e->hash == h &&
            e->expr_len == expr_len &&
            memcmp(e->expr_copy, expr, expr_len) == 0) {
            return e;
        }
    }
    return NULL;
}

static void lru_unlink_locked(xpath_ast_cache_entry* e) {
    if (e->lru_prev) e->lru_prev->lru_next = e->lru_next;
    else if (g_lru_mru == e) g_lru_mru = e->lru_next;
    if (e->lru_next) e->lru_next->lru_prev = e->lru_prev;
    else if (g_lru_lru == e) g_lru_lru = e->lru_prev;
    e->lru_prev = NULL;
    e->lru_next = NULL;
}

static void lru_push_mru_locked(xpath_ast_cache_entry* e) {
    e->lru_prev = NULL;
    e->lru_next = g_lru_mru;
    if (g_lru_mru) g_lru_mru->lru_prev = e;
    else g_lru_lru = e;
    g_lru_mru = e;
}

static void lru_touch_locked(xpath_ast_cache_entry* e) {
    if (g_lru_mru == e) return;
    lru_unlink_locked(e);
    lru_push_mru_locked(e);
}

static void ptr_link_locked(xpath_ast_cache_entry* e) {
    size_t p = ast_ptr_index(e->ast, g_bucket_count);
    e->ptr_next = g_ptr_buckets[p];
    g_ptr_buckets[p] = e;
}

static void ptr_unlink_locked(xpath_ast_cache_entry* e) {
    size_t p = ast_ptr_index(e->ast, g_bucket_count);
    xpath_ast_cache_entry** pp = &g_ptr_buckets[p];
    while (*pp && *pp != e) pp = &(*pp)->ptr_next;
    if (*pp) *pp = e->ptr_next;
    e->ptr_next = NULL;
}

static xpath_ast_cache_entry* ptr_find_locked(const XPathASTNode* ast) {
    if (!g_ptr_buckets) return NULL;
    size_t p = ast_ptr_index(ast, g_bucket_count);
    for (xpath_ast_cache_entry* e = g_ptr_buckets[p]; e; e = e->ptr_next)
        if (e->ast == ast) return e;
    return NULL;
}

/* The bytecode's constants reference the AST, so it dies first. */
static void entry_free_locked(xpath_ast_cache_entry* e) {
    LeptrisXPathBytecode* bc = e->bc ? xcache_bc_load(&e->bc) : NULL;
    if (bc) leptris_xpath_bytecode_free(bc);
    if (e->ast) ast_node_free(e->ast);
    if (e->expr_copy) LEPTRIS_FREE(e->expr_copy);
    free(e);
}

/* Evict the least-recently-used entry. A pinned entry parks in the
 * graveyard (still findable by AST for its borrowers' release); an
 * unpinned one dies here. */
static void cache_evict_lru_locked(void) {
    xpath_ast_cache_entry* victim = g_lru_lru;
    if (!victim) return;
    size_t b = (size_t)victim->hash & (g_bucket_count - 1);
    xpath_ast_cache_entry** pp = &g_buckets[b];
    while (*pp && *pp != victim) pp = &(*pp)->expr_next;
    if (*pp) *pp = victim->expr_next;
    victim->expr_next = NULL;
    lru_unlink_locked(victim);
    g_entry_count--;
    if (xcache_pin_load(&victim->pins) > 0) {
        xcache_evicted_store(&victim->evicted, 1);
        victim->gray_next = g_graveyard;
        g_graveyard = victim;
    } else {
        ptr_unlink_locked(victim);
        entry_free_locked(victim);
    }
}

static XPathASTNode* cache_lookup_locked(const char* expr, size_t expr_len) {
    if (!expr || expr_len == 0) return NULL;
    unsigned h = xpath_hash(expr, expr_len);
    xpath_ast_cache_entry* e = cache_find_locked(expr, expr_len, h);
    return e ? e->ast : NULL;
}

/* Combined lookup (TODO 159 Phase E drive-by): single hash + scan
 * that returns both AST and bytecode. A hit pins the entry for one
 * evaluate and refreshes its LRU position. When entry_out is non-NULL
 * the matched entry pointer is returned too (the TLS memo's slot pin). */
static int cache_get_locked(const char* expr, size_t expr_len,
                             XPathCacheEntry* out,
                             xpath_ast_cache_entry** entry_out) {
    if (entry_out) *entry_out = NULL;
    if (!expr || expr_len == 0 || !out) return 0;
    out->ast = NULL;
    out->bc = NULL;
    if (!g_buckets) return 0;
    unsigned h = xpath_hash(expr, expr_len);
    xpath_ast_cache_entry* e = cache_find_locked(expr, expr_len, h);
    if (!e) return 0;
    out->ast = e->ast;
    out->bc = xcache_bc_load(&e->bc);
    xcache_pin_inc(&e->pins);  /* borrow pinned for one evaluate */
    lru_touch_locked(e);
    if (entry_out) *entry_out = e;
    return 1;
}

/* Returns the canonical AST for `expr` after insert. The caller
 * MUST use the returned pointer (a racing twin insert may have won
 * the entry; the passed AST is then freed and using it would be a
 * use-after-free). The returned entry comes back pinned for the
 * caller — pair with xpath_ast_cache_release. */
static XPathASTNode* cache_insert_locked(const char* expr, size_t expr_len, XPathASTNode* ast) {
    if (!expr || expr_len == 0 || !ast) return ast;
    if (!cache_ensure_tables_locked()) {
        ast_node_free(ast);
        return NULL;
    }
    unsigned h = xpath_hash(expr, expr_len);

    xpath_ast_cache_entry* twin = cache_find_locked(expr, expr_len, h);
    if (twin) {
        /* Already cached (racing twin won). The cached one is
         * canonical; free the caller's private twin. */
        ast_node_free(ast);
        xcache_pin_inc(&twin->pins);
        lru_touch_locked(twin);
        return twin->ast;
    }

    /* Make room, then keep the load factor bounded. */
    while (g_entry_count >= XPATH_AST_CACHE_MAX_ENTRIES)
        cache_evict_lru_locked();
    cache_maybe_grow_locked();

    xpath_ast_cache_entry* e =
        (xpath_ast_cache_entry*)calloc(1, sizeof(*e));
    char* copy = LEPTRIS_ALLOC_N(char, expr_len + 1);
    if (!e || !copy) {
        free(e);
        if (copy) LEPTRIS_FREE(copy);
        ast_node_free(ast);
        return NULL;
    }
    memcpy(copy, expr, expr_len);
    copy[expr_len] = '\0';

    e->hash = h;
    e->expr_copy = copy;
    e->expr_len = expr_len;
    e->ast = ast;
    e->bc = NULL;  /* lazy; compiled on first VM eval */
    e->pins = 1;   /* pinned for the inserting caller */

    size_t b = (size_t)h & (g_bucket_count - 1);
    e->expr_next = g_buckets[b];
    g_buckets[b] = e;
    ptr_link_locked(e);
    lru_push_mru_locked(e);
    g_entry_count++;
    return ast;
}

/* Drop one pin on `e` (caller holds the cache mutex); reap when the
 * pin count reaches zero on an evicted (parked) entry. */
static void cache_release_entry_locked(xpath_ast_cache_entry* e) {
    if (!e) return;
    if (xcache_pin_load(&e->pins) <= 0) return;
    if (xcache_pin_dec(&e->pins) == 0 && xcache_evicted_load(&e->evicted)) {
        for (xpath_ast_cache_entry** pp = &g_graveyard; *pp;
             pp = &(*pp)->gray_next) {
            if (*pp == e) {
                *pp = e->gray_next;
                break;
            }
        }
        ptr_unlink_locked(e);
        entry_free_locked(e);
    }
}

static void cache_release_locked(XPathASTNode* ast) {
    if (!ast) return;
    xpath_ast_cache_entry* e = ptr_find_locked(ast);
    if (!e) return;
    cache_release_entry_locked(e);
}

/* Release one memo slot's pin (caller holds the cache mutex). */
static void xcache_tls_slot_release_locked(XcacheTlsSlot* slot) {
    xpath_ast_cache_entry* e = slot->e;
    if (!e) return;
    slot->e = NULL;
    slot->len = 0;
    cache_release_entry_locked(e);
}

static LeptrisXPathBytecode* cache_get_bc_locked(const char* expr, size_t expr_len) {
    if (!expr || expr_len == 0 || !g_buckets) return NULL;
    unsigned h = xpath_hash(expr, expr_len);
    xpath_ast_cache_entry* e = cache_find_locked(expr, expr_len, h);
    return e ? xcache_bc_load(&e->bc) : NULL;
}

static void cache_store_bc_locked(const char* expr, size_t expr_len,
                                   LeptrisXPathBytecode* bc) {
    if (!expr || expr_len == 0 || !bc) {
        if (bc) leptris_xpath_bytecode_free(bc);
        return;
    }
    unsigned h = xpath_hash(expr, expr_len);
    xpath_ast_cache_entry* e = g_buckets
        ? cache_find_locked(expr, expr_len, h) : NULL;
    /* Not in the live table: a pinned entry may have been evicted to
     * the graveyard during the caller's compile window
     * (leptris-ruby#757). Store the bytecode on that entry — it lives
     * as long as the graveyard entry does and dies with it. */
    if (!e) {
        for (xpath_ast_cache_entry* g = g_graveyard; g; g = g->gray_next) {
            if (g->hash == h && g->expr_len == expr_len &&
                memcmp(g->expr_copy, expr, expr_len) == 0) {
                e = g;
                break;
            }
        }
    }
    if (!e) {
        /* Not found — defensive free. */
        leptris_xpath_bytecode_free(bc);
        return;
    }
    /* Race-safe last-writer-wins. If two threads compile
     * concurrently, the loser frees its bytecode to avoid a leak. The
     * winner's bytecode stays referenced until the entry is evicted. */
    if (xcache_bc_load(&e->bc)) leptris_xpath_bytecode_free(bc);
    else xcache_bc_store(&e->bc, bc);
}

/* ---- Public entry points: mutex-guarded (TODO.concurrency/08) ---- */

XPathASTNode* xpath_ast_cache_lookup(const char* expr, size_t expr_len) {
    LEPTRIS_MUTEX_LOCK(&g_cache_mutex);
    XPathASTNode* r = cache_lookup_locked(expr, expr_len);
    LEPTRIS_MUTEX_UNLOCK(&g_cache_mutex);
    return r;
}

int xpath_ast_cache_get(const char* expr, size_t expr_len,
                         XPathCacheEntry* out) {
    if (!expr || expr_len == 0 || !out) return 0;
    out->ast = NULL;
    out->bc = NULL;
    XcacheTlsSlot* slots = g_tls_slot;
    /* Fast path: one of the last expressions this thread evaluated.
     * The slot holds its own pin, so `e` cannot be freed while we read
     * it; the caller's pin is atomic (no lock). */
    if (expr_len <= XCACHE_TLS_EXPR_MAX) {
        for (int i = 0; i < XCACHE_TLS_SLOTS; i++) {
            XcacheTlsSlot* slot = &slots[i];
            if (slot->e && !xcache_evicted_load(&slot->e->evicted) &&
                slot->len == expr_len &&
                memcmp(slot->expr, expr, expr_len) == 0) {
                xpath_ast_cache_entry* e = slot->e;
                out->ast = e->ast;
                out->bc = xcache_bc_load(&e->bc);
                xcache_pin_inc(&e->pins);
                return 1;
            }
        }
    }
    xpath_ast_cache_entry* e = NULL;
    LEPTRIS_MUTEX_LOCK(&g_cache_mutex);
    int r = cache_get_locked(expr, expr_len, out, &e);
    if (r && e && expr_len <= XCACHE_TLS_EXPR_MAX) {
        /* find an empty slot first, else round-robin */
        XcacheTlsSlot* slot = NULL;
        for (int i = 0; i < XCACHE_TLS_SLOTS; i++) {
            if (!slots[i].e) { slot = &slots[i]; break; }
        }
        if (!slot) {
            slot = &slots[g_tls_next % XCACHE_TLS_SLOTS];
            g_tls_next++;
            if (slot->e == e) {
                /* same entry already memoized: refresh only */
                memcpy(slot->expr, expr, expr_len);
                slot->expr[expr_len] = '\0';
                slot->len = expr_len;
                LEPTRIS_MUTEX_UNLOCK(&g_cache_mutex);
                return r;
            }
            xcache_tls_slot_release_locked(slot);
        }
        memcpy(slot->expr, expr, expr_len);
        slot->expr[expr_len] = '\0';
        slot->len = expr_len;
        slot->e = e;
        xcache_pin_inc(&e->pins);   /* slot pin */
    }
    LEPTRIS_MUTEX_UNLOCK(&g_cache_mutex);
    return r;
}

XPathASTNode* xpath_ast_cache_insert(const char* expr, size_t expr_len, XPathASTNode* ast) {
    LEPTRIS_MUTEX_LOCK(&g_cache_mutex);
    XPathASTNode* r = cache_insert_locked(expr, expr_len, ast);
    LEPTRIS_MUTEX_UNLOCK(&g_cache_mutex);
    return r;
}

void xpath_ast_cache_release(XPathASTNode* ast) {
    if (!ast) return;
    XcacheTlsSlot* slots = g_tls_slot;
    xpath_ast_cache_entry* slot_e = NULL;
    for (int i = 0; i < XCACHE_TLS_SLOTS; i++) {
        if (slots[i].e && slots[i].e->ast == ast) {
            slot_e = slots[i].e;
            break;
        }
    }
    if (slot_e) {
        /* Fast release: the slot pin keeps `slot_e` alive; decrement
         * the caller pin atomically and only take the lock when this
         * was the last pin and an eviction may have parked the entry. */
        int left = xcache_pin_dec(&slot_e->pins);
        if (left > 0) return;
        LEPTRIS_MUTEX_LOCK(&g_cache_mutex);
        /* Never dereference `slot_e` here: a concurrent eviction may
         * have freed it when it observed pins == 0; match by AST
         * pointer in the graveyard instead. */
        for (xpath_ast_cache_entry** pp = &g_graveyard; *pp;
             pp = &(*pp)->gray_next) {
            if ((*pp)->ast == ast) {
                xpath_ast_cache_entry* g = *pp;
                if (xcache_pin_load(&g->pins) == 0) {
                    *pp = g->gray_next;
                    ptr_unlink_locked(g);
                    entry_free_locked(g);
                }
                break;
            }
        }
        LEPTRIS_MUTEX_UNLOCK(&g_cache_mutex);
        return;
    }
    LEPTRIS_MUTEX_LOCK(&g_cache_mutex);
    cache_release_locked(ast);
    LEPTRIS_MUTEX_UNLOCK(&g_cache_mutex);
}

/* Thread-exit drain (leptris_thread_cleanup): release the slot pins. */
void xpath_ast_cache_tls_drain(void) {
    int any = 0;
    for (int i = 0; i < XCACHE_TLS_SLOTS; i++)
        if (g_tls_slot[i].e) { any = 1; break; }
    if (!any) return;
    LEPTRIS_MUTEX_LOCK(&g_cache_mutex);
    for (int i = 0; i < XCACHE_TLS_SLOTS; i++)
        xcache_tls_slot_release_locked(&g_tls_slot[i]);
    LEPTRIS_MUTEX_UNLOCK(&g_cache_mutex);
}

/* hardening C1 finding 6, part 3: adopt a closure body for the FN
 * carrier. Marks the subtree `adopted` (ast_node_free skips it) and
 * lists it in g_adopted, so the carrier's embedded address stays
 * valid no matter when its enclosing compiled expression dies.
 * Idempotent per node — re-synthesis of the same closure is a
 * no-op. The node is NOT moved; the carrier's hex address remains
 * the node's address. */
void xpath_ast_cache_adopt(XPathASTNode* body) {
    if (!body) return;
    LEPTRIS_MUTEX_LOCK(&g_cache_mutex);
    if (body->adopted) {
        LEPTRIS_MUTEX_UNLOCK(&g_cache_mutex);
        return;
    }
    for (adopted_body* a = g_adopted; a; a = a->next)
        if (a->body == body) {
            LEPTRIS_MUTEX_UNLOCK(&g_cache_mutex);
            return;
        }
    adopted_body* a = (adopted_body*)malloc(sizeof(*a));
    if (!a) { LEPTRIS_MUTEX_UNLOCK(&g_cache_mutex); return; }
    a->body = body;
    a->next = g_adopted;
    g_adopted = a;
    body->adopted = 1;
    LEPTRIS_MUTEX_UNLOCK(&g_cache_mutex);
}

LeptrisXPathBytecode* xpath_ast_cache_get_bc(const char* expr, size_t expr_len) {
    LEPTRIS_MUTEX_LOCK(&g_cache_mutex);
    LeptrisXPathBytecode* r = cache_get_bc_locked(expr, expr_len);
    LEPTRIS_MUTEX_UNLOCK(&g_cache_mutex);
    return r;
}

void xpath_ast_cache_store_bc(const char* expr, size_t expr_len,
                               LeptrisXPathBytecode* bc) {
    LEPTRIS_MUTEX_LOCK(&g_cache_mutex);
    cache_store_bc_locked(expr, expr_len, bc);
    LEPTRIS_MUTEX_UNLOCK(&g_cache_mutex);
}
