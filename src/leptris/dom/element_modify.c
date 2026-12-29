/* lib/src/dom/element_modify.c - DOM Modification API (Compact Mode)
 * Copyright (c) 2024, Ribose Inc.
 *
 * Public API for modifying DOM trees in-place.
 * COMPACT MODE: Uses compact pointer encoding and accessor functions.
 */

#include "../../include/leptris.h"
#include "../leptris_internal.h"
#include "../common/string_view.h"
#include "../common/qname.h"
#include "../memory/pool.h"
#include "element.h"
#include "element_index.h"
#include "compact.h"
#include "root_doc_map.h"
#include "node.h"
#include "edges.h"
#include "text.h"
#include "comment.h"
#include "cdata.h"
#include "pi.h"
#include "entity_ref.h"
#include "document_node.h"
#include "mut_recycle.h"
#include "name_intern.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

/* ===========================================================================
 * Public API Implementation - DOM Modification (Compact Mode)
 * =========================================================================== */

/* Round 21: carve mutation element names from a per-document
 * contiguous block — replaces leptris_pool_strdup on the create path
 * (call chain + arena slack checks cost ~9ns for a 2-byte name;
 * this is bump + copy). Oversized names (> block size) fall back
 * to the pool.
 * #2132 phase 2: now the shared leptris_dom_name_slot_carve (the
 * intern table inserts through the same carve; was static here). */
char* leptris_dom_name_slot_carve(struct leptris_document* doc,
                                  const char* name, size_t name_len) {
    /* Slot layout: [8B doc backpointer][name bytes][NUL]. The
     * backpointer + header bit 6 let get_document resolve this
     * element while unattached with zero registration (see
     * leptris_elem_namebp_doc). */
    size_t need = sizeof(struct leptris_document*) + name_len + 1;
    if (name_len > 254 || need > MUT_NAME_BLOCK_BYTES / 4) {
        /* Long names: pool path (rare; element names are short).
         * No backpointer — caller must register in the root map. */
        return NULL;
    }
    /* Small-name fast path (S8): a runtime-length memcpy is a libc
     * call; element names are 1-8 bytes, so one 8-byte store wins.
     * The store writes the full word — reserve it so the block-bound
     * check accounts for the write, never just the logical size. */
    if (name_len <= 8) need = sizeof(struct leptris_document*) + 9;
    /* Keep every slot pointer-aligned: namebp reads the doc
     * backpointer as ((struct leptris_document**)name)[-1]. The
     * raw sizes above (17B for the S8 path) walk the cursor
     * through every alignment mod 8 — misaligned pointer stores
     * (UB, faults on alignment-strict targets). */
    need = (need + sizeof(void*) - 1) & ~(sizeof(void*) - 1);
    if (!doc->mut_name_cursor ||
        doc->mut_name_cursor + need > doc->mut_name_end) {
        struct leptris_mut_name_block* blk = leptris_mut_recycle_pop_name();
        if (!blk) {
            blk = (struct leptris_mut_name_block*)malloc(
                sizeof(struct leptris_mut_name_block) + MUT_NAME_BLOCK_BYTES);
            if (!blk) return NULL;
        }
        blk->next = doc->mut_name_blocks;
        doc->mut_name_blocks = blk;
        doc->mut_name_cursor = blk->bytes;
        doc->mut_name_end = blk->bytes + MUT_NAME_BLOCK_BYTES;
    }
    char* slot = doc->mut_name_cursor;
    doc->mut_name_cursor += need;
    *(struct leptris_document**)slot = doc;
    char* dst = slot + sizeof(struct leptris_document*);
    if (name_len <= 8) {
        /* S8: direct byte stores. The old stack-word + memcpy(dst,
         * &w, 8) dance compiled to a LIBC CALL per create (clang
         * could not prove the destination alignment, so the
         * fixed-width copy emitted _platform_memmove — the #2132
         * append-uniq profile's second-biggest leaf). 1-8 strb
         * stores inline; the reserve contract is unchanged (the
         * bound check above still reserves the full word, and bytes
         * past the NUL stay unwritten — nothing reads past it:
         * cstr_len16/memeq_short/strcmp all stop at the NUL). */
        for (size_t i = 0; i < name_len; i++) dst[i] = name[i];
        dst[name_len] = '\0';
    } else {
        memcpy(dst, name, name_len);
        dst[name_len] = '\0';
    }
    return slot + sizeof(struct leptris_document*);
}

/* Round 22: carve mutation attrs from a per-document contiguous
 * 40-byte-stride block (adjacent attrs keep their cp16 next-edges
 * in-range — no compact-overflow traffic for programmatic builds).
 * Falls back to the pool when a block can't be allocated. */
static struct leptris_attribute* mut_attr_carve(struct leptris_document* doc) {
    if (doc->mut_attr_cursor && doc->mut_attr_cursor < doc->mut_attr_end) {
        return doc->mut_attr_cursor++;
    }
    struct leptris_mut_attr_block* blk = leptris_mut_recycle_pop_attr();
    if (!blk) {
        blk = (struct leptris_mut_attr_block*)malloc(
            sizeof(struct leptris_mut_attr_block) +
            (size_t)MUT_ATTR_BLOCK_COUNT * sizeof(struct leptris_attribute));
        if (!blk) return NULL;
    }
    blk->next = doc->mut_attr_blocks;
    doc->mut_attr_blocks = blk;
    doc->mut_attr_cursor = (struct leptris_attribute*)blk->bytes;
    doc->mut_attr_end = doc->mut_attr_cursor + MUT_ATTR_BLOCK_COUNT;
    return doc->mut_attr_cursor++;
}

/* The mut_str_slot stride (leptris-ts#154): [8B unused header]
 * [string][NUL], rounded up to the 8-byte word store
 * mut_str_carve_word8 writes at slot+8. Round to the WORD size, not
 * sizeof(void*): on ILP32 (wasm32, i686, armv7) a 4-byte round-up
 * left only 12 bytes for len <= 3, and the store at +8 ran 4 bytes
 * past the slot — past the end of the 4 KB name block whenever that
 * slot was its last carve, corrupting the malloc chunk header.
 * Exposed for the layout gate
 * (MutationNameSlot.ShortStringStrideReservesTheWord8Window). */
size_t leptris_mut_str_slot_need(size_t len) {
    size_t need = 8 + len + 1;
    return (need + sizeof(uint64_t) - 1) & ~(sizeof(uint64_t) - 1);
}

/* Round 22: short string carve for attr names/values — reuses the
 * name block (its 8-byte doc header is unused here; harmless).
 * Returns NULL for long strings — caller falls back to the pool. */
static char* mut_str_slot(struct leptris_document* doc, size_t len) {
    if (len + 1 > MUT_NAME_BLOCK_BYTES / 4) return NULL;
    /* The stride is a multiple of the word-store window (see
     * leptris_mut_str_slot_need): this carve shares the name block's
     * cursor with mut_name_carve, and the slot's payload is >= 8
     * bytes for every len <= 8 (16 at len <= 7, 24 at len 8) — the
     * word-store form below writes the whole 8-byte window. */
    size_t need = leptris_mut_str_slot_need(len);
    if (!doc->mut_name_cursor ||
        doc->mut_name_cursor + need > doc->mut_name_end) {
        struct leptris_mut_name_block* blk = leptris_mut_recycle_pop_name();
        if (!blk) {
            blk = (struct leptris_mut_name_block*)malloc(
                sizeof(struct leptris_mut_name_block) + MUT_NAME_BLOCK_BYTES);
            if (!blk) return NULL;
        }
        blk->next = doc->mut_name_blocks;
        doc->mut_name_blocks = blk;
        doc->mut_name_cursor = blk->bytes;
        doc->mut_name_end = blk->bytes + MUT_NAME_BLOCK_BYTES;
    }
    char* p = doc->mut_name_cursor + 8;
    doc->mut_name_cursor += need;
    return p;
}

static char* mut_str_carve(struct leptris_document* doc, const char* s,
                           size_t len) {
    char* p = mut_str_slot(doc, len);
    if (!p) return NULL;
    memcpy(p, s, len);
    p[len] = '\0';
    return p;
}

/* #2274 set-attr: the scanned-word form — the caller holds the string's
 * zero-padded word from leptris_cstr_word8 (len <= 7), so the copy is
 * one store and the NUL rides along (the S8-store law of
 * leptris_dom_name_slot_carve: a fixed-width copy beats a libc call).
 * The word carries nothing but the name: the scan stops at the NUL.
 * The store goes through leptris_word8_store — the word is LOGICAL and
 * its memory image is the host's, so a raw memcpy reversed the name on
 * big-endian (leptris-ruby#699). */
static char* mut_str_carve_word8(struct leptris_document* doc, uint64_t w,
                                 size_t len) {
    char* p = mut_str_slot(doc, len);
    if (!p) return NULL;
    leptris_word8_store(p, w);
    p[len] = '\0';
    return p;
}

/* #2132 mutcycle: the field-init half of assign-instead-of-clear.
 * Assigns EVERY leptris_element field the create branches do not
 * themselves set, so a carved slot — recycled from a previous
 * document or freshly malloc'd — never carries stale bits into a new
 * element. The branches assign base.type, base.eflags (NAMEBP),
 * name_off (elem_set_name_doc), name_hash, and name_len; everything
 * else lands here. 32 bytes of plain stores, one write pass over the
 * element, no memset call (the old bulk memset rewrote the same cache
 * lines create was about to write). Pin: MutCarve.
 * RecycledBlocksYieldFullyInitializedElements. */
static inline void mut_elem_init_fields(LeptrisElement e) {
    e->base.frozen = 0u;
    e->base.raw = 0u;
    e->base.eflags = 0u;
    e->base.aux = 0u;
    e->base.line = 0u;
    e->attr_count = 0u;
    e->ns_cache_off = 0;
    e->parent_off = 0;
    e->first_child_off = 0;
    e->next_sibling_off = 0;
    e->first_attribute_off = 0;
    e->name_off = 0;
}

/* Round 18: carve mutation elements from a per-document contiguous
 * bump block. The pool extension path malloc'd each element
 * separately, scattering them across heap regions — sibling edges
 * (self-relative offsets) still worked but landed far apart, and
 * every fresh malloc paid allocator + page costs. Contiguous
 * carving keeps sequential-append elements cache-adjacent. Blocks
 * chain via ->next and are freed with the document. */
/* #2132 mutcycle (2nd lever, ~6.3% of the row): the block-acquire
 * bulk memset is GONE — create assigns every field instead. The
 * memset wrote all 44 bytes per element in one pass and create then
 * rewrote its fields: double the write bandwidth over the same
 * cache lines, plus the libc call per block. leptris_element_create
 * now runs mut_elem_init_fields (plain stores of the fields it does
 * not otherwise set), so each carved element is written exactly
 * once. Recycled blocks hold a previous document's values and fresh
 * mallocs hold garbage — both need the full assignment set, which is
 * what makes the skip sound (spec: MutCarve.RecycledBlocksYield-
 * FullyInitializedElements). mut_attr_carve / mut_str_carve have
 * always lived assign-only; the elem block was the odd one out. */
static LeptrisElement mut_elem_carve(struct leptris_document* doc) {
    if (doc->mut_elem_cursor && doc->mut_elem_cursor < doc->mut_elem_end) {
        return doc->mut_elem_cursor++;
    }

    struct leptris_mut_elem_block* blk = leptris_mut_recycle_pop_elem();
    if (!blk) {
        blk = (struct leptris_mut_elem_block*)malloc(
            sizeof(struct leptris_mut_elem_block) +
            (size_t)MUT_ELEM_BLOCK_COUNT * sizeof(struct leptris_element));
        if (!blk) return NULL;
    }
    /* NO bulk zero here (#2132): the per-element memset this used to
     * run — 44 bytes x block count at acquire, cold — was 5.5% of the
     * append-uniq row and 6.3% of mutcycle (#2230's assign-not-clear
     * carve made it redundant the same way). The per-element fresh
     * pass restores the memset's observable contract: unassigned
     * fields read as zero, initialized while the slot is hot. */

    blk->next = doc->mut_elem_blocks;
    doc->mut_elem_blocks = blk;
    doc->mut_elem_cursor = (LeptrisElement)blk->bytes;
    doc->mut_elem_end = doc->mut_elem_cursor + MUT_ELEM_BLOCK_COUNT;
    return doc->mut_elem_cursor++;
}



/**
 * Create new element in document (Public API)
 */
LeptrisElement leptris_element_create(LeptrisDocument doc, const char* name) {
    if (!doc || !name) return NULL;

    /* Issue #187: trigger lazy promote if the doc was produced by
     * the flat-parse fast path. The compact-pointer tree must exist
     * before we can allocate a new element into it. */
    leptris_document_ensure_promoted(doc);

    LeptrisElement elem = NULL;
    if (doc->pool) {
        /* Round 18: struct from the bump block, name from the pool.
         * Same init contract as leptris_element_create_with_view
         * (memset-zero + type/name/name_hash/name_len). Falls back
         * to the plain pool path when a block can't be allocated. */
        /* #2132 append-uniq: ONE fused pass derives the length, the
         * colon presence, and the canonical 16-bit name hash. The
         * distinct-heavy shape (200k unique names — the append-uniq
         * bench row, steady state post-cap) paid FOUR serial byte
         * scans per create — the len scan, the intern-gate colon
         * probe, the carve path's leptris_name_hash_compute
         * recompute, and split_qname's own probe — ~58% of the
         * profiled row (2026-11-27 sample); the fused scan collapses
         * them to one loop. scan_hash is the engine-canonical FNV-1a
         * 16-bit over the same bytes (identical algorithm to
         * leptris_name_hash_compute), so the carve path consumes it
         * directly; the intern path keeps its own authoritative
         * table cache. Names past 254 bytes keep the exact legacy
         * routing (strlen + pool strdup + hash recompute, no split). */
        size_t name_len = 0;
        int colon_seen = 0;
        uint16_t scan_hash = 0x811C;
        while (name_len < 255) {
            unsigned char c = (unsigned char)name[name_len];
            if (!c) break;
            scan_hash = (uint16_t)((scan_hash ^ c) * 0x0193u);
            colon_seen |= (c == ':');
            name_len++;
        }
        if (name_len == 255 && name[255]) name_len = strlen(name);
        elem = mut_elem_carve(doc);
        if (elem) {
            /* #2132 mutcycle + uniq: assign-instead-of-clear — the
             * block acquire no longer bulk-zeroes, so every field the
             * branches below do not set is assigned here (recycled
             * storage holds the previous document's values; fresh
             * mallocs hold garbage). Plain stores fold into the
             * branch assignments' cache lines: one write pass over
             * the element, no memset call. */
            mut_elem_init_fields(elem);
            /* #2132 phase 2: per-document name interning — the
             * default create path for colon-free names. The table
             * maps name bytes -> one shared mut-block slot (doc-
             * backpointer layout preserved) + the cached 16-bit
             * hash, so a repeat create skips the per-element name
             * copy + hash compute entirely. The colon gate keeps
             * #846's carve+split path disjoint: the split mutates
             * name bytes IN PLACE, so a shared slot must never be a
             * split candidate. The probe is split_qname's own law:
             * names < 3 bytes cannot carry a splittable QName;
             * <= 16 scan inline; beyond, memchr.
             *
             * Hot-path law (CI 45592059216): the repeated-name shape
             * — the mutcycle row — pays NO call here. doc->name_intern
             * is a plain load (get() only on the very first create of
             * the document), overflow exits FIRST (post-cap documents
             * cost two loads over the carve path), and the last-name
             * memo compares INLINE via leptris_memeq_short — a libc
             * memcmp call costs more than the tiny scan it replaces
             * (the S9 law). Only the memo MISS crosses into
             * name_intern.c (table probe / insert). */
            const char* shared = NULL;
            uint16_t shared_hash = 0;
            if (name_len >= 1 && name_len <= 254) {
                struct leptris_name_intern* ix = doc->name_intern;
                if (!ix) ix = leptris_name_intern_get(doc);
                if (ix && !ix->overflow) {
                    /* Colon gate from the fused pass: names under 3
                     * bytes cannot carry a splittable QName (the
                     * split_qname probe law — today's `name_len < 3`
                     * trivial-accept is preserved exactly, so 1-2
                     * byte names with a colon stay internable). */
                    int colon_free = (name_len < 3) || !colon_seen;
                    if (colon_free) {
                        if (ix->memo_len == (uint16_t)name_len &&
                            ix->memo_name &&
                            leptris_memeq_short(name, ix->memo_name,
                                                name_len) &&
                            name[name_len] == '\0') {
                            /* Sequential same-name create: the memo
                             * answers inline — no hash, no probe. */
                            shared = ix->memo_name;
                            shared_hash = ix->memo_hash;
                        } else {
                            shared = leptris_name_intern_intern(
                                doc, ix, name, name_len, &shared_hash);
                        }
                    }
                }
            }
            if (shared) {
                /* mut_elem_init_fields assigned the rest at carve —
                 * no split_qname here: the name is colon-free by the
                 * gate AND the slot is shared — #846's in-place
                 * split must never see an interned slot. */
                elem->base.type = LEPTRIS_NODE_TYPE_ELEMENT;
                elem->base.eflags |= LEPTRIS_NAMEBP_FLAG;
                elem_set_name_doc(elem, (char*)shared, doc);
                elem->name_hash = shared_hash;
                elem->name_len =
                    (name_len > 254) ? 0xFF : (uint8_t)name_len;
                /* #2461: stamp the create certificate (see
                 * leptris_document.mut_last_created). Both return
                 * points stamp — the append's same-document proof
                 * reads it on the very next call. */
                doc->mut_last_created = elem;
                return elem;
            }
            char* name_copy = leptris_dom_name_slot_carve(doc, name, name_len);
            if (name_copy) {
                /* mut_elem_init_fields assigned the fields not set
                 * below (#2132: the block-acquire memset is gone). */
                elem->base.type = LEPTRIS_NODE_TYPE_ELEMENT;
                elem->base.eflags |= LEPTRIS_NAMEBP_FLAG;
                elem_set_name_doc(elem, name_copy, doc);
                /* The fused pass already hashed these exact bytes —
                 * the recompute pass is gone (#2132 append-uniq).
                 * #2255: 0 is the lazy-hash sentinel, never stored. */
                elem->name_hash = scan_hash ? scan_hash : 1;
                elem->name_len = (name_len > 254) ? 0xFF : (uint8_t)name_len;
                /* Round 20 contract: create registers every new element
                 * so pre-attach ops (set_root validation, get_document
                 * on detached elements) can resolve the doc. The bump-
                 * block fast path omitted it, leaving detached elements
                 * unresolvable until attached. Register is O(1) with
                 * the ROOTMAP_FLAG fast-out, so no measurable cost. */
                /* Lane 18 P1: NO map registration — mut_name_carve
                 * stamped the doc backpointer and header bit 6, and
                 * get_document resolves namebp BEFORE the map, so
                 * the entry is pure redundancy here (the #905 class
                 * only broke paths where namebp was NOT guaranteed;
                 * this branch guarantees it). The pool fallbacks
                 * below keep registering — their names carry no
                 * backpointer. */
                /* Mut-block copy is writable: a QName splits in
                 * place (#846). Called only when a splittable colon
                 * exists — the colon-free case is a proven no-op
                 * (split_qname's probe would scan and find nothing;
                 * the 1-2-byte tier trivially skips), so skipping it
                 * is byte-identical (#2132 append-uniq: the third
                 * byte scan gone). */
                if (name_len >= 3 && colon_seen)
                    leptris_elem_split_qname(elem, doc->pool);
            } else {
                /* Long name or block alloc failure: fall through to
                 * the pool path (registration follows below — pool
                 * names carry no backpointer). mut_elem_init_fields
                 * already assigned every field at carve; flags stay 0
                 * (pool names carry no NAMEBP). */
                char* pooled = leptris_pool_strdup(doc->pool, name);
                if (!pooled) return NULL;
                elem->base.type = LEPTRIS_NODE_TYPE_ELEMENT;
                elem_set_name_doc(elem, pooled, doc);
                elem->name_hash = leptris_name_hash_compute(pooled);
                elem->name_len = (name_len > 254) ? 0xFF : (uint8_t)name_len;
                leptris_root_doc_register(elem, doc);
            }
        } else {
            elem = leptris_element_create_pooled(name, doc->pool);
            if (elem) leptris_root_doc_register(elem, doc);
        }
    } else {
        elem = leptris_element_create_pooled(name, doc->pool);
        if (elem) leptris_root_doc_register(elem, doc);
    }
    /* #2461: the certificate covers the pool-fallback elements too —
     * they are as much this document's own create as a carved one. */
    if (elem) doc->mut_last_created = elem;
    return elem;
}

/* #1344: fused create + attribute-set — one crossing for the
 * builder path. Identical per-pair semantics to
 * leptris_element_set_attribute. */
LeptrisElement leptris_element_new_with_attributes(
        LeptrisDocument doc, const char* name, const char** attr_names,
        const char** attr_values, size_t attr_count) {
    LeptrisElement elem = leptris_element_create(doc, name);
    if (!elem) return NULL;
    if (attr_count && !attr_names) return NULL;
    for (size_t i = 0; i < attr_count; i++) {
        if (!attr_names[i]) return NULL;
        if (leptris_element_set_attribute(
                elem, attr_names[i],
                (attr_values && attr_values[i]) ? attr_values[i] : "") !=
            LEPTRIS_OK)
            return NULL;
    }
    return elem;
}

/**
 * Append child element (Public API)
 */
/* Lane 18: the fused create+append. Shares the exact create and
 * append internals with the two-call pair — one doc resolution and
 * one public frame instead of two of each. */
LeptrisElement leptris_element_create_child(LeptrisElement parent, const char* name) {
    if (!parent || !name) return NULL;
    /* #2132: inline first-tier resolve — see
     * leptris_element_get_document_mutation. */
    struct leptris_document* doc =
        leptris_element_get_document_mutation(parent);
    if (!doc || !doc->pool) return NULL;
    LeptrisElement elem = leptris_element_create(doc, name);
    if (!elem) return NULL;
    /* The append-fuse splice (the #2255 row): the elem came from THIS
     * document's create — same-document by construction whether it
     * carved the mut block or took the pool fallback — and is
     * parentless, childless, and typed ELEMENT by the create
     * contract. Those are exactly the proofs the public fresh path
     * establishes, so the whole append chain (type gate, unlink
     * probe, hint/tail re-derivation, the internal+hint frames, the
     * cross-TU set_parent call, and the unconditional index
     * invalidate call) collapses to the splice + fixups, mirroring
     * leptris_element_append_child's child_fresh branch inline. */
    {
        leptris_doc_mut_tail_init(doc);
        struct leptris_mut_tail* s =
            &doc->mut_tail[(((uintptr_t)parent) >> 4) & 63];
        /* #1220: an empty child list must win over any cached tail —
         * a recycled slot can validate spuriously (the stale chain
         * still reads parent == parent). #2461: the field test — see
         * leptris_element_append_child's note. */
        int list_empty = (parent->first_child_off == 0);
        LeptrisNode* tail = NULL;
        if (!list_empty && s->parent == parent && s->child &&
            leptris_node_parent_inline(s->child) == parent)
            tail = s->child;
        else if (!list_empty)
            tail = leptris_elem_last_child(parent);
        if (tail) {
            /* Lane 18 P3: sequential appends' tail is an element —
             * the offset store directly; the type-dispatching node
             * setter only pays off for mixed-kind tails. */
            if (tail->type == LEPTRIS_NODE_TYPE_ELEMENT)
                leptris_elem_set_next_sibling((LeptrisElement)tail,
                                              (LeptrisNode*)elem);
            else
                leptris_node_set_next_sibling(tail, (LeptrisNode*)elem);
        } else {
            leptris_elem_set_first_child(parent, (LeptrisNode*)elem);
        }
        leptris_elem_set_parent(elem, parent);
        parent->base.aux++;
        s->parent = parent;
        s->child = (LeptrisNode*)elem;
        leptris_element_invalidate_child_cache(parent);
        /* The index invalidate's fast half, inline (the out-of-line
         * call only added a frame around these two steps): the
         * doc-order rank cache keys on the version bump (#485); the
         * index itself is only freed when one was ever built. */
        doc->mutation_version++;
        if (doc->element_index) leptris_element_index_invalidate(doc);
    }
    return elem;
}

/* #1528 hot bail: the child was carved from THIS document's
 * current mut block — the live extent [end - BLOCK_COUNT, cursor)
 * is this doc's own malloc, so nothing foreign can alias into it.
 * Two loads off the doc struct the create call just touched. */
static int node_in_current_mut_block(struct leptris_document* doc,
                                     LeptrisElement child) {
    return doc && doc->mut_elem_cursor &&
           child >= doc->mut_elem_end - MUT_ELEM_BLOCK_COUNT &&
           child < doc->mut_elem_cursor;
}

/* #2461: is this child provably THIS document's own create? Two
 * independent proofs of the same fact, cheapest first:
 *
 *   1. the create certificate — doc->mut_last_created is written by
 *      nothing but this document's leptris_element_create, so pointer
 *      equality is a same-document proof in ONE load;
 *   2. the mut-block extent (#1528 hot bail) — the fallback keeps the
 *      coverage the row had before the certificate existed: a caller
 *      that creates SEVERAL elements before appending any of them
 *      leaves the certificate pointing at the last one only, and the
 *      earlier ones still answer through the extent.
 *
 * Both disjuncts establish the same conclusion — "this document created
 * child" — so every case the extent accepted is still accepted, and the
 * one case the certificate adds (a create that fell back to the pool and
 * so lives outside the block) satisfies the same three proofs the fast
 * path needs: same-document by the stamp, and childless/parentless by
 * the probes below. What changes is only the cost of the common
 * create-then-append shape, where the extent's two loads land on fields
 * the create call has just STORED — that is where the ~2 ns went. */
static inline int child_is_this_docs_create(struct leptris_document* doc,
                                            LeptrisElement child) {
    return doc &&
           (doc->mut_last_created == child ||
            node_in_current_mut_block(doc, child));
}

/* #1528: a node arriving from a DIFFERENT document is adopted by
 * deep copy (the set_root precedent, #371). Splicing the raw
 * pointer leaves the tree holding nodes — and text content — from
 * the source document's pool; when the caller frees that source
 * (Document.parse scratch docs in the cleanup pipelines), every
 * adopted node dangles and the next native walk detonates.
 * Same-document moves and nodes with no resolvable document
 * (detached chains, #540) stay zero-copy. Returns the node to
 * splice, or NULL on copy failure. */
/* #1534: ownership evidence for a non-element splice argument.
 * ATTACHED leaves resolve through their element walk (the parent
 * chain tops out at a root element). UNATTACHED leaves carry the
 * #1320-family doc stamps: text an int32 offset, cdata/comment/pi
 * a direct pointer. Unstamped = the #540 same-doc detached-chain
 * contract (public creators stamp; hand-built chains don't). */
struct leptris_document* leptris_leaf_owner_doc(LeptrisNode* n) {
    switch (n->type) {
        case LEPTRIS_NODE_TYPE_TEXT:
            return leptris_textnode_owner_doc((LeptrisTextNode*)n);
        case LEPTRIS_NODE_TYPE_CDATA:
            return ((LeptrisCDATANode*)n)->owner_doc;
        case LEPTRIS_NODE_TYPE_COMMENT:
            return ((LeptrisCommentNode*)n)->owner_doc;
        case LEPTRIS_NODE_TYPE_PI:
            return ((LeptrisPINode*)n)->owner_doc;
        case LEPTRIS_NODE_TYPE_DOCUMENT:
            /* #2278: the XPath document node carries its document
             * right after the base header (document_node.h) — "/" and
             * "//" results resolve to it for base-uri()/document-uri(). */
            return ((LeptrisDocumentNode*)n)->doc;
        default:
            return NULL;
    }
}

/* #1534/#1539: copy ONE non-element node into the target pool.
 * Doc-level arguments (prolog/epilog leaves on the #580 children
 * chain) MUST copy single-node: their sibling chain includes the
 * ROOT ELEMENT, and the chain copier misreads that element as an
 * OOM failure (#1539's LEPTRIS_ERROR_MEMORY). */
static LeptrisNode* copy_leaf_one(LeptrisNode* c,
                                  struct leptris_document* target) {
    switch (c->type) {
        case LEPTRIS_NODE_TYPE_TEXT: {
            LeptrisTextNode* t = (LeptrisTextNode*)c;
            const char* content = leptris_textnode_content(t);
            return (LeptrisNode*)leptris_text_create(
                content, t->content_len, target->pool, target);
        }
        case LEPTRIS_NODE_TYPE_CDATA: {
            LeptrisCDATANode* cd = (LeptrisCDATANode*)c;
            return (LeptrisNode*)leptris_cdata_create(
                cd->content, cd->content ? strlen(cd->content) : 0,
                target->pool);
        }
        case LEPTRIS_NODE_TYPE_COMMENT: {
            LeptrisCommentNode* cm = (LeptrisCommentNode*)c;
            return (LeptrisNode*)leptris_comment_create(
                cm->content,
                cm->content ? strlen(cm->content) : 0,
                target->pool);
        }
        case LEPTRIS_NODE_TYPE_PI: {
            LeptrisPINode* pi = (LeptrisPINode*)c;
            return (LeptrisNode*)leptris_pi_create(
                pi->target, pi->target ? strlen(pi->target) : 0,
                pi->data ? pi->data : "",
                pi->data ? strlen(pi->data) : 0, target->pool);
        }
        case LEPTRIS_NODE_TYPE_ENTITY_REF: {
            LeptrisEntityRefNode* er = (LeptrisEntityRefNode*)c;
            return (LeptrisNode*)leptris_entity_ref_create(
                er->name, er->name ? strlen(er->name) : 0,
                target->pool);
        }
        default:
            return NULL;
    }
}

static LeptrisNode* adopt_for_splice(LeptrisNode* node,
                                     struct leptris_document* target) {
    if (!node || !target) return node;
    /* Hot bail (Lane 18 bar): an UNATTACHED namebp element is
     * authoritatively stamped with its create-time document
     * (#1189) — the freshly-created-then-appended shape. Two loads
     * and a pointer compare, no name-slot resolution (get_document
     * computes elem_name before its fast-out, which cost the
     * append bench +40%). */
    if (node->type == LEPTRIS_NODE_TYPE_ELEMENT &&
        !leptris_elem_parent((LeptrisElement)node) &&
        leptris_elem_has_namebp((LeptrisElement)node) &&
        leptris_elem_namebp_doc((LeptrisElement)node) == target)
        return node;
    /* #1534: a non-element splice argument copies by kind —
     * routing it through the element walk/copy would misread the
     * struct. Foreign (stamped or attached elsewhere) adopts by
     * copy; same-doc and unstamped detached chains (#540) stay
     * zero-copy. */
    if (node->type != LEPTRIS_NODE_TYPE_ELEMENT) {
        struct leptris_document* src;
        LeptrisNode* top = node;
        for (;;) {
            LeptrisElement p = leptris_node_parent(top);
            if (!p) break;
            top = (LeptrisNode*)p;
        }
        if (top->type == LEPTRIS_NODE_TYPE_ELEMENT) {
            src = leptris_element_get_document(
                (LeptrisElement)top);
        } else {
            src = leptris_leaf_owner_doc(top);
        }
        if (!src || src == target) return node;
        /* #1548: the source is a doomed scratch doc absorbed into
         * the target — its pool dies with the target, so the node
         * moves by reference. */
        if (src->absorbed_by == target) return node;
        /* Copy exactly the argument (#1755): the callers of this
         * face append fragment children INDIVIDUALLY (the binding's
         * fragment loop, moxml's NodeSet iteration), so a wholesale
         * run copy duplicated every later sibling — and its missing
         * ELEMENT case failed the whole append with
         * LEPTRIS_ERROR_MEMORY on the first mixed-content chain.
         * Doc-level leaves (prolog/epilog, #580) were already
         * single-node for the same reason (#1539). */
        return copy_leaf_one(node, target);
    }
    /* Type-safe walk to the chain top: get_document reads
     * element-form fields and misreads non-element structs. */
    LeptrisNode* top = node;
    for (;;) {
        LeptrisElement p = leptris_node_parent(top);
        if (!p) break;
        top = (LeptrisNode*)p;
    }
    struct leptris_document* src =
        leptris_element_get_document((LeptrisElement)top);
    if (!src || src == target) return node;
    /* #1548: the source is a doomed scratch doc absorbed into
     * the target — its pool dies with the target, so the subtree
     * moves by reference (O(1), no live-set doubling). */
    if (src->absorbed_by == target) return node;
    LeptrisElement copy =
        leptris_element_copy((LeptrisElement)node, target);
    return copy ? (LeptrisNode*)copy : NULL;
}

LeptrisStatus leptris_element_add_child_addr(uintptr_t parent_addr,
                                             uintptr_t child_addr) {
    if (!parent_addr || !child_addr) return LEPTRIS_ERROR_NULL_ARG;
    return leptris_element_append_child((LeptrisElement)parent_addr,
                                        (LeptrisElement)child_addr);
}

LeptrisStatus leptris_element_add_child_addr_installed(
    uintptr_t parent_addr, uintptr_t child_addr,
    uintptr_t* installed_addr) {
    if (!parent_addr || !child_addr) return LEPTRIS_ERROR_NULL_ARG;
    if (installed_addr) *installed_addr = child_addr;

    /* The same-document fast path installs the argument itself;
     * the foreign gate deep-copies (#1528) and the status-only
     * face drops the copy's address — callers kept addressing the
     * foreign original, which dies with its document (#1636).
     * This face always reports the effective node. */
    LeptrisElement original = (LeptrisElement)child_addr;
    /* #2132: inline first-tier resolves (same face family as
     * append_child — the binding fragment loop rides this). */
    if (leptris_element_get_document_mutation(original) ==
        leptris_element_get_document_mutation(
            (LeptrisElement)parent_addr)) {
        return leptris_element_append_child(
            (LeptrisElement)parent_addr, original);
    }

    LeptrisElement installed =
        (LeptrisElement)adopt_for_splice((LeptrisNode*)original,
                                         leptris_element_get_document_mutation(
                                             (LeptrisElement)parent_addr));
    if (!installed) return LEPTRIS_ERROR_MEMORY;

    /* Cycle rejection rides the append; report the copy. */
    LeptrisStatus rc = leptris_element_append_child(
        (LeptrisElement)parent_addr, installed);
    if (rc != LEPTRIS_OK) return rc;
    if (installed_addr) *installed_addr = (uintptr_t)installed;
    return LEPTRIS_OK;
}

/* leptris/yeptris-py#249: build-loop append with a caller-tracked last-child hint.
 * The shared mut_tail cache is direct-mapped by parent address, and
 * a DFS build allocates each child's subtree between two appends to
 * the same parent — the parent's slot is clobbered constantly, so
 * every append fell back to leptris_elem_last_child's O(children)
 * walk (quadratic on wide parents). The hint is validated inside
 * leptris_element_append_child_tail (stale slots are ignored); the
 * remaining bookkeeping matches the public append's fresh fast path
 * so an in-flight tree's caches never describe a stale shape. */
void leptris_element_append_child_tail_sync(LeptrisElement elem,
                                            LeptrisNode* child,
                                            struct leptris_document* doc,
                                            LeptrisNode* hint) {
    if (!elem || !child) return;
    leptris_element_append_child_tail(elem, child, doc, hint);
    leptris_element_invalidate_child_cache(elem);
    if (doc) leptris_element_index_invalidate(doc);
}

/* #2479 mutcycle: the fresh splice's FULL form — the authoritative
 * implementation (#2132/#2461, unchanged). Every shape the call-free
 * splice in leptris_element_append_child refuses lands here:
 *   - mut_tail not yet initialised (the document's first mutation);
 *   - a non-empty child list whose cached tail does not validate (the
 *     O(children) last_child walk, #1220/#682);
 *   - a non-element cached tail (the type-dispatching node setter);
 *   - an edge offset that would spill into the overflow table;
 *   - a live element index (its free + invalidation);
 *   - a sentinel-encoded ns-cache edge (its overflow-table decode).
 * NOINLINE: those calls live HERE so the public entry — which enters
 * with nothing live across the call — needs no callee-saved register. */
static LEPTRIS_NOINLINE LeptrisStatus leptris_element_append_child_fresh_full(
    struct leptris_document* doc, LeptrisElement parent, LeptrisElement child) {
    leptris_doc_mut_tail_init(doc);
    struct leptris_mut_tail* s =
        &doc->mut_tail[(((uintptr_t)parent) >> 4) & 63];
    LeptrisNode* tail = NULL;
    /* #1220: an empty child list must win over any cached
     * tail — a recycled slot can validate spuriously (the
     * stale chain still reads parent == parent), and appending
     * through it splices onto a detached node while
     * first_child stays NULL.
     * #2461: the field test, not the decode — the answer is used
     * only as a boolean, and decode_inline answers NULL exactly for
     * the 0 offset. The two can diverge only on an INT32_MIN slot
     * whose overflow lookup misses (an already-unreadable edge);
     * there reading "non-empty" and letting the cache validation
     * below decide is the conservative answer. */
    int list_empty = (parent->first_child_off == 0);
    if (!list_empty && s->parent == parent && s->child &&
        leptris_node_parent_inline(s->child) == parent)
        tail = s->child;
    else if (!list_empty)
        /* The cache missed on a NON-empty list (an interleaved
         * parent collision — the #682 shape): the fallback is
         * the O(children) tail walk, never a first-child store
         * (that clobbers the chain — the interleaved-strict-
         * order failure this path's first draft hit). */
        tail = leptris_elem_last_child(parent);
    if (tail) {
        /* Lane 18 P3: sequential appends' tail is an element —
         * the offset store directly; the type-dispatching node
         * setter only pays off for mixed-kind tails. */
        if (tail->type == LEPTRIS_NODE_TYPE_ELEMENT)
            leptris_elem_set_next_sibling((LeptrisElement)tail,
                                          (LeptrisNode*)child);
        else
            leptris_node_set_next_sibling(tail,
                                          (LeptrisNode*)child);
    } else {
        leptris_elem_set_first_child(parent, (LeptrisNode*)child);
    }
    leptris_element_set_parent(child, parent);
    parent->base.aux++;
    s->parent = parent;
    s->child = (LeptrisNode*)child;
    leptris_element_invalidate_child_cache(parent);
    /* The index invalidate's fast half: bump the version always
     * (the doc-order rank cache keys on it, #485); the index
     * itself is only freed when one was ever built. */
    doc->mutation_version++;
    if (doc->element_index) leptris_element_index_invalidate(doc);
    return LEPTRIS_OK;
}

/* #2479: the append's general path — every shape the call-free fresh
 * splice in leptris_element_append_child cannot answer. `doc` is the
 * document its caller already resolved, or NULL to resolve here through
 * the resolver's slow tiers (an ATTACHED parent — tiers 1 and 2 both
 * require parent_off == 0 — or an element the inline tiers cannot
 * read); the fresh splice still runs for such shapes, through the full
 * form. The #1636 cycle walk, the #1528 foreign-node adoption and the
 * internal splice are carried verbatim. */
static LEPTRIS_NOINLINE LeptrisStatus leptris_element_append_child_general(
    LeptrisElement parent, LeptrisElement child, struct leptris_document* doc) {
    if (!doc) doc = leptris_element_get_document_mutation(parent);

    /* The #2461 proofs, evaluated on the offset fields: the extent
     * disjunct keeps the coverage of a caller that created SEVERAL
     * elements before appending any of them (the certificate then
     * names only the last one). See leptris_element_append_child. */
    int child_fresh = child_is_this_docs_create(doc, child) &&
                      child->first_child_off == 0 &&
                      child->parent_off == 0;
    if (child_fresh)
        return leptris_element_append_child_fresh_full(doc, parent, child);

    /* #1636: appending a node into its own descendant subtree
     * builds a parent cycle — every tree walker (serializer
     * first) then recurses without bound and the process dies
     * (_chkstk SEGV on Windows). Parse-built trees cannot cycle
     * (the open stack is a stack); only mutation can. Reject the
     * ancestor edge: walk child's parent chain for parent. The
     * same-document fast path never sees foreign copies as
     * ancestors, so the walk runs on the caller's node —
     * O(depth), depth bounded by the parse cap. */
    {
        LeptrisElement p = leptris_element_parent(parent);
        int guard = 0;
        while (p && guard++ < 8192) {
            if (p == child) return LEPTRIS_ERROR_INVALID_ARG;
            p = leptris_element_parent(p);
        }
    }

    /* #1528: a foreign document's node is adopted by copy, never
     * spliced raw. The freshly-created-then-appended shape proves
     * same-doc in two hot loads (the fresh branch above); everything
     * else takes the full check (Lane 18 append bar). */
    child = (LeptrisElement)adopt_for_splice((LeptrisNode*)child,
                                             doc);
    if (!child) return LEPTRIS_ERROR_MEMORY;

    /* Call internal void function, assume success */
    leptris_element_append_child_internal_doc(parent, (LeptrisNode*)child, doc);
    leptris_element_invalidate_child_cache(parent);

    /* Invalidate element index (TODO 132): the new child changes
     * the document's element set. The index will be rebuilt lazily
     * on the next descendant-axis query. */
    if (doc) {
        leptris_element_index_invalidate(doc);
    }
    return LEPTRIS_OK;
}

/* #1636 / #2132 / #2461 — the proofs, and where each is established.
 * The cycle guard rejects parent == child here, before anything else;
 * an ancestor edge is impossible for the fresh shape (a childless child
 * cannot be an ancestor of anything) and is walked in the general path
 * otherwise. The splice assumes the child has NO parent (#2132: the
 * create-time zeroed edge, "no unlink") — a fresh childless child that
 * was already appended elsewhere must take the general path, whose
 * unlink gives the move contract. Both edge probes test the OFFSET
 * FIELDS instead of decoding them (decode_inline answers NULL only for
 * the 0 offset; where the two can differ at all — an INT32_MIN slot
 * whose overflow lookup misses — the field test reads "not empty" and
 * routes to the general path, the safe answer). */
LeptrisStatus leptris_element_append_child(LeptrisElement parent, LeptrisElement child) {
    if (!parent || !child) return LEPTRIS_ERROR_NULL_ARG;
    if (parent == child) return LEPTRIS_ERROR_INVALID_ARG;

    /* #2132: the inline first-tier resolve; #2479: its CALL-FREE form,
     * because one conditional call in this body is enough to force the
     * entry to save every value it needs across it in callee-saved
     * registers — the 80-byte frame this row carried. NULL here means
     * "needs the full resolver", which the general path performs. */
    struct leptris_document* doc =
        leptris_element_get_document_mutation_nocall(parent);

    /* The fresh shape's three proofs, cheapest first: same-document by
     * the #2461 create certificate (one load; the mut-block extent
     * stays in the general path for a caller that created several
     * elements before appending any), childless by the field test
     * (#1636), parentless by the field test (#2132). Any miss hands the
     * WHOLE decision to the general path with the document already
     * resolved — so a refused shape costs nothing twice. */
    if (!doc ||
        doc->mut_last_created != child ||
        child->first_child_off != 0 ||
        child->parent_off != 0)
        return leptris_element_append_child_general(parent, child, doc);

    struct leptris_mut_tail* s =
        &doc->mut_tail[(((uintptr_t)parent) >> 4) & 63];
    LeptrisNode* tail = NULL;
    if (parent->first_child_off != 0) {
        /* Non-empty list: the cached tail must validate with no call —
         * an element (the direct offset store; anything else is the
         * type-dispatching setter's job) whose parent edge decodes
         * inline back to this parent. A miss is the full form's
         * O(children) walk. */
        LeptrisNode* cached = s->child;
        if (s->parent != parent || !cached ||
            cached->type != LEPTRIS_NODE_TYPE_ELEMENT)
            return leptris_element_append_child_fresh_full(doc, parent,
                                                           child);
        int32_t poff = ((LeptrisTreeNodeHdr*)cached)->parent_off;
        if (poff == 0 || poff == LEPTRIS_INT32_OVERFLOW_SENTINEL_H ||
            (char*)cached + poff != (char*)parent)
            return leptris_element_append_child_fresh_full(doc, parent,
                                                           child);
        tail = cached;
    }

    /* The remaining probes are all plain loads; each refuses into the
     * full form BEFORE any store lands, so a refused shape has done
     * nothing and the full form performs the whole splice. */
    if (!doc->mut_tail_inited || doc->element_index)
        return leptris_element_append_child_fresh_full(doc, parent, child);

    /* The ns-cache invalidation's inline decode (element.h's
     * leptris_element_invalidate_child_cache): 0 = no cache, the
     * sentinel = the full form's overflow-table decode. #2536: a
     * bit0-tagged offset is a raw-journal head (no ns_cache, no child
     * cache to invalidate) — only an untagged offset is a cache. */
    int32_t nsoff = parent->ns_cache_off;
    if (nsoff == LEPTRIS_INT32_OVERFLOW_SENTINEL_H)
        return leptris_element_append_child_fresh_full(doc, parent, child);
    const int parent_has_nsc = (nsoff != 0) && ((nsoff & 1) == 0);

    /* The three edge encodes, range-checked with no call. The bounds are
     * leptris_compact_int32_encode_inline's own (INT32_MIN is the
     * overflow sentinel, INT32_MAX the shared-"" sentinel): a delta
     * outside them takes the full form, whose checked encodes register
     * the overflow-table entry. */
    char* link_base = tail ? (char*)tail : (char*)parent;
    ptrdiff_t d_link = (char*)child - link_base;
    ptrdiff_t d_par = (char*)parent - (char*)child;
    if (d_link <= INT32_MIN || d_link >= INT32_MAX ||
        d_par <= INT32_MIN || d_par >= INT32_MAX)
        return leptris_element_append_child_fresh_full(doc, parent, child);

    /* #2479: the splice, with the two offset stores LAST — nothing is
     * live after them, so the entry needs no callee-saved register:
     * its only remaining call on any path is the tier-2 TLS memo probe,
     * which preserves the argument registers, and every other callee
     * is a tail call. (The 16-byte fp/lr frame the tier-2 `blr` forces
     * is the whole frame; the tier-1 path executes no call at all.) */
    parent->base.aux++;
    s->parent = parent;
    s->child = (LeptrisNode*)child;
    if (parent_has_nsc) {
        struct leptris_ns_cache* nsc =
            (struct leptris_ns_cache*)((char*)parent + nsoff);
        nsc->child_gen++;
        nsc->child_node = NULL;
    }
    doc->mutation_version++;
    if (tail)
        ((LeptrisTreeNodeHdr*)tail)->next_sibling_off = (int32_t)d_link;
    else
        parent->first_child_off = (int32_t)d_link;
    child->parent_off = (int32_t)d_par;
    return LEPTRIS_OK;
}

/**
 * Prepend child element at the beginning (Public API)
 */
LeptrisStatus leptris_element_prepend_child(LeptrisElement parent, LeptrisElement child) {
    if (!parent || !child) return LEPTRIS_ERROR_NULL_ARG;

    /* #1636: no cycles — see leptris_element_append_child. */
    if (parent == child) return LEPTRIS_ERROR_INVALID_ARG;
    for (LeptrisElement p = leptris_element_parent(parent);
         p; p = leptris_element_parent(p)) {
        if (p == child) return LEPTRIS_ERROR_INVALID_ARG;
    }

    /* #1528: a foreign document's node is adopted by copy, never
     * spliced raw. */
    child = (LeptrisElement)adopt_for_splice(
        (LeptrisNode*)child, leptris_element_get_document(parent));
    if (!child) return LEPTRIS_ERROR_MEMORY;

    /* Call internal void function, assume success */
    leptris_element_prepend_child_internal(parent, (LeptrisNode*)child);
    leptris_element_invalidate_child_cache(parent);

    /* TODO 132: the child splice changed the element set — a cached
     * index would describe the pre-insert tree (leptris-ruby #519). */
    if (leptris_element_get_document(parent)) {
        leptris_element_index_invalidate(
            leptris_element_get_document(parent));
    }
    return LEPTRIS_OK;
}

/**
 * Insert new node before a sibling (Public API)
 * Issue #216: supports all child node types (element, text, comment,
 * cdata, pi), not just elements. The LeptrisElement signature is kept
 * for ABI stability; callers cast non-element node pointers.
 */
LeptrisStatus leptris_element_insert_before(LeptrisElement sibling, LeptrisElement new_node) {
    if (!sibling || !new_node) return LEPTRIS_ERROR_NULL_ARG;

    /* #1636: reparenting a node into its own descendant subtree
     * builds a parent cycle — tree walkers recurse unbounded and
     * the process dies. Reject when the new parent position lies
     * under the node itself. */
    if (((LeptrisNode*)new_node)->type == LEPTRIS_NODE_TYPE_ELEMENT) {
        if ((LeptrisElement)sibling == (LeptrisElement)new_node)
            return LEPTRIS_ERROR_INVALID_ARG;
        for (LeptrisElement p = leptris_element_parent(sibling);
             p; p = leptris_element_parent(p)) {
            if (p == (LeptrisElement)new_node)
                return LEPTRIS_ERROR_INVALID_ARG;
        }
    }
    LeptrisNode* new_node_ptr = (LeptrisNode*)new_node;
    LeptrisNode* sibling_ptr = (LeptrisNode*)sibling;

    /* Validate new_node type. */
    if (new_node_ptr->type != LEPTRIS_NODE_TYPE_ELEMENT &&
        new_node_ptr->type != LEPTRIS_NODE_TYPE_TEXT &&
        new_node_ptr->type != LEPTRIS_NODE_TYPE_CDATA &&
        new_node_ptr->type != LEPTRIS_NODE_TYPE_COMMENT &&
        new_node_ptr->type != LEPTRIS_NODE_TYPE_PI &&
        new_node_ptr->type != LEPTRIS_NODE_TYPE_ENTITY_REF) {
        return LEPTRIS_ERROR_INVALID_ARG;
    }

    /* Get parent using the type-dispatching accessor — sibling may
     * be any child node type. Issue #540: a DETACHED sibling is
     * legal — link-only mode below chains the two nodes so a later
     * append of the chain head under a parent carries the whole
     * sequence (libxml2 xmlAddPrevSibling semantics for unlinked
     * nodes; the flat next-sibling layout needs no extra state). */
    LeptrisElement parent = leptris_node_parent(sibling_ptr);

    /* #1528: a foreign document's node is adopted by copy, never
     * spliced raw. The target document resolves from the attached
     * parent (type-safe); a detached sibling stays zero-copy — the
     * chain-link mode below keeps its contract. */
    new_node_ptr = adopt_for_splice(
        new_node_ptr,
        parent ? leptris_element_get_document(parent) : NULL);
    if (!new_node_ptr) return LEPTRIS_ERROR_MEMORY;
    new_node = (LeptrisElement)new_node_ptr;

    if (!parent) {
        if (leptris_node_parent(new_node_ptr)) {
            leptris_node_unlink(new_node_ptr);
        }
        /* new_node becomes the HEAD of the detached chain. */
        leptris_node_set_next_sibling(new_node_ptr, sibling_ptr);
        return LEPTRIS_OK;
    }

    /* Issue #217 + #518: unlink new_node from ANY current parent —
     * including THIS one. A same-parent move without the unlink left
     * the old next-sibling link in place and the splice below built
     * a cycle in the child chain (later inserts/serializes hung
     * forever). leptris_node_unlink also decrements the old parent's
     * child_count, so the ++ below stays balanced for moves. */
    if (leptris_node_parent(new_node_ptr)) {
        leptris_node_unlink(new_node_ptr);
    }

    /* Walk the parent's true child chain (including non-element
     * children) to find the node before sibling. MUST run after the
     * unlink — new_node may have been in this chain. */
    LeptrisNode* prev_child = NULL;
    LeptrisNode* current = leptris_node_first_child_internal((LeptrisNode*)parent);
    while (current && current != sibling_ptr) {
        prev_child = current;
        current = leptris_node_get_next_sibling(current);
    }
    if (!current) return LEPTRIS_ERROR_INVALID_ARG;

    /* Splice new_node in between prev_child and sibling. */
    if (prev_child) {
        leptris_node_set_next_sibling(prev_child, new_node_ptr);
    } else {
        leptris_elem_set_first_child(parent, new_node_ptr);
    }
    leptris_node_set_next_sibling(new_node_ptr, sibling_ptr);

    /* Set parent (type-dispatching). TODO 155 Phase A: document field
     * removed; non-root elements reach doc via walk to root. */
    if (((LeptrisNode*)new_node)->type == LEPTRIS_NODE_TYPE_ELEMENT) {
        leptris_element_set_parent((LeptrisElement)new_node_ptr, parent);
    } else {
        switch (new_node_ptr->type) {
            case LEPTRIS_NODE_TYPE_TEXT:
                leptris_textnode_set_parent((LeptrisTextNode*)new_node_ptr, parent);
                break;
            case LEPTRIS_NODE_TYPE_COMMENT:
                leptris_comment_set_parent((LeptrisCommentNode*)new_node_ptr, parent);
                break;
            case LEPTRIS_NODE_TYPE_CDATA:
                leptris_cdata_set_parent((LeptrisCDATANode*)new_node_ptr, parent);
                break;
            case LEPTRIS_NODE_TYPE_PI:
                leptris_pi_set_parent((LeptrisPINode*)new_node_ptr, parent);
                break;
            case LEPTRIS_NODE_TYPE_ENTITY_REF:
                leptris_entity_ref_set_parent(
                    (LeptrisEntityRefNode*)new_node_ptr, parent);
                break;
            default: break;
        }
    }

    /* Issue #213: maintain child_count for element children only,
     * matching leptris_element_append_child_internal. */
    if (((LeptrisNode*)new_node)->type == LEPTRIS_NODE_TYPE_ELEMENT) {
        parent->base.aux++;
    }

    leptris_element_invalidate_child_cache(parent);

    /* TODO 132: the sibling splice changed the element set — a cached
     * index would describe the pre-insert tree (leptris-ruby #519). */
    if (leptris_element_get_document(parent)) {
        leptris_element_index_invalidate(
            leptris_element_get_document(parent));
    }
    return LEPTRIS_OK;
}

/**
 * Insert new node after a sibling (Public API)
 * Issue #216: supports all child node types.
 */
LeptrisStatus leptris_element_insert_after(LeptrisElement sibling, LeptrisElement new_node) {
    if (!sibling || !new_node) return LEPTRIS_ERROR_NULL_ARG;

    /* #1636: reparenting a node into its own descendant subtree
     * builds a parent cycle — tree walkers recurse unbounded and
     * the process dies. Reject when the new parent position lies
     * under the node itself. */
    if (((LeptrisNode*)new_node)->type == LEPTRIS_NODE_TYPE_ELEMENT) {
        if ((LeptrisElement)sibling == (LeptrisElement)new_node)
            return LEPTRIS_ERROR_INVALID_ARG;
        for (LeptrisElement p = leptris_element_parent(sibling);
             p; p = leptris_element_parent(p)) {
            if (p == (LeptrisElement)new_node)
                return LEPTRIS_ERROR_INVALID_ARG;
        }
    }
    LeptrisNode* new_node_ptr = (LeptrisNode*)new_node;
    LeptrisNode* sibling_ptr = (LeptrisNode*)sibling;

    if (new_node_ptr->type != LEPTRIS_NODE_TYPE_ELEMENT &&
        new_node_ptr->type != LEPTRIS_NODE_TYPE_TEXT &&
        new_node_ptr->type != LEPTRIS_NODE_TYPE_CDATA &&
        new_node_ptr->type != LEPTRIS_NODE_TYPE_COMMENT &&
        new_node_ptr->type != LEPTRIS_NODE_TYPE_PI &&
        new_node_ptr->type != LEPTRIS_NODE_TYPE_ENTITY_REF) {
        return LEPTRIS_ERROR_INVALID_ARG;
    }

    LeptrisElement parent = leptris_node_parent(sibling_ptr);

    /* #1528: a foreign document's node is adopted by copy, never
     * spliced raw. The target document resolves from the attached
     * parent (type-safe); a detached sibling stays zero-copy — the
     * chain-link mode below keeps its contract. */
    new_node_ptr = adopt_for_splice(
        new_node_ptr,
        parent ? leptris_element_get_document(parent) : NULL);
    if (!new_node_ptr) return LEPTRIS_ERROR_MEMORY;
    new_node = (LeptrisElement)new_node_ptr;

    if (!parent) {
        /* Issue #540: detached sibling — link-only append after it. */
        if (leptris_node_parent(new_node_ptr)) {
            leptris_node_unlink(new_node_ptr);
        }
        LeptrisNode* after = leptris_node_get_next_sibling(sibling_ptr);
        leptris_node_set_next_sibling(sibling_ptr, new_node_ptr);
        leptris_node_set_next_sibling(new_node_ptr, after);
        return LEPTRIS_OK;
    }

    /* Issue #217 + #518: unlink from ANY current parent — including
     * this one (a same-parent move must first come out of the chain,
     * else the splice below cycles it; see insert_before). */
    if (leptris_node_parent(new_node_ptr)) {
        leptris_node_unlink(new_node_ptr);
    }

    /* Read AFTER the unlink: if new_node was sibling's next sibling,
     * reading before would capture new_node itself and the splice
     * would link it to itself. */
    LeptrisNode* next_sibling = leptris_node_get_next_sibling(sibling_ptr);

    /* Splice new_node between sibling and next_sibling. Use the
     * type-dispatching setter on new_node — leptris_elem_set_next_sibling
     * only writes the element-form of the field. */
    leptris_node_set_next_sibling(sibling_ptr, new_node_ptr);
    leptris_node_set_next_sibling(new_node_ptr, next_sibling);

    /* Set parent (type-dispatching). TODO 155 Phase A: document field
     * removed; non-root elements reach doc via walk to root. */
    if (((LeptrisNode*)new_node)->type == LEPTRIS_NODE_TYPE_ELEMENT) {
        leptris_element_set_parent((LeptrisElement)new_node_ptr, parent);
    } else {
        switch (new_node_ptr->type) {
            case LEPTRIS_NODE_TYPE_TEXT:
                leptris_textnode_set_parent((LeptrisTextNode*)new_node_ptr, parent);
                break;
            case LEPTRIS_NODE_TYPE_COMMENT:
                leptris_comment_set_parent((LeptrisCommentNode*)new_node_ptr, parent);
                break;
            case LEPTRIS_NODE_TYPE_CDATA:
                leptris_cdata_set_parent((LeptrisCDATANode*)new_node_ptr, parent);
                break;
            case LEPTRIS_NODE_TYPE_PI:
                leptris_pi_set_parent((LeptrisPINode*)new_node_ptr, parent);
                break;
            case LEPTRIS_NODE_TYPE_ENTITY_REF:
                leptris_entity_ref_set_parent(
                    (LeptrisEntityRefNode*)new_node_ptr, parent);
                break;
            default: break;
        }
    }

    /* Update last_child if sibling was the last child. */
    LeptrisNode* last = leptris_node_last_child_internal((LeptrisNode*)parent);
    if (last == sibling_ptr) {
        leptris_elem_set_last_child(parent, new_node_ptr);
    }

    if (((LeptrisNode*)new_node)->type == LEPTRIS_NODE_TYPE_ELEMENT) {
        parent->base.aux++;
    }

    leptris_element_invalidate_child_cache(parent);

    /* TODO 132: the sibling splice changed the element set — a cached
     * index would describe the pre-insert tree (leptris-ruby #519). */
    if (leptris_element_get_document(parent)) {
        leptris_element_index_invalidate(
            leptris_element_get_document(parent));
    }
    return LEPTRIS_OK;
}

/**
 * Remove child element (Public API)
 * COMPACT MODE: Simplified implementation
 */
LeptrisStatus leptris_element_remove_child(LeptrisElement parent, LeptrisElement child) {
    if (!parent || !child) return LEPTRIS_ERROR_NULL_ARG;

    /* Walk and relink with TYPE-SAFE accessors. The element-filtered
     * getters skip non-element siblings, so with a chain like
     * [<a>, text] the removal of <a> resolved next(<a>) to NULL and
     * set first_child to NULL — orphaning the leaf tail (#1534, the
     * #1220 class; remove_all_children walks type-safely for the same
     * reason). `child` itself may be any node type: the LeptrisElement
     * signature is ABI-stable only (same convention as insert_before). */
    LeptrisNode* prev = NULL;
    LeptrisNode* cur = leptris_node_first_child_internal((LeptrisNode*)parent);
    while (cur && cur != (LeptrisNode*)child) {
        prev = cur;
        cur = leptris_node_get_next_sibling(cur);
    }
    if (!cur) {
        return LEPTRIS_ERROR_INVALID_ARG;
    }

    LeptrisNode* next = leptris_node_get_next_sibling(cur);

    /* Unlink child from the list */
    if (prev) {
        leptris_node_set_next_sibling(prev, next);
    } else {
        /* Child was first child */
        leptris_elem_set_first_child(parent, next);
    }

    /* Update last_child pointer - directly check instead of using get_last_child */
    if (leptris_elem_last_child(parent) == (LeptrisNode*)child) {
        /* Child was last child */
        leptris_elem_set_last_child(parent, prev);
    }

    /* Clear parent and decrement count. The unlinked child must also
     * lose its OWN next_sibling: leptris_node_unlink and the document
     * chain remover both clear it, and a surviving link splices the
     * former following siblings into whichever parent later adopts
     * the child — up to self-containing cycles (leptris-ruby #370). */
    leptris_node_set_next_sibling((LeptrisNode*)child, NULL);
    switch (((LeptrisNode*)child)->type) {
        case LEPTRIS_NODE_TYPE_ELEMENT:
            leptris_elem_set_parent((LeptrisElement)child, NULL);
            /* Issue #213 semantics: child_count counts ELEMENT
             * children only — removing a leaf must not decrement. */
            parent->base.aux--;
            break;
        case LEPTRIS_NODE_TYPE_TEXT:
            leptris_textnode_set_parent((LeptrisTextNode*)child, NULL);
            break;
        case LEPTRIS_NODE_TYPE_COMMENT:
            leptris_comment_set_parent((LeptrisCommentNode*)child, NULL);
            break;
        case LEPTRIS_NODE_TYPE_CDATA:
            leptris_cdata_set_parent((LeptrisCDATANode*)child, NULL);
            break;
        case LEPTRIS_NODE_TYPE_PI:
            leptris_pi_set_parent((LeptrisPINode*)child, NULL);
            break;
        case LEPTRIS_NODE_TYPE_ENTITY_REF:
            leptris_entity_ref_set_parent(
                (LeptrisEntityRefNode*)child, NULL);
            break;
        default:
            break;
    }

    leptris_element_invalidate_child_cache(parent);

    /* Structural mutation: a cached element index would describe the
     * pre-removal tree (append_child invalidates; removal must too). */
    if (leptris_element_get_document(parent)) {
        leptris_element_index_invalidate(leptris_element_get_document(parent));
    }
    return LEPTRIS_OK;
}

/**
 * Remove all children (Public API)
 */
LeptrisStatus leptris_element_remove_all_children(LeptrisElement elem) {
    if (!elem) return LEPTRIS_ERROR_NULL_ARG;

    /* Walk EVERY child. The element-filtered getters skip text and
     * other non-element nodes, which left their parent backpointers
     * dangling; a later append then validated a stale mutation-tail
     * entry against the detached child and spliced the new subtree
     * onto it instead of the emptied element (#1220: HTML set_text
     * produced an empty <p/>). */
    LeptrisNode* child =
        leptris_node_first_child_internal((LeptrisNode*)elem);
    while (child) {
        LeptrisNode* next = leptris_node_get_next_sibling(child);
        switch (child->type) {
            case LEPTRIS_NODE_TYPE_ELEMENT:
                leptris_elem_set_parent((LeptrisElement)child, NULL);
                break;
            case LEPTRIS_NODE_TYPE_TEXT:
                leptris_textnode_set_parent((LeptrisTextNode*)child, NULL);
                break;
            case LEPTRIS_NODE_TYPE_COMMENT:
                leptris_comment_set_parent((LeptrisCommentNode*)child, NULL);
                break;
            case LEPTRIS_NODE_TYPE_CDATA:
                leptris_cdata_set_parent((LeptrisCDATANode*)child, NULL);
                break;
            case LEPTRIS_NODE_TYPE_PI:
                leptris_pi_set_parent((LeptrisPINode*)child, NULL);
                break;
            case LEPTRIS_NODE_TYPE_ENTITY_REF:
                leptris_entity_ref_set_parent(
                    (LeptrisEntityRefNode*)child, NULL);
                break;
            default:
                break;
        }
        /* Each removed child becomes a clean orphan: the sibling run
         * must not survive the bulk removal (leptris-ruby #370). */
        leptris_node_set_next_sibling(child, NULL);
        child = next;
    }

    /* Clear child pointers */
    leptris_elem_set_first_child(elem, NULL);
    leptris_elem_set_last_child(elem, NULL);
    elem->base.aux = 0;

    leptris_element_invalidate_child_cache(elem);

    /* Structural mutation: invalidate any cached element index. */
    if (leptris_element_get_document(elem)) {
        leptris_element_index_invalidate(leptris_element_get_document(elem));
    }
    return LEPTRIS_OK;
}

/**
 * Set element name (Public API)
 */
LeptrisStatus leptris_element_set_name(LeptrisElement elem, const char* name) {
    if (!elem) return LEPTRIS_ERROR_NULL_ARG;
    if (!name) return LEPTRIS_ERROR_INVALID_ARG;

    /* CRITICAL FIX: Don't free old name - it might be pool-allocated!
     * Pool-allocated strings will be freed when the pool is destroyed.
     * If we free() a pool-allocated string, we get undefined behavior. */

    /* Set new name - prefer pool allocation if document is available.
     * Round 21: resolve the doc BEFORE clearing the mutation name-
     * backpointer bit — the element was reachable only through that
     * backpointer, and clearing it first sends the element down the
     * standalone/malloc path (breaking every later mutation op).
     * A replacement name is pool storage with no backpointer: clear
     * the bit and register in the root map instead. */
    struct leptris_document* sn_doc = leptris_element_get_document(elem);
    /* #2132 phase 2: colon-free renames intern — the shared slot
     * keeps the backpointer layout, so the element re-points at the
     * table's storage without a pool strdup. STRICTLY colon-free
     * here: this gate must stay byte-for-byte for every name that
     * carries a colon (create's split_qname and the #817 block below
     * agree on which of those split — common/qname.h, leptris#2302);
     * those names must keep today's carve behavior. */
    size_t sn_len = leptris_cstr_len16(name);
    struct leptris_name_intern* sn_ix =
        (sn_doc && sn_doc->pool && sn_len >= 1 && sn_len <= 254)
            ? leptris_name_intern_get(sn_doc)
            : NULL;
    const char* sn_shared = NULL;
    uint16_t sn_shared_hash = 0;
    if (sn_ix && !sn_ix->overflow) {
        int colon_free = 1;
        if (sn_len > 16) {
            colon_free = memchr(name, ':', sn_len) == NULL;
        } else {
            for (const char* c = name; *c; c++) {
                if (*c == ':') { colon_free = 0; break; }
            }
        }
        if (colon_free) {
            sn_shared = leptris_name_intern_intern(
                sn_doc, sn_ix, name, sn_len, &sn_shared_hash);
        }
    }
    elem->base.eflags &= (uint8_t)(~LEPTRIS_NAMEBP_FLAG & 0xFFu);
    char* nm;
    if (sn_shared) {
        /* Interned: the slot carries the doc backpointer — namebp
         * resolves without root-map registration (the create path's
         * Lane-18 P1 contract). */
        nm = (char*)sn_shared;
        elem->base.eflags |= LEPTRIS_NAMEBP_FLAG;
        elem_set_name_doc(elem, nm, sn_doc);
    } else if (sn_doc && sn_doc->pool) {
        /* Use pool allocation for consistency with parsing */
        nm = leptris_pool_strdup(sn_doc->pool, name);
        elem_set_name_doc(elem, nm, sn_doc);
        if (nm) leptris_root_doc_register(elem, sn_doc);
    } else {
        /* Fallback to malloc for standalone elements */
        nm = leptris_strdup(name);
        elem_set_name(elem, nm);
    }
    if (!nm) return LEPTRIS_ERROR_MEMORY;
    /* #817: keep the prefix cache coherent with the new name — an
     * UNQUALIFIED rename must not let the serializer resurrect the
     * old prefix (p:child renamed to child emitted p:child). A
     * qualified rename adopts the lexical prefix; its URI stays
     * whatever is in scope (set_namespace rebinds explicitly). The
     * split is the parser's rule (common/qname.h): a trailing ':'
     * leaves no LocalPart, so such a name is unqualified here exactly
     * as create's split_qname already treats it (leptris#2302). */
    {
        const char* colon = strchr(nm, ':');
        LeptrisMemoryPool* npool = leptris_element_get_pool(elem);
        if (colon && leptris_qname_separates(nm, sn_len, colon)) {
            size_t pl = (size_t)(colon - nm);
            char* pfx = (char*)leptris_pool_alloc(
                npool, pl + 1);
            if (pfx) {
                memcpy(pfx, nm, pl);
                pfx[pl] = 0;
                leptris_elem_set_prefix(elem, pfx, npool);
                /* Name storage is the LOCAL part; slide past the
                 * prefix. */
                elem_set_name(elem, (char*)colon + 1);
            }
        } else {
            leptris_elem_set_prefix(elem, NULL, npool);
        }
    }
    char* local = elem_name(elem);
    if (sn_shared) {
        /* Cached hash + length from the table — no recompute. */
        elem->name_hash = sn_shared_hash;
        elem->name_len = (uint8_t)sn_len;
    } else {
        elem->name_hash = leptris_name_hash_compute(local);
        elem->name_len = (uint8_t)(strlen(local) > 254
                                       ? 0xFF : strlen(local));
    }

    /* #2428: the element index buckets are keyed by name — a rename
     * leaves the old bucket holding this element. Invalidate like the
     * structural mutation paths do. */
    if (sn_doc && sn_doc->element_index)
        leptris_element_index_invalidate(sn_doc);

    return LEPTRIS_OK;
}

/**
 * Set element text content (Public API)
 * COMPACT MODE: Removes all existing children and adds a single text node
 */
LeptrisStatus leptris_element_set_text(LeptrisElement elem, const char* text) {
    if (!elem) return LEPTRIS_ERROR_NULL_ARG;

    /* Remove all existing children */
    leptris_element_remove_all_children(elem);

    if (text) {
        /* Create new text node (even if empty to match pugixml behavior) */
        LeptrisMemoryPool* pool = leptris_element_get_pool(elem);
        LeptrisTextNode* text_node = leptris_text_create(text, strlen(text), pool,
            leptris_element_get_document(elem));
        if (!text_node) {
            return LEPTRIS_ERROR_MEMORY;
        }

        /* Add as child */
        leptris_element_append_child_internal(elem, (LeptrisNode*)text_node);
    }

    return LEPTRIS_OK;
}

/**
 * Set attribute (Public API)
 * COMPACT MODE: Uses linked list attribute storage
 */

/* ---- Attribute index (mutation path) -------------------------------------
 *
 * leptris_element_set_attribute walks the attr list per call to
 * reject duplicates — O(N) per set, O(N^2) for programmatic builds
 * (11 ms at 2000 attrs on one element). The index makes the duplicate
 * check O(1). Safety: nodes are arena-backed and element removal only
 * unlinks (never frees), so raw attr pointers cannot dangle before
 * leptris_document_free.
 *
 * #2274 locality lever — two open-addressed levels, one discipline:
 *
 *   DIRECTORY (per document, doc->attr_index): element -> the element's
 *   OWN table. One record per indexed element, so it stays a few KB; a
 *   back-to-back element (the programmatic-builder shape, the whole
 *   set-attr bench row) skips even that probe through the memo pair.
 *
 *   TABLE (per element, struct leptris_attr_table): name hash -> attr,
 *   keyed WITHOUT the element pointer, over PACKED 8-byte slot words
 *   (key || dense index) so a probe and its insert touch ONE cache line
 *   — the doc-level layout walked a 192 KB calloc'd table (24 B x 8192
 *   slots shared by the whole document), and the first local cut's
 *   split key/value arrays still paid a second, random line per insert.
 *   Values append densely (prefetch-friendly) in the same carve as the
 *   slots. Everything is POOL-CARVED with the document's own mutation
 *   storage instead of a cold calloc per doc-cycle: the pool destroy
 *   reclaims it (no free path of its own, and the recycled spans stay
 *   warm across cycles).
 *
 * The PR #2274 profile put the doc-level probe at 48% of set_attribute
 * and its rehash at 21% on the row shape — a 192 KB table shared by the
 * whole document scattered every probe over a different line. Slot
 * states: EMPTY (a probe stops), live word, TOMBSTONE (a probe
 * continues; remove_attribute writes it). A table whose insert cannot
 * land (a full table whose rehash could not allocate) is POISONED and
 * rebuilt from the chain on the element's next touch — the chain is the
 * truth, so the index is never observably partial. Both levels share
 * the load gate and the growth law (attr_idx_grow_cap).
 *
 * Row arithmetic (row-isolated harness, engine-only share of 2000 sets,
 * 2026-12-03/04): the engine share was 57 us on the doc-level index —
 * 38 us of it the append path alone (three byte passes over the name
 * and value: len16's loop, the index FNV, memchr for ':'; two libc
 * copies), the rest the probe. The S9 word scan (leptris_cstr_word8)
 * answers length, ':' and the key in one pass and turns the copies into
 * stores: 38 -> 18 us with the first cut's 8-byte window, ~2 us more
 * for the byte scan that replaced it (a window reads past the caller's
 * object even inside the page — ASAN flags it; the scan never does).
 * The index then costs 11-12 us at the ×16 growth law below against
 * 29 us at ×2 — the move cycles, not the final table size, were the
 * price (skipping the moves entirely saved 1 us). Engine share 57 ->
 * 33 us; the paired bench_matrix row (snprintf included) 216-226 ->
 * 201-202 us against pugixml's 198-205.
 * ---------------------------------------------------------------------- */

/* struct leptris_attr_table / _index: leptris_internal.h (the pool owns
 * all of it; document_free only clears the pointer). The directory
 * record is exactly two pointers — no padding at either word size
 * (16 bytes on LP64, 8 on the ILP32 layouts the i686/armv7 legs pin). */
LEPTRIS_STATIC_ASSERT(sizeof(struct leptris_attr_dir_entry) ==
                          2 * sizeof(void*),
                      "attr index directory record is two pointers");

/* #2255 set-attr row measurement (paired bench_matrix, 2026-12-02):
 * the probe is load-sensitive — the 2000-distinct-names build shape
 * at load 0.24 probes ~1.0 slot, at load 0.49 ~1.5-2 (each visited
 * slot a random line in the table). The doc-level table started at
 * 8192 entries for that reason. The per-element table starts at the
 * threshold-crossing size (32 slots, 384 B — small elements pay almost
 * nothing) and grows under the law below. */
#ifndef ATTR_TBL_INIT_CAP
#define ATTR_TBL_INIT_CAP 32u
#endif
/* Tables jump ×16 while small (32 -> 512 -> 8192): a table that
 * outgrows its first 16 live entries belongs to an attr-heavy element,
 * and each skipped move cycle is worth more than the slack — the row
 * measures +11 us here against +18 us at ×4 and +29 us at ×2. Past
 * ATTR_TBL_BIG_CAP the slack is real memory (an element with thousands
 * of attrs), so growth settles to ×4: the caps an element of N attrs
 * lands on are 384 B / 6 KB / 96 KB / 384 KB / ..., at or under what
 * the doc-level table's 192 KB floor cost EVERY indexed document. */
#define ATTR_TBL_GROW_FACTOR 16u
#define ATTR_TBL_GROW_FACTOR_BIG 4u
#define ATTR_TBL_BIG_CAP 8192u

/* The directory keys one record per indexed ELEMENT: a few dozen
 * entries cover every element of an ordinary tree. It grows ×4 — its
 * records are 16 B apiece and its move cycles are tiny, so a wide
 * jump would only buy slack (1000 indexed elements: 16 KB at ×4). */
#define ATTR_DIR_INIT_CAP 64u
#define ATTR_DIR_GROW_FACTOR 4u

/* Walk-first threshold: elements at or below this attr count use the
 * hash-prefiltered list walk for the duplicate check instead of an
 * index table. XSLT result elements typically carry 1–3 attrs — a
 * table carve + directory probe costs more than walking a handful of
 * nodes, and the index never re-pays for a short-lived result tree.
 * Elements that grow past the threshold lazily build their table on
 * their next mutation (attr_tbl_for fills it from the chain). */
#define ATTR_INDEX_WALK_MAX 8

/* Index keys are full 32-bit words — independent of the attr field's
 * 15-bit lazy hash (round 20). The u15 field feeds per-element walk
 * pre-filters; the open-addressed table needs full-width keys so
 * distinct names never share a probe key (a u15 key space turns each
 * hash collision into an O(N) fallback walk, re-quadraticizing
 * programmatic builds).
 *
 * A live slot word's key field never reads 0 or 1 — those are the
 * EMPTY and TOMBSTONE words — so a raw hash of 0/1 (one name in 2^32)
 * is nudged; the string compare behind every probe still settles it
 * exactly. */
static inline uint32_t attr_tbl_key(uint32_t hash) {
    return hash < 2u ? hash + 2u : hash;
}

/* Names past the scan: FNV-1a under the round-20 avalanche (a raw FNV
 * truncation maps digit-differing names onto arithmetic progressions
 * that pile onto single probe chains). */
static uint32_t attr_index_hash(const char* s, size_t len) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < len; i++) {
        h ^= (unsigned char)s[i];
        h *= 16777619u;
    }
    return attr_hash32_finish(h);
}

/* Names inside the scan (the NUL is inside `w`, zero-padded past it, so
 * "ab" and "abc" never share a key): one multiply spreads the whole
 * word into the high half — the FNV loop costs a dependent multiply per
 * byte and bought nothing here. */
static inline uint32_t attr_index_key_word_raw(uint64_t w) {
    uint64_t h = w * 0x9E3779B97F4A7C15ULL;
    h ^= h >> 29;
    return (uint32_t)(h >> 32);
}
static inline uint32_t attr_index_key_word(uint64_t w) {
    return attr_tbl_key(attr_index_key_word_raw(w));
}

/* The probe key for a name: the word form when the scan holds the
 * whole name (NUL inside), FNV otherwise. EVERY writer and reader of a
 * table derives its key through this one function — the insert path
 * (which already holds the word) and the remove / chain-fill paths
 * (which do not) must agree bit-for-bit, or a removed name's entry
 * stays live (the next set resurrects the detached attr) or a
 * chain-built table misses every short name (duplicates append). */
static inline uint32_t attr_index_key(const char* name, size_t len) {
    uint64_t w;
    if (len < 8 && leptris_cstr_word8(name, &w) &&
        leptris_word8_len(w) == len) {
        return attr_index_key_word(w);
    }
    return attr_index_hash(name, len);
}

/* Directory slot from the element pointer (round 20: fold after the
 * multiply — the old `h2 ^= h2 >> 15` was a no-op for 15-bit hashes,
 * and stride-256 progressions piled whole arithmetic sequences onto
 * single probe chains). */
static size_t attr_dir_slot(LeptrisElement elem, size_t cap) {
    uint64_t h = (uint64_t)(uintptr_t)elem;
    h ^= h >> 33;
    h *= 0xff51afd7ed558ccdULL;
    return (size_t)(h & (cap - 1));
}

/* The growth law both levels share (#2255): grow PAST the doubling — to
 * the power of two holding ~`factor` x the occupancy — so a monotonic
 * build (the set-attr bench shape) crosses a fraction of the rehash
 * cycles; each cycle carves a fresh array and re-moves every entry.
 * ATTR_IDX_LOAD_PCT is the gate (percent of cap): with linear probing a
 * MISS costs ~1/2(1 + 1/(1-a)^2) probes — 2.5 at a = 0.5, 6 at 0.7 — so
 * the gate trades probe length against the number of move cycles
 * (measured on the row: 0.5 beat 0.4 and 0.7 at every factor). */
#ifndef ATTR_IDX_LOAD_PCT
#define ATTR_IDX_LOAD_PCT 50u
#endif
static size_t attr_idx_grow_cap(size_t cap, size_t used, size_t factor) {
    size_t want = cap * 2;
    while (want < (used + 1) * factor) want <<= 1;
    return want;
}
static inline int attr_idx_gate_hit(size_t cap, size_t used) {
    return used * 100u >= cap * ATTR_IDX_LOAD_PCT;
}

/* ---- per-element table ------------------------------------------------- */

/* Slot word (leptris_internal.h): key in the high 32 bits, dense index
 * + 1 in the low, so a live word is never EMPTY (0) or TOMBSTONE (1). */
#define ATTR_TBL_SLOT_EMPTY 0u
#define ATTR_TBL_SLOT_TOMBSTONE 1u
static inline uint64_t attr_slot_word(uint32_t key, size_t idx) {
    return ((uint64_t)key << 32) | (uint64_t)(idx + 1);
}
static inline uint32_t attr_slot_key(uint64_t w) {
    return (uint32_t)(w >> 32);
}
static inline size_t attr_slot_idx(uint64_t w) {
    return (size_t)(w & 0xFFFFFFFFu) - 1;
}

/* Pool-carved slot array (`ncap` words) and dense value array (ncap/2
 * entries — the 50% load gate bounds nvals below it) in ONE carve. Only
 * the slots are cleared (they carry the state; values are written
 * before they are ever read). The clear is explicit — pool memory is
 * uninitialized (recycled spans carry the previous document's slots). */
static int attr_tbl_arrays_new(struct leptris_document* doc, size_t ncap,
                               uint64_t** slots_out,
                               struct leptris_attribute*** vals_out) {
    uint64_t* slots = (uint64_t*)leptris_pool_alloc(
        doc->pool, ncap * (sizeof(uint64_t) + sizeof(struct leptris_attribute*) / 2));
    if (!slots) return 0;
    memset(slots, 0, ncap * sizeof(uint64_t));
    *slots_out = slots;
    *vals_out = (struct leptris_attribute**)(slots + ncap);
    return 1;
}

/* A fresh table with `cap` slots — struct and arrays in ONE pool carve
 * (the threshold-crossing element pays a single alloc). The header is
 * rounded to 8 bytes: the slot words are uint64_t and sizeof(*t) is 20
 * on ILP32, where the carve's 8-byte alignment alone would leave them
 * misaligned. */
static struct leptris_attr_table* attr_tbl_new(struct leptris_document* doc,
                                               size_t cap) {
    const size_t hdr = (sizeof(struct leptris_attr_table) + 7u) & ~(size_t)7u;
    struct leptris_attr_table* t = (struct leptris_attr_table*)
        leptris_pool_alloc(doc->pool, hdr + cap *
                               (sizeof(uint64_t) +
                                sizeof(struct leptris_attribute*) / 2));
    if (!t) return NULL;
    t->slots = (uint64_t*)((char*)t + hdr);
    memset(t->slots, 0, cap * sizeof(uint64_t));
    t->vals = (struct leptris_attribute**)(t->slots + cap);
    t->cap = cap;
    t->used = 0;
    t->nvals = 0;
    return t;
}

/* Probe for `key` (a raw hash — normalized here so every caller is
 * covered). On hit returns the slot index with *attr_out set. On miss
 * returns the first EMPTY slot for insertion (tombstones are passed
 * over), or (size_t)-1 when the table holds no empty slot.
 *
 * The two hot outcomes — the home slot is EMPTY (a fresh name: every
 * set of the build shape) or already holds this key (a replace) —
 * share ONE branch, taken for ~95% of lookups at the row's load; the
 * chain walk is the rare path. Measured on the row: the per-slot test
 * of the first cut was a coin flip at load ~0.5 (a 4096-slot table ran
 * 4 us SLOWER than 8192 at 2000 names) — the probe's price is the
 * mispredict, not the line. */
static size_t attr_tbl_probe(const struct leptris_attr_table* t,
                             uint32_t hash,
                             struct leptris_attribute** attr_out,
                             int* found) {
    size_t cap = t->cap;
    const uint64_t* slots = t->slots;
    uint32_t key = attr_tbl_key(hash);
    size_t i = (size_t)key & (cap - 1);
    *found = 0;
    uint64_t w = slots[i];
    if (w == ATTR_TBL_SLOT_EMPTY || attr_slot_key(w) == key) {
        if (w != ATTR_TBL_SLOT_EMPTY) {
            *attr_out = t->vals[attr_slot_idx(w)];
            *found = 1;
        }
        return i;
    }
    for (size_t n_ = 1; n_ < cap; n_++) {
        i = (i + 1) & (cap - 1);
        w = slots[i];
        if (w == ATTR_TBL_SLOT_EMPTY) return i;   /* never used: miss */
        if (attr_slot_key(w) == key) {
            *attr_out = t->vals[attr_slot_idx(w)];
            *found = 1;
            return i;
        }
    }
    return (size_t)-1;
}

static void attr_tbl_rehash_to(struct leptris_document* doc,
                               struct leptris_attr_table* t, size_t ncap) {
    uint64_t* nslots;
    struct leptris_attribute** nvals;
    if (!attr_tbl_arrays_new(doc, ncap, &nslots, &nvals))
        return; /* stay at old size; the probe bound tolerates it */
    /* Live entries re-land in slot order and the dense array compacts
     * (tombstones drop with their dead entries). */
    size_t moved = 0;
    for (size_t i = 0; i < t->cap; i++) {
        uint64_t w = t->slots[i];
        if (w < 2u) continue;                       /* empty or tombstone */
        nvals[moved] = t->vals[attr_slot_idx(w)];
        size_t j = (size_t)attr_slot_key(w) & (ncap - 1);
        while (nslots[j]) j = (j + 1) & (ncap - 1);
        nslots[j] = attr_slot_word(attr_slot_key(w), moved);
        moved++;
    }
    t->slots = nslots; /* the old arrays are abandoned to the pool */
    t->vals = nvals;
    t->cap = ncap;
    t->used = moved;
    t->nvals = moved;
}

/* Record (key -> attr) at `slot` — the EMPTY slot the caller's probe
 * returned (re-probed if it is no longer empty). An insert that cannot
 * land POISONS the table (slots = NULL): the element's next touch
 * rebuilds it from the chain, which stays the truth throughout. The
 * dense array cannot overflow: nvals <= used, and a used past the gate
 * whose rehash could not allocate (the only way nvals reaches cap/2)
 * poisons here instead of writing past the carve. */
static void attr_tbl_put(struct leptris_document* doc,
                         struct leptris_attr_table* t, uint32_t hash,
                         struct leptris_attribute* attr, size_t slot) {
    if (!t->slots) return;  /* already poisoned */
    uint32_t key = attr_tbl_key(hash);
    if (slot >= t->cap || t->slots[slot] != ATTR_TBL_SLOT_EMPTY) {
        struct leptris_attribute* dummy;
        int f;
        slot = attr_tbl_probe(t, key, &dummy, &f);
        if (f) return;  /* live duplicate: nothing to record */
    }
    if (slot == (size_t)-1 || t->nvals >= t->cap / 2) {
        /* The memo pair must not keep serving a poisoned table: the
         * fast lanes read memo_tbl as a live table (slots != NULL). */
        if (doc->attr_index && doc->attr_index->memo_tbl == t) {
            doc->attr_index->memo_elem = NULL;
            doc->attr_index->memo_tbl = NULL;
        }
        t->slots = NULL;
        t->vals = NULL;
        t->cap = 0;
        t->used = 0;
        t->nvals = 0;
        return;
    }
    t->vals[t->nvals] = attr;
    t->slots[slot] = attr_slot_word(key, t->nvals);   /* publish */
    t->nvals++;
    t->used++;
    if (attr_idx_gate_hit(t->cap, t->used)) {
        attr_tbl_rehash_to(doc, t, attr_idx_grow_cap(
            t->cap, t->used,
            t->cap >= ATTR_TBL_BIG_CAP ? ATTR_TBL_GROW_FACTOR_BIG
                                       : ATTR_TBL_GROW_FACTOR));
    }
}

/* Tombstone the slot a remove hit (the chain unlink is the removal;
 * the index must not resurrect the detached storage on a later set).
 * `used` is unchanged: tombstones count toward the load so the next
 * rehash drops them (and compacts their dense entries away). */
static void attr_tbl_tombstone(struct leptris_attr_table* t, size_t slot) {
    t->slots[slot] = ATTR_TBL_SLOT_TOMBSTONE;
}

/* ---- per-document directory -------------------------------------------- */

static struct leptris_attr_index* attr_dir_get(struct leptris_document* doc) {
    if (doc->attr_index) return doc->attr_index;
    if (!doc->pool) return NULL;
    struct leptris_attr_index* ix = (struct leptris_attr_index*)
        leptris_pool_alloc(doc->pool, sizeof(*ix) +
                               ATTR_DIR_INIT_CAP *
                                   sizeof(struct leptris_attr_dir_entry));
    if (!ix) return NULL;
    ix->slots = (struct leptris_attr_dir_entry*)(ix + 1);
    memset(ix->slots, 0,
           ATTR_DIR_INIT_CAP * sizeof(struct leptris_attr_dir_entry));
    ix->cap = ATTR_DIR_INIT_CAP;
    ix->used = 0;
    ix->memo_elem = NULL;
    ix->memo_tbl = NULL;
    doc->attr_index = ix;
    return ix;
}

/* Probe for `elem`'s record. On hit returns the slot with *tbl_out;
 * on miss the empty slot for insertion (the directory never
 * tombstones — records live as long as the document). */
static size_t attr_dir_probe(struct leptris_attr_index* ix,
                             LeptrisElement elem,
                             struct leptris_attr_table** tbl_out,
                             int* found) {
    size_t cap = ix->cap;
    size_t i = attr_dir_slot(elem, cap);
    *found = 0;
    for (size_t n_ = 0; n_ < cap; n_++) {
        struct leptris_attr_dir_entry* e = &ix->slots[i];
        if (!e->elem) return i;                   /* never used: miss */
        if (e->elem == elem) { *tbl_out = e->tbl; *found = 1; return i; }
        i = (i + 1) & (cap - 1);
    }
    return (size_t)-1; /* full (cannot happen: the gate keeps load < 1/2) */
}

static void attr_dir_rehash_to(struct leptris_document* doc,
                               struct leptris_attr_index* ix, size_t ncap) {
    struct leptris_attr_dir_entry* ns = (struct leptris_attr_dir_entry*)
        leptris_pool_alloc(doc->pool, ncap * sizeof(*ns));
    if (!ns) return; /* stay at old size; the probe loop tolerates it */
    memset(ns, 0, ncap * sizeof(*ns));
    size_t moved = 0;
    for (size_t i = 0; i < ix->cap; i++) {
        struct leptris_attr_dir_entry e = ix->slots[i];
        if (!e.elem) continue;
        size_t j = attr_dir_slot(e.elem, ncap);
        while (ns[j].elem) j = (j + 1) & (ncap - 1);
        ns[j] = e;
        moved++;
    }
    ix->slots = ns; /* the old array is abandoned to the pool */
    ix->cap = ncap;
    ix->used = moved;
}

/* Publish `tbl` as `elem`'s record at `slot` (a found slot overwrites
 * — the rebuilt-table path replaces a poisoned record in place). */
static void attr_dir_put(struct leptris_document* doc,
                         struct leptris_attr_index* ix, LeptrisElement elem,
                         struct leptris_attr_table* tbl, size_t slot) {
    if (slot == (size_t)-1) return;   /* full and could not grow: unindexed */
    struct leptris_attr_dir_entry* e = &ix->slots[slot];
    if (!e->elem) ix->used++;
    e->elem = elem;
    e->tbl = tbl;
    if (attr_idx_gate_hit(ix->cap, ix->used)) {
        attr_dir_rehash_to(doc, ix, attr_idx_grow_cap(ix->cap, ix->used,
                                                      ATTR_DIR_GROW_FACTOR));
    }
}

/* A table is sound to serve only while its slot array exists (a
 * poisoned one is rebuilt, never probed). */
static inline struct leptris_attr_table* attr_tbl_live(
    struct leptris_attr_table* t) {
    return (t && t->slots) ? t : NULL;
}

/* The element's existing table — memo first, then the directory —
 * WITHOUT building one. NULL when the element has none (walk tier) or
 * its table is poisoned. remove_attribute is the caller. */
static struct leptris_attr_table* attr_tbl_existing(
    struct leptris_attr_index* ix, LeptrisElement elem) {
    struct leptris_attr_table* tbl = NULL;
    if (ix->memo_elem == elem) {
        tbl = ix->memo_tbl;
    } else {
        int found;
        attr_dir_probe(ix, elem, &tbl, &found);
        if (!found) tbl = NULL;
    }
    return attr_tbl_live(tbl);
}

/* The element's table, built on first touch: pre-sized once from the
 * chain length (threshold-crossing and parse-built chains never pay
 * the grow-by-carving chain on the fill pass) and filled with every
 * existing attr, so later probes are authoritative. Returns NULL when
 * the table cannot land (allocation failure) — the caller walks, and
 * nothing is memoized. */
static struct leptris_attr_table* attr_tbl_for(struct leptris_document* doc,
                                               struct leptris_attr_index* ix,
                                               LeptrisElement elem) {
    if (ix->memo_elem == elem && attr_tbl_live(ix->memo_tbl))
        return ix->memo_tbl;
    struct leptris_attr_table* tbl = NULL;
    int found;
    size_t slot = attr_dir_probe(ix, elem, &tbl, &found);
    if (found && attr_tbl_live(tbl)) {
        ix->memo_elem = elem;
        ix->memo_tbl = tbl;
        return tbl;
    }
    /* Fresh table: (n entries) at the 0.7 load gate need cap > 1.4n —
     * the 2x round-up covers it. */
    size_t n = 0;
    for (struct leptris_attribute* a = leptris_element_get_first_attribute(elem);
         a; a = leptris_attr_next(a)) n++;
    size_t want = ATTR_TBL_INIT_CAP;
    while (want < (n + 1) * 2) want <<= 1;
    struct leptris_attr_table* nt = attr_tbl_new(doc, want);
    if (!nt) return NULL;
    for (struct leptris_attribute* a = leptris_element_get_first_attribute(elem);
         a; a = leptris_attr_next(a)) {
        uint32_t key = attr_index_key(attr_cname(a), a->name_view.length);
        struct leptris_attribute* dummy;
        int f;
        size_t s = attr_tbl_probe(nt, key, &dummy, &f);
        if (!f) attr_tbl_put(doc, nt, key, a, s);
    }
    if (!attr_tbl_live(nt)) return NULL;   /* the fill could not land: walk */
    attr_dir_put(doc, ix, elem, nt, slot);
    ix->memo_elem = elem;
    ix->memo_tbl = nt;
    return nt;
}

/* O(1) duplicate check against the element's table. Returns the
 * existing attr or NULL; *insert_slot lets the caller record the new
 * attr without re-probing. A key collision with a different name falls
 * back to the chain walk, which is authoritative. */
static struct leptris_attribute* attr_tbl_lookup(
    struct leptris_attr_table* tbl, LeptrisElement elem, const char* name,
    size_t name_len, uint32_t key, size_t* insert_slot) {
    *insert_slot = (size_t)-1;
    struct leptris_attribute* hit = NULL;
    int found;
    size_t slot = attr_tbl_probe(tbl, key, &hit, &found);
    if (!found) {
        if (slot != (size_t)-1) *insert_slot = slot;
        return NULL;
    }
    /* Confirm with the string (hash collisions). */
    if (hit->name_view.length == name_len &&
        memcmp(attr_cname(hit), name, name_len) == 0) {
        return hit;
    }
    /* Collision with a different name: fall back to the walk. */
    return leptris_element_get_attribute_by_name(elem, name);
}

/* #2274: the inline-value decision through the word scan — 1 when the
 * value was stored INLINE (len <= MAX_INLINE, NUL inside the scan,
 * which is exactly the inline-able range + 1), 0 when the caller takes
 * the byte-pass / long-value path and computes vlen itself. */
static inline int attr_value_try_inline_word(struct leptris_attribute* a,
                                             const char* value) {
    uint64_t vw;
    if (!LEPTRIS_ATTR_VALUE_CAN_INLINE) return 0;
    if (!leptris_cstr_word8(value, &vw)) return 0;   /* 8+ bytes: not inline */
    size_t vlen = leptris_word8_len(vw);
    if (vlen > LEPTRIS_ATTR_VALUE_MAX_INLINE) return 0;
    leptris_attr_value_set_inline_word(a, vw, vlen);
    return 1;
}

/* #2535: the set-attribute fast lane — the programmatic-builder
 * shape (a short colon-free name and short value, a fresh attribute
 * on an indexed element with the tail cache warm, all mutation-block
 * cursors in range). The general path below is compiler-visible as a
 * callee, so every value live across its call was spilled and every
 * resolver probe, index probe and table put paid its own frame.
 * This lane reaches the same decisions with plain loads and stores
 * and no call at all:
 *   - doc by the call-free mutation resolver (the parse root carries
 *     its namebp backpointer, the #2535 stamp);
 *   - one word scan each for name and value (the colon probe rides
 *     the name word's zero-byte mask: the word is NUL-padded, and a
 *     padded byte is never ':');
 *   - the element's memoized attr table probed in place (a hit —
 *     the overwrite path — takes the general lane);
 *   - the attribute and name carved by cursor with both bound checks
 *     made before either cursor moves, the value stored inline, the
 *     list tail linked, the table slot written.
 * ANY precondition that does not hold before the first store hands
 * the whole call to set_attribute_general, which is the
 * authoritative implementation — the fast lane never leaves partial
 * state behind. */
static LEPTRIS_NOINLINE LeptrisStatus set_attribute_general(
    LeptrisElement elem, const char* name, const char* value);

/* #2535: the fast lane's document resolve — the mutation tier-1
 * namebp answer (the stateless doc backpointer stamped by the
 * mutation create path and by the parse-root stamp), folded with the
 * INDEXED-flag requirement into one base-header read: on
 * little-endian the header is [type][frozen:1|raw:1|eflags:6], so
 * type == ELEMENT (0) with NAME_BP (0x40) and ATTR_INDEXED (0x20)
 * set is (hdr & 0x60FF) == 0x6000. Big-endian builds keep the
 * fieldwise tests (bitfield order is implementation-defined).
 * elem is non-NULL by the caller's check. memo_tbl non-NULL implies
 * the document had a pool (the index directory is pool-carved and
 * refuses without one), so no separate pool test is needed. */
static inline struct leptris_document*
set_attr_fast_doc(LeptrisElement elem) {
#if LEPTRIS_HOST_BIG_ENDIAN == 0
    uint16_t hdr;
    memcpy(&hdr, elem, sizeof hdr);
    if ((hdr & 0x60FFu) != 0x6000u) return NULL;
#else
    if (((LeptrisNodeRef)elem)->type != LEPTRIS_NODE_TYPE_ELEMENT ||
        !leptris_elem_has_namebp(elem) ||
        !(elem->base.eflags & LEPTRIS_ATTR_INDEXED_FLAG))
        return NULL;
#endif
    if (elem->parent_off != 0) return NULL;
    int32_t off = elem->name_off;
    if (off == 0 || off == LEPTRIS_INT32_OVERFLOW_SENTINEL_H) return NULL;
    return ((struct leptris_document* const*)((char*)elem + off))[-1];
}

LeptrisStatus leptris_element_set_attribute(LeptrisElement elem,
                                            const char* name,
                                            const char* value) {
    if (!elem || !name) return LEPTRIS_ERROR_NULL_ARG;

    uint64_t nw;
    uint64_t vw;
    if (LEPTRIS_ATTR_VALUE_CAN_INLINE && value &&
        leptris_cstr_word8(name, &nw) &&
        !leptris_word8_zero_mask(nw ^ 0x3a3a3a3a3a3a3a3aULL) &&
        leptris_cstr_word8(value, &vw)) {
        size_t nlen = leptris_word8_len(nw);
        size_t vlen = leptris_word8_len(vw);
        struct leptris_document* doc = set_attr_fast_doc(elem);
        if (doc) {
            struct leptris_attr_index* ix = doc->attr_index;
            struct leptris_attr_table* t =
                (ix && ix->memo_elem == elem) ? ix->memo_tbl : NULL;
            if (t) {
                /* The raw word key; the 2-in-2^32 raw 0/1 keys are the
                 * EMPTY/TOMBSTONE slot words — the general lane nudges
                 * them. */
                uint32_t key = attr_index_key_word_raw(nw);
                if (key < 2) goto set_attr_slow;
                /* The attr_tbl_probe walk in place: EMPTY is the new
                 * name. A key match (duplicate, or a hash collision
                 * the general lane confirms by string) or a full
                 * table hands the whole call to the general lane. */
                size_t cap = t->cap;
                size_t mask = cap - 1;
                size_t slot = (size_t)key & mask;
                uint64_t w = t->slots[slot];
                if (w != ATTR_TBL_SLOT_EMPTY) {
                    size_t n;
                    for (n = 1; n < cap; n++) {
                        if (attr_slot_key(w) == key) break;
                        slot = (slot + 1) & mask;
                        w = t->slots[slot];
                        if (w == ATTR_TBL_SLOT_EMPTY) break;
                    }
                    if (n == cap || attr_slot_key(w) == key)
                        goto set_attr_slow;
                }
                /* The no-rehash half of attr_tbl_put's gate on the
                 * post-insert count (used + 1), at the default 50%
                 * load gate written without the multiply. It also
                 * keeps nvals under cap/2 below: nvals <= used.
                 * The cursor end tests are integer extents: the
                 * cursor/end pairs start NULL and are set together,
                 * so a NULL cursor yields 0 >= need (false). */
#if ATTR_IDX_LOAD_PCT == 50u
                if (t->used + 1 < t->cap / 2 &&
#else
                if (t->nvals < t->cap / 2 &&
                    (t->used + 1) * 100u <
                        t->cap * ATTR_IDX_LOAD_PCT &&
#endif
                    (uintptr_t)doc->mut_attr_cursor +
                            sizeof(struct leptris_attribute) <=
                        (uintptr_t)doc->mut_attr_end &&
                    (uintptr_t)doc->mut_name_cursor + 16u <=
                        (uintptr_t)doc->mut_name_end &&
                    doc->mut_attr_elem == elem) {
                    struct leptris_attribute* attr =
                        doc->mut_attr_cursor;
                    struct leptris_attribute* last =
                        doc->mut_attr_tail;
                    ptrdiff_t d = (char*)attr - (char*)last;
                    ptrdiff_t scaled = d >> 3;
                    if ((d & 7) == 0 && scaled > INT16_MIN &&
                        scaled <= INT16_MAX) {
                        /* Every precondition holds: no failing step
                         * from here — only the stores. The word stores
                         * are NUL-padded (the scan's word carries zero
                         * bytes past the NUL), so no trailing NUL
                         * store is needed. */
                        char* p = doc->mut_name_cursor + 8;
                        doc->mut_name_cursor += 16;
                        leptris_word8_store(p, nw);
                        doc->mut_attr_cursor = attr + 1;
                        attr->name_view.data = p;
                        attr->name_view.length = nlen;
                        attr->name_hash = 0;
                        attr->ns_cache_off = 0;
                        attr->next_cp = 0;
                        leptris_word8_store(attr->value.inline_value, vw);
                        attr->value.heap.length =
                            LEPTRIS_ATTR_VALUE_INLINE_BIT | vlen;
                        last->next_cp = (int16_t)scaled;
                        elem_attr_count_inc(elem);
                        doc->mut_attr_tail = attr;
                        t->vals[t->nvals] = attr;
                        t->slots[slot] = attr_slot_word(key, t->nvals);
                        t->nvals++;
                        t->used++;
                        return LEPTRIS_OK;
                    }
                }
            }
        }
    }
set_attr_slow:
    return set_attribute_general(elem, name, value);
}

static LEPTRIS_NOINLINE LeptrisStatus set_attribute_general(
        LeptrisElement elem, const char* name, const char* value) {
    if (!elem || !name) return LEPTRIS_ERROR_NULL_ARG;

    /* Mutation-path perf: skip the pool's string interning hash table
     * (TODO 106 Phase 1).  Interning deduplicates attribute NAMES that
     * recur across many elements during parsing; on the public mutation
     * path the user knows the attr is unique, and the hash lookup/insert
     * is pure overhead — ~200ns × N attrs.  Inline pool_alloc + memcpy
     * is faster than leptris_sv_to_cstr_pooled for this case. */

    /* Check if attribute already exists — O(1) via the element's own
     * attr index table (lazy build from the chain covers parse-created
     * attrs); no table (allocation failure) falls back to the list
     * walk. */
    /* #2274: one scan over the name answers its length, its ':' (the
     * ns side-cache gate below) and the index key — the three byte
     * passes this paid (len16's loop, the FNV loop, memchr) were most
     * of the insert path's remaining cost. A name of 8+ bytes takes the
     * byte-pass forms (set_short == 0). */
    uint64_t set_nw = 0;
    size_t set_name_len;
    const int set_short =
        leptris_cstr_word8(name, &set_nw) &&
        (set_name_len = leptris_word8_len(set_nw)) != (size_t)-1;
    if (!set_short) set_name_len = leptris_cstr_len16(name);
    uint32_t set_key = 0;
    /* #2255: the mutation tier — identical answers to get_document,
     * and the builder shape (the bench row's parse-built root
     * terminus) answers inline from the packed memo. */
    struct leptris_document* set_doc =
        leptris_element_get_document_mutation(elem);
    struct leptris_attr_table* set_tbl = NULL;
    size_t set_slot = (size_t)-1;
    struct leptris_attribute* existing;
    if (set_doc &&
        ((elem->base.eflags & LEPTRIS_ATTR_INDEXED_FLAG) != 0 ||
         elem->attr_count > ATTR_INDEX_WALK_MAX)) {
        /* Lane 18: the flag latches — attr_count saturates at 255
         * (#2394) and must never flip a high-attr element back to the
         * walk. */
        elem->base.eflags |= LEPTRIS_ATTR_INDEXED_FLAG;
        /* #2274: the element's own table — NULL when it cannot be
         * built (allocation failure), and the chain walk answers. */
        if (set_doc->pool) {
            struct leptris_attr_index* set_dir = attr_dir_get(set_doc);
            if (set_dir) set_tbl = attr_tbl_for(set_doc, set_dir, elem);
        }
        if (set_tbl) {
            /* attr_index_key with the scanned word already in hand. */
            set_key = set_short ? attr_index_key_word(set_nw)
                                : attr_index_hash(name, set_name_len);
            existing = attr_tbl_lookup(set_tbl, elem, name, set_name_len,
                                       set_key, &set_slot);
        } else {
            existing = leptris_dom_attr_find(elem, name, set_name_len);
        }
    } else {
        /* Walk-first (small elements): set_tbl stays NULL so the
         * insert below skips the index put too. */
        existing = leptris_dom_attr_find(elem, name, set_name_len);
    }
    if (existing) {
        /* Update existing attribute's value. One resolution (the
         * set_doc from the top of the function) — the old path
         * re-climbed get_document/get_pool twice per overwrite. */
        LeptrisMemoryPool* pool = set_doc ? set_doc->pool : NULL;

        if (value && attr_value_try_inline_word(existing, value)) {
            /* lane18 S1 through the word scan: small values store
             * INLINE in the slot — zero allocation per overwrite. Every
             * inline-able value ends inside the scan, so the long-value
             * paths below are 8+ bytes (or ILP32, which has no inline). */
            attr_set_entities(existing, 0);
            return LEPTRIS_OK;
        }
        if (pool) {
            /* Pool-allocated document: pool_strdup the new value (no
             * interning — see header comment).  Old value is pool-
             * allocated and reclaims when the pool frees. */
            if (value) {
                size_t vlen = leptris_cstr_len16(value);
                char* storage = (char*)leptris_pool_alloc(pool, vlen + 1);
                if (!storage) return LEPTRIS_ERROR_MEMORY;
                memcpy(storage, value, vlen);
                storage[vlen] = '\0';
                leptris_attr_value_set_heap(existing, leptris_sv_from_ptr(storage, vlen));
            } else {
                leptris_attr_value_set_heap(existing, leptris_sv_empty());
            }
            attr_set_entities(existing, 0);
        } else {
            /* No pool available: views into the caller's string
             * (fallback for edge cases — mutation API contract says
             * the value string must outlive the attribute here). */
            leptris_attr_value_set_heap(existing, value ? leptris_sv_from_cstr(value) : leptris_sv_empty());
            attr_set_entities(existing, 0);
        }
    } else {
        /* #2255 set-attr: the entry resolution above IS the doc —
         * the old pool probe re-climbed get_document and
         * get_pool->get_document twice more per new attribute
         * (~19% of the profiled row: three redundant resolver walks
         * on the two-thousand-distinct-names shape). get_pool is
         * exactly set_doc->pool-or-NULL, so the same decision falls
         * out of the value already in hand. */
        LeptrisMemoryPool* pool = set_doc ? set_doc->pool : NULL;
        if (!pool) {
            /* CRITICAL: No pool available - cannot allocate attributes without memory pool */
            return LEPTRIS_ERROR_MEMORY;
        }

        /* Round 22: struct from the per-doc attr bump block (adjacent
         * attrs keep cp16 next-edges in-range); strings from the name
         * block. Pool fallbacks preserve the never-fail contract. */
        struct leptris_attribute* attr = mut_attr_carve(set_doc);
        if (!attr) attr = (struct leptris_attribute*)leptris_pool_alloc(
            pool, sizeof(struct leptris_attribute));
        if (!attr) {
            return LEPTRIS_ERROR_MEMORY;
        }

        /* set_name_len (resolved above for the dup probe) IS this
         * name's length — no second strlen on the insert path. The
         * word scan, when it holds the whole name, is also the
         * copy: one store, NUL included. */
        size_t nlen = set_name_len;
        char* name_storage = set_short
                                 ? mut_str_carve_word8(set_doc, set_nw, nlen)
                                 : mut_str_carve(set_doc, name, nlen);
        if (!name_storage) {
            name_storage = (char*)leptris_pool_alloc(pool, nlen + 1);
            if (!name_storage) return LEPTRIS_ERROR_MEMORY;
            memcpy(name_storage, name, nlen);
            name_storage[nlen] = '\0';
        }
        attr->name_view = leptris_sv_from_ptr(name_storage, nlen);

        /* Name hash for O(1) lookup filtering (TODO 113; round 19:
         * 15-bit + entity flag share the field). LAZY — the parse
         * path's convention (direct_parse's lazy-hash sentinel): the
         * index key above is no longer an FNV whose low 15 bits could
         * be reused, and readers compute the cut once on first use via
         * attr_name_hash. Bit 15 clear = no entities, which is what
         * the old eager store left behind too. */
        attr->name_hash = 0;

        if (value && attr_value_try_inline_word(attr, value)) {
            /* lane18 S1 through the word scan: small new values inline
             * in the slot — no carve, no pool round-trip. */
        } else if (value) {
            /* 8+ bytes (every shorter value ended inside the scan), or
             * ILP32 where inline storage is unavailable. */
            size_t vlen = leptris_cstr_len16(value);
            char* value_storage = mut_str_carve(set_doc, value, vlen);
            if (!value_storage) {
                value_storage = (char*)leptris_pool_alloc(pool, vlen + 1);
                if (!value_storage) return LEPTRIS_ERROR_MEMORY;
                memcpy(value_storage, value, vlen);
                value_storage[vlen] = '\0';
            }
            leptris_attr_value_set_heap(
                attr, leptris_sv_from_ptr(value_storage, vlen));
        } else {
            leptris_attr_value_set_heap(attr, leptris_sv_empty());
        }

        attr->ns_cache_off = 0;  /* TODO 173 */
        leptris_attr_set_next(attr, NULL);

        /* leptris#1664: prefixed names get their ns side-cache at
         * creation (reserved prefixes then resolve on
         * declaration-free/mutation trees). #2274: the word scan
         * already knows whether a short name carries a ':' — memchr
         * runs only when it does. An edge colon separates nothing
         * (common/qname.h, leptris#2302). */
        {
            const char* colon = set_short
                ? (leptris_word8_has(set_nw, ':')
                       ? (const char*)memchr(name_storage, ':', nlen)
                       : NULL)
                : (const char*)memchr(name_storage, ':', nlen);
            if (leptris_qname_separates(name_storage, nlen, colon)) {
                struct leptris_memory_pool* spool =
                    leptris_element_get_pool(elem);
                struct leptris_attr_ns_cache* c =
                    (struct leptris_attr_ns_cache*)
                        (spool ? leptris_pool_alloc(spool, sizeof(*c))
                               : NULL);
                if (c) {
                    memset(c, 0, sizeof(*c));
                    size_t pl = (size_t)(colon - name_storage);
                    char* pfx = spool
                        ? (char*)leptris_pool_alloc(spool, pl + 1)
                        : NULL;
                    if (pfx) {
                        memcpy(pfx, name_storage, pl);
                        pfx[pl] = '\0';
                        c->prefix = pfx;
                    }
                    c->owner_elem = elem;
                    attr_set_ns_cache(attr, c);
                }
            }
        }

        /* Append via the doc-level attr-tail cache — O(1) for the
         * sequential case (the element struct carries no last-attr
         * edge by the 64-byte layout law; the walk is O(attr_count)
         * and made programmatic builds quadratic). */
        struct leptris_attribute* last =
            (set_doc && set_doc->mut_attr_elem == elem)
                ? set_doc->mut_attr_tail
                : leptris_elem_last_attribute(elem);
        if (last) {
            leptris_attr_set_next(last, attr);
        } else {
            leptris_elem_set_first_attribute(elem, attr);
        }
        leptris_elem_set_last_attribute(elem, attr);
        if (set_doc) {
            set_doc->mut_attr_elem = elem;
            set_doc->mut_attr_tail = attr;
        }

        elem_attr_count_inc(elem);

        if (set_tbl && set_slot != (size_t)-1) {
            attr_tbl_put(set_doc, set_tbl, set_key, attr, set_slot);
        }
    }

    return LEPTRIS_OK;
}

/**
 * Remove attribute (Public API)
 */
LeptrisStatus leptris_element_remove_attribute(LeptrisElement elem, const char* name) {
    if (!elem || !name) return LEPTRIS_ERROR_NULL_ARG;

    struct leptris_document* rm_doc = leptris_element_get_document(elem);

    struct leptris_attribute* attr = leptris_element_get_first_attribute(elem);
    struct leptris_attribute* prev = NULL;

    while (attr) {
        const char* attr_name = attr_cname(attr);

        int match = 0;
        if (attr_name) {
            match = (strcmp(attr_name, name) == 0);
        }

        if (match) {
            /* Found - remove from linked list */
            if (prev) {
                leptris_attr_set_next(prev, leptris_attr_next(attr));
            } else {
                /* Was first attribute - update first_attribute pointer */
                if (leptris_attr_next(attr)) {
                    leptris_element_set_first_attribute(elem, leptris_attr_next(attr));
                } else {
                    /* No more attributes */
                    leptris_element_set_first_attribute(elem, NULL);
                }
            }

            /* CRITICAL: Don't free pool-allocated attributes!
             * Attributes are allocated from the memory pool and will be freed
             * when the pool is destroyed. If we free() them here, we get undefined behavior.
             * Just decrement the count and let the pool handle cleanup. */

            /* CRITICAL: Don't free attribute strings!
             * Attributes created by parser or programmatically use pool allocation.
             * Pool-allocated strings cannot be individually freed - they will be
             * reclaimed when the entire document/pool is freed.
             * Trying to free() them here causes undefined behavior (Abort trap). */

            /* Tombstone the index slot: the attr memory stays valid
             * (pool-backed) but is detached — a later set_attribute
             * must not resurrect it. The element's table only exists
             * past the walk threshold; a walk-tier element has none. */
            if (rm_doc && rm_doc->mut_attr_elem == elem &&
                rm_doc->mut_attr_tail == attr) {
                rm_doc->mut_attr_elem = NULL;
                rm_doc->mut_attr_tail = NULL;
            }
            if (rm_doc && rm_doc->attr_index) {
                struct leptris_attr_table* rm_tbl =
                    attr_tbl_existing(rm_doc->attr_index, elem);
                if (rm_tbl) {
                    struct leptris_attribute* hit = NULL;
                    int found;
                    size_t slot = attr_tbl_probe(
                        rm_tbl, attr_index_key(name, strlen(name)),
                        &hit, &found);
                    /* Only the removed attr's own slot: a key collision
                     * with a different name owns its entry. */
                    if (found && hit == attr) attr_tbl_tombstone(rm_tbl, slot);
                }
            }

            if (elem->attr_count < 255) {
                elem->attr_count--;
            } else {
                /* #2394: saturated — recount the list after the unlink. */
                size_t n = 0;
                for (struct leptris_attribute* a =
                         leptris_element_get_first_attribute(elem);
                     a; a = leptris_attr_next(a))
                    n++;
                elem_attr_count_set(elem, n);
            }
                    return LEPTRIS_OK;
        }

        prev = attr;
        attr = leptris_attr_next(attr);
    }

    return LEPTRIS_ERROR_NOT_FOUND;  /* Attribute not found */
}

/* element.c: attach a namespace declaration node to the element's
 * list (takes ownership; the pooled deep-copy path builds its own
 * pooled declarations). */
int leptris_element_add_namespace(struct leptris_element* elem,
                                  struct leptris_namespace* ns);

/* #721: copy an element's namespace identity — the cached prefix and
 * namespace URI (the name is stored LOCAL; the prefix is a separate
 * cache slot) plus every xmlns:* declaration. Strings are duplicated
 * into the target pool (leptris_element_name_view shares the source
 * buffer cross-doc, and so do these). Call AFTER the copy is attached
 * or registered so get_pool/get_document resolve through the chain. */
/* #804 perf: pool-threaded core of copy_element_namespaces — the
 * deep copier already knows the pool; resolving it through the
 * parent chain (root-map walk + TLS) per element dominated subtree
 * duplication profiles. */
/* Returns 1 when any xmlns declaration was attached (the caller
 * sets the document's has_namespaces resolution gate). */
static int copy_element_namespaces_pooled(LeptrisElement copy,
                                          LeptrisElement source,
                                          LeptrisMemoryPool* pool,
                                          struct leptris_document* doc) {
    int any_decl = 0;
    if (!pool) return 0;
    /* #2294: the explicit-detach intent survives an adoption copy. */
    if (leptris_elem_ns_cleared(source))
        leptris_elem_set_ns_cleared(copy, 1);
    char* pfx = leptris_elem_prefix(source);
    if (pfx) {
        LeptrisStringView pv = leptris_sv_from_cstr(pfx);
        leptris_elem_set_prefix_doc(
            copy, leptris_sv_to_cstr_pooled(&pv, pool), pool, doc);
    }
    char* uri = leptris_elem_ns_uri(source);
    if (uri) {
        LeptrisStringView uv = leptris_sv_from_cstr(uri);
        leptris_elem_set_ns_uri_doc(
            copy, leptris_sv_to_cstr_pooled(&uv, pool), pool, doc);
    }
    for (int i = 0;; i++) {
        const char* np = leptris_element_namespace_decl_prefix(source, i);
        const char* nu = leptris_element_namespace_decl_uri(source, i);
        if (!nu) break;
        /* Pool-owned declaration linked through the THREADED pool.
         * The public leptris_element_add_namespace re-resolves the
         * pool via get_document — the detached copy is NOT
         * root-registered mid-recursion, so that path silently
         * dropped every declaration (#812) or heap-leaked (the
         * mutator's fallback, PR #806). The head accessor is the
         * same one add_namespace writes. */
        const char* norm = (np && !*np) ? NULL : np;
        struct leptris_namespace* ns =
            leptris_namespace_new_pooled(norm, nu, pool);
        if (!ns) break;
        ns->next = NULL;
        struct leptris_namespace** head =
            leptris_elem_namespaces_ptr_doc(copy, pool, doc);
        if (!head) break;
        if (!*head) {
            *head = ns;
        } else {
            struct leptris_namespace* tail = *head;
            while (tail->next) tail = tail->next;
            tail->next = ns;
        }
        any_decl = 1;
    }
    return any_decl;
}

static void copy_element_namespaces(LeptrisElement copy, LeptrisElement source,
                                    LeptrisElement parent) {
    LeptrisMemoryPool* pool = leptris_element_get_pool(parent);
    if (!pool) return;
    copy_element_namespaces_pooled(copy, source, pool,
                                   leptris_element_get_document(parent));
}

/**
 * Append copy of element (Public API)
 */
LeptrisElement leptris_element_append_copy(LeptrisElement parent, LeptrisElement source) {
    if (!parent || !source) return NULL;

    /* CRITICAL: Check document pointer FIRST before any other access!
     * Use volatile to prevent compiler from reordering this check. */
    volatile struct leptris_document* parent_doc = leptris_element_get_document(parent);
    if (!parent_doc) {
        return NULL;
    }

    if (!parent_doc->pool) {
        return NULL;
    }

    /* Verify source has document too */
    if (!leptris_element_get_document(source)) {
        return NULL;  /* Source element must have a document */
    }

    /* Get source name as StringView (zero-copy, O(1) access) */
    LeptrisStringView name_view = leptris_element_name_view(source);
    if (leptris_sv_is_empty(&name_view)) return NULL;

    /* Check if this is a cross-document copy */
    int is_cross_doc = (leptris_element_get_document(source) != leptris_element_get_document(parent));

    /* For cross-document copies, we need to copy the name string data
     * because the StringView points to the source document's XML buffer */
    LeptrisStringView name_copy_view = name_view;  /* Default: use original StringView */
    if (is_cross_doc) {
        /* Double-check that target pool is valid before allocating */
        if (!leptris_element_get_pool(parent)) {
            return NULL;  /* Pool became NULL somehow */
        }

        /* Allocate and copy name string to target document's pool */
        char* name_copy = leptris_sv_to_cstr_pooled(&name_view, leptris_element_get_pool(parent));
        if (!name_copy) return NULL;
        name_copy_view = leptris_sv_from_cstr(name_copy);
    }

    /* Fast path: Simple element (no attributes, no children) - skip all loops */
    if (!leptris_element_get_first_attribute(source) && !leptris_elem_first_child(source)) {
        LeptrisElement copy = leptris_element_create_with_view(name_copy_view, leptris_element_get_pool(parent));
        if (!copy) return NULL;
        if (leptris_element_append_child(parent, copy) != LEPTRIS_OK) {
            return NULL;
        }
        /* #721: namespaces — after append_child so pool/doc lookups
         * resolve through the parent chain. A bare <p:c/> takes this
         * path and must keep its binding. */
        copy_element_namespaces(copy, source, parent);
        return copy;
    }

    /* Create new element with StringView (no C string conversion!) */
    LeptrisElement copy = leptris_element_create_with_view(name_copy_view, leptris_element_get_pool(parent));
    if (!copy) return NULL;

    /* TODO 155 Phase A: register copy as a temporary root so recursive
     * child-copy calls can reach the pool via leptris_element_get_pool. */
    leptris_root_doc_register(copy, leptris_element_get_document(parent));

    /* #721: namespaces — after registration so the internal
     * accessors can allocate the ns_cache through the pool. */
    copy_element_namespaces(copy, source, parent);

    /* Copy attributes - optimized: direct StringView copy when same document */
    size_t attr_count = leptris_element_attribute_count(source);
    for (size_t i = 0; i < attr_count; i++) {
        struct leptris_attribute* attr = leptris_element_get_attribute_by_index(source, i);
        if (attr && !leptris_sv_is_empty(&attr->name_view)) {
            LeptrisStringView attr_name_view = attr->name_view;
            LeptrisStringView attr_value_view = leptris_attr_value_sv(attr);

            /* For cross-document copies, copy the attribute string data */
            if (is_cross_doc) {
                /* Double-check that target pool is valid */
                if (!leptris_element_get_pool(parent)) {
                    continue;  /* Skip this attribute if pool is invalid */
                }

                char* name_copy = leptris_sv_to_cstr_pooled(&attr->name_view, leptris_element_get_pool(parent));
                LeptrisStringView av_ = leptris_attr_value_sv(attr);
                char* value_copy =
                    leptris_sv_to_cstr_pooled(&av_, leptris_element_get_pool(parent));
                if (!name_copy || !value_copy) {
                    /* Allocation failed - skip this attribute */
                    if (name_copy) /* Nothing to free, pool-allocated */
                    if (value_copy) /* Nothing to free, pool-allocated */
                    continue;
                }
                attr_name_view = leptris_sv_from_cstr(name_copy);
                attr_value_view = leptris_sv_from_cstr(value_copy);
            }

            /* Use pool-based fast path if available, otherwise fallback to set_attribute
             * Pool path is 2-3x faster (no hash lookup, no string conversion) */
            if (leptris_element_get_pool(parent)) {
                leptris_element_add_attribute(copy, attr_name_view, attr_value_view, leptris_element_get_pool(parent));
            } else {
                /* Fallback: C-string API (views are always valid C
                 * strings under the single representation). */
                const char* attr_name = attr_cname(attr);
                const char* attr_value = attr_cvalue(attr);
                if (attr_name && attr_value) {
                    leptris_element_set_attribute(copy, attr_name, attr_value);
                }
            }
        }
    }

    /* Copy children recursively */
    LeptrisElement child = (LeptrisElement)leptris_elem_first_child(source);

    /* SAFETY: Verify child pointer is valid before accessing.
     * Small values like 0x4 indicate memory corruption or uninitialized fields. */
    while (child) {
        /* Check if pointer looks valid (not obviously corrupted)
         * Values less than 0x1000 are likely invalid pointers or offsets */
        if ((uintptr_t)child < 0x1000) {
            /* Invalid pointer - skip this child to prevent crash */
            break;
        }

        /* Additional safety: Check if pointer points to readable memory
         * by verifying the type field is within valid range */
        LeptrisNode* child_node = (LeptrisNode*)child;

        if (child_node->type < LEPTRIS_NODE_TYPE_ELEMENT ||
            child_node->type > LEPTRIS_NODE_TYPE_DOCTYPE) {
            /* Invalid type field - likely corrupted or pointing to wrong memory */
            break;
        }

        if (child_node->type == LEPTRIS_NODE_TYPE_ELEMENT) {
            /* Recursively copy element child */
            leptris_element_append_copy(copy, child);
        } else if (child_node->type == LEPTRIS_NODE_TYPE_TEXT) {
            LeptrisTextNode* text = (LeptrisTextNode*)child;
            /* SAFETY: Verify text pointer is valid before accessing content */
            if ((uintptr_t)text > 0x1000) {
                LeptrisTextNode* text_copy = leptris_text_create(leptris_textnode_content(text),
                    text->content_len,
                    leptris_element_get_pool(copy),
                    leptris_element_get_document(copy));
                if (text_copy) {
                    leptris_element_append_child_internal(copy, (LeptrisNode*)text_copy);
                }
            }
        } else if (child_node->type == LEPTRIS_NODE_TYPE_CDATA) {
            LeptrisCDATANode* cdata = (LeptrisCDATANode*)child;
            if ((uintptr_t)cdata > 0x1000) {
                LeptrisCDATANode* cdata_copy = leptris_cdata_create(cdata->content,
                    cdata->content ? strlen(cdata->content) : 0,
                    leptris_element_get_pool(copy));
                if (cdata_copy) {
                    leptris_element_append_child_internal(copy, (LeptrisNode*)cdata_copy);
                }
            }
        }
        /* COMMENT and PI children copy too (issue #696 — the copy
         * loop used to drop them silently at every level). */
        else if (child_node->type == LEPTRIS_NODE_TYPE_COMMENT) {
            LeptrisCommentNode* cm = (LeptrisCommentNode*)child;
            if ((uintptr_t)cm > 0x1000 && cm->content) {
                LeptrisCommentNode* cc = leptris_comment_create(
                    cm->content, strlen(cm->content),
                    leptris_element_get_pool(copy));
                if (cc)
                    leptris_element_append_child_internal(copy,
                                                          (LeptrisNode*)cc);
            }
        } else if (child_node->type == LEPTRIS_NODE_TYPE_PI) {
            LeptrisPINode* pi = (LeptrisPINode*)child;
            if ((uintptr_t)pi > 0x1000) {
                LeptrisPINode* pc = leptris_pi_create(
                    pi->target, pi->target ? strlen(pi->target) : 0,
                    pi->data ? pi->data : "",
                    pi->data ? strlen(pi->data) : 0,
                    leptris_element_get_pool(copy));
                if (pc)
                    leptris_element_append_child_internal(copy,
                                                          (LeptrisNode*)pc);
            }
        } else if (child_node->type == LEPTRIS_NODE_TYPE_ENTITY_REF) {
            LeptrisEntityRefNode* er = (LeptrisEntityRefNode*)child;
            if (er->name) {
                LeptrisEntityRefNode* ec = leptris_entity_ref_create(
                    er->name, strlen(er->name),
                    leptris_element_get_pool(copy));
                if (ec)
                    leptris_element_append_child_internal(copy,
                                                          (LeptrisNode*)ec);
            }
        }

        /* CRITICAL FIX: Get next sibling using generic accessor
         * The child variable is declared as LeptrisElement but might actually
         * point to a text node or other node type. Each node type has next_sibling
         * at a different offset, so we must use the generic accessor.
         * Note: child_node is already declared above at line 598 */
        LeptrisNode* next = leptris_node_get_next_sibling(child_node);
        if (!next) {
            /* No more siblings */
            break;
        }
        child = (LeptrisElement)next;
    }

    /* Append to parent */
    if (leptris_element_append_child(parent, copy) != LEPTRIS_OK) {
        /* Note: copy is pool-allocated, will be freed with document */
        return NULL;
    }

    return copy;
}

/**
 * Prepend copy of element (Public API)
 */
LeptrisElement leptris_element_prepend_copy(LeptrisElement parent, LeptrisElement source) {
    if (!parent || !source) return NULL;

    /* Get source name as StringView (zero-copy, O(1) access) */
    LeptrisStringView name_view = leptris_element_name_view(source);
    if (leptris_sv_is_empty(&name_view)) return NULL;

    /* Check if this is a cross-document copy */
    int is_cross_doc = (leptris_element_get_document(source) != leptris_element_get_document(parent));

    /* For cross-document copies, we need to copy the name string data
     * because the StringView points to the source document's XML buffer */
    LeptrisStringView name_copy_view = name_view;  /* Default: use original StringView */
    if (is_cross_doc) {
        /* Allocate and copy name string to target document's pool */
        char* name_copy = leptris_sv_to_cstr_pooled(&name_view, leptris_element_get_pool(parent));
        if (!name_copy) return NULL;
        name_copy_view = leptris_sv_from_cstr(name_copy);
    }

    /* Fast path: Simple element (no attributes, no children) */
    if (!leptris_element_get_first_attribute(source) && !leptris_elem_first_child(source)) {
        LeptrisElement copy = leptris_element_create_with_view(name_copy_view, leptris_element_get_pool(parent));
        if (!copy) return NULL;
        if (leptris_element_prepend_child(parent, copy) != LEPTRIS_OK) {
            return NULL;
        }
        return copy;
    }

    /* Create new element with StringView (no C string conversion!) */
    LeptrisElement copy = leptris_element_create_with_view(name_copy_view, leptris_element_get_pool(parent));
    if (!copy) return NULL;

    /* TODO 155 Phase A: register copy as a temporary root so recursive
     * child-copy calls can reach the pool via leptris_element_get_pool. */
    leptris_root_doc_register(copy, leptris_element_get_document(parent));

    /* Copy attributes - optimized: direct StringView copy when same document */
    size_t attr_count = leptris_element_attribute_count(source);
    for (size_t i = 0; i < attr_count; i++) {
        struct leptris_attribute* attr = leptris_element_get_attribute_by_index(source, i);
        if (attr && !leptris_sv_is_empty(&attr->name_view)) {
            LeptrisStringView attr_name_view = attr->name_view;
            LeptrisStringView attr_value_view = leptris_attr_value_sv(attr);

            /* For cross-document copies, copy the attribute string data */
            if (is_cross_doc) {
                char* name_copy = leptris_sv_to_cstr_pooled(&attr->name_view, leptris_element_get_pool(parent));
                LeptrisStringView av_ = leptris_attr_value_sv(attr);
                char* value_copy =
                    leptris_sv_to_cstr_pooled(&av_, leptris_element_get_pool(parent));
                if (!name_copy || !value_copy) {
                    /* Allocation failed - skip this attribute */
                    if (name_copy) /* Nothing to free, pool-allocated */
                    if (value_copy) /* Nothing to free, pool-allocated */
                    continue;
                }
                attr_name_view = leptris_sv_from_cstr(name_copy);
                attr_value_view = leptris_sv_from_cstr(value_copy);
            }

            /* Use pool-based fast path if available, otherwise fallback to set_attribute
             * Pool path is 2-3x faster (no hash lookup, no string conversion) */
            if (leptris_element_get_pool(parent)) {
                leptris_element_add_attribute(copy, attr_name_view, attr_value_view, leptris_element_get_pool(parent));
            } else {
                /* Fallback: C-string API (views are always valid C
                 * strings under the single representation). */
                const char* attr_name = attr_cname(attr);
                const char* attr_value = attr_cvalue(attr);
                if (attr_name && attr_value) {
                    leptris_element_set_attribute(copy, attr_name, attr_value);
                }
            }
        }
    }

    /* Copy children recursively */
    LeptrisElement child = (LeptrisElement)leptris_elem_first_child(source);
    while (child) {
        LeptrisNode* child_node = (LeptrisNode*)child;
        if (child_node->type == LEPTRIS_NODE_TYPE_ELEMENT) {
            /* Recursively copy element child */
            leptris_element_append_copy(copy, child);
        } else if (child_node->type == LEPTRIS_NODE_TYPE_TEXT) {
            LeptrisTextNode* text = (LeptrisTextNode*)child;
            LeptrisTextNode* text_copy = leptris_text_create(leptris_textnode_content(text),
                text->content_len,
                leptris_element_get_pool(copy),
                leptris_element_get_document(copy));
            if (text_copy) {
                leptris_element_append_child_internal(copy, (LeptrisNode*)text_copy);
            }
        }
        /* Use generic accessor to get next sibling - child might be any node type */
        LeptrisNode* next = leptris_node_get_next_sibling(child_node);
        if (!next) break;
        child = (LeptrisElement)next;
    }

    /* Prepend to parent */
    if (leptris_element_prepend_child(parent, copy) != LEPTRIS_OK) {
        return NULL;
    }

    return copy;
}

/**
 * Insert copy after sibling (Public API)
 */
LeptrisElement leptris_element_insert_copy_after(LeptrisElement sibling, LeptrisElement source) {
    if (!sibling || !source) return NULL;

    /* Get parent of sibling */
    LeptrisElement parent = leptris_element_parent(sibling);
    if (!parent) return NULL;

    /* Get source name as StringView (zero-copy, O(1) access) */
    LeptrisStringView name_view = leptris_element_name_view(source);
    if (leptris_sv_is_empty(&name_view)) return NULL;

    /* Check if this is a cross-document copy */
    int is_cross_doc = (leptris_element_get_document(source) != leptris_element_get_document(parent));

    /* For cross-document copies, we need to copy the name string data
     * because the StringView points to the source document's XML buffer */
    LeptrisStringView name_copy_view = name_view;  /* Default: use original StringView */
    if (is_cross_doc) {
        /* Allocate and copy name string to target document's pool */
        char* name_copy = leptris_sv_to_cstr_pooled(&name_view, leptris_element_get_pool(parent));
        if (!name_copy) return NULL;
        name_copy_view = leptris_sv_from_cstr(name_copy);
    }

    /* Fast path: Simple element (no attributes, no children) */
    if (!leptris_element_get_first_attribute(source) && !leptris_elem_first_child(source)) {
        LeptrisElement copy = leptris_element_create_with_view(name_copy_view, leptris_element_get_pool(parent));
        if (!copy) return NULL;
        if (leptris_element_insert_after(sibling, copy) != LEPTRIS_OK) {
            return NULL;
        }
        return copy;
    }

    /* Create new element with StringView (no C string conversion!) */
    LeptrisElement copy = leptris_element_create_with_view(name_copy_view, leptris_element_get_pool(parent));
    if (!copy) return NULL;

    /* TODO 155 Phase A: register copy as a temporary root so recursive
     * child-copy calls can reach the pool via leptris_element_get_pool. */
    leptris_root_doc_register(copy, leptris_element_get_document(parent));

    /* Copy attributes - optimized: direct StringView copy when same document */
    size_t attr_count = leptris_element_attribute_count(source);
    for (size_t i = 0; i < attr_count; i++) {
        struct leptris_attribute* attr = leptris_element_get_attribute_by_index(source, i);
        if (attr && !leptris_sv_is_empty(&attr->name_view)) {
            LeptrisStringView attr_name_view = attr->name_view;
            LeptrisStringView attr_value_view = leptris_attr_value_sv(attr);

            /* For cross-document copies, copy the attribute string data */
            if (is_cross_doc) {
                char* name_copy = leptris_sv_to_cstr_pooled(&attr->name_view, leptris_element_get_pool(parent));
                LeptrisStringView av_ = leptris_attr_value_sv(attr);
                char* value_copy =
                    leptris_sv_to_cstr_pooled(&av_, leptris_element_get_pool(parent));
                if (!name_copy || !value_copy) {
                    /* Allocation failed - skip this attribute */
                    if (name_copy) /* Nothing to free, pool-allocated */
                    if (value_copy) /* Nothing to free, pool-allocated */
                    continue;
                }
                attr_name_view = leptris_sv_from_cstr(name_copy);
                attr_value_view = leptris_sv_from_cstr(value_copy);
            }

            /* Use pool-based fast path if available, otherwise fallback to set_attribute
             * Pool path is 2-3x faster (no hash lookup, no string conversion) */
            if (leptris_element_get_pool(parent)) {
                leptris_element_add_attribute(copy, attr_name_view, attr_value_view, leptris_element_get_pool(parent));
            } else {
                /* Fallback: C-string API (views are always valid C
                 * strings under the single representation). */
                const char* attr_name = attr_cname(attr);
                const char* attr_value = attr_cvalue(attr);
                if (attr_name && attr_value) {
                    leptris_element_set_attribute(copy, attr_name, attr_value);
                }
            }
        }
    }

    /* Copy children recursively */
    LeptrisElement child = (LeptrisElement)leptris_elem_first_child(source);
    while (child) {
        LeptrisNode* child_node = (LeptrisNode*)child;
        if (child_node->type == LEPTRIS_NODE_TYPE_ELEMENT) {
            /* Recursively copy element child */
            leptris_element_append_copy(copy, child);
        } else if (child_node->type == LEPTRIS_NODE_TYPE_TEXT) {
            LeptrisTextNode* text = (LeptrisTextNode*)child;
            LeptrisTextNode* text_copy = leptris_text_create(leptris_textnode_content(text),
                text->content_len,
                leptris_element_get_pool(copy),
                leptris_element_get_document(copy));
            if (text_copy) {
                leptris_element_append_child_internal(copy, (LeptrisNode*)text_copy);
            }
        }
        /* Use generic accessor to get next sibling - child might be any node type */
        LeptrisNode* next = leptris_node_get_next_sibling(child_node);
        if (!next) break;
        child = (LeptrisElement)next;
    }

    /* Insert after sibling */
    if (leptris_element_insert_after(sibling, copy) != LEPTRIS_OK) {
        return NULL;
    }

    return copy;
}

/**
 * Insert copy before sibling (Public API)
 */
LeptrisElement leptris_element_insert_copy_before(LeptrisElement sibling, LeptrisElement source) {
    if (!sibling || !source) return NULL;

    /* Get parent of sibling */
    LeptrisElement parent = leptris_element_parent(sibling);
    if (!parent) return NULL;

    /* Get source name as StringView (zero-copy, O(1) access) */
    LeptrisStringView name_view = leptris_element_name_view(source);
    if (leptris_sv_is_empty(&name_view)) return NULL;

    /* Check if this is a cross-document copy */
    int is_cross_doc = (leptris_element_get_document(source) != leptris_element_get_document(parent));

    /* For cross-document copies, we need to copy the name string data
     * because the StringView points to the source document's XML buffer */
    LeptrisStringView name_copy_view = name_view;  /* Default: use original StringView */
    if (is_cross_doc) {
        /* Allocate and copy name string to target document's pool */
        char* name_copy = leptris_sv_to_cstr_pooled(&name_view, leptris_element_get_pool(parent));
        if (!name_copy) return NULL;
        name_copy_view = leptris_sv_from_cstr(name_copy);
    }

    /* Fast path: Simple element (no attributes, no children) */
    if (!leptris_element_get_first_attribute(source) && !leptris_elem_first_child(source)) {
        LeptrisElement copy = leptris_element_create_with_view(name_copy_view, leptris_element_get_pool(parent));
        if (!copy) return NULL;
        if (leptris_element_insert_before(sibling, copy) != LEPTRIS_OK) {
            return NULL;
        }
        return copy;
    }

    /* Create new element with StringView (no C string conversion!) */
    LeptrisElement copy = leptris_element_create_with_view(name_copy_view, leptris_element_get_pool(parent));
    if (!copy) return NULL;

    /* TODO 155 Phase A: register copy as a temporary root so recursive
     * child-copy calls can reach the pool via leptris_element_get_pool. */
    leptris_root_doc_register(copy, leptris_element_get_document(parent));

    /* Copy attributes - optimized: direct StringView copy when same document */
    size_t attr_count = leptris_element_attribute_count(source);
    for (size_t i = 0; i < attr_count; i++) {
        struct leptris_attribute* attr = leptris_element_get_attribute_by_index(source, i);
        if (attr && !leptris_sv_is_empty(&attr->name_view)) {
            LeptrisStringView attr_name_view = attr->name_view;
            LeptrisStringView attr_value_view = leptris_attr_value_sv(attr);

            /* For cross-document copies, copy the attribute string data */
            if (is_cross_doc) {
                char* name_copy = leptris_sv_to_cstr_pooled(&attr->name_view, leptris_element_get_pool(parent));
                LeptrisStringView av_ = leptris_attr_value_sv(attr);
                char* value_copy =
                    leptris_sv_to_cstr_pooled(&av_, leptris_element_get_pool(parent));
                if (!name_copy || !value_copy) {
                    /* Allocation failed - skip this attribute */
                    if (name_copy) /* Nothing to free, pool-allocated */
                    if (value_copy) /* Nothing to free, pool-allocated */
                    continue;
                }
                attr_name_view = leptris_sv_from_cstr(name_copy);
                attr_value_view = leptris_sv_from_cstr(value_copy);
            }

            /* Use pool-based fast path if available, otherwise fallback to set_attribute
             * Pool path is 2-3x faster (no hash lookup, no string conversion) */
            if (leptris_element_get_pool(parent)) {
                leptris_element_add_attribute(copy, attr_name_view, attr_value_view, leptris_element_get_pool(parent));
            } else {
                /* Fallback: C-string API (views are always valid C
                 * strings under the single representation). */
                const char* attr_name = attr_cname(attr);
                const char* attr_value = attr_cvalue(attr);
                if (attr_name && attr_value) {
                    leptris_element_set_attribute(copy, attr_name, attr_value);
                }
            }
        }
    }

    /* Copy children recursively */
    LeptrisElement child = (LeptrisElement)leptris_elem_first_child(source);
    while (child) {
        LeptrisNode* child_node = (LeptrisNode*)child;
        if (child_node->type == LEPTRIS_NODE_TYPE_ELEMENT) {
            /* Recursively copy element child */
            leptris_element_append_copy(copy, child);
        } else if (child_node->type == LEPTRIS_NODE_TYPE_TEXT) {
            LeptrisTextNode* text = (LeptrisTextNode*)child;
            LeptrisTextNode* text_copy = leptris_text_create(leptris_textnode_content(text),
                text->content_len,
                leptris_element_get_pool(copy),
                leptris_element_get_document(copy));
            if (text_copy) {
                leptris_element_append_child_internal(copy, (LeptrisNode*)text_copy);
            }
        }
        /* Use generic accessor to get next sibling - child might be any node type */
        LeptrisNode* next = leptris_node_get_next_sibling(child_node);
        if (!next) break;
        child = (LeptrisElement)next;
    }

    /* Insert before sibling */
    if (leptris_element_insert_before(sibling, copy) != LEPTRIS_OK) {
        return NULL;
    }

    return copy;
}


/**
 * Remove all children (Public API) - Alias for remove_all_children
 */
LeptrisStatus leptris_element_remove_children(LeptrisElement elem) {
    return leptris_element_remove_all_children(elem);
}

/* ============================================================================
 * Bulk Allocation for Subtree Copy (Task 40)
 * ============================================================================ */

/**
 * Internal: Build a map from source elements to pre-allocated copies
 *
 * This is used during bulk copy to link elements without knowing their
 * final addresses ahead of time. We allocate space for the map, then
 * build it while copying.
 *
 * @param pool Memory pool for allocations
 * @param count Number of elements in subtree
 * @return Pointer to element array, or NULL on failure
 */
static LeptrisElement* leptris_element_create_copy_map(LeptrisMemoryPool* pool, size_t count) {
    if (!pool || count == 0) return NULL;
    return (LeptrisElement*)leptris_pool_alloc(pool, sizeof(LeptrisElement) * count);
}

/**
 * Internal: Copy subtree using pre-allocated elements (bulk allocation)
 *
 * This function assumes elements have already been allocated and stored
 * in the copy_map array. It initializes each element and builds parent-child
 * relationships.
 *
 * @param parent_copy Parent element to attach copies to
 * @param source Source element to copy
 * @param copy_map Array of pre-allocated element copies
 * @param copy_index Pointer to current index in copy_map (updated during traversal)
 * @param pool Memory pool for additional allocations (attributes, strings)
 * @return The copy of the source element, or NULL on failure
 */
static LeptrisElement leptris_element_copy_subtree_bulk_internal(
    LeptrisElement parent_copy,
    LeptrisElement source,
    LeptrisElement* copy_map,
    size_t* copy_index,
    LeptrisMemoryPool* pool,
    struct leptris_document* doc
) {
    if (!source || !copy_map || !copy_index) return NULL;

    /* Get current index and advance for children */
    size_t this_index = *copy_index;
    (*copy_index)++;

    LeptrisElement copy = copy_map[this_index];
    if (!copy) return NULL;

    /* Initialize the copy element with minimal memset (only what we need) */
    memset(copy, 0, sizeof(struct leptris_element));

    /* Copy base node type */
    copy->base.type = LEPTRIS_NODE_TYPE_ELEMENT;

    /* name_view removed (TODO 90) — name is already pool-strdup'd
     * by create_with_view during the deep_copy_element call above. */

    /* Copy prefix and namespace as StringView (TODO 90) */
    /* prefix_view removed (TODO 90) — prefix is copied as char* below */;
    /* Phase 2e-B: copy namespace_uri through ns_cache. */
    {
        char* src_uri = leptris_elem_ns_uri(source);
        if (src_uri) {
            LeptrisMemoryPool* p = leptris_element_get_pool(copy);
            leptris_elem_set_ns_uri_doc(copy, src_uri, p, doc);
        }
    }

    /* Set parent pointer */
    leptris_elem_set_parent(copy, parent_copy);

    /* Copy attributes */
    copy->attr_count = source->attr_count;

    /* Copy attribute linked list - we need to allocate attributes individually
     * since they're stored as a compact pointer linked list */
    struct leptris_attribute* src_attr = leptris_element_get_first_attribute(source);
    struct leptris_attribute* prev_dst_attr = NULL;

    while (src_attr) {
        /* Allocate attribute from pool */
        struct leptris_attribute* dst_attr = (struct leptris_attribute*)leptris_pool_alloc(pool, sizeof(struct leptris_attribute));
        if (!dst_attr) break;

        /* Initialize attribute */
        memset(dst_attr, 0, sizeof(struct leptris_attribute));

        /* Owned copies in the DESTINATION pool (single representation,
         * round 4): the source's views may point into the source
         * document's buffer, which can be freed before this copy. */
        if (!leptris_sv_is_empty(&src_attr->name_view)) {
            char* n = leptris_pool_strdup(pool, src_attr->name_view.data);
            if (n) dst_attr->name_view = leptris_sv_from_cstr(n);
        }
        LeptrisStringView svv_ = leptris_attr_value_sv(src_attr);
        if (!leptris_sv_is_empty(&svv_)) {
            char* v = leptris_pool_strdup(pool, leptris_attr_value_sv(src_attr).data);
            if (v) leptris_attr_value_set_heap(dst_attr, leptris_sv_from_cstr(v));
        }
        dst_attr->name_hash = src_attr->name_hash;  /* hash + entity flag */
        dst_attr->ns_cache_off = 0;  /* set below if source has cache */

        /* Copy namespace cache if present (TODO 173). */
        struct leptris_attr_ns_cache* src_ns = attr_get_ns_cache(src_attr);
        if (src_ns) {
            struct leptris_attr_ns_cache* dst_ns =
                (struct leptris_attr_ns_cache*)leptris_pool_alloc(
                    pool, sizeof(struct leptris_attr_ns_cache));
            if (dst_ns) {
                dst_ns->prefix_view = src_ns->prefix_view;
                dst_ns->namespace_uri_view = src_ns->namespace_uri_view;
                dst_ns->prefix = src_ns->prefix
                    ? leptris_pool_strdup(pool, src_ns->prefix) : NULL;
                dst_ns->namespace_uri = src_ns->namespace_uri
                    ? leptris_pool_strdup(pool, src_ns->namespace_uri) : NULL;
                attr_set_ns_cache(dst_attr, dst_ns);
            }
        }

        /* Entity flag: already carried in the copied name_hash
         * (bit 15, round 19). */

        /* Link to previous attribute or set as first attribute */
        if (!prev_dst_attr) {
            leptris_elem_set_first_attribute(copy, dst_attr);
        } else {
            leptris_attr_set_next(prev_dst_attr, dst_attr);
        }
        leptris_elem_set_last_attribute(copy, dst_attr);
        prev_dst_attr = dst_attr;
        src_attr = leptris_attr_next(src_attr);
    }

    /* Copy children recursively and link them */
    LeptrisElement first_child = NULL;
    LeptrisElement last_child = NULL;

    LeptrisElement child = (LeptrisElement)leptris_elem_first_child(source);
    while (child) {
        LeptrisNode* child_node = (LeptrisNode*)child;

        if (child_node->type == LEPTRIS_NODE_TYPE_ELEMENT) {
            /* Recursively copy element child using bulk allocation */
            LeptrisElement child_copy = leptris_element_copy_subtree_bulk_internal(
                copy, child, copy_map, copy_index, pool, doc
            );

            if (child_copy) {
                /* Link to parent's child list */
                if (!first_child) {
                    first_child = child_copy;
                }
                last_child = child_copy;
            }
        } else if (child_node->type == LEPTRIS_NODE_TYPE_TEXT) {
            /* Copy text node (not bulk-allocated) */
            LeptrisTextNode* text = (LeptrisTextNode*)child;
            LeptrisTextNode* text_copy = leptris_text_create(leptris_textnode_content(text),
                text->content_len,
                leptris_element_get_pool(copy),
                leptris_element_get_document(copy));
            if (text_copy) {
                /* Link as child using internal function */
                leptris_element_append_child_internal(copy, (LeptrisNode*)text_copy);
                if (!first_child) {
                    first_child = (LeptrisElement)text_copy;
                }
                if (last_child) {
                    leptris_elem_set_next_sibling(last_child, (LeptrisNode*)text_copy);
                }
                last_child = (LeptrisElement)text_copy;
            }
        }

        /* Use generic accessor to get next sibling - child might be any node type */
        LeptrisNode* next = leptris_node_get_next_sibling(child_node);
        if (!next) break;
        child = (LeptrisElement)next;
    }

    /* Set child pointers */
    leptris_elem_set_first_child(copy, (LeptrisNode*)first_child);
    leptris_elem_set_last_child(copy, (LeptrisNode*)last_child);

    /* Copy child count */
    copy->base.aux = source->base.aux;

    return copy;
}

/**
 * Copy subtree using bulk allocation (10-15% faster for large subtrees)
 *
 * Pre-allocates all element structures in a single contiguous block,
 * then initializes them. This reduces:
 * - Pool allocation overhead (1 call vs N calls)
 * - memset calls (1 call vs N calls)
 * - Cache misses (contiguous memory access)
 *
 * @param parent Parent element to attach copy to
 * @param source Source element to copy
 * @return Copy of the source element, or NULL on failure
 */
LeptrisElement leptris_element_append_copy_bulk(LeptrisElement parent, LeptrisElement source) {
    if (!parent || !source) return NULL;
    if (!leptris_element_get_document(parent) || !leptris_element_get_pool(parent)) {
        /* Fallback to regular copy if no pool */
        return leptris_element_append_copy(parent, source);
    }

    LeptrisMemoryPool* pool = leptris_element_get_pool(parent);

    /* Count subtree nodes to determine allocation size */
    LeptrisSubtreeStats stats;
    leptris_element_count_subtree(source, &stats);

    size_t total_elements = stats.element_count;
    if (total_elements == 0) return NULL;

    /* Allocate all element structures in one batch */
    LeptrisElement* copy_map = leptris_element_create_copy_map(pool, total_elements);
    if (!copy_map) {
        /* Fallback to regular copy if batch allocation fails */
        return leptris_element_append_copy(parent, source);
    }

    /* Copy the subtree using pre-allocated elements */
    size_t copy_index = 0;
    LeptrisElement copy = leptris_element_copy_subtree_bulk_internal(
        NULL, source, copy_map, &copy_index, pool,
        leptris_element_get_document(parent)
    );

    if (!copy) {
        return NULL;
    }

    /* TODO 155 Phase A: document field removed; copy reaches doc
     * via parent chain once appended below. */

    /* Attach to parent */
    if (leptris_element_append_child(parent, copy) != LEPTRIS_OK) {
        return NULL;
    }

    return copy;
}

/* #804 perf: detached deep-copy core. Threads the destination pool
 * through the recursion — no per-node document/pool resolution, no
 * per-element root-map registration (a malloc each), no public-API
 * mutation dispatch. The TOP copy registers in the root map once so
 * the detached tree still resolves its document; descendants reach
 * it through the parent chain they already carry. Fidelity matches
 * leptris_element_append_copy: elements, text, cdata, comment, PI
 * children (issue #696), attributes, and namespace declarations
 * (issue #721). */
static LeptrisElement copy_subtree_detached(LeptrisElement source,
                                            LeptrisElement parent_copy,
                                            LeptrisMemoryPool* pool,
                                            struct leptris_document* doc) {
    LeptrisStringView name_view = leptris_element_name_view(source);
    if (leptris_sv_is_empty(&name_view)) return NULL;
    char* name_copy = leptris_sv_to_cstr_pooled(&name_view, pool);
    if (!name_copy) return NULL;
    LeptrisElement copy = leptris_element_create_with_view(
        leptris_sv_from_ptr(name_copy, name_view.length), pool);
    if (!copy) return NULL;
    leptris_elem_set_parent(copy, parent_copy);

    if (copy_element_namespaces_pooled(copy, source, pool, doc))
        doc->has_namespaces = 1;

    struct leptris_attribute* last_attr = NULL;
    for (struct leptris_attribute* sa =
             leptris_element_get_first_attribute(source);
         sa; sa = leptris_attr_next(sa)) {
        if (leptris_sv_is_empty(&sa->name_view)) continue;
        /* Prefixed attrs carry the TODO-173 side cache (prefix +
         * namespace_uri) — rare; keep the full mutation-API path. */
        if (attr_get_ns_cache(sa)) {
            char* n = leptris_sv_to_cstr_pooled(&sa->name_view, pool);
            if (!n) continue;
            LeptrisStringView sav_ = leptris_attr_value_sv(sa);
            char* v = leptris_sv_is_empty(&sav_)
                          ? NULL
                          : leptris_sv_to_cstr_pooled(&sav_, pool);
            LeptrisStringView nv = leptris_sv_from_ptr(
                n, sa->name_view.length);
            LeptrisStringView vv =
                v ? leptris_sv_from_ptr(v, sav_.length)
                  : leptris_sv_from_cstr("");
            leptris_element_add_attribute(copy, nv, vv, pool);
            /* leptris#1866: add_attribute appends via the element's
             * cached last_attribute — the LOCAL tail below is now
             * stale. A following direct placement linked onto the
             * stale tail and orphaned every attribute between the
             * two wirings (a `<use xlink:href id>` copy lost the id:
             * invisible to the @-axis XPath, dropped at serialize,
             * and the attr_count-vs-chain mismatch fed the O(1)
             * index an empty name — `<use ="">`). Resync from the
             * element's cached tail, which add_attribute maintains. */
            last_attr = leptris_elem_last_attribute(copy);
            continue;
        }
        /* Direct placement: the source attr is already decoded and
         * hashed — add_attribute's mutation-API work (second string
         * copy, hash recompute, entity scan) re-derives what the
         * source struct already carries. Materialize the views into
         * the destination pool (source views are source-document
         * lifetime), carry the lazy-hash sentinel and the entity
         * flag bit verbatim, and wire the chain the way the parser
         * does. */
        char* n = leptris_sv_to_cstr_pooled(&sa->name_view, pool);
        if (!n) continue;
        LeptrisStringView sav_ = leptris_attr_value_sv(sa);
        char* v = leptris_sv_is_empty(&sav_)
                      ? NULL
                      : leptris_sv_to_cstr_pooled(&sav_, pool);
        struct leptris_attribute* attr =
            (struct leptris_attribute*)leptris_pool_alloc(
                pool, sizeof(struct leptris_attribute));
        if (!attr) continue;
        attr->name_view = leptris_sv_from_ptr(n, sa->name_view.length);
        leptris_attr_value_set_heap(
            attr, v ? leptris_sv_from_ptr(v, sav_.length)
                    : leptris_sv_from_cstr(""));
        attr->name_hash = sa->name_hash;
        attr->ns_cache_off = 0;
        attr->next_cp = 0;
        if (copy->first_attribute_off != 0) {
            leptris_attr_set_next(last_attr, attr);
        } else {
            /* The destination pool may hand this allocation from an
             * arena EXTENSION block — malloc'd far from the arena
             * span (leptris#1866: macOS puts it ~105 TB away, beyond
             * int32). The raw cast truncated that delta and decode
             * produced a wild pointer (blank names, serializer SEGV);
             * the setter spills out-of-range deltas to the overflow
             * table. */
            leptris_elem_set_first_attribute(copy, attr);
        }
        last_attr = attr;
        /* leptris#1866: keep the element's cached tail in step with
         * the local chain tail — a following add_attribute appends
         * via the cached tail, and a stale one orphans everything
         * wired since. */
        leptris_elem_set_last_attribute(copy, attr);
        /* add_attribute's increment — attr_count is what the count
         * accessor and the O(1) index fast path read (#2394: the byte
         * field saturates at 255 — "255 or more"). */
        elem_attr_count_inc(copy);
    }

    LeptrisNodeRef first = NULL;
    LeptrisNodeRef last = NULL;
    for (LeptrisNodeRef c = leptris_elem_first_child(source); c;
         c = leptris_node_get_next_sibling(c)) {
        int ty = leptris_node_get_type(c);
        LeptrisNodeRef cc = NULL;
        if (ty == LEPTRIS_NODE_TYPE_ELEMENT) {
            cc = (LeptrisNodeRef)copy_subtree_detached((LeptrisElement)c,
                                                       copy, pool, doc);
        } else if (ty == LEPTRIS_NODE_TYPE_TEXT) {
            LeptrisTextNode* t = (LeptrisTextNode*)c;
            cc = (LeptrisNodeRef)leptris_text_create(leptris_textnode_content(t),
                                                     t->content_len, pool, doc);
            if (cc) leptris_textnode_set_parent((LeptrisTextNode*)cc, copy);
        } else if (ty == LEPTRIS_NODE_TYPE_CDATA) {
            LeptrisCDATANode* cd = (LeptrisCDATANode*)c;
            cc = (LeptrisNodeRef)leptris_cdata_create(
                cd->content, cd->content ? strlen(cd->content) : 0, pool);
            if (cc) leptris_cdata_set_parent((LeptrisCDATANode*)cc, copy);
        } else if (ty == LEPTRIS_NODE_TYPE_COMMENT) {
            LeptrisCommentNode* cm = (LeptrisCommentNode*)c;
            cc = (LeptrisNodeRef)leptris_comment_create(
                cm->content, cm->content ? strlen(cm->content) : 0, pool);
            if (cc)
                leptris_comment_set_parent((LeptrisCommentNode*)cc, copy);
        } else if (ty == LEPTRIS_NODE_TYPE_PI) {
            LeptrisPINode* pi = (LeptrisPINode*)c;
            cc = (LeptrisNodeRef)leptris_pi_create(
                pi->target, pi->target ? strlen(pi->target) : 0,
                pi->data ? pi->data : "",
                pi->data ? strlen(pi->data) : 0, pool);
            if (cc) leptris_pi_set_parent((LeptrisPINode*)cc, copy);
        } else if (ty == LEPTRIS_NODE_TYPE_ENTITY_REF) {
            LeptrisEntityRefNode* er = (LeptrisEntityRefNode*)c;
            cc = (LeptrisNodeRef)leptris_entity_ref_create(
                er->name, er->name ? strlen(er->name) : 0, pool);
            if (cc)
                leptris_entity_ref_set_parent((LeptrisEntityRefNode*)cc, copy);
        }
        if (!cc) continue;
        if (!first) {
            first = cc;
        } else {
            leptris_node_set_next_sibling(last, cc);
        }
        last = cc;
    }
    leptris_elem_set_first_child(copy, first);
    leptris_elem_set_last_child(copy, last);
    /* Issue #213 semantics: child_count counts ELEMENT children. */
    copy->base.aux = source->base.aux;
    return copy;
}

/* Issue #148 Phase 1: detached deep copy.
 *
 * Copies the subtree into dest_doc's pool (one register of the copy
 * root keeps document resolution working while detached) and
 * returns it with no parent — the caller attaches it. All node
 * kinds, attributes, and namespace declarations survive (issues
 * #696/#721); leptris_document_free on dest_doc releases
 * everything. */
LEPTRIS_API LeptrisElement leptris_element_copy(LeptrisElement src,
                                              LeptrisDocument dest_doc) {
    if (!src || !dest_doc) return NULL;
    if (!dest_doc->pool) return NULL;

    /* Trigger lazy promote on dest so the pool is initialized. */
    leptris_document_ensure_promoted(dest_doc);

    LeptrisElement copy =
        copy_subtree_detached(src, NULL, dest_doc->pool, dest_doc);
    if (!copy) return NULL;

    /* Pool-named copies carry no name backpointer — one root-map
     * registration keeps the detached tree resolving to dest_doc. */
    leptris_root_doc_register(copy, dest_doc);
    return copy;
}


/* Full-document deep copy (Issue #148 Phase 1).
 *
 * Builds a fresh LeptrisDocument then uses leptris_element_copy to
 * duplicate the root. Carries the XML declaration
 * (version/encoding/standalone) and the document-level PIs.
 */
LEPTRIS_API LeptrisDocument leptris_document_copy(LeptrisDocument src) {
    if (!src) return NULL;

    /* Force lazy promotion so src->new_dom_root is populated. */
    leptris_document_ensure_promoted(src);

    LeptrisDocument dest = (LeptrisDocument)calloc(1, sizeof(*dest));
    if (!dest) return NULL;
    dest->strict_mode = src->strict_mode;
    dest->ref_count = 1;

    /* Pool — sized to source pool's used bytes for one-shot alloc. */
    size_t page_size = 4096;
    if (src->pool) {
        /* Estimate: same size as source's current page. */
        page_size = src->pool->page_size;
    }
    dest->pool = leptris_pool_create_with_page_size(page_size);
    if (!dest->pool) { free(dest); return NULL; }
    dest->page_base = leptris_pool_get_base(dest->pool);

    /* XML declaration fields — heap-strdup; freed by leptris_document_free. */
    if (src->encoding) {
        dest->encoding = strdup(src->encoding);
        if (!dest->encoding) goto fail;
    }
    if (src->xml_version) {
        dest->xml_version = strdup(src->xml_version);
        if (!dest->xml_version) goto fail;
    }
    dest->standalone = src->standalone;
    dest->had_declaration = src->had_declaration;

    /* Root tree. */
    LeptrisElement root_copy = NULL;
    if (src->new_dom_root) {
        root_copy = leptris_element_copy((LeptrisElement)src->new_dom_root,
                                         dest);
        if (!root_copy) goto fail;
        dest->new_dom_root = root_copy;
    }

    /* Document children (issue #580): copy each doc-level node and
     * splice the root copy in at its chain position — the dest chain
     * mirrors [prolog..., root, epilog...]. */
    {
        LeptrisNode* tail = NULL;
        for (LeptrisNode* c = (LeptrisNode*)src->doc_children_head; c;
             c = leptris_node_get_next_sibling(c)) {
            LeptrisNode* dup = NULL;
            if (c->type == LEPTRIS_NODE_TYPE_ELEMENT) {
                if ((LeptrisElement)c == (LeptrisElement)src->new_dom_root)
                    dup = (LeptrisNode*)root_copy;
                if (!dup) continue;
            } else if (c->type == LEPTRIS_NODE_TYPE_PI) {
                LeptrisPINode* pi = (LeptrisPINode*)c;
                dup = (LeptrisNode*)leptris_pi_node_create(
                    dest,
                    pi->target ? pi->target : "",
                    pi->data ? pi->data : "");
            } else if (c->type == LEPTRIS_NODE_TYPE_COMMENT) {
                dup = (LeptrisNode*)leptris_comment_node_create(
                    dest,
                    leptris_comment_get_content((LeptrisCommentNode*)c));
            }
            if (!dup) goto fail;
            if (tail) leptris_node_set_next_sibling(tail, dup);
            else dest->doc_children_head = dup;
            tail = dup;
        }
        dest->doc_children_tail = tail;
    }

    return dest;

fail:
    leptris_document_free(dest);
    return NULL;
}

/* ===========================================================================
 * #1548: move/steal node adoption (leptris_document_adopt_move)
 *
 * DESIGN LAW (owner directive): adoption/transfer paths are MOVE or
 * COPY-ON-WRITE — never eager deep copy. absorb (#1529's fallback)
 * re-homes ZERO bytes but pins the source pool into the destination
 * forever; the splice deep copy re-duplicates every node but leaves
 * the source freeable. The move face is the third point: the source
 * loses the subtree AND stays freeable, so after splice+cleanup the
 * live set holds only the destination's copy.
 *
 * Mechanism (measured, not assumed): the pool is per-document and
 * doc-scoped, so bytes cannot hand over — the subtree is re-homed
 * PER NODE as a struct-image transfer: every node struct is
 * re-allocated in the destination (elements/attrs in the mutation
 * blocks, leaves in the pool) and its payload fields re-stamped —
 * element names interned into dst's table, pool/zero-copy strings
 * (text content, attribute values, namespace URIs) re-duplicated
 * into dst's pool, every document backreference re-stamped to dst.
 * int32 tree edges and the overflow-table spill are re-encoded from
 * the DECODED source values against the destination addresses (a
 * raw image copy would decode src offsets — and src overflow-table
 * entries keyed by src field addresses — against dst memory).
 * Scalars (name hashes, lengths, counts, the text verbatim bit)
 * carry byte-for-byte. On any allocation failure the destination
 * garbage stays pool-scoped and the SOURCE IS UNTOUCHED
 * (build-then-detach).
 *
 * Fidelity notes (matching the deep copy's contract): source line /
 * byte-offset info resets (0 = unknown — base.line may hold a
 * byteOffset+1 the dst buffer cannot resolve); the raw-attribute
 * source-order view is not transferred; text keeps its verbatim
 * (raw) serialize flag and its verbatim CDATA content; the attr
 * index bit resets (dst rebuilds lazily).
 * =========================================================================== */

/* Doc-tagged int32 edge store (the #1320 pattern): out-of-range
 * deltas spill to the overflow table tagged with the EXPLICIT
 * destination document — the move runs outside parse context, where
 * a TLS-tagged entry would leak past document teardown. */
static inline void mv_edge32(void* base, void* target, int32_t* field,
                             struct leptris_document* doc) {
    if (!target) { *field = 0; return; }
    *field = leptris_compact_int32_encode_doc(base, target, field, doc);
}

/* Re-home one element's namespace side cache into dst's pool. All
 * strings re-duplicate (the src cache lives in src's pool or holds
 * src-scoped views); the heap-string tracking chain (doc_next +
 * prefix_heap/uri_heap) resets — every moved string is pool-owned
 * by dst. The raw-attribute source-order view is NOT transferred
 * (same contract as the deep copy); the child-iteration cache
 * resets (it cached src node addresses). */
static int mv_ns_cache(LeptrisElement dst_e, LeptrisElement src_e,
                       struct leptris_document* dst,
                       LeptrisMemoryPool* pool, int* any_ns) {
    /* The source cache lives in the SOURCE document's map; the copy
     * registers in dst's. */
    struct leptris_ns_cache* src_nc = elem_get_ns_cache(src_e);
    if (!src_nc) {
        dst_e->ns_cache_off = 0;
        return 1;
    }
    struct leptris_ns_cache* dst_nc = (struct leptris_ns_cache*)
        leptris_pool_alloc(pool, sizeof(struct leptris_ns_cache));
    if (!dst_nc) return 0;
    memset(dst_nc, 0, sizeof(*dst_nc));
    if (src_nc->prefix) {
        dst_nc->prefix = leptris_pool_strdup(pool, src_nc->prefix);
        if (!dst_nc->prefix) return 0;
    }
    if (src_nc->namespace_uri) {
        dst_nc->namespace_uri =
            leptris_pool_strdup(pool, src_nc->namespace_uri);
        if (!dst_nc->namespace_uri) return 0;
    }
    /* xmlns:* declarations: pool-copied chain in source order. */
    struct leptris_namespace** tail_link = &dst_nc->declarations;
    for (struct leptris_namespace* sd = src_nc->declarations; sd;
         sd = sd->next) {
        struct leptris_namespace* ns = leptris_namespace_new_pooled(
            sd->prefix, sd->uri, pool);
        if (!ns) return 0;
        ns->next = NULL;
        *tail_link = ns;
        tail_link = &ns->next;
    }
    if (src_nc->prefix || src_nc->namespace_uri || src_nc->declarations)
        *any_ns = 1;
    mv_edge32(dst_e, dst_nc, &dst_e->ns_cache_off, dst);
    return 1;
}

/* Re-home one attribute into dst's mutation attr block (the round-22
 * carve: dst attrs of one element land contiguously, keeping their
 * cp16 next-edges in range). Assign-instead-of-clear (#2132): the
 * recycled slot gets EVERY field assigned. Values <= 7 bytes are
 * INLINE in the struct — the bytes carry over with no allocation;
 * longer values re-duplicate into dst's pool. */
static int mv_attr_chain(LeptrisElement dst_e, LeptrisElement src_e,
                         struct leptris_document* dst,
                         LeptrisMemoryPool* pool, int* any_ns) {
    struct leptris_attribute* prev_dst = NULL;
    for (struct leptris_attribute* sa =
             leptris_element_get_first_attribute(src_e);
         sa; sa = leptris_attr_next(sa)) {
        struct leptris_attribute* da = mut_attr_carve(dst);
        if (!da) return 0;
        /* Name: re-duplicated (the view points into src's buffer or
         * pool). */
        if (!leptris_sv_is_empty(&sa->name_view)) {
            char* n = leptris_sv_to_cstr_pooled(&sa->name_view, pool);
            if (!n) return 0;
            da->name_view = leptris_sv_from_ptr(n, sa->name_view.length);
        } else {
            da->name_view = leptris_sv_empty();
        }
        /* Value: inline bytes carry; heap views re-duplicate. */
        if (leptris_attr_value_is_inline(sa)) {
            da->value = sa->value;
        } else {
            LeptrisStringView sv = leptris_attr_value_sv(sa);
            if (!leptris_sv_is_empty(&sv) && sv.data) {
                char* v = leptris_sv_to_cstr_pooled(&sv, pool);
                if (!v) return 0;
                leptris_attr_value_set_heap(da,
                                            leptris_sv_from_ptr(v, sv.length));
            } else {
                da->value.heap.data = NULL;
                da->value.heap.length = 0;
            }
        }
        da->name_hash = sa->name_hash; /* 15-bit hash + entity flag */
        /* Namespace side cache (prefix + URI): re-homed, and the
         * #542 owner backpointer re-stamps to the MOVED element — a
         * carried src pointer would be the #1528 detonation class;
         * a NULL stamp would blind every URI resolution (the
         * resolver walks owner_elem's in-scope declarations). */
        struct leptris_attr_ns_cache* src_ns = attr_get_ns_cache(sa);
        if (src_ns) {
            struct leptris_attr_ns_cache* dst_ns =
                (struct leptris_attr_ns_cache*)leptris_pool_alloc(
                    pool, sizeof(struct leptris_attr_ns_cache));
            if (!dst_ns) return 0;
            memset(dst_ns, 0, sizeof(*dst_ns));
            dst_ns->owner_elem = dst_e;
            if (src_ns->prefix) {
                dst_ns->prefix =
                    leptris_pool_strdup(pool, src_ns->prefix);
                if (!dst_ns->prefix) return 0;
                dst_ns->prefix_view = leptris_sv_from_cstr(dst_ns->prefix);
            }
            if (src_ns->namespace_uri) {
                dst_ns->namespace_uri =
                    leptris_pool_strdup(pool, src_ns->namespace_uri);
                if (!dst_ns->namespace_uri) return 0;
                dst_ns->namespace_uri_view =
                    leptris_sv_from_cstr(dst_ns->namespace_uri);
            }
            if (src_ns->prefix || src_ns->namespace_uri) *any_ns = 1;
            mv_edge32(da, dst_ns, &da->ns_cache_off, dst);
        } else {
            da->ns_cache_off = 0;
        }
        da->next_cp = 0;
        if (!prev_dst) {
            mv_edge32(dst_e, da, &dst_e->first_attribute_off, dst);
        } else {
            leptris_attr_set_next(prev_dst, da);
        }
        prev_dst = da;
        /* add_attribute's increment convention (#2394: saturates at
         * 255 — "255 or more"). */
        elem_attr_count_inc(dst_e);
    }
    return 1;
}

/* Re-home one non-element child node (struct-image transfer: base
 * bits carry — the text verbatim serialize flag survives — payload
 * re-duplicates, edges re-encode). Returns the dst node or NULL on
 * allocation failure. */
static LeptrisNode* mv_leaf(LeptrisNode* c, struct leptris_document* dst,
                            LeptrisMemoryPool* pool) {
    switch (c->type) {
        case LEPTRIS_NODE_TYPE_TEXT: {
            LeptrisTextNode* st = (LeptrisTextNode*)c;
            LeptrisTextNode* dt = (LeptrisTextNode*)leptris_pool_alloc(
                pool, sizeof(LeptrisTextNode));
            if (!dt) return NULL;
            *dt = *st; /* struct image: base bits + content_len carry */
            dt->base.line = 0;
            dt->owner_doc_off = 0;
            dt->parent_off = 0;
            dt->next_sibling_off = 0;
            if (st->content_off == LEPTRIS_COMPACT_INT32_EMPTY) {
                /* The shared static "" sentinel — carry it, not a
                 * copy. */
                dt->content_off = LEPTRIS_COMPACT_INT32_EMPTY;
            } else {
                const char* content = leptris_textnode_content(st);
                if (content) {
                    char* copy = (char*)leptris_pool_alloc(
                        pool, (size_t)st->content_len + 1);
                    if (!copy) return NULL;
                    memcpy(copy, content, st->content_len);
                    copy[st->content_len] = '\0';
                    leptris_textnode_set_content_ptr_doc(dt, copy,
                                                         st->content_len,
                                                         dst);
                } else {
                    dt->content_off = 0;
                }
            }
            return (LeptrisNode*)dt;
        }
        case LEPTRIS_NODE_TYPE_CDATA: {
            LeptrisCDATANode* sc = (LeptrisCDATANode*)c;
            LeptrisCDATANode* dc = (LeptrisCDATANode*)leptris_pool_alloc(
                pool, sizeof(LeptrisCDATANode));
            if (!dc) return NULL;
            *dc = *sc;
            dc->base.line = 0;
            dc->owner_doc = NULL;
            dc->parent_off = 0;
            dc->next_sibling_off = 0;
            dc->content = NULL;
            if (sc->content) {
                dc->content = leptris_pool_strdup(pool, sc->content);
                if (!dc->content) return NULL;
            }
            return (LeptrisNode*)dc;
        }
        case LEPTRIS_NODE_TYPE_COMMENT: {
            LeptrisCommentNode* sc = (LeptrisCommentNode*)c;
            LeptrisCommentNode* dc = (LeptrisCommentNode*)leptris_pool_alloc(
                pool, sizeof(LeptrisCommentNode));
            if (!dc) return NULL;
            *dc = *sc;
            dc->base.line = 0;
            dc->owner_doc = NULL;
            dc->parent_off = 0;
            dc->next_sibling_off = 0;
            dc->content = NULL;
            if (sc->content) {
                dc->content = leptris_pool_strdup(pool, sc->content);
                if (!dc->content) return NULL;
            }
            return (LeptrisNode*)dc;
        }
        case LEPTRIS_NODE_TYPE_PI: {
            LeptrisPINode* sp = (LeptrisPINode*)c;
            LeptrisPINode* dp = (LeptrisPINode*)leptris_pool_alloc(
                pool, sizeof(LeptrisPINode));
            if (!dp) return NULL;
            *dp = *sp;
            dp->base.line = 0;
            dp->owner_doc = NULL;
            dp->parent_off = 0;
            dp->next_sibling_off = 0;
            dp->target = NULL;
            dp->data = NULL;
            if (sp->target) {
                dp->target = leptris_pool_strdup(pool, sp->target);
                if (!dp->target) return NULL;
            }
            if (sp->data) {
                dp->data = leptris_pool_strdup(pool, sp->data);
                if (!dp->data) return NULL;
            }
            return (LeptrisNode*)dp;
        }
        case LEPTRIS_NODE_TYPE_ENTITY_REF: {
            LeptrisEntityRefNode* sr = (LeptrisEntityRefNode*)c;
            LeptrisEntityRefNode* dr = (LeptrisEntityRefNode*)
                leptris_pool_alloc(pool, sizeof(LeptrisEntityRefNode));
            if (!dr) return NULL;
            *dr = *sr;
            dr->base.line = 0;
            dr->owner_doc = NULL;
            dr->parent_off = 0;
            dr->next_sibling_off = 0;
            dr->name = NULL;
            if (sr->name) {
                dr->name = leptris_pool_strdup(pool, sr->name);
                if (!dr->name) return NULL;
            }
            return (LeptrisNode*)dr;
        }
        default:
            return NULL;
    }
}

/* Wire a moved LEAF child under its moved parent (the parent edge is
 * a self-relative int32 — every store uses the MOVED node's own
 * address as base). Element children set their own parent edge in
 * mv_element. */
static void mv_link_child(LeptrisElement parent, LeptrisNode* child,
                          struct leptris_document* dst) {
    switch (child->type) {
        case LEPTRIS_NODE_TYPE_TEXT:
            mv_edge32(child, parent, &((LeptrisTextNode*)child)->parent_off,
                      dst);
            break;
        case LEPTRIS_NODE_TYPE_CDATA:
            mv_edge32(child, parent, &((LeptrisCDATANode*)child)->parent_off,
                      dst);
            break;
        case LEPTRIS_NODE_TYPE_COMMENT:
            mv_edge32(child, parent,
                      &((LeptrisCommentNode*)child)->parent_off, dst);
            break;
        case LEPTRIS_NODE_TYPE_PI:
            mv_edge32(child, parent, &((LeptrisPINode*)child)->parent_off,
                      dst);
            break;
        case LEPTRIS_NODE_TYPE_ENTITY_REF:
            mv_edge32(child, parent,
                      &((LeptrisEntityRefNode*)child)->parent_off, dst);
            break;
        default:
            break;
    }
}

/* ---- out-of-subtree namespace context ----
 *
 * The absorb path preserves prefixed-name resolution by leaving the
 * whole source context alive; the move must CARRY it. Prefixes used
 * by moved elements/attributes but declared OUTSIDE the moved
 * subtree are re-declared on the moved top (the namespace-balancing
 * precedent): without it, `a:att` moved out from under its
 * `xmlns:a` resolves to nothing in dst — every read lane (snapshot
 * URI column, live resolver) goes blind, which is the #1548 cg3
 * shape (xmi:type & co. declared on ancestors). */

/* Temp node: a declaration prefix found within the subtree. Holds
 * SRC-scoped pointers — valid until detach, freed before return. */
struct mv_pfx {
    const char* p;
    size_t len;
    struct mv_pfx* next;
};

/* Temp node: a (prefix, URI) pair that must be re-declared on the
 * moved top. SRC-scoped pointers; synthesized into dst pool copies. */
struct mv_ns_need {
    const char* prefix;
    const char* uri;
    struct mv_ns_need* next;
};

static int mv_pfx_seen(const struct mv_pfx* head, const char* p) {
    size_t len = strlen(p);
    for (; head; head = head->next)
        if (head->len == len && memcmp(head->p, p, len) == 0) return 1;
    return 0;
}

/* Needs-list membership (same bytes, different node type). */
static int mv_need_seen(const struct mv_ns_need* head, const char* p) {
    for (; head; head = head->next)
        if (strcmp(head->prefix, p) == 0) return 1;
    return 0;
}

/* Reserved prefixes never synthesize (the resolver hard-codes both). */
static int mv_pfx_reserved(const char* p) {
    return strcmp(p, "xml") == 0 || strcmp(p, "xmlns") == 0;
}

/* Collect every prefixed declaration inside the subtree. */
static int mv_walk_decls(LeptrisElement e, struct mv_pfx** head) {
    for (struct leptris_namespace* d = leptris_elem_namespaces(e); d;
         d = d->next) {
        if (!d->prefix || !*d->prefix) continue; /* default decl */
        if (mv_pfx_seen(*head, d->prefix)) continue;
        struct mv_pfx* n = (struct mv_pfx*)malloc(sizeof(*n));
        if (!n) return 0;
        n->p = d->prefix;
        n->len = strlen(d->prefix);
        n->next = *head;
        *head = n;
    }
    for (LeptrisNode* c = leptris_elem_first_child(e); c;
         c = leptris_node_get_next_sibling(c)) {
        if (c->type != LEPTRIS_NODE_TYPE_ELEMENT) continue;
        if (!mv_walk_decls((LeptrisElement)c, head)) return 0;
    }
    return 1;
}

/* Collect the (prefix, URI) pairs resolved in the SOURCE context but
 * declared outside the subtree. Dedup by prefix: a prefix with no
 * in-subtree declaration resolves to exactly one ancestor URI. */
static int mv_walk_needs(LeptrisElement e, const struct mv_pfx* declared,
                         struct mv_ns_need** head) {
    const char* pfx = leptris_elem_prefix(e);
    if (pfx && *pfx && !mv_pfx_reserved(pfx) &&
        !mv_pfx_seen(declared, pfx) && !mv_need_seen(*head, pfx)) {
        const char* uri = leptris_element_lookup_namespace(e, pfx);
        if (uri && *uri) {
            struct mv_ns_need* n = (struct mv_ns_need*)malloc(sizeof(*n));
            if (!n) return 0;
            n->prefix = pfx;
            n->uri = uri;
            n->next = *head;
            *head = n;
        }
    }
    for (struct leptris_attribute* a =
             leptris_element_get_first_attribute(e);
         a; a = leptris_attr_next(a)) {
        const char* p = attr_get_prefix(a);
        if (!p || !*p || mv_pfx_reserved(p)) continue;
        if (mv_pfx_seen(declared, p) || mv_need_seen(*head, p)) continue;
        /* Live resolution through the src owner anchor — valid until
         * the source detaches. */
        const char* uri = leptris_attribute_namespace_uri(a);
        if (!uri || !*uri) continue;
        struct mv_ns_need* n = (struct mv_ns_need*)malloc(sizeof(*n));
        if (!n) return 0;
        n->prefix = p;
        n->uri = uri;
        n->next = *head;
        *head = n;
    }
    for (LeptrisNode* c = leptris_elem_first_child(e); c;
         c = leptris_node_get_next_sibling(c)) {
        if (c->type != LEPTRIS_NODE_TYPE_ELEMENT) continue;
        if (!mv_walk_needs((LeptrisElement)c, declared, head)) return 0;
    }
    return 1;
}

static void mv_free_pfx(struct mv_pfx* head) {
    while (head) {
        struct mv_pfx* n = head->next;
        free(head);
        head = n;
    }
}

static void mv_free_needs(struct mv_ns_need* head) {
    while (head) {
        struct mv_ns_need* n = head->next;
        free(head);
        head = n;
    }
}

/* Re-declare the collected needs on the moved top: pool-copied
 * prefix/URI appended to the moved element's declaration chain. */
static int mv_synthesize_decls(LeptrisElement moved_top,
                               const struct mv_ns_need* needs,
                               LeptrisMemoryPool* pool,
                               struct leptris_document* doc, int* any_ns) {
    if (!needs) return 1;
    struct leptris_namespace** head =
        leptris_elem_namespaces_ptr_doc(moved_top, pool, doc);
    if (!head) return 0;
    for (const struct mv_ns_need* n = needs; n; n = n->next) {
        struct leptris_namespace* ns = leptris_namespace_new_pooled(
            n->prefix, n->uri, pool);
        if (!ns) return 0;
        ns->next = NULL;
        if (!*head) {
            *head = ns;
        } else {
            struct leptris_namespace* tail = *head;
            while (tail->next) tail = tail->next;
            tail->next = ns;
        }
        *any_ns = 1;
    }
    return 1;
}

/* Recursive core: build the dst-resident twin of src_e. Returns the
 * moved element, or NULL on allocation failure (src untouched). */
static LeptrisElement mv_element(LeptrisElement src_e,
                                 LeptrisElement dst_parent,
                                 struct leptris_document* dst,
                                 LeptrisMemoryPool* pool, int* any_ns) {
    char* src_name = elem_name(src_e);
    if (!src_name || !*src_name) return NULL; /* matches the deep copy */

    /* Assign-instead-of-clear carve (#2132): init_fields assigns
     * every field; the payload assignments below complete the image
     * transfer. */
    LeptrisElement dst_e = mut_elem_carve(dst);
    if (!dst_e) return NULL;
    mut_elem_init_fields(dst_e);
    dst_e->base.type = LEPTRIS_NODE_TYPE_ELEMENT;
    /* COW/verbatim bits carry; position info resets (the byteOffset
     * stamp is unresolvable against dst's buffer). */
    dst_e->base.frozen = src_e->base.frozen;
    dst_e->base.raw = src_e->base.raw;

    /* Name: intern into dst's table (the create path's gate — the
     * stored name is the LOCAL part; colon'd >= 3-byte names carve a
     * PRIVATE writable slot so #846's in-place split contract never
     * sees a shared slot). Fallback ladder matches create:
     * intern -> name-slot carve (NAMEBP, doc-stamped) -> pool
     * strdup (no NAMEBP; the top-level register covers resolution). */
    size_t name_len = (src_e->name_len == 0xFF) ? strlen(src_name)
                                                : (size_t)src_e->name_len;
    const char* shared = NULL;
    uint16_t shared_hash = 0;
    if (name_len >= 1 && name_len <= 254) {
        struct leptris_name_intern* ix = dst->name_intern;
        if (!ix) ix = leptris_name_intern_get(dst);
        if (ix && !ix->overflow) {
            int colon_free = (name_len < 3) ||
                             !memchr(src_name, ':', name_len);
            if (colon_free)
                shared = leptris_name_intern_intern(dst, ix, src_name,
                                                    name_len, &shared_hash);
        }
    }
    if (shared) {
        dst_e->base.eflags |= LEPTRIS_NAMEBP_FLAG;
        elem_set_name_doc(dst_e, (char*)shared, dst);
        dst_e->name_hash = shared_hash;
    } else {
        char* slot = leptris_dom_name_slot_carve(dst, src_name, name_len);
        if (slot) {
            dst_e->base.eflags |= LEPTRIS_NAMEBP_FLAG;
            elem_set_name_doc(dst_e, slot, dst);
        } else {
            char* pooled = leptris_pool_strdup(pool, src_name);
            if (!pooled) return NULL;
            elem_set_name_doc(dst_e, pooled, dst);
        }
        dst_e->name_hash = src_e->name_hash;
    }
    dst_e->name_len = src_e->name_len;

    if (!mv_ns_cache(dst_e, src_e, dst, pool, any_ns)) return NULL;
    if (!mv_attr_chain(dst_e, src_e, dst, pool, any_ns)) return NULL;

    /* Children: struct-image transfer per kind; sibling chain and
     * parent edges re-encoded against the moved addresses. */
    LeptrisNode* first = NULL;
    LeptrisNode* last = NULL;
    for (LeptrisNode* c = leptris_elem_first_child(src_e); c;
         c = leptris_node_get_next_sibling(c)) {
        LeptrisNode* mc = NULL;
        if (c->type == LEPTRIS_NODE_TYPE_ELEMENT) {
            mc = (LeptrisNode*)mv_element((LeptrisElement)c, dst_e, dst,
                                          pool, any_ns);
        } else {
            mc = mv_leaf(c, dst, pool);
        }
        if (!mc) return NULL;
        mv_link_child(dst_e, mc, dst);
        if (last) {
            /* Generic setter dispatches the per-type int32 stores. */
            leptris_node_set_next_sibling(last, mc);
        } else {
            first = mc;
        }
        last = mc;
    }
    mv_edge32(dst_e, first, &dst_e->first_child_off, dst);
    dst_e->base.aux = src_e->base.aux;

    if (dst_parent) {
        mv_edge32(dst_e, dst_parent, &dst_e->parent_off, dst);
    } else {
        dst_e->parent_off = 0;
    }
    dst_e->next_sibling_off = 0;
    return dst_e;
}

/* Detach the source subtree after a successful build. The source
 * document stays a live, usable tree minus the moved element. */
static void mv_detach_source(struct leptris_document* src,
                             LeptrisElement element) {
    if (src->root == element) src->root = NULL;
    if (src->new_dom_root == element) src->new_dom_root = NULL;
    /* Roots sit in the #580 document-children chain (between prolog
     * and epilog nodes) — splice out if present. */
    {
        LeptrisNode* prev = NULL;
        for (LeptrisNode* c = (LeptrisNode*)src->doc_children_head; c;) {
            LeptrisNode* next = leptris_node_get_next_sibling(c);
            if (c == (LeptrisNode*)element) {
                if (prev)
                    leptris_node_set_next_sibling(prev, next);
                else
                    src->doc_children_head = next;
                if (src->doc_children_tail == (void*)c)
                    src->doc_children_tail = (void*)prev;
                leptris_node_set_next_sibling(c, NULL);
                break;
            }
            prev = c;
            c = next;
        }
    }
    /* Interior element: unlink from the parent's child list. */
    LeptrisElement p = leptris_elem_parent(element);
    if (p) {
        LeptrisNode* prev = NULL;
        for (LeptrisNode* c = leptris_elem_first_child(p); c;) {
            LeptrisNode* next = leptris_node_get_next_sibling(c);
            if (c == (LeptrisNode*)element) {
                if (prev)
                    leptris_node_set_next_sibling(prev, next);
                else
                    leptris_elem_set_first_child(p, next);
                break;
            }
            prev = c;
            c = next;
        }
        /* child_count counts ELEMENT children (#213); the moved top
         * is an element. */
        if (p->base.aux) p->base.aux--;
        leptris_element_invalidate_child_cache(p);
    }
    /* The caller's handle is void per the contract — clear the edges
     * so an accidental post-move walk stops immediately instead of
     * reading the source's remaining tree. */
    element->parent_off = 0;
    element->next_sibling_off = 0;
    /* Cache teardown: the element set and the serialized view both
     * changed under src. */
    src->mutation_version++;
    src->ser_version++;
    if (src->element_index) leptris_element_index_invalidate(src);
    leptris_root_doc_memo_invalidate(src);
}

LEPTRIS_API LeptrisStatus leptris_document_adopt_move(
    LeptrisDocument dest_doc, LeptrisDocument src_doc,
    LeptrisElement element, LeptrisElement* moved_out) {
    if (!dest_doc || !src_doc || !element) return LEPTRIS_ERROR_NULL_ARG;
    if (!moved_out) return LEPTRIS_ERROR_INVALID_ARG;
    if (dest_doc == src_doc) return LEPTRIS_ERROR_INVALID_ARG;
    if (((LeptrisNodeRef)element)->type != LEPTRIS_NODE_TYPE_ELEMENT)
        return LEPTRIS_ERROR_INVALID_ARG;
    /* A source absorbed by some OTHER document is anchored there —
     * its pool belongs to that absorber. */
    if (src_doc->absorbed_by && src_doc->absorbed_by != dest_doc)
        return LEPTRIS_ERROR_INVALID_ARG;
    /* Ownership: the element must belong to src_doc (third-doc and
     * dst-resident aliases rejected). */
    if (leptris_element_get_document(element) != src_doc)
        return LEPTRIS_ERROR_INVALID_ARG;

    leptris_document_ensure_promoted(dest_doc);
    leptris_document_ensure_promoted(src_doc);
    if (!dest_doc->pool) return LEPTRIS_ERROR_MEMORY;

    /* #1548 fast path: the source is a doomed scratch doc absorbed
     * into the destination — the storage already lives with dst (its
     * pool dies with dst), so the move is a pure detach and the
     * handle moves BY IDENTITY. */
    if (src_doc->absorbed_by == dest_doc) {
        mv_detach_source(src_doc, element);
        *moved_out = element;
        return LEPTRIS_OK;
    }

    /* Build-then-detach: any failure below leaves src untouched. */
    int any_ns = 0;
    /* Namespace context first: prefixes declared outside the moved
     * subtree must re-declare on the moved top, or every prefixed
     * name goes blind in dst (the resolution walks in-scope
     * declarations). Collected against the still-attached source;
     * freed before return. */
    struct mv_pfx* declared = NULL;
    struct mv_ns_need* needs = NULL;
    int ctx_ok = mv_walk_decls(element, &declared) &&
                 mv_walk_needs(element, declared, &needs);
    mv_free_pfx(declared);
    if (!ctx_ok) {
        mv_free_needs(needs);
        return LEPTRIS_ERROR_MEMORY;
    }

    LeptrisElement moved = mv_element(element, NULL, dest_doc,
                                      dest_doc->pool, &any_ns);
    if (moved) {
        if (!mv_synthesize_decls(moved, needs, dest_doc->pool,
                                dest_doc, &any_ns))
            moved = NULL;
    }
    mv_free_needs(needs);
    if (!moved) return LEPTRIS_ERROR_MEMORY;

    if (any_ns) dest_doc->has_namespaces = 1;
    /* Pool-named fallback elements carry no namebp — one root-map
     * registration keeps the detached tree resolving to dst (the
     * leptris_element_copy precedent). */
    leptris_root_doc_register(moved, dest_doc);
    dest_doc->mutation_version++;
    dest_doc->ser_version++;
    if (dest_doc->element_index)
        leptris_element_index_invalidate(dest_doc);

    mv_detach_source(src_doc, element);
    leptris_root_doc_memo_invalidate(dest_doc);
    *moved_out = moved;
    return LEPTRIS_OK;
}


