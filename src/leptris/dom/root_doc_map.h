/* dom/root_doc_map.h — root-element → document mapping (process-global
 * state behind one mutex; per-thread memo validated by a global
 * generation — see leptris-ruby#321).
 *
 * The resolver's hot layers live here too: the packed (root, doc,
 * generation) memo the full resolver (root_doc_map.c) trusts, and the
 * inline mutation tier (leptris_element_get_document_mutation) that
 * answers from it. The inline functions sit OUTSIDE the extern "C"
 * block on purpose — C++ TUs include element.h unwrapped, and a
 * static inline in C linkage would double-declare its resolver
 * dependency under a different language linkage. */
#ifndef LEPTRIS_DOM_ROOT_DOC_MAP_H
#define LEPTRIS_DOM_ROOT_DOC_MAP_H

#include "element.h"
#include "../memory/pool.h"  /* LeptrisMemoryPool — single canonical typedef */
#include "../common/port.h"  /* LEPTRIS_THREAD_LOCAL, LEPTRIS_LOCAL */

struct leptris_document;

#ifdef __cplusplus
extern "C" {
#endif

void leptris_root_doc_register(LeptrisElement root, struct leptris_document* doc);
/* #2604: attach a parse-built root through the namebp stamp alone —
 * the lock-free stateless resolution every resolver consults before
 * the map; falls back to leptris_root_doc_register when the stamp
 * declines. */
void leptris_root_doc_attach_parse_root(LeptrisElement root,
                                        struct leptris_document* doc);
void leptris_root_doc_unregister(LeptrisElement root);
/* #1038: unregister every element registered for this document
 * (fallback-path registrations). Returns the number removed. */
size_t leptris_root_doc_unregister_doc(struct leptris_document* doc);
struct leptris_document* leptris_root_doc_lookup(LeptrisElement root);
void leptris_root_doc_memo_invalidate(const struct leptris_document* doc);
/* Test hook (#1242): the memo's current root, or NULL. */
LeptrisElement leptris_root_doc_memo_root_for_tests(void);
/* #904: prime the TLS (root, doc) memo from a driver that knows
 * the pair (iterparse yields). Root must be registered. */
void leptris_root_doc_memo_prime(LeptrisElement root,
                                 struct leptris_document* doc);

/* ---- Packed resolver memo (#2255) -------------------------------------
 * One thread-local struct instead of three __thread variables: every
 * distinct TLS symbol costs a TLV descriptor resolution per access
 * (the tlv_get_addr call class was the hottest site in the
 * create+append profile), while fields of one variable share the base
 * symbol and fold to constant offsets. Same contents, same laws as
 * the three-variable memo this replaces:
 *   root        — the terminus the memo was primed with
 *   doc         — the document that terminus resolved to
 *   generation  — the prime-time snapshot of the #1242 global
 *                 generation; any map mutation invalidates. */
struct leptris_root_doc_memo {
    LeptrisElement root;
    struct leptris_document* doc;
    uint64_t generation;
};

extern LEPTRIS_LOCAL LEPTRIS_THREAD_LOCAL struct leptris_root_doc_memo
    g_leptris_root_doc_memo;
extern LEPTRIS_LOCAL uint64_t g_leptris_rootmap_generation;

#ifdef __cplusplus
}
#endif

/* Snapshot of the global generation. Written by every map mutation
 * (under the map lock) and read on every memo probe; the acquire load
 * pairs with the bump's release so a later-observed generation never
 * pairs with an earlier map state. Portability per arena.c's lock
 * precedent: __atomic on GCC/Clang, _Interlocked on MSVC. */
#if defined(_MSC_VER)
#include <intrin.h>
static inline uint64_t leptris_rootmap_generation_load(void) {
    /* MSVC's interlocked intrinsics are typed to __int64; C++ mode
     * makes the uint64_t* -> volatile __int64* conversion a hard
     * error (C2664) — the explicit casts are load-bearing here
     * (this inline compiles into C++ TUs via element.h). */
    return (uint64_t)_InterlockedCompareExchange64(
        (volatile __int64*)&g_leptris_rootmap_generation, 0, 0);
}
#else
static inline uint64_t leptris_rootmap_generation_load(void) {
    return __atomic_load_n(&g_leptris_rootmap_generation, __ATOMIC_ACQUIRE);
}
#endif

/* #2132 mutcycle: the mutation entry points resolve the parent's
 * document once per operation, and the builder-loop shape always
 * answered through the full resolver's own fast tiers — the
 * out-of-line call plus the walk cost measurable row time. Two
 * inline tiers answer before delegating, each an EXACT fast path of
 * a check the full resolver performs:
 *
 *   Tier 1: an UNATTACHED namebp-carrying element roots itself in
 *   the name slot (#1189) — that slot is its authoritative document,
 *   read statelessly. Same condition, same answer as the resolver's
 *   R3 fast-out (name_off non-zero is elem_name non-NULL:
 *   decode_inline returns NULL only for the 0 offset).
 *
 *   Tier 2 (#2255): the element IS the memo's root terminus and the
 *   generation still matches the prime — the memo hit the full
 *   resolver performs after its terminus walk (same root compare,
 *   same generation snapshot, same namebp refusal: tier 1 already
 *   took every unattached namebp element, and a namebp element with
 *   name_off 0 falls through exactly as the resolver's walk does),
 *   minus the walk and the out-of-line call. The builder shapes —
 *   the append row's parse-built root and the set-attr row's same —
 *   answer here every iteration after the first resolves.
 *
 * Everything else delegates to the full resolver unchanged (its
 * declaration comes from element.h, included above). Answers are
 * identical by construction; callers observe no behavior change. */
static inline struct leptris_document* leptris_element_get_document_mutation(
    LeptrisElement elem) {
    if (elem &&
        ((LeptrisNodeRef)elem)->type == LEPTRIS_NODE_TYPE_ELEMENT &&
        (elem->base.eflags & LEPTRIS_NAMEBP_FLAG) &&
        elem->name_off != 0 &&
        elem->parent_off == 0)
        return ((struct leptris_document* const*)elem_name(elem))[-1];
    if (elem &&
        ((LeptrisNodeRef)elem)->type == LEPTRIS_NODE_TYPE_ELEMENT &&
        elem->parent_off == 0 &&
        !leptris_elem_has_namebp(elem) &&
        g_leptris_root_doc_memo.root == elem &&
        g_leptris_root_doc_memo.generation ==
            leptris_rootmap_generation_load())
        return g_leptris_root_doc_memo.doc;
    return leptris_element_get_document(elem);
}

/* #2479 mutcycle: the CALL-FREE form of the same resolver, for a caller
 * whose hot path must not contain a call at all (a single conditional
 * call forces that function to save every value it needs across it in
 * callee-saved registers — the 80-byte frame the append row carried).
 *
 * It answers exactly where the mutation tier answers without a call:
 *
 *   tier 1 with the name decode's overflow-sentinel branch excluded —
 *     for any other name_off, elem_name(elem) is (char*)elem + name_off,
 *     which is the pointer the doc backpointer is read behind, so the
 *     answer is the same load;
 *   tier 2 unchanged — the packed memo read and the generation load are
 *     both inline on every path.
 *
 * NULL means "this element needs the full resolver", NOT "no document":
 * the caller must take a resolving path (the general one) rather than
 * treat the answer as a document. Answers are otherwise identical to
 * leptris_element_get_document_mutation by the tier-1/tier-2 arguments
 * above. */
static inline struct leptris_document*
leptris_element_get_document_mutation_nocall(LeptrisElement elem) {
    if (elem &&
        ((LeptrisNodeRef)elem)->type == LEPTRIS_NODE_TYPE_ELEMENT &&
        elem->parent_off == 0) {
        if ((elem->base.eflags & LEPTRIS_NAMEBP_FLAG) && elem->name_off != 0 &&
            elem->name_off != LEPTRIS_INT32_OVERFLOW_SENTINEL_H)
            return ((struct leptris_document* const*)(
                (char*)elem + elem->name_off))[-1];
        if (!leptris_elem_has_namebp(elem) &&
            g_leptris_root_doc_memo.root == elem &&
            g_leptris_root_doc_memo.generation ==
                leptris_rootmap_generation_load())
            return g_leptris_root_doc_memo.doc;
    }
    return NULL;
}

#endif
