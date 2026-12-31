/* dom/root_doc_map.c — root-element → document mapping.
 *
 * TODO 155 Phase A: the `document` field was removed from struct
 * leptris_element to fit it in one 64-byte cache line. Non-root
 * elements reach their document by walking parent_off to the root,
 * then looking up the root in this hash table.
 *
 * leptris-ruby#321: the map (buckets, entries, generation) was
 * THREAD-LOCAL, but document death is not — binding finalizers free
 * documents on arbitrary threads. A cross-thread free could not
 * reach the owner thread's buckets, leaving a stale {root -> freed
 * doc} entry and a memo the owner's TLS generation still trusted:
 * the next owner-thread walk that address-matched the stale entry
 * dereferenced (and rewired) the freed document, and lookups handed
 * the freed document to callers. The map state is process-global
 * now, guarded by one mutex; the per-thread (root, doc) memo stays
 * lock-free, validated against a GLOBAL atomic generation that any
 * thread's mutation bumps.
 *
 * TODO 157 (perf): uses a free-list to avoid per-parse malloc/free.
 * After warmup, register and unregister are O(1) with zero heap ops. */
#include "root_doc_map.h"
#include "element.h"
#include "../common/port.h"
#include <stdlib.h>

#define ROOT_DOC_BUCKETS 256

/* Round 20: header.flags bit marking "an entry for this element is
 * (possibly) in the map". flags is otherwise reserved — node types
 * live in base.type. With the bit, register skips the duplicate-
 * check walk for never-registered elements (the mutation hot path:
 * create registers every new element so pre-attach ops can resolve
 * the doc; the walk made sequential appends O(chain) with chains
 * polluted by every element ever created). */
#define ROOTMAP_FLAG LEPTRIS_EFLAG_ROOTMAP

static inline int rootmap_marked(LeptrisElement e) {
    return (e->base.eflags & ROOTMAP_FLAG) != 0;
}

static inline void rootmap_set(LeptrisElement e, int on) {
    if (on) e->base.eflags |= ROOTMAP_FLAG;
    else e->base.eflags &= (uint8_t)(~ROOTMAP_FLAG & 0xFFu);
}

typedef struct root_doc_entry {
    LeptrisElement root;
    struct leptris_document* doc;
    struct root_doc_entry* next;       /* bucket chain */
    struct root_doc_entry* doc_next;   /* owning doc's chain */
} RootDocEntry;

static RootDocEntry* g_root_doc_buckets[ROOT_DOC_BUCKETS];

/* One lock guards buckets, entry chunks/free-list, and doc chains.
 * Uncontended acquisition is the whole per-op cost single-threaded
 * callers pay; the memo fast path below needs no lock at all. */
static leptris_mutex_t g_root_doc_lock = LEPTRIS_MUTEX_INIT;

/* Doc-entry chain helpers: every register pushes the entry onto its
 * document's list (doc->map_entries), so unregister_doc walks exactly
 * this doc's entries instead of all 256 TLS buckets (the #1038 sweep
 * was ~42% of small-document parse+free). Entries are map-owned
 * storage — the chain never touches element headers, preserving the
 * #1038 adopted-pool rule. */
static void doc_chain_push(struct leptris_document* doc, RootDocEntry* e) {
    e->doc_next = doc->map_entries;
    doc->map_entries = e;
}

static void doc_chain_unlink(struct leptris_document* doc, RootDocEntry* e) {
    RootDocEntry** pp = (RootDocEntry**)&doc->map_entries;
    while (*pp) {
        if (*pp == e) { *pp = e->doc_next; return; }
        pp = &(*pp)->doc_next;
    }
}

/* Free-list: recycled entries from unregistered roots. Eliminates
 * malloc/free churn on the parse→free cycle. */
static RootDocEntry* g_free_list;

/* Entry chunks (lane 18 P0): one TLS bump chunk serves fresh
 * entries so a create-heavy document pays no malloc per element —
 * the free-list only refills after unregister. Entries are still
 * exactly the same map nodes with the same lifetime; only the
 * allocation source changed. */
#define ROOTMAP_CHUNK 128
typedef struct root_doc_chunk {
    struct root_doc_chunk* next;
    RootDocEntry entries[ROOTMAP_CHUNK];
} RootDocChunk;
static RootDocChunk* g_entry_chunks;
static RootDocEntry* g_entry_cursor;
static RootDocEntry* g_entry_end;

static RootDocEntry* entry_take(void) {
    if (g_free_list) {
        RootDocEntry* e = g_free_list;
        g_free_list = e->next;
        return e;
    }
    if (g_entry_cursor < g_entry_end) return g_entry_cursor++;
    RootDocChunk* c = (RootDocChunk*)malloc(sizeof(*c));
    if (!c) return NULL;
    c->next = g_entry_chunks;
    g_entry_chunks = c;
    g_entry_end = c->entries + ROOTMAP_CHUNK;
    RootDocEntry* e = c->entries;
    g_entry_cursor = e + 1;
    return e;
}

static size_t bucket_index(LeptrisElement root) {
    uintptr_t v = (uintptr_t)root;
    v ^= v >> 16;
    v ^= v >> 8;
    return (size_t)(v & (ROOT_DOC_BUCKETS - 1));
}

/* #682 2x lever (sound): last-hit (root, doc) memo. The climb to
 * the root is unavoidable without a per-element field, but the TLS
 * bucket-array walk is not — consecutive queries in a transform
 * hit the same root, so one pointer compare replaces the hash
 * bucket chain. One TLS access total (the memo pair), and the
 * 1M-loop sentinel becomes a plain NULL check.
 *
 * #2255: the three __thread variables are ONE packed struct
 * (root_doc_map.h) — each distinct TLS symbol paid a TLV descriptor
 * resolution per access; fields of one symbol share the base. The
 * struct is defined here (non-static, hidden visibility) so the
 * inline mutation tiers in root_doc_map.h read the same memo. */
LEPTRIS_LOCAL LEPTRIS_THREAD_LOCAL struct leptris_root_doc_memo
    g_leptris_root_doc_memo = {NULL, NULL, 0};

/* #1242 strike-12: the memo was keyed on the root ADDRESS alone.
 * The iterparse yield path primes it with a subtree root the
 * consumer frees; the allocator then recycles that address —
 * frequently for the NEXT parsed document's root — and the stale
 * (address, old-doc) pair resolved the new root to the OLD
 * document. Both observed symptoms come from that one resolution:
 * all-NULL attribute reads (wrong-doc bail upstream of the
 * ATTR_MISS dump) and set_root's "element belongs to a different
 * document" false positive on a same-document element.
 *
 * The fix is a generation counter: every map mutation
 * (register / unregister / doc sweep / explicit invalidate) bumps
 * it, and a memo hit requires the prime-time generation to match.
 * The transform steady state the #682 lever targets performs
 * lookups only, so the memo keeps hitting there; any churn —
 * precisely the strike interleaving — kills it deterministically
 * instead of by allocator luck. */
/* Global: a mutation on ANY thread must invalidate EVERY thread's
 * memo snapshot (the TLS counter let a foreign document death go
 * unseen — leptris-ruby#321). Defined here (non-static, hidden
 * visibility); root_doc_map.h holds the acquire load inline. */
LEPTRIS_LOCAL uint64_t g_leptris_rootmap_generation;

#if defined(_MSC_VER)
#include <intrin.h>
#if defined(_M_X64) || defined(_M_ARM) || defined(_M_ARM64)
static uint64_t rootmap_generation_bump(void) {
    return _InterlockedIncrement64(&g_leptris_rootmap_generation) - 1;
}
#else
/* _InterlockedIncrement64 has no x86 intrinsic (the symbol does not
 * resolve under MSVC targeting Win32 — LNK2001); cmpxchg8b covers the
 * 64-bit add there. GCC/Clang i686 never reaches this branch. The
 * acquire load lives inline in root_doc_map.h. */
static uint64_t rootmap_generation_bump(void) {
    uint64_t cur = _InterlockedCompareExchange64(
        &g_leptris_rootmap_generation, 0, 0);
    for (;;) {
        uint64_t want = cur + 1;
        uint64_t prev = _InterlockedCompareExchange64(
            &g_leptris_rootmap_generation, want, cur);
        if (prev == cur)
            return want;
        cur = prev;
    }
}
#endif
#else
static uint64_t rootmap_generation_bump(void) {
    return __atomic_add_fetch(&g_leptris_rootmap_generation, 1,
                              __ATOMIC_ACQ_REL);
}
#endif

/* #2535 parse-root doc backpointer: a parse-built root's name lives
 * in the document buffer and carries no doc pointer, so every
 * mutation entry point on it (create_child / append_child /
 * set_attribute) had to resolve its document through the root map's
 * per-thread memo — a tlv_get_addr call on Darwin (9-17% of the
 * mutation rows' engine time). Stamp the root's name into a
 * pool-carved namebp slot (the mutation-name layout: an 8-byte doc
 * pointer immediately before the name) and set the flag: the
 * mutation resolvers' tier-1 then answers statelessly with plain
 * loads. Only the document's own root is stamped — register also
 * serves temporary copy roots, and those must stay map-resolved.
 * The slot lives in the document pool and dies with it. */
static void root_stamp_namebp(LeptrisElement root,
                              struct leptris_document* doc) {
    if (!doc || !doc->pool) return;
    if (((LeptrisNodeRef)root)->type != LEPTRIS_NODE_TYPE_ELEMENT) return;
    if (leptris_elem_has_namebp(root)) return;
    if (root->parent_off != 0 || root->name_off == 0) return;
    char* nm = elem_name(root);
    if (!nm) return;
    /* Always measure the bytes: a parse root's name_len is exact or
     * the 0xFF sentinel, but the copy must never trust a stale field. */
    size_t len = strlen(nm);
    const size_t hdr = sizeof(struct leptris_document*);
    char* slot = (char*)leptris_pool_alloc(doc->pool, hdr + len + 1);
    if (!slot) return;
    *(struct leptris_document**)slot = doc;
    memcpy(slot + hdr, nm, len);
    slot[hdr + len] = '\0';
    elem_set_name_doc(root, slot + hdr, doc);
    root->base.eflags |= LEPTRIS_NAMEBP_FLAG;
}

/* #2604 tiny-doc fixed row: a parse-built root resolves its document
 * through the namebp backpointer just stamped — every resolver
 * fast-out (leptris_element_get_document's R3 tier, the mutation
 * tier-1, the resolver's climb-then-namebp check) consults it before
 * the process-global map, so registering the parse root there would
 * only repeat what the stamp already answers: no lock, no entry, no
 * generation bump, and document_free's rootmap_marked probe returns
 * in O(1). Temporary/copy roots still take leptris_root_doc_register
 * (they are not stamped). When the stamp declines (no pool / no name
 * / pool OOM) the map registration runs as before so resolution
 * never loses a root. */
void leptris_root_doc_attach_parse_root(LeptrisElement root,
                                        struct leptris_document* doc) {
    if (!root || !doc) return;
    root_stamp_namebp(root, doc);
    if (rootmap_marked(root) || leptris_elem_has_namebp(root)) return;
    leptris_root_doc_register(root, doc);
}

void leptris_root_doc_register(LeptrisElement root, struct leptris_document* doc) {
    if (!root || !doc) return;
    /* The document's own root gets the stateless doc backpointer
     * (see root_stamp_namebp); temporary copy roots do not. */
    if (root == doc->root || root == (LeptrisElement)doc->new_dom_root)
        root_stamp_namebp(root, doc);
    LEPTRIS_MUTEX_LOCK(&g_root_doc_lock);
    rootmap_generation_bump();
    size_t idx = bucket_index(root);
    if (rootmap_marked(root)) {
        /* Possibly already present: walk to update. */
        for (RootDocEntry* e = g_root_doc_buckets[idx]; e; e = e->next) {
            if (e->root == root) {
                if (e->doc != doc) {
                    /* Re-registered under a new document: the entry
                     * must move to the new doc's chain or the old
                     * doc's sweep would recycle a live entry. */
                    doc_chain_unlink(e->doc, e);
                    e->doc = doc;
                    doc_chain_push(doc, e);
                }
                LEPTRIS_MUTEX_UNLOCK(&g_root_doc_lock);
                return;
            }
        }
    } else {
        /* Never registered: prepend directly, no duplicate walk. */
        RootDocEntry* e = entry_take();
        if (!e) {
            LEPTRIS_MUTEX_UNLOCK(&g_root_doc_lock);
            return;
        }
        e->root = root; e->doc = doc;
        e->next = g_root_doc_buckets[idx];
        g_root_doc_buckets[idx] = e;
        doc_chain_push(doc, e);
        rootmap_set(root, 1);
        LEPTRIS_MUTEX_UNLOCK(&g_root_doc_lock);
        return;
    }
    /* Pop from free-list, or the bump chunk. */
    RootDocEntry* e = entry_take();
    if (!e) {
        LEPTRIS_MUTEX_UNLOCK(&g_root_doc_lock);
        return;
    }
    e->root = root; e->doc = doc;
    e->next = g_root_doc_buckets[idx];
    g_root_doc_buckets[idx] = e;
    doc_chain_push(doc, e);
    LEPTRIS_MUTEX_UNLOCK(&g_root_doc_lock);
}

/* TODO.concurrency/08, adjusted for #321: entry chunks are
 * process-global and reused for the life of the process (they were
 * per-thread and never torn down either). A dying thread now has
 * only its memo to drop. */
void leptris_root_doc_drain_thread_caches(void) {
    g_leptris_root_doc_memo.root = NULL;
    g_leptris_root_doc_memo.doc = NULL;
    g_leptris_root_doc_memo.generation = leptris_rootmap_generation_load();
}

void leptris_root_doc_unregister(LeptrisElement root) {
    if (!root) return;
    /* The flag read touches element storage; elements die only with
     * their document, and a cross-thread document death cannot run
     * concurrently with THIS thread's unregister for the same tree
     * (the binding never touches a freed document), so the probe is
     * safe outside the lock. */
    if (!rootmap_marked(root)) return;  /* never registered: O(1) out */
    /* #1242: any map mutation kills the memo (generation bump).
     * The address-match clear below stays as the immediate drop;
     * the generation covers the prime-then-churn interleaving the
     * address match cannot see. */
    rootmap_generation_bump();
    if (g_leptris_root_doc_memo.root == root) {
        g_leptris_root_doc_memo.root = NULL;
        g_leptris_root_doc_memo.doc = NULL;
    }
    LEPTRIS_MUTEX_LOCK(&g_root_doc_lock);
    size_t idx = bucket_index(root);
    RootDocEntry** pp = &g_root_doc_buckets[idx];
    while (*pp) {
        if ((*pp)->root == root) {
            RootDocEntry* freed = *pp;
            *pp = freed->next;
            /* Leave the owning doc's chain too — a stale doc_next
             * here would alias a free-list-recycled entry. */
            doc_chain_unlink(freed->doc, freed);
            /* Push to free-list instead of free(). */
            freed->next = g_free_list;
            g_free_list = freed;
            rootmap_set(root, 0);
            LEPTRIS_MUTEX_UNLOCK(&g_root_doc_lock);
            return;
        }
        pp = &(*pp)->next;
    }
    LEPTRIS_MUTEX_UNLOCK(&g_root_doc_lock);
}

/* #1038: root-doc map entries must die with their document. The
 * pool-fallback create paths register DETACHED elements (long
 * names, carve failure) that never become new_dom_root, and the
 * adopted-child free path nulls new_dom_root before recursing —
 * pre-fix those entries outlived the doc, and a malloc-recycled
 * element address later resolved the FREED doc through the stale
 * entry: roaming heap corruption in downstream binding suites
 * (~5% of runs, v1.9.151-155).
 *
 * The doc-entry chain (doc->map_entries) makes the sweep O(this
 * doc's entries) instead of O(all 256 TLS buckets) — the bucket
 * sweep was ~42% of small-document parse+free cost, which had
 * pushed the CI parse-ratio guard to its margin. Bucket unlinking
 * uses only the entry ADDRESS and its root POINTER VALUE (bucket
 * hashing): element storage is never dereferenced or written,
 * preserving the adopted-pool rule above. */
size_t leptris_root_doc_unregister_doc(struct leptris_document* doc) {
    if (!doc) return 0;
    /* #2459: the chain is this document's own field (the binding never
     * touches a freed document), so an empty one answers before the
     * lock — document_free already unregistered the root by name, which
     * leaves exactly that shape for every parsed document. */
    if (!doc->map_entries) return 0;
    LEPTRIS_MUTEX_LOCK(&g_root_doc_lock);
    size_t removed = 0;
    /* #1242: doc sweep mutates the map — kill the memo. */
    rootmap_generation_bump();
    RootDocEntry* e = (RootDocEntry*)doc->map_entries;
    doc->map_entries = NULL;
    while (e) {
        RootDocEntry* next = e->doc_next;
        /* #1242: a swept root address must not survive in the memo
         * even when the memo's doc differs (a previously poisoned
         * pair). */
        if (g_leptris_root_doc_memo.root == e->root) {
            g_leptris_root_doc_memo.root = NULL;
            g_leptris_root_doc_memo.doc = NULL;
        }
        size_t idx = bucket_index(e->root);
        RootDocEntry** pp = &g_root_doc_buckets[idx];
        while (*pp) {
            if (*pp == e) {
                *pp = e->next;
                break;
            }
            pp = &(*pp)->next;
        }
        e->next = g_free_list;
        g_free_list = e;
        removed++;
        e = next;
    }
    LEPTRIS_MUTEX_UNLOCK(&g_root_doc_lock);
    return removed;
}

struct leptris_document* leptris_root_doc_lookup(LeptrisElement root) {
    if (!root) return NULL;
    LEPTRIS_MUTEX_LOCK(&g_root_doc_lock);
    size_t idx = bucket_index(root);
    struct leptris_document* found = NULL;
    for (RootDocEntry* e = g_root_doc_buckets[idx]; e; e = e->next) {
        if (e->root == root) { found = e->doc; break; }
    }
    LEPTRIS_MUTEX_UNLOCK(&g_root_doc_lock);
    return found;
}

/* #682 2x lever: an ambient document hint set by the transform
 * driver. Result-tree elements walk up to a root created in THIS
 * document — when the hint matches, the root climb + TLS hash map
 * are skipped entirely (get_document was 3.5% of the light bench).
 * Hint is thread-local-scoped by construction (one transform per
 * thread), validated by the root-walk fallback when it misses. */
/* #904: prime the TLS last-root memo from a driver that already
 * knows the (root, doc) pair — the iterparse yield path hands out
 * a subtree that is released before the next, so the memo misses
 * on every cold read and each pays the climb + bucket walk. The
 * caller must pass a REGISTERED root (register-on-create contract
 * guarantees created subtree roots are); free invalidates. */
void leptris_root_doc_memo_prime(LeptrisElement root,
                                 struct leptris_document* doc) {
    if (!root || !doc) return;
    LEPTRIS_MUTEX_LOCK(&g_root_doc_lock);
    /* Verify the pair is still live under the lock: a document that
     * died on another thread between the caller's registration
     * guarantee and this prime must not seed a trusted memo. */
    size_t idx = bucket_index(root);
    struct leptris_document* live = NULL;
    for (RootDocEntry* e = g_root_doc_buckets[idx]; e; e = e->next) {
        if (e->root == root) { live = e->doc; break; }
    }
    if (live != doc) {
        LEPTRIS_MUTEX_UNLOCK(&g_root_doc_lock);
        return;
    }
    uint64_t gen = leptris_rootmap_generation_load();
    LEPTRIS_MUTEX_UNLOCK(&g_root_doc_lock);
    g_leptris_root_doc_memo.root = root;
    g_leptris_root_doc_memo.doc = doc;
    g_leptris_root_doc_memo.generation = gen;
}

void leptris_root_doc_memo_invalidate(const struct leptris_document* doc) {
    if (g_leptris_root_doc_memo.doc == doc) {
        rootmap_generation_bump();
        g_leptris_root_doc_memo.root = NULL;
        g_leptris_root_doc_memo.doc = NULL;
    }
}

/* Test hook (#1242): the memo root the engine would TRUST — NULL
 * when the memo is generation-stale (primed before a map
 * mutation), even if the pair fields still hold values. */
LeptrisElement leptris_root_doc_memo_root_for_tests(void) {
    if (g_leptris_root_doc_memo.generation !=
        leptris_rootmap_generation_load())
        return NULL;
    return g_leptris_root_doc_memo.root;
}

struct leptris_document* leptris_element_get_document(LeptrisElement elem) {
    if (!elem) return NULL;
    /* #487: a non-element node must never read element-form fields
     * (the namebp fast-outs and element parent offsets below) — a
     * recycled or heap-backed text handed the walk a wild pointer
     * and the process died. Route through the kind-safe owner
     * read; NULL answers are part of the contract (unstamped
     * detached leaves). */
    if (((LeptrisNodeRef)elem)->type != LEPTRIS_NODE_TYPE_ELEMENT)
        return leptris_leaf_owner_doc((LeptrisNode*)elem);
    /* Lane 18 R3: an UNATTACHED namebp-carrying element roots
     * itself in the name slot (#1189) — that slot is its
     * authoritative document and must never see the recyclable-
     * address memo. Answer BEFORE the TLS memo reads: builder
     * loops appending under a fast-path root paid two
     * tlv_get_addr per append for this answer. ATTACHED elements
     * keep the walk — the namebp stamp is the CREATE-time doc
     * (dp_il elements are stamped then attached, where the slot
     * is not the tree's doc). */
    if (elem_name(elem) && leptris_elem_has_namebp(elem) &&
        !leptris_elem_parent(elem))
        return leptris_elem_namebp_doc(elem);
    LeptrisElement cur = elem;
    /* lane18 S2: hoist the TLS memo read (tlv_get_addr was the
     * hottest site in the create+append profile). Bisect note: the
     * fused name pass is reverted — this push isolates the TLS
     * hoist against the macos small-doc parse-ratio guard. */
    LeptrisElement memo_root = g_leptris_root_doc_memo.root;
    /* #1242: the memo hit requires the prime-time generation to
     * match — a map mutation since the prime means the primed
     * root may be freed and its address recycled, so the pair is
     * untrustworthy regardless of the address match. */
    uint64_t memo_generation = g_leptris_root_doc_memo.generation;
    for (;;) {
        /* #1189: a namebp-carrying element is UNATTACHED by
         * definition - its document lives statelessly in the name
         * slot and must never resolve through this recyclable-
         * address memo. A freed root's address recycled by the
         * allocator made the memo hit with a stale document
         * before the authoritative namebp was consulted. */
        if (cur == memo_root &&
            memo_generation == leptris_rootmap_generation_load() &&
            !leptris_elem_has_namebp(cur))
            return g_leptris_root_doc_memo.doc;
        LeptrisElement parent = leptris_elem_parent(cur);
        if (!parent) break;
        cur = parent;
    }
    for (int i = 0; i < 1000000; i++) {
        LeptrisElement parent = leptris_elem_parent(cur);
        if (!parent) break;
        cur = parent;
    }
    /* Lane 18 P2: resolve the namebp backpointer BEFORE the locked
     * map. Fast-path-created roots (mut_elem_carve) carry the doc
     * statelessly in the name slot and never register, so the map
     * below always misses for them — the append/builder loop paid
     * the mutex on every call to reach the same answer. The namebp
     * value is stamped at create and cannot go stale. */
    if (elem_name(cur) && leptris_elem_has_namebp(cur))
        return leptris_elem_namebp_doc(cur);
    /* Locked bucket walk with an UNDER-THE-LOCK generation
     * snapshot: a death that acquires the lock after we release
     * bumps the global generation past our snapshot, so the primed
     * pair is untrusted on the next read. Priming from outside the
     * lock (the old shape) could snapshot the NEW generation for a
     * pair whose document was freed in between (#321). */
    {
        struct leptris_document* d = NULL;
        uint64_t now;
        LEPTRIS_MUTEX_LOCK(&g_root_doc_lock);
        size_t ridx = bucket_index(cur);
        for (RootDocEntry* e = g_root_doc_buckets[ridx]; e; e = e->next) {
            if (e->root == cur) { d = e->doc; break; }
        }
        now = leptris_rootmap_generation_load();
        LEPTRIS_MUTEX_UNLOCK(&g_root_doc_lock);
        if (d) {
            g_leptris_root_doc_memo.root = cur;
            g_leptris_root_doc_memo.doc = d;
            g_leptris_root_doc_memo.generation = now;
            return d;
        }
    }
    /* Round 21: unattached mutation elements carry their doc in the
     * name slot backpointer — a stateless fallback that replaced the
     * register-on-create / unregister-on-attach map pair. */
    if (elem_name(cur) && leptris_elem_has_namebp(cur)) {
        return leptris_elem_namebp_doc(cur);
    }
    return NULL;
}

LeptrisMemoryPool* leptris_element_get_pool(LeptrisElement elem) {
    struct leptris_document* d = leptris_element_get_document(elem);
    return d ? d->pool : NULL;
}
