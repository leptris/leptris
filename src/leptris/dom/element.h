/* lib/src/dom/element.h - Element node type
 * Copyright (c) 2024, Ribose Inc.
 *
 * Element nodes contain:
 * - Name and namespace information
 * - Attributes
 * - Child nodes (elements, text, comments, CDATA, PIs)
 *
 * COMPACT ARCHITECTURE:
 * Uses compressed pointer encoding for minimal memory footprint.
 * - ~72 bytes per element (source offsets + compressed pointers)
 * - 1-2 byte compressed pointers instead of 8-byte pointers
 * - Better cache locality and faster tree traversal
 */

#ifndef LEPTRIS_DOM_ELEMENT_H
#define LEPTRIS_DOM_ELEMENT_H

/* These typedefs match the public leptris.h / leptris/types.h.  Guarded
 * so internal headers can be included in any order without triggering
 * C99's typedef-redefinition warning.  See TODO 12. */
#ifndef LEPTRIS_INTERNAL_TYPES_DEFINED
#define LEPTRIS_INTERNAL_TYPES_DEFINED
typedef struct leptris_node*            LeptrisNodeRef;
typedef struct leptris_document*        LeptrisDocument;
typedef struct leptris_element*         LeptrisElement;
typedef struct leptris_attribute*       LeptrisAttribute;
typedef struct leptris_doctype*         LeptrisDoctype;
typedef const char*                    LeptrisNamespace;
typedef struct leptris_xpath_result*    LeptrisXPathResult;
typedef struct leptris_relaxng* LeptrisRelaxNG;
typedef struct leptris_xsd_schema* LeptrisXsdSchema;
#endif

#include "node.h"
#include "../common/string_view.h"
#include "../common/port.h"  /* LEPTRIS_CTZ64 — the S9 word window */
#include "../common/qname.h"  /* the QName split rule (leptris#2302) */
#include "compact.h"  /* Compressed pointer types */
#include <string.h>

/* Forward decl: LeptrisMemoryPool is defined in memory/pool.h. */
struct leptris_memory_pool;

/* Attribute structure - inline storage for minimal memory footprint
 *
 * Instead of storing pointers to attribute structures, we store attributes
 * as a linked list with inline StringView storage. This eliminates pointer
 * indirection and improves cache locality.
 *
 * Size: 72 bytes (was 112 before TODO 173).
 *
 * TODO 173: prefix / namespace_uri (views + pointers) moved into a side
 * cache struct (leptris_attr_ns_cache) allocated only when actually needed.
 * The common case (no namespace activity) has ns_cache == NULL — saves
 * 48 bytes per attribute. For 100,000 attrs that's 4.8 MB less memory
 * pressure and better cache locality. */
struct leptris_attr_ns_cache {
    LeptrisStringView prefix_view;
    LeptrisStringView namespace_uri_view;
    char* prefix;                /* NULL until first access */
    char* namespace_uri;         /* NULL until first access */
    /* Issue #542: owning element for standalone expanded-name
     * accessors — stamped at parse / set time. The URI itself stays
     * UNRESOLVED (resolved per read through the owner's in-scope
     * declarations, so namespace mutation stays correct). */
    struct leptris_element* owner_elem;
};

struct leptris_attribute {
    /* SINGLE string representation (TODO 184 round 4): the views.
     * - Parse path: zero-copy into the document buffer (NUL-
     *   terminated in place by the parser; document-lifetime).
     * - Mutation API / entity expansion: view.data is an OWNED
     *   pool/heap copy, NUL-terminated, length set. Owned copies
     *   REPLACE the view because callers' strings may be temporary
     *   and the raw entity text is never needed post-expansion.
     * 40 bytes: 16 + 16 + 8-byte packed tail (round 19). */

    LeptrisStringView name_view;
    /* lane18 S1: values <= 7 bytes store INLINE in this 16-byte
     * slot (zero allocation on overwrite); longer values keep the
     * heap view. The union field name (value, not value_view) is
     * deliberate: the compiler finds every reader. Layout: value
     * bytes + NUL occupy [0..7]; heap.length (bytes 8-15) holds
     * FLAG|len for the inline form — value content NEVER overlaps
     * the length field. */
    union {
        LeptrisStringView heap;
        char inline_value[16];
    } value;

    /* Side cache for namespace activity. 0 when the attr has no
     * prefix and no namespace_uri (the common case). Points via
     * self-relative offset at a pool-allocated struct; use
     * attr_get_ns_cache()/attr_set_ns_cache(). TODO 173.
     * Round 19: was a raw pointer — now an int32 offset so the
     * struct fits 40 bytes (compact.c overflow-table fallback
     * covers >2GB spans). */


int32_t ns_cache_off;

    /* Next attribute in linked list. TODO 183 Phase 5 (TODO 181
     * Phase D): cp16 compact pointer — the attr `next` edge only
     * connects attrs of the SAME element, which are allocated as
     * adjacent slots in the parser's attr_block (contiguous by
     * construction since TODO 183 Phase 3; distance ≤ K × sizeof,
     * ~3 KB at K=100 — always within cp16's ±256 KB). Mutation-
     * created attrs (different region) go through the encoder's
     * overflow-table path. 0 = NULL end-of-list. */
    int16_t next_cp;

    /* Bits 0-14: 15-bit FNV-1a of the name, LAZY (0 = not yet
     * computed; the first read via attr_name_hash() computes and
     * caches; a real hash is never stored as 0 — the compute maps
     * 0 to 1). Bit 15: has_entities (1 if value_view contains '&',
     * 0 otherwise; set during parsing, cleared after eager
     * expansion). The parse path skips the hash entirely (saves
     * ~5ns per attr on attr-heavy inputs); query paths pay it on
     * first access, then cached. The hash is a pre-filter only —
     * every hash hit is confirmed by memcmp — so 15 bits suffice.
     * TODO 172.
     *
     * Layout note: ns_cache_off + name_hash + next_cp pack into one
     * 8-byte tail — sizeof is 40 (was 48, 64 with separate char*
     * fields, 72 with a raw next pointer). */
    uint16_t name_hash;

    /* MEASURED LAYOUT DECISION (TODO 186, revises TODO 184 round 4;
     * round 19 revises again): sizeof was 48 through v0.26.x. 40 B
     * (ns_cache as int32 offset + 15-bit hash + entity flag in the
     * tail) reaches pugixml attr density (1.6/line vs 1.33). The
     * 56 B point measured dead and the 32 B split-stream upper
     * bound dead — 40 was the last unmeasured point on the axis. */
};
/* The inline form's flag lives in heap.length's top bit, so it
 * requires a 64-bit size_t: on ILP32 the length word occupies the
 * same bytes as the inline content. Values there always take the
 * heap view (#1174); callers must gate set_inline on CAN_INLINE. */
#if SIZE_MAX == UINT64_MAX
#define LEPTRIS_ATTR_VALUE_INLINE_BIT ((size_t)1 << 63)
#define LEPTRIS_ATTR_VALUE_CAN_INLINE 1
#else
#define LEPTRIS_ATTR_VALUE_INLINE_BIT ((size_t)0)
#define LEPTRIS_ATTR_VALUE_CAN_INLINE 0
#endif
#define LEPTRIS_ATTR_VALUE_MAX_INLINE 7

/* S9 short-string scan (#2274 set-attr). The mutation insert path needs
 * three facts about a caller's short string — its length, whether it
 * carries a ':', and a probe key for the attr index — and paid three
 * byte passes for them (len16's loop, memchr, the FNV loop). One
 * unrolled scan gathers the first 8 bytes into a word when the string
 * ends inside them, and the word answers all three.
 *
 * Soundness for every caller's C string: the scan is byte-wise and
 * STOPS at the terminator — it never reads past the string (the parser
 * can afford slack-backed probe windows because it owns the buffer's
 * slack; the public API cannot assume it, and a literal or a 5-byte
 * heap buffer ends right there — ASAN flags any wider load as an
 * object over-read, which is exactly what the first cut's 8-byte
 * window tripped on "k"). The word arrives zero-padded past the NUL:
 * a key hashes exactly the string, and a copy stores exactly the
 * string, with no bytes of the caller's buffer riding along. */
static inline int leptris_cstr_word8(const char* s, uint64_t* w) {
    uint64_t acc = 0;
    for (size_t i = 0; i < 8; i++) {
        unsigned char c = (unsigned char)s[i];   /* legal: s[i-1] != 0 */
        if (c == 0) {
            *w = acc;                            /* bytes [0..i), NUL-padded */
            return 1;
        }
        acc |= (uint64_t)c << (8 * i);
    }
    *w = acc;
    return 0;                                    /* 8+ bytes: scan on */
}

/* The word's zero-byte mask: a set bit 7 marks a zero byte (the
 * classic haszero — exact for zero bytes). */
static inline uint64_t leptris_word8_zero_mask(uint64_t w) {
    return (w - 0x0101010101010101ULL) & ~w & 0x8080808080808080ULL;
}

/* Length of the scanned string: the NUL's position (the first zero
 * byte of a word leptris_cstr_word8 returned 1 for). */
static inline size_t leptris_word8_len(uint64_t w) {
    uint64_t m = leptris_word8_zero_mask(w);
    return m ? (size_t)(LEPTRIS_CTZ64(m) >> 3) : (size_t)-1;
}

/* 1 when byte `c` (ASCII) occurs before the word's NUL. */
static inline int leptris_word8_has(uint64_t w, uint8_t c) {
    size_t len = leptris_word8_len(w);
    uint64_t live = (len == (size_t)-1)
                        ? ~(uint64_t)0
                        : (((uint64_t)1 << (len * 8)) - 1);
    uint64_t x = w ^ (0x0101010101010101ULL * (uint64_t)c);
    return ((x - 0x0101010101010101ULL) & ~x & 0x8080808080808080ULL &
            live) != 0;
}

/* The word <-> string boundary (the endian law of this family).
 *
 * The word's layout is LOGICAL: string byte i occupies bits
 * [8i, 8i+8) — the shifts in leptris_cstr_word8 build it that way, and
 * the zero-mask / length / ':' helpers above read it that way on every
 * host. The MEMORY image of that word is the host's own, so a raw
 * memcpy between word and string is string order only on little-endian:
 * on a big-endian host the bytes reverse and the zero padding lands
 * FIRST — an inline value reads back empty and the serializer truncates
 * at the attribute (leptris-ruby#699, the genuinely-emulated s390x leg;
 * parse-built attributes were fine because they never take this path).
 *
 * Every word<->string copy goes through this pair, which converts at
 * the boundary. LEPTRIS_HOST_BIG_ENDIAN is a compile-time 0/1, so on
 * little-endian the swap is not emitted and the store stays a single
 * plain word store — the codegen this family was written for. */
static inline uint64_t leptris_word8_swap_if(uint64_t w, int big_endian) {
    return big_endian ? LEPTRIS_BSWAP64(w) : w;
}

/* Store `w`'s bytes in string order. The explicit `big_endian`
 * parameter is the testability seam: the spec drives both dialects on
 * one machine and proves the pair inverts in each (see
 * MutationSetAttrWordWindow.WordStoreLoadAreEndianCorrectBothDialects). */
static inline void leptris_word8_store_order(char dst[8], uint64_t w,
                                             int big_endian) {
    uint64_t mem = leptris_word8_swap_if(w, big_endian);
    memcpy(dst, &mem, sizeof(mem));
}

/* Load a logical word from bytes in string order — the exact inverse. */
static inline uint64_t leptris_word8_load_order(const char src[8],
                                                int big_endian) {
    uint64_t mem;
    memcpy(&mem, src, sizeof(mem));
    return leptris_word8_swap_if(mem, big_endian);
}

static inline void leptris_word8_store(char dst[8], uint64_t w) {
    leptris_word8_store_order(dst, w, LEPTRIS_HOST_BIG_ENDIAN);
}

static inline uint64_t leptris_word8_load(const char src[8]) {
    return leptris_word8_load_order(src, LEPTRIS_HOST_BIG_ENDIAN);
}

static inline LeptrisStringView leptris_attr_value_sv(
    const struct leptris_attribute* a) {
    if (a->value.heap.length & LEPTRIS_ATTR_VALUE_INLINE_BIT) {
        LeptrisStringView sv;
        sv.data = a->value.inline_value;
        sv.length = a->value.heap.length & ~LEPTRIS_ATTR_VALUE_INLINE_BIT;
        return sv;
    }
    return a->value.heap;
}

static inline void leptris_attr_value_set_heap(
    struct leptris_attribute* a, LeptrisStringView sv) {
    sv.length &= ~LEPTRIS_ATTR_VALUE_INLINE_BIT;
    a->value.heap = sv;
}

static inline void leptris_attr_value_set_inline(
    struct leptris_attribute* a, const char* s, size_t len) {
    if (len > LEPTRIS_ATTR_VALUE_MAX_INLINE) len = LEPTRIS_ATTR_VALUE_MAX_INLINE;
    memcpy(a->value.inline_value, s, len);
    a->value.inline_value[len] = '\0';
    a->value.heap.length = LEPTRIS_ATTR_VALUE_INLINE_BIT | len;
}

/* #2274 set-attr: the scanned-word form (leptris_cstr_word8 above)
 * — the caller already holds the value's bytes, and every inline-able
 * length (LEPTRIS_ATTR_VALUE_MAX_INLINE + 1 == 8) ends inside the
 * scan, so the copy is one store of the zero-padded word and the NUL
 * rides along. `len` must be the word's own NUL position and
 * <= MAX_INLINE; gate on CAN_INLINE like the pointer form (the 8-byte
 * store overlaps the heap view's length word on ILP32).
 *
 * The store goes through leptris_word8_store: the word is LOGICAL, its
 * memory image is the host's, and a raw memcpy reversed the bytes on
 * big-endian (leptris-ruby#699). */
static inline void leptris_attr_value_set_inline_word(
    struct leptris_attribute* a, uint64_t w, size_t len) {
    leptris_word8_store(a->value.inline_value, w);
    a->value.inline_value[len] = '\0';
    a->value.heap.length = LEPTRIS_ATTR_VALUE_INLINE_BIT | len;
}

static inline int leptris_attr_value_is_inline(
    const struct leptris_attribute* a) {
    return (a->value.heap.length & LEPTRIS_ATTR_VALUE_INLINE_BIT) != 0;
}


/* Size pin lives with the LEPTRIS_STATIC_ASSERT macro below (C++-
 * compatible), next to the element size pin. */

/* C-string accessors (TODO 184 rounds 3–4). The views are the
 * single representation; their data is always NUL-terminated
 * (parse path: in the document buffer; mutation/expansion: owned
 * copy). attr_cvalue does NOT expand entities — callers needing
 * expansion use leptris_element_attribute(), which materializes
 * lazily. */
static inline const char* attr_cname(const struct leptris_attribute* a) {
    return a->name_view.data ? a->name_view.data : "";
}

static inline const char* attr_cvalue(const struct leptris_attribute* a) {
    return a ? (leptris_attr_value_sv(a).data ? leptris_attr_value_sv(a).data
                                              : "")
             : "";
}

/* Attr list-edge accessors (TODO 183 Phase 5). next_cp stores the
 * byte offset to the next attr scaled by 8 (align_log2=3); attrs are
 * 8-byte aligned pool/arena residents. The encoder falls back to the
 * per-field overflow table when the pair spans regions (mutation-
 * created attrs). */
static inline struct leptris_attribute* leptris_attr_next(
    const struct leptris_attribute* a) {
    return (a)
        ? (struct leptris_attribute*)leptris_compact_ptr16_decode_inline(
              (const void*)a, a->next_cp, 3, &a->next_cp)
        : NULL;
}

static inline void leptris_attr_set_next(struct leptris_attribute* a,
                                         struct leptris_attribute* next) {
    if (!a) return;
    a->next_cp = leptris_compact_ptr16_encode_inline(a, next, 3, &a->next_cp);
}

/* 15-bit FNV-1a of a name (round 19). Single source of truth for
 * both the lazy attr accessor and query-side pre-filters — both
 * sides must truncate identically or hash compares silently
 * mismatch. Truncation: keep bits 16-30 of the 32-bit FNV (the
 * low bits sit under the multiply's carry chain; the upper half
 * mixes better). Returns nonzero: 0 maps to 1 so the "uncomputed"
 * sentinel stays unambiguous. */
/* Round-20 finalizer, full width: raw FNV truncation (h>>16) mapped
 * names differing in their last digit to hashes exactly 256
 * apart — arithmetic progressions that collide onto one open-
 * addressing chain at every cap ≤ 256. A murmur-style avalanche
 * step breaks the progression before the cut. Shared by the 15-bit
 * attr field hash below and the mutation index's FNV key for names
 * past the word window (element_modify.c attr_index_key) — one
 * finalizer, so the two hashes can never drift apart. */
static inline uint32_t attr_hash32_finish(uint32_t h) {
    h ^= h >> 16;
    h *= 0x7FEB352Du;
    h ^= h >> 15;
    return h;
}

static inline uint16_t attr_hash15_finish(uint32_t h) {
    uint16_t h15 = (uint16_t)(attr_hash32_finish(h) & 0x7FFFu);
    return h15 ? h15 : 1;
}

static inline uint16_t attr_hash15(const char* s, size_t len) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < len; i++) {
        h ^= (unsigned char)s[i];
        h *= 16777619u;
    }
    return attr_hash15_finish(h);
}

/* Entity flag (round 19): name_hash bit 15. */
static inline int attr_has_entities(const struct leptris_attribute* a) {
    return (a->name_hash & 0x8000u) != 0;
}
static inline void attr_set_entities(struct leptris_attribute* a, int v) {
    if (v) a->name_hash |= 0x8000u;
    else   a->name_hash &= 0x7FFFu;
}

/* Lazy 15-bit hash accessor (TODO 172). Computes and caches on first
 * call, preserving the entity flag in bit 15. Thread-unsafe in the
 * strict sense (racy writes), but the worst case is two threads
 * both writing the same value (idempotent). Documents are
 * single-threaded by contract. */
static inline uint16_t attr_name_hash(struct leptris_attribute* a) {
    if ((a->name_hash & 0x7FFFu) == 0) {
        a->name_hash = (uint16_t)((a->name_hash & 0x8000u) |
            attr_hash15(a->name_view.data, a->name_view.length));
    }
    return (uint16_t)(a->name_hash & 0x7FFFu);
}

/* S9 short-string helpers (the TODO 174 law, applied to the
 * attribute hot paths): a libc strlen/memcmp call costs more than
 * the scan for the 1-16 byte names and values that dominate
 * attribute traffic. The length scan reads at most up to the NUL it
 * returns — never past the terminator. */
static inline size_t leptris_cstr_len16(const char* s) {
    for (size_t i = 0; i < 16; i++) if (!s[i]) return i;
    return strlen(s);
}

static inline int leptris_memeq_short(const char* a, const char* b,
                                      size_t n) {
    for (size_t i = 0; i < n; i++) if (a[i] != b[i]) return 0;
    return 1;
}

/* The S9 word-window helpers live above the value accessors, which
 * use them (leptris_attr_value_set_inline_word). */

/* Internal: hash-prefiltered attribute find with the caller's
 * already-computed name length (element.c). */
struct leptris_attribute* leptris_dom_attr_find(LeptrisElement elem,
                                                const char* name,
                                                size_t name_len);

/* Attribute namespace-cache accessors (TODO 173). The prefix and
 * namespace_uri (both view and cstr form) live in a side cache struct
 * that's only allocated when one of them is set. The common case (attr
 * without prefix, no namespace_uri) has ns_cache_off == 0.
 *
 * Readers use these helpers — they return NULL / empty when no cache.
 * Round 19: the cache is reached via a self-relative int32 offset
 * (0 = none; overflow-table fallback for >2GB spans). */
static inline struct leptris_attr_ns_cache* attr_get_ns_cache(
    struct leptris_attribute* a) {
    return (struct leptris_attr_ns_cache*)leptris_compact_int32_decode_inline(
        a, a->ns_cache_off, &a->ns_cache_off);
}
static inline void attr_set_ns_cache(struct leptris_attribute* a,
                                     struct leptris_attr_ns_cache* ns) {
    a->ns_cache_off = leptris_compact_int32_encode_inline(a, ns, &a->ns_cache_off);
}
static inline const char* attr_get_prefix(struct leptris_attribute* a) {
    struct leptris_attr_ns_cache* c = attr_get_ns_cache(a);
    return c ? c->prefix : NULL;
}
static inline const char* attr_get_namespace_uri(struct leptris_attribute* a) {
    struct leptris_attr_ns_cache* c = attr_get_ns_cache(a);
    return c ? c->namespace_uri : NULL;
}
static inline LeptrisStringView attr_get_prefix_view(struct leptris_attribute* a) {
    struct leptris_attr_ns_cache* c = attr_get_ns_cache(a);
    return c ? c->prefix_view : leptris_sv_empty();
}
static inline LeptrisStringView attr_get_namespace_uri_view(struct leptris_attribute* a) {
    struct leptris_attr_ns_cache* c = attr_get_ns_cache(a);
    return c ? c->namespace_uri_view : leptris_sv_empty();
}

/* Element node - compact architecture
 *
 * Uses compressed pointers and inline strings for minimal memory footprint.
 * This enables better cache locality and faster tree traversal.
 *
 * Size: ~72 bytes (source positions are parser-recorded; the
 * previous 64-byte cache-line pin is intentionally retired). *
 * Key features:
 * - 1-byte compressed pointers for child/sibling/attribute (±504 bytes)
 * - 2-byte compressed pointer for parent (±262KB)
 * - StringView storage for zero-copy parsing
 * - uint8_t counts instead of size_t (1 byte vs 8 bytes)
 * - 4-byte base node (vs 32 bytes in legacy) - no redundant pointers
 * - Falls back to hash table for large offsets
 */
/* Phase 2e-B (TODO 150): merged prefix + namespace_uri into a single
 * nullable ns_cache pointer. Most elements have no prefix and no
 * namespace_uri → ns_cache is NULL, zero overhead. Only elements that
 * have a prefix (qualified name like foo:bar) or resolved namespace_uri
 * pay the 16-byte pool allocation for the cache struct.
 *
 * Saves 8 bytes per element (88 → 80). */
/* Phase 2e-B + TODO 155 Phase B: ns_cache holds BOTH the element's
 * own prefix/URI AND the linked list of xmlns:* declarations parsed
 * on this element. Merging the parallel `namespaces` head pointer
 * into ns_cache saves 8 bytes per element (88 → 80).
 *
 * Most elements have no namespace activity → ns_cache is NULL,
 * zero overhead. Elements that declare namespaces OR have a prefix
 * pay one 16-byte pool allocation for the cache struct. */
/* One raw attribute view entry (issue #635): qname + value as
 * written, xmlns declarations included, source order preserved. */
struct leptris_raw_attr {
    const char* qname;
    const char* value;
    struct leptris_raw_attr* next;
};

struct leptris_ns_cache {
    char* prefix;                       /* This element's prefix (from `<p:loc>`) */
    char* namespace_uri;                /* Resolved URI for this element's prefix */
    struct leptris_namespace* declarations;  /* xmlns:* declared on this element */
    /* Raw attribute view (issue #635): every attr AND xmlns decl in
     * SOURCE order — the mixed qname-ordered list the streaming
     * transports deliver. Lazily built at parse; pool-allocated
     * entries with borrowed (parse zero-copy) strings. */
    struct leptris_raw_attr* raw_attrs;
    /* Document-owned chain (issue: LSan leak): HEAP strings on a
     * POOL-allocated cache need an explicit document_free walk. The
     * flags mark exactly which pointers are heap-owned — the cache
     * also carries pool-allocated and borrowed (parse zero-copy)
     * strings the pool/buffer own. */
    struct leptris_ns_cache* doc_next;
    unsigned char prefix_heap;
    unsigned char uri_heap;
    /* Lane-18 round 13: child-iteration cache. child_gen is bumped by
     * every child-list mutator (prepend/insert/remove); child() stores
     * (child_cached_gen, child_idx, child_node) after a walk and
     * resumes from it while the generations agree — sequential indexed
     * access becomes O(1) per step. append_child needs no bump: it
     * preserves existing indices. */
    uint32_t child_gen;
    uint32_t child_cached_gen;
    uint32_t child_idx;
    LeptrisNode* child_node;
};

struct leptris_element {
    /* Compact base node (8 bytes) - MUST be first for casting. */
    LeptrisNode base;

    /* Unified tree edges at +8/+12 across all six child-bearing node types. */
    int32_t parent_off;
    int32_t next_sibling_off;

    int32_t first_child_off;
    int32_t first_attribute_off;
    int32_t name_off;
    int32_t ns_cache_off;

    uint16_t name_hash;               /* 2 bytes — FNV-1a of local name */
    uint8_t attr_count;                /* 1 byte — SATURATES at 255 (#2394) */
    uint8_t name_len;                  /* 1 byte; 0xFF = >=255, fall back to strlen */
};

/* #2394: attr_count is one byte and saturates at 255 — the value 255
 * means "255 or more"; the linked list carries the exact length (the
 * count accessor and snapshot walk it when saturated). Increments stop
 * at 255; a removal at saturation recounts after the unlink. */
static inline void elem_attr_count_inc(struct leptris_element* e) {
    unsigned c = e->attr_count;
    e->attr_count = (uint8_t)(c + (c < 255u));   /* saturating at 255 */
}
static inline void elem_attr_count_set(struct leptris_element* e, size_t n) {
    e->attr_count = n >= 255 ? 255 : (uint8_t)n;
}

/* Element-name accessors (#1285): the name string is reached via a
 * self-relative int32 offset (0 = none; overflow-table fallback for
 * >2GB spans) — the tree-edge encoding. */
static inline char* elem_name(const struct leptris_element* e) {
    return (char*)leptris_compact_int32_decode_inline(
        (void*)e, e->name_off, &e->name_off);
}
static inline void elem_set_name(struct leptris_element* e, char* p) {
    e->name_off = leptris_compact_int32_encode_inline(e, p, &e->name_off);
}

/* Doc-tagged stamp (#1320 pattern): the >2GB spill must register in
 * the overflow table tagged with the EXPLICIT document — public node
 * creators and mutation carves run outside parse context, where the
 * TLS current-doc slot is unset or stale and a mis-tagged entry
 * would outlive its document. Parse-lane sites (TLS doc valid) use
 * elem_set_name; every site holding a document uses this form. */
static inline void elem_set_name_doc(struct leptris_element* e, char* p,
                                     struct leptris_document* doc) {
    if (!p) { e->name_off = 0; return; }
    ptrdiff_t d = (char*)p - (char*)e;
    if (d <= INT32_MIN || d >= INT32_MAX)
        e->name_off = leptris_compact_int32_encode_doc(
            e, p, &e->name_off, doc);
    else
        e->name_off = (int32_t)d;
}

/* Element side-flags (#2279): six bits of base's flag byte (the
 * bits 2..7 the base reserves as eflags; frozen/raw own bits 0..1).
 * The CompactHeader byte these replace stored the same flags plus a
 * page_offset that was write-only (stored 0, never read). Values are
 * masks within the 6-bit field — remapped from the old 0x10/0x20/0x40/
 * 0x80 header.bits, which cannot all fit next to frozen/raw. */
/* spare */
#define LEPTRIS_EFLAG_SPARE1  0x01u
#define LEPTRIS_EFLAG_SPARE2  0x02u
/* #2294: "namespace explicitly cleared" — set by
 * leptris_element_set_namespace(elem, "") (the #817 detach), cleared
 * whenever the element gains a namespace again. Unlike an explicit
 * xmlns="" DECLARATION (which is dropped at call time when no
 * non-empty default is in scope, #1040), the intent must survive a
 * later attachment: an element explicitly detached from namespaces
 * and then parented under a default-namespaced element would
 * otherwise be silently captured by that default. The serializer
 * emits xmlns="" for a flagged element under a non-empty in-scope
 * default, and leptris_element_get_namespace_uri reports no
 * namespace. Parsed declarations never set it. */
#define LEPTRIS_NS_CLEARED_FLAG 0x04u
/* Lane 18: "this element's attributes are doc-index-served".
 * elem->attr_count is uint8_t and wraps past 255; the walk-vs-index
 * threshold must not oscillate with the wrapped count or high-attr
 * elements periodically walk the whole chain (O(N) per set). Once
 * set, never cleared: removals leave tombstones in the index and
 * lookups stay correct. */
#define LEPTRIS_ATTR_INDEXED_FLAG 0x08u
/* Round 21: "elem->name is preceded by 8 bytes holding the owning
 * document pointer" (mutation name-block carve layout). Lets
 * get_document resolve UNATTACHED mutation elements with zero
 * registration: the map is only consulted for roots and
 * map-registered (parse/copy) elements; a stateless backpointer
 * replaces the register-on-create / unregister-on-attach pair that
 * cost ~11ns per append. */
#define LEPTRIS_NAMEBP_FLAG 0x10u
/* Round 20 (root_doc_map.c): "an entry for this element exists in
 * the root->document map". */
#define LEPTRIS_EFLAG_ROOTMAP 0x20u

static inline int leptris_elem_ns_cleared(const LeptrisElement e) {
    return (e->base.eflags & LEPTRIS_NS_CLEARED_FLAG) != 0;
}

static inline void leptris_elem_set_ns_cleared(LeptrisElement e, int on) {
    if (!e) return;
    if (on) e->base.eflags |= LEPTRIS_NS_CLEARED_FLAG;
    else e->base.eflags &= (uint8_t)(~LEPTRIS_NS_CLEARED_FLAG & 0xFFu);
}

static inline int leptris_elem_has_namebp(const LeptrisElement e) {
    return (e->base.eflags & LEPTRIS_NAMEBP_FLAG) != 0;
}

/* Cold document resolver — declared here because the ns-cache
 * fallback below resolves through it; the mutation-tier inline
 * resolver lives in root_doc_map.h (included at the foot). */
struct leptris_document* leptris_element_get_document(LeptrisElement elem);

/* Namespace side-cache accessors (#1285 slice 3a): the cache is
 * reached via a self-relative int32 offset (0 = none; overflow-table
 * fallback for >2GB spans) — the attrs' round-19 pattern. The -doc
 * forms carry the owning document for the >2GB spill (the #1320
 * doc-tagged encode — mutation carves run outside parse context);
 * NULL falls back to the TLS-tagged inline encode.
 *
 * #2536: `ns_cache_off` carries one of three states:
 *   0                        no namespace side state and no raw journal
 *   untagged 8-aligned ptr   struct leptris_ns_cache* (full cache)
 *   bit0-tagged ptr          struct leptris_raw_attr* raw-journal head
 * A parse of a plain attribute-bearing element (no prefix, no xmlns
 * declaration) used to allocate a 64-byte ns_cache solely to hold the
 * raw-attribute journal pointer (#1431 eager-journal contract). The
 * journal head is now stored directly in ns_cache_off with bit 0 set:
 * every pool target is 8-byte aligned and elements sit on a 4-byte
 * grid (36-byte stride), so the tag bit is free in both the inline
 * delta and the overflow-table pointer; `head + 1` is inside the
 * raw_attr allocation, so no invalid pointer is formed. The accessors
 * below decode that single field and report NULL for a tagged journal
 * (a journal-only element has no prefix, URI, declarations or child
 * cache); elem_get_raw_journal reads the head from either state.
 * Paths that need a full cache (namespace mutation, child-cache
 * materialization, xmlns arriving after plain attributes) go through
 * leptris_elem_cache_ensure_doc, which migrates the tagged chain into
 * the fresh cache. The #1431 stale-element contract is byte-identical:
 * one field is read, stale-zero ns_cache_off returns NULL early. */
#define LEPTRIS_RAW_JOURNAL_TAG ((uintptr_t)1u)

static inline void* elem_ns_cache_off_target(struct leptris_element* e) {
    return leptris_compact_int32_decode_inline(
        e, e->ns_cache_off, &e->ns_cache_off);
}
static inline struct leptris_ns_cache* elem_get_ns_cache_doc(
    struct leptris_element* e, struct leptris_document* doc) {
    (void)doc;
    void* t = elem_ns_cache_off_target(e);
    if (!t || ((uintptr_t)t & LEPTRIS_RAW_JOURNAL_TAG)) return NULL;
    return (struct leptris_ns_cache*)t;
}
static inline void elem_set_ns_cache_doc(struct leptris_element* e,
                                         struct leptris_ns_cache* ns,
                                         struct leptris_document* doc) {
    if (!doc) {
        e->ns_cache_off = leptris_compact_int32_encode_inline(
            e, ns, &e->ns_cache_off);
        return;
    }
    e->ns_cache_off = leptris_compact_int32_encode_doc(
        e, ns, &e->ns_cache_off, doc);
}
static inline struct leptris_ns_cache* elem_get_ns_cache(
    struct leptris_element* e) {
    return elem_get_ns_cache_doc(e, NULL);
}

/* Raw-attribute journal (#635): the head entry for this element, from a
 * full ns_cache (cache->raw_attrs) or a tagged journal-only element. */
static inline struct leptris_raw_attr* elem_get_raw_journal(
    struct leptris_element* e) {
    void* t = elem_ns_cache_off_target(e);
    if (!t) return NULL;
    if ((uintptr_t)t & LEPTRIS_RAW_JOURNAL_TAG)
        return (struct leptris_raw_attr*)((char*)t - 1);
    return ((struct leptris_ns_cache*)t)->raw_attrs;
}
/* Store a journal head for an element that has no full ns_cache yet
 * (parse lanes, plain elements). If a cache is later needed,
 * leptris_elem_cache_ensure_doc migrates the chain into it. */
static inline void elem_set_raw_journal_doc(struct leptris_element* e,
                                            struct leptris_raw_attr* head,
                                            struct leptris_document* doc) {
    void* tagged = (void*)((uintptr_t)head | LEPTRIS_RAW_JOURNAL_TAG);
    if (!doc) {
        e->ns_cache_off = leptris_compact_int32_encode_inline(
            e, tagged, &e->ns_cache_off);
        return;
    }
    e->ns_cache_off = leptris_compact_int32_encode_doc_inline(
        e, tagged, &e->ns_cache_off, doc);
}

/* Ensure a full ns_cache exists (allocating if needed) and return it.
 * A tagged raw-journal chain is migrated into the fresh cache's
 * raw_attrs first, so namespace mutation / child-cache materialization
 * on a plain parsed element keeps its raw-attribute view. */
static inline struct leptris_ns_cache* leptris_elem_cache_ensure_doc(
    LeptrisElement e, LeptrisMemoryPool* pool,
    struct leptris_document* doc) {
    if (!e) return NULL;
    void* t = elem_ns_cache_off_target(e);
    if (t && !((uintptr_t)t & LEPTRIS_RAW_JOURNAL_TAG))
        return (struct leptris_ns_cache*)t;
    if (!pool) return NULL;
    struct leptris_ns_cache* nc = (struct leptris_ns_cache*)
        leptris_pool_alloc(pool, sizeof(struct leptris_ns_cache));
    if (!nc) return NULL;
    memset(nc, 0, sizeof(*nc));
    if (t)   /* tagged journal head: migrate the chain into the cache */
        nc->raw_attrs = (struct leptris_raw_attr*)((char*)t - 1);
    elem_set_ns_cache_doc(e, nc, doc);
    return nc;
}
static inline struct leptris_ns_cache* leptris_elem_cache_ensure(
    LeptrisElement e, LeptrisMemoryPool* pool) {
    if (!e) return NULL;
    return leptris_elem_cache_ensure_doc(
        e, pool, leptris_element_get_document(e));
}

/* child_count rides base.aux (#2279): the uint16 slot that was
 * alignment padding on the 12-byte base. */
static inline uint16_t elem_child_count(const struct leptris_element* e) {
    return e->base.aux;
}
static inline void elem_set_child_count(struct leptris_element* e,
                                        uint16_t n) {
    e->base.aux = n;
}

/* #2571: child_count maintenance. aux is uint16, so a plain ++ wraps to
 * 0 at 65536 element children; `leptris_element_first_child_any` reads
 * aux == 0 as "no element children" (the walk fast path). Saturate at
 * 0xFFFF (mirrors attr_count #2394) so zero is a reliable absence
 * marker; a removal at saturation recounts the element children left in
 * the chain. */
#define LEPTRIS_CHILD_COUNT_SAT 0xFFFFu

static inline void elem_child_count_inc(struct leptris_element* e) {
    uint16_t c = e->base.aux;
    e->base.aux = (uint16_t)(c + (uint16_t)(c != LEPTRIS_CHILD_COUNT_SAT));
}
static inline void elem_child_count_add(struct leptris_element* e,
                                        uint32_t n) {
    uint32_t t = (uint32_t)e->base.aux + n;
    e->base.aux = t >= LEPTRIS_CHILD_COUNT_SAT
        ? (uint16_t)LEPTRIS_CHILD_COUNT_SAT : (uint16_t)t;
}
static inline void elem_child_count_set(struct leptris_element* e,
                                        uint32_t n) {
    e->base.aux = n >= LEPTRIS_CHILD_COUNT_SAT
        ? (uint16_t)LEPTRIS_CHILD_COUNT_SAT : (uint16_t)n;
}
static inline void elem_child_count_dec(struct leptris_element* e) {
    uint16_t c = e->base.aux;
    if (c == LEPTRIS_CHILD_COUNT_SAT) {
        uint32_t n = 0;
        LeptrisNode* child = (LeptrisNode*)leptris_compact_int32_decode_inline(
            (void*)e, e->first_child_off, &e->first_child_off);
        while (child) {
            if (child->type == LEPTRIS_NODE_TYPE_ELEMENT &&
                n < LEPTRIS_CHILD_COUNT_SAT)
                n++;
            int32_t* f = (int32_t*)((char*)child + 12);
            int32_t off = *f;
            child = (LeptrisNode*)leptris_compact_int32_decode_inline(
                (void*)child, off, f);
        }
        e->base.aux = (uint16_t)n;
    } else if (c > 0) {
        e->base.aux = (uint16_t)(c - 1u);
    }
}

/* #1124 source-offset journal (elem_pos.c). Parse lanes append at
 * element open (slot returned for the close-side update) and update
 * by slot at close; the position accessor probes. Absent = unknown
 * (0). */
int leptris_elem_pos_record(struct leptris_document* doc,
                            struct leptris_element* elem,
                            uint32_t start_tag_end, uint32_t element_end);
void leptris_elem_pos_close_at(struct leptris_document* doc, int slot,
                               uint32_t element_end);
int leptris_elem_pos_lookup(const struct leptris_document* doc,
                            const struct leptris_element* elem,
                            uint32_t* start_tag_end, uint32_t* element_end);

/* #2278: the base URI of a node — the document URI resolved through
 * every xml:base on the root-to-node chain (XML Base; element_query.c).
 * A malloc'd string (free()); "" when the document carries no URI and
 * no xml:base applies. */
char* leptris_node_base_uri(LeptrisNodeRef nd);

/* #487: the KIND-SAFE document resolver for non-element nodes
 * (text/cdata/comment/pi) — reads each struct's own owner_doc
 * field instead of element-form views. get_document routes
 * non-elements here; element callers keep the element path. */
struct leptris_document* leptris_leaf_owner_doc(LeptrisNode* n);
LeptrisMemoryPool* leptris_element_get_pool(LeptrisElement elem);

static inline struct leptris_document* leptris_elem_namebp_doc(
    const LeptrisElement e) {
    /* name points at slot+8; slot start holds the doc pointer. */
    return ((struct leptris_document* const*)elem_name(e))[-1];
}

/* #2132 mutcycle + #2255: the mutation entry points resolve the
 * parent's document through leptris_element_get_document_mutation —
 * the inline tiers (namebp slot answer, packed terminus memo hit)
 * live with the memo they read, in root_doc_map.h, included below. */


/* Compute 16-bit FNV-1a hash of an element name string. Used
 * together with elem_name_hash() for fast pre-filtering in child-
 * axis lookups. TODO 159: fast child-name matching.
 *
 * #2255: the result is never 0 — 0 is the element's lazy-hash
 * sentinel (see elem_name_hash). Every inline copy of this chain
 * (name_intern.c, element_modify.c's set-name scan, the IL lane's
 * dp_split_hash_name) applies the same 0 -> 1 mapping at its store. */
static inline uint16_t leptris_name_hash_compute(const char* name) {
    uint16_t h = 0x811C;
    for (const char* c = name; *c; c++) {
        h ^= (unsigned char)*c;
        h *= 0x0193;
    }
    return h ? h : 1;
}

/* Lazy element-name hash (#2255, the attributes' round-19 pattern):
 * name_hash == 0 means "not computed yet". The parse lanes no longer
 * fold the FNV chain into every element name scan — the catalog-5000
 * profile put that chain at ~4.7% of the parse (one dependent
 * multiply per name byte on the critical path of every open tag) —
 * and XPath name tests probe a small subset of a tree's elements,
 * so the first probe per element computes and caches instead. Every
 * eager writer stores a nonzero value (leptris_name_hash_compute maps
 * 0 to 1), so a nameless element (name_off == 0) is the only case
 * that leaves the sentinel in place — and no name test can match it.
 *
 * Thread-safety as attr_name_hash: racy writes are idempotent (two
 * threads store the same value); documents are single-threaded by
 * contract. */
static inline uint16_t elem_name_hash(struct leptris_element* e) {
    uint16_t h = e->name_hash;
    if (h == 0) {
        if (e->name_off == 0) return 0;
        char* n = elem_name(e);
        h = leptris_name_hash_compute(n);
        e->name_hash = h;
    }
    return h;
}

/* Fast element-name equality check: compare 2-byte hash first,
 * fall back to strcmp only on hash match. Rejects non-matching
 * names in ~1ns vs ~5ns for strcmp on short names. */
static inline int leptris_elem_name_is(LeptrisElement e, const char* name,
                                       uint16_t target_hash) {
    if (!e || elem_name_hash(e) != target_hash) return 0;
    char* n = elem_name(e);
    if (!n) return 0;
    return strcmp(n, name) == 0;
}

/* Inline accessors — use these instead of direct field access. */
static inline char* leptris_elem_prefix_doc(const LeptrisElement e,
                                            struct leptris_document* doc) {
    if (!e) return NULL;
    struct leptris_ns_cache* nc = elem_get_ns_cache_doc(e, doc);
    return nc ? nc->prefix : NULL;
}
static inline char* leptris_elem_prefix(const LeptrisElement e) {
    if (!e) return NULL;
    struct leptris_ns_cache* nc = elem_get_ns_cache(e);
    return nc ? nc->prefix : NULL;
}
static inline char* leptris_elem_ns_uri(const LeptrisElement e) {
    if (!e) return NULL;
    struct leptris_ns_cache* nc = elem_get_ns_cache(e);
    return nc ? nc->namespace_uri : NULL;
}

/* Allocate ns_cache if needed, then set the prefix. Pool required
 * for the one-time allocation. The cache struct is zeroed so all
 * fields (prefix, namespace_uri, declarations) start as NULL.
 * The -doc form is for callers holding the document (parse lanes —
 * during parse the root is not registered yet, so the resolver
 * cannot answer); the plain forms resolve post-parse. */
static inline void leptris_elem_set_prefix_doc(LeptrisElement e,
                                               char* prefix,
                                               LeptrisMemoryPool* pool,
                                               struct leptris_document* doc) {
    if (!e) return;
    struct leptris_ns_cache* nc =
        leptris_elem_cache_ensure_doc(e, pool, doc);
    if (!nc) return;
    nc->prefix = prefix;
}
static inline void leptris_elem_set_prefix(LeptrisElement e, char* prefix,
                                           LeptrisMemoryPool* pool) {
    if (!e) return;
    leptris_elem_set_prefix_doc(e, prefix, pool,
                                leptris_element_get_document(e));
}

/* Allocate ns_cache if needed, then set the namespace URI. */
static inline void leptris_elem_set_ns_uri_doc(LeptrisElement e, char* uri,
                                               LeptrisMemoryPool* pool,
                                               struct leptris_document* doc) {
    if (!e) return;
    struct leptris_ns_cache* nc =
        leptris_elem_cache_ensure_doc(e, pool, doc);
    if (!nc) return;
    nc->namespace_uri = uri;
}
static inline void leptris_elem_set_ns_uri(LeptrisElement e, char* uri,
                                           LeptrisMemoryPool* pool) {
    if (!e) return;
    leptris_elem_set_ns_uri_doc(e, uri, pool,
                                leptris_element_get_document(e));
}

/* #846: split a just-stored QName copy ("p:local") into prefix +
 * local, giving constructed elements the same shape the parser
 * produces (dp_split_hash_name): name points at the local part,
 * ns_cache->prefix at the pre-colon span, hash/len recomputed for
 * the local part. The name storage must be owned and writable
 * (pool or mut-block copy) — the split NULs the colon in place.
 * No-op for colon-free names. */
static inline void leptris_elem_split_qname(LeptrisElement e,
                                            LeptrisMemoryPool* pool) {
    if (!e) return;
    char* nm = elem_name(e);
    if (!nm) return;
    /* Colon probe (S8): a prefix needs >= 3 bytes (prefix + ':' +
     * local), and e->name_len is exact here (every caller sets it
     * before splitting; >254-byte names store 0xFF which keeps the
     * probe). 1-2 byte names skip entirely; short names scan inline —
     * one strchr libc call per created element cost more than the
     * scan (the dp_split_hash_name law). */
    char* colon = NULL;
    size_t probe_len = (e->name_len != 0xFF) ? e->name_len : strlen(nm);
    if (probe_len >= 3) {
        if (probe_len <= 16) {
            for (const char* c9 = nm; *c9; c9++) {
                if (*c9 == ':') { colon = (char*)c9; break; }
            }
        } else {
            colon = strchr(nm, ':');
        }
    }
    /* A colon with NO local part (a trailing ':') is not a QName
     * split — garbage tag names like the tokenizer's 'rdar:' keep
     * their whole token as the local name (html5lib semantics,
     * webkit01:14); splitting produced an empty element name. Neither
     * is one with NO Prefix (a leading ':', which used to split off an
     * empty prefix where the parser splits nothing): the one rule,
     * common/qname.h (leptris#2302). */
    if (!leptris_qname_separates(nm, probe_len, colon)) return;
    /* Lane 18 P1: read the doc backpointer BEFORE the split moves
     * the name — then re-stamp it in a fresh slot so namebp
     * resolution survives (public creates no longer register in
     * the map; the re-stamp keeps prefixed elements resolvable
     * while detached). */
    struct leptris_document* bp_doc =
        leptris_elem_has_namebp(e) ? leptris_elem_namebp_doc(e) : NULL;
    *colon = '\0';
    /* The split runs on the mutation path: bp_doc when the element
     * carries a namebp slot (unattached), else the full resolver.
     * Parse lanes never take this helper. */
    leptris_elem_set_prefix_doc(
        e, nm, pool,
        bp_doc ? bp_doc : leptris_element_get_document(e));
    elem_set_name(e, colon + 1);
    if (bp_doc && pool) {
        char* local = elem_name(e);
        size_t keep_len = strlen(local);
        char* slot = (char*)leptris_pool_alloc(
            pool, sizeof(struct leptris_document*) + keep_len + 1);
        if (slot) {
            *(struct leptris_document**)slot = bp_doc;
            memcpy(slot + sizeof(struct leptris_document*),
                   local, keep_len);
            slot[sizeof(struct leptris_document*) + keep_len] = '\0';
            elem_set_name(e, slot + sizeof(struct leptris_document*));
        } else {
            e->base.eflags &=
                (uint8_t)(~LEPTRIS_NAMEBP_FLAG & 0xFFu);
        }
    } else {
        /* The name moved into the name bytes: the Round-21
         * backpointer slot at name[-1] is no longer the doc — the
         * flag must not outlive the slot. */
        e->base.eflags &= (uint8_t)(~LEPTRIS_NAMEBP_FLAG & 0xFFu);
    }
    char* local = elem_name(e);
    size_t local_len = strlen(local);
    e->name_len = (local_len > 254) ? 0xFF : (uint8_t)local_len;
    e->name_hash = leptris_name_hash_compute(local);
}

/* Get the linked list of xmlns:* declarations on this element.
 * Returns NULL when the element has no namespace declarations
 * (the overwhelmingly common case). TODO 155 Phase B. */
static inline struct leptris_namespace* leptris_elem_namespaces(const LeptrisElement e) {
    if (!e) return NULL;
    struct leptris_ns_cache* nc = elem_get_ns_cache(e);
    return nc ? nc->declarations : NULL;
}

static inline struct leptris_namespace** leptris_elem_namespaces_ptr_doc(
    LeptrisElement e, LeptrisMemoryPool* pool,
    struct leptris_document* doc) {
    struct leptris_ns_cache* c = leptris_elem_cache_ensure_doc(e, pool, doc);
    return c ? &c->declarations : NULL;
}
static inline struct leptris_namespace** leptris_elem_namespaces_ptr(
    LeptrisElement e, LeptrisMemoryPool* pool) {
    struct leptris_ns_cache* c = leptris_elem_cache_ensure(e, pool);
    return c ? &c->declarations : NULL;
}


/* Compile-time element-size tracker (TODO 90).
 *
 * Current layout (Phase 1 + 2a + 2b + 2d complete, 88 bytes):
 *   - 12-byte base (LeptrisNode + uint32_t line for #223)
 *     + 2-byte header + 1-byte attr_count + 2-byte child_count
 *     packed into the 4-byte tail of base's alignment slot
 *     (5 bytes used, 3 pad)
 *   - 24 bytes of cached name/prefix/namespace_uri char* pointers
 *   - 16 bytes of int32_t tree-edge offsets (parent, first/last/next)
 *   - 8 bytes of int32_t attribute-list offsets (first, last)
 *   - 16 bytes of document context (namespaces, document)
 *   - 8 bytes binding_wrapper (LeptrisNode base, #262 FFI cache)
 *
 * pugixml compact node: 44 bytes. The binding_wrapper field adds
 * ~10% memory but eliminates per-node FFI call overhead for
 * language bindings (7× nodeset XPath speedup at Ruby level). */
#ifndef LEPTRIS_STATIC_ASSERT
#  ifdef __cplusplus
#    define LEPTRIS_STATIC_ASSERT(cond, msg) static_assert(cond, msg)
#  elif defined(_MSC_VER)
#    define LEPTRIS_STATIC_ASSERT(cond, msg) static_assert(cond, msg)
#  else
#    define LEPTRIS_STATIC_ASSERT(cond, msg) _Static_assert(cond, msg)
#  endif
#endif

/* Size pins are per-wordsize (#1174): the LP64 layouts shrank on
 * ILP32 targets (armv7, i686) where pointers are 4 bytes. #2279
 * leaves the ELEMENT pointer-free (base 8 + 4-byte header + six
 * int32 edges), so it pins at 36 on BOTH word sizes; the attribute
 * still holds pointers and stays per-wordsize. */
#if SIZE_MAX == UINT64_MAX
LEPTRIS_STATIC_ASSERT(sizeof(struct leptris_element) == 36,
    "#2279: base 8 + name_hash/attr_count/name_len 4 + ns_cache_off + five int32 edges = 36");

LEPTRIS_STATIC_ASSERT(sizeof(struct leptris_attribute) == 40,
    "round 19 attr layout: 16+16+4+2+2 = 40");
#else
/* ILP32: LeptrisNode 16->12 (#1285 slice 3b), 8 (#2279); attribute
 * name_view 16->8 (value union stays 16 via inline_value[16]).
 * The element is pointer-free: same 32 bytes as LP64. */
LEPTRIS_STATIC_ASSERT(sizeof(struct leptris_element) == 36,
    "#2279 ILP32: base 8 + 4 + six int32 edges = 36 bytes");

LEPTRIS_STATIC_ASSERT(sizeof(struct leptris_attribute) == 32,
    "leptris_attribute ILP32 layout: 8+16+4+2+2 = 32");
#endif

/* ============================================================================
 * Compact tree-edge accessors (Phase 2b of TODO 90)
 *
 * Tree edges (parent, first_child, last_child, next_sibling) are stored
 * as int32_t byte-offsets relative to the element's own address, not as
 * raw pointers. This cuts the element struct from 104 → 88 bytes (better
 * cache locality, fewer pool pages on large documents).
 *
 * Offset 0 encodes NULL (no element has zero offset to itself because
 * pool-allocated elements are 8-byte aligned). Read via these inline
 * accessors; never read the `_off` fields directly.
 *
 * Type aliases preserve the original types: parent is always an element;
 * the child/sibling edges may point to any node type (element, text,
 * comment, cdata, pi) so they return LeptrisNode*.
 * ============================================================================ */

static inline LeptrisElement leptris_elem_parent(const LeptrisElement e) {
    return (e)
        ? (LeptrisElement)leptris_compact_int32_decode_inline((void*)e, e->parent_off, &e->parent_off)
        : NULL;
}

static inline LeptrisNode* leptris_elem_first_child(const LeptrisElement e) {
    return (e)
        ? (LeptrisNode*)leptris_compact_int32_decode_inline((void*)e, e->first_child_off, &e->first_child_off)
        : NULL;
}

/* Unified +12 next_sibling_off read (layout pinned by 12 static
 * asserts in dom/edges.h). Keeps element.h's inline child/sibling
 * walkers out of node.c's out-of-line leptris_node_get_next_sibling. */
static LEPTRIS_ALWAYS_INLINE LeptrisNode* leptris_node_next_sibling_fast(
    LeptrisNode* node) {
    if (!node) return NULL;
    unsigned t = (unsigned)node->type;
    if (t > 4u && t != 10u) return NULL;
    int32_t off;
    memcpy(&off, (const char*)node + 12, sizeof(off));
    if (off == 0) return NULL;
    return (LeptrisNode*)leptris_compact_int32_decode_inline(
        (void*)node, off, (const int32_t*)((const char*)node + 12));
}

static inline LeptrisNode* leptris_elem_last_child(const LeptrisElement e) {
    /* TODO 155 Phase C: last_child_off removed. Walk the child list
     * to find the tail. O(child_count); the typical element has few
     * children, and cold paths (mutation, traversal) tolerable.
     * Parse path uses a parser-local cache (DParser.last_child_of_depth)
     * to avoid this walk during the hot parse loop. */
    if (!e) return NULL;
    LeptrisNode* c = leptris_elem_first_child(e);
    if (!c) return NULL;
    while (1) {
        LeptrisNode* next = leptris_node_next_sibling_fast(c);
        if (!next) return c;
        c = next;
    }
}

static inline LeptrisNode* leptris_elem_next_sibling(const LeptrisElement e) {
    return (e)
        ? (LeptrisNode*)leptris_compact_int32_decode_inline((void*)e, e->next_sibling_off, &e->next_sibling_off)
        : NULL;
}

/* Setters. NULL target resets the offset to 0.  TODO 121: on int32
 * overflow (macOS ASLR can place pool-resident nodes > 2GB apart),
 * fall back to the global overflow table keyed on the field address
 * instead of silently dropping the edge. */
static inline void leptris_elem_set_parent(LeptrisElement e, LeptrisElement parent) {
    if (!e) return;
    e->parent_off = leptris_compact_int32_encode_inline(e, parent, &e->parent_off);
}

static inline void leptris_elem_set_first_child(LeptrisElement e, LeptrisNode* child) {
    if (!e) return;
    e->first_child_off = leptris_compact_int32_encode_inline(e, child, &e->first_child_off);
}

static inline void leptris_elem_set_last_child(LeptrisElement e, LeptrisNode* child) {
    /* TODO 155 Phase C: last_child_off removed. This setter is now a
     * no-op retained for ABI compatibility. Callers that need to
     * append a child use leptris_element_append_child_internal, which
     * walks the child list (or uses the parser-local cache). */
    (void)e; (void)child;
}

static inline void leptris_elem_set_next_sibling(LeptrisElement e, LeptrisNode* sibling) {
    if (!e) return;
    e->next_sibling_off = leptris_compact_int32_encode_inline(e, sibling, &e->next_sibling_off);
}

/* Compact attribute-list accessors (Phase 2d of TODO 90).
 * first_attribute and last_attribute are int32_t byte-offsets to
 * leptris_attribute records in the document's pool; 0 = empty list.
 * Pool-allocated, same safety argument as the tree edges. */
static inline struct leptris_attribute* leptris_elem_first_attribute(const LeptrisElement e) {
    return (e)
        ? (struct leptris_attribute*)leptris_compact_int32_decode_inline((void*)e, e->first_attribute_off, &e->first_attribute_off)
        : NULL;
}

static inline struct leptris_attribute* leptris_elem_last_attribute(const LeptrisElement e) {
    /* TODO 155 Phase C: last_attribute_off removed. Walk the attr
     * list to find the tail. O(attr_count) — typically ≤ 10. */
    if (!e) return NULL;
    struct leptris_attribute* a = leptris_elem_first_attribute(e);
    if (!a) return NULL;
    while (leptris_attr_next(a)) a = leptris_attr_next(a);
    return a;
}

static inline void leptris_elem_set_first_attribute(LeptrisElement e, struct leptris_attribute* attr) {
    if (!e) return;
    e->first_attribute_off = leptris_compact_int32_encode_inline(e, attr, &e->first_attribute_off);
}

static inline void leptris_elem_set_last_attribute(LeptrisElement e, struct leptris_attribute* attr) {
    /* TODO 155 Phase C: last_attribute_off removed. No-op retained
     * for ABI compatibility. Callers should use the append helpers
     * (leptris_elem_last_attribute walks the list to find the tail). */
    (void)e; (void)attr;
}

/* LeptrisElement typedef comes from the public include/leptris/types.h
 * (re-exported via leptris.h).  No local redefinition — see TODO 12. */

/* ============================================================================
 * Element Creation
 * ============================================================================ */

/* Create element with StringView (true zero-copy!) */
LeptrisElement leptris_element_create_with_view(
    LeptrisStringView name_view,
    LeptrisMemoryPool* pool
);

/* Create element with in-place string (zero-copy) */
LeptrisElement leptris_element_create_pooled_inplace(char* name, LeptrisMemoryPool* pool);

/* Create element skeleton for the deferred-NUL zero-copy parser path
 * (TODO 113 Phase 5). Element name is left NULL — parser fills it in
 * after consuming the opening tag. See leptris_element_create_zero_copy. */
LeptrisElement leptris_element_create_zero_copy(LeptrisMemoryPool* pool);

/* Create element using memory pool (O(1) bump allocation).
 * Single pool-routed entry point — TODO 26 removed the _fast wrapper. */
LeptrisElement leptris_element_create_pooled(const char* name, LeptrisMemoryPool* pool);

void leptris_element_free(LeptrisElement elem);

/* ============================================================================
 * Hot Accessor Functions (static inline for performance)
 * ============================================================================ */

/* These are static inline to eliminate function call overhead.
 * The compiler can inline these across translation units for maximum performance.
 * All are simple field accesses with NULL checks - O(1) operations. */

static inline LeptrisElement leptris_element_get_parent(LeptrisElement elem) {
    return leptris_elem_parent(elem);
}

static inline LeptrisElement leptris_element_get_first_child(LeptrisElement elem) {
    if (!elem) return NULL;

    /* Fast path: if first child is an element, return immediately
     * This covers the common case where elements are directly nested */
    LeptrisNode* node = leptris_elem_first_child(elem);
    if (node && node->type == LEPTRIS_NODE_TYPE_ELEMENT) {
        return (LeptrisElement)node;
    }

    /* Slow path: skip non-element nodes (text, comments, etc.) */
    while (node) {
        if (node->type == LEPTRIS_NODE_TYPE_ELEMENT) {
            return (LeptrisElement)node;
        }
        node = leptris_node_next_sibling_fast(node);
    }
    return NULL;
}

static inline LeptrisElement leptris_element_get_last_child(LeptrisElement elem) {
    if (!elem) return NULL;

    /* last_child might point to a non-element node (text, comment, etc.)
     * We need to scan from first_child to find the last element child */
    LeptrisNode* node = leptris_elem_first_child(elem);
    LeptrisElement last_elem = NULL;

    while (node) {
        if (node->type == LEPTRIS_NODE_TYPE_ELEMENT) {
            last_elem = (LeptrisElement)node;
        }
        node = leptris_node_next_sibling_fast(node);
    }
    return last_elem;
}

static inline LeptrisElement leptris_element_get_next_sibling(LeptrisElement elem) {
    if (!elem) return NULL;
    /* Get next sibling and skip non-element nodes
     * This implements the XPath semantics where sibling axis only returns elements */
    LeptrisNode* next = leptris_elem_next_sibling(elem);

    /* Fast path: if next sibling is an element, return immediately
     * This covers the common case where elements are directly nested */
    if (next && next->type == LEPTRIS_NODE_TYPE_ELEMENT) {
        return (LeptrisElement)next;
    }

    /* Slow path: skip non-element nodes (text, comments, etc.) */
    while (next && next->type != LEPTRIS_NODE_TYPE_ELEMENT) {
        next = leptris_node_next_sibling_fast(next);
    }

    return (LeptrisElement)next;
}

/* ============================================================================
 * Compressed Pointer Access Functions (deprecated/removed - use inline above)
 * ============================================================================ */
LeptrisElement leptris_element_get_parent(LeptrisElement elem);
LeptrisElement leptris_element_get_first_child(LeptrisElement elem);
LeptrisElement leptris_element_get_last_child(LeptrisElement elem);
LeptrisElement leptris_element_get_next_sibling(LeptrisElement elem);

/* Set encoded pointers in element */
void leptris_element_set_parent(LeptrisElement elem, LeptrisElement parent);
void leptris_element_set_first_child(LeptrisElement elem, LeptrisElement child);
void leptris_element_set_last_child(LeptrisElement elem, LeptrisElement child);
void leptris_element_set_next_sibling(LeptrisElement elem, LeptrisElement sibling);

/* Cache invalidation hook: no-op since children_array was removed in
 * TODO 90 Phase 1. Retained as a single mutation-site chokepoint so a
 * future compact-storage cache (e.g. pugixml-style compact pointer
 * table) can plug in without touching every mutation call site. */
static inline void leptris_element_invalidate_child_cache(LeptrisElement elem) {
    /* Lane-18 round 13: the hook now drives the ns_cache child-
     * iteration cache (child_idx/child_node below). Bumping child_gen
     * AND nulling child_node means a stale cache can never serve a
     * node even across a 2^32 generation wrap. */
    struct leptris_ns_cache* c = elem_get_ns_cache(elem);
    if (c) {
        c->child_gen++;
        c->child_node = NULL;
    }
}

/* ============================================================================
 * Attribute Access Functions
 * ============================================================================ */

/* Get first attribute from element */
struct leptris_attribute* leptris_element_get_first_attribute(LeptrisElement elem);

/* Set first attribute in element */
void leptris_element_set_first_attribute(LeptrisElement elem, struct leptris_attribute* attr);

/* Get attribute count (size_t for public API compatibility — TODO 138) */
LEPTRIS_API size_t leptris_element_attribute_count(LeptrisElement elem);

/* Get attribute by index */
struct leptris_attribute* leptris_element_get_attribute_by_index(LeptrisElement elem, size_t index);

/* Get attribute by name */
struct leptris_attribute* leptris_element_get_attribute_by_name(LeptrisElement elem, const char* name);

/* Get attribute by name (StringView version - internal, faster) */
struct leptris_attribute* leptris_element_get_attribute_by_name_view(LeptrisElement elem, LeptrisStringView name);

/* Add attribute to element */
int leptris_element_add_attribute(LeptrisElement elem,
                                LeptrisStringView name_view,
                                LeptrisStringView value_view,
                                LeptrisMemoryPool* pool);

/* Add attribute in deferred-NUL mode (TODO 113 Phase 5).
 * Leaves attr->name and attr->value NULL; parser finalizes them
 * after consuming the opening tag. */
int leptris_element_add_attribute_zero_copy(LeptrisElement elem,
                                           LeptrisStringView name_view,
                                           LeptrisStringView value_view,
                                           LeptrisMemoryPool* pool);

/* ============================================================================
 * Name and Namespace Access
 * ============================================================================ */

/* Get element name (lazy conversion from StringView to C string) */
const char* leptris_element_get_name(LeptrisElement elem);

/* Set prefix using StringView (zero-copy!) */

/* Set namespace URI from StringView (eager pool-strdup — TODO 90).
 * The namespace_uri_view field was removed from the struct; this
 * setter does the conversion eagerly so the cached char* is always
 * available. */
void leptris_element_set_namespace_uri_view(LeptrisElement elem, LeptrisStringView uri_view);

/* Get element prefix */
const char* leptris_element_get_prefix(LeptrisElement elem);

/* Get element namespace URI */
const char* leptris_element_get_namespace_uri(LeptrisElement elem);

/* Legacy functions for C string input */
void leptris_element_set_prefix(LeptrisElement elem, const char* prefix);
void leptris_element_set_namespace_uri(LeptrisElement elem, const char* uri);

/* ============================================================================
 * Internal StringView Accessors (for performance-critical internal code)
 * ============================================================================ */

/* Get element name as StringView (derived from the name string). */
static inline LeptrisStringView leptris_element_name_view(LeptrisElement elem) {
    char* n = elem ? elem_name(elem) : NULL;
    return n ? leptris_sv_from_ptr(n, strlen(n)) : leptris_sv_empty();
}

/* Get element prefix as StringView (NO conversion, O(1) access) */
static inline LeptrisStringView leptris_element_prefix_view(LeptrisElement elem) {
    char* p = leptris_elem_prefix(elem);
    return p ? leptris_sv_from_ptr(p, strlen(p)) : leptris_sv_empty();
}

/* Get element namespace URI as StringView (derived from cached char*). */
static inline LeptrisStringView leptris_element_namespace_view(LeptrisElement elem) {
    char* u = leptris_elem_ns_uri(elem);
    return u ? leptris_sv_from_ptr(u, strlen(u)) : leptris_sv_empty();
}

/* Get attribute name as StringView (NO conversion, O(1) access) */
static inline LeptrisStringView leptris_attribute_name_view(const struct leptris_attribute* attr) {
    return attr ? attr->name_view : leptris_sv_empty();
}

/* Get attribute value as StringView (NO conversion, O(1) access) */
static inline LeptrisStringView leptris_attribute_value_view(const struct leptris_attribute* attr) {
    return attr ? leptris_attr_value_sv(attr) : leptris_sv_empty();
}

/* Fast name comparison helpers (for hot paths like traversal) */
static inline int leptris_element_name_equals(LeptrisElement elem, LeptrisStringView name) {
    if (!elem) return 0;
    char* n = elem_name(elem);
    if (!n) return 0;
    return name.length == strlen(n) &&
           memcmp(n, name.data, name.length) == 0;
}

static inline int leptris_element_name_equals_lit(LeptrisElement elem, const char* lit) {
    if (!elem || !lit) return 0;
    char* n = elem_name(elem);
    if (!n) return 0;
    return strcmp(n, lit) == 0;
}

/* ============================================================================
 * Child Access Functions
 * ============================================================================ */

/* Get child count */
LEPTRIS_API size_t leptris_element_child_count(LeptrisElement elem);

/* Get child by index */
LeptrisElement leptris_element_get_child(LeptrisElement elem, uint16_t index);

/* ============================================================================
 * Legacy Public API Functions (compatibility wrappers)
 * ============================================================================ */

/* Add attribute (legacy C string API) */
void leptris_element_add_attribute_legacy(LeptrisElement elem,
                                   const char* name,
                                   const char* value);

/* Add attribute using memory pool (fast) */
void leptris_element_add_attribute_pooled(LeptrisElement elem,
                                   const char* name,
                                   const char* value,
                                   LeptrisMemoryPool* pool);

/* Add attribute with in-place strings (zero-copy) */
void leptris_element_add_attribute_pooled_inplace(LeptrisElement elem,
                                                   char* name,
                                                   char* value,
                                                   LeptrisMemoryPool* pool);

/* Get attribute value by name (legacy API) */
const char* leptris_element_get_attribute_legacy(LeptrisElement elem, const char* name);

/* NOTE: Use leptris_namespace_new() + leptris_element_add_namespace() from leptris_memory.h
 * for proper namespace management. This function is deprecated. */
void leptris_element_add_namespace_deprecated(LeptrisElement elem,
                                             const char* prefix,
                                             const char* uri);

/* Add namespace with in-place strings (zero-copy) */
void leptris_element_add_namespace_inplace(LeptrisElement elem,
                                           char* prefix,
                                           char* uri,
                                           LeptrisMemoryPool* pool);

/* Create namespace structure using pool allocation (recommended for parsing)
 * Namespace and strings are automatically freed when pool is destroyed.
 * This supports multiple documents being parsed simultaneously. */
struct leptris_namespace* leptris_namespace_new_pooled(
    const char* prefix,
    const char* uri,
    LeptrisMemoryPool* pool);

/* Lookup namespace URI by prefix */
const char* leptris_element_lookup_namespace(LeptrisElement elem,
                                             const char* prefix);

/* Children manipulation */
void leptris_element_append_child_internal(LeptrisElement elem, LeptrisNode* child);
void leptris_element_append_child_internal_doc(LeptrisElement elem, LeptrisNode* child,
                                              struct leptris_document* doc);
/* #1225: validated last-child hint skips the tail-cache/walk. */
void leptris_element_append_child_tail(LeptrisElement elem,
                                       LeptrisNode* child,
                                       struct leptris_document* doc,
                                       LeptrisNode* hint);
/* leptris/yeptris-py#249: leptris_element_append_child_tail plus the public append's
 * document bookkeeping (child-cache invalidate + element prefix
 * index/rank invalidate). For build loops that track their own tail
 * stack (iterparse). */
void leptris_element_append_child_tail_sync(LeptrisElement elem,
                                            LeptrisNode* child,
                                            struct leptris_document* doc,
                                            LeptrisNode* hint);
void leptris_element_prepend_child_internal(LeptrisElement elem, LeptrisNode* child);

/* Bulk allocation for subtree copy (10-15% faster for large subtrees) */
LeptrisElement leptris_element_append_copy_bulk(LeptrisElement parent, LeptrisElement source);

/* Text content extraction (concatenates all text nodes) */
char* leptris_element_get_text_content(LeptrisElement elem);

/* Document tree operations */
void leptris_element_set_document_tree(LeptrisElement elem, struct leptris_document* doc);

/* ============================================================================
 * Subtree Analysis (for bulk allocation planning)
 * ============================================================================ */

/* Structure to hold subtree statistics for bulk allocation */
typedef struct leptris_subtree_stats {
    uint32_t element_count;    /* Total elements in subtree */
    uint32_t attribute_count;  /* Total attributes in subtree */
    uint32_t text_count;       /* Total text nodes in subtree */
    uint32_t comment_count;    /* Total comment nodes in subtree */
    uint32_t cdata_count;     /* Total CDATA sections in subtree */
    uint32_t pi_count;         /* Total PIs in subtree */
} LeptrisSubtreeStats;

/* Count all nodes in subtree (for bulk allocation planning)
 * Recursively traverses element tree and counts all nodes by type.
 * Used to pre-calculate allocation size for bulk operations.
 *
 * @param elem Root element to count
 * @param stats Output structure to fill with counts
 */
void leptris_element_count_subtree(LeptrisElement elem, LeptrisSubtreeStats* stats);

/* Internal pair accessor: the N-th namespace declaration of elem in a
 * single scan (the public prefix/uri accessors each rescan the whole
 * namespace list / attribute list independently). Returns 1 when
 * index exists; 0 ends the declaration list. */
int leptris_element_ns_decl_at_internal(LeptrisElement elem, size_t index,
                                        const char** out_prefix,
                                        const char** out_uri);

/* ============================================================================
 * Casting Helpers
 * ============================================================================ */

#define LEPTRIS_NODE_AS_ELEMENT(node) \
    (LEPTRIS_NODE_IS_ELEMENT(node) ? (LeptrisElement)(node) : NULL)

#define LEPTRIS_ELEMENT_AS_NODE(elem) \
    ((LeptrisNode*)(elem))

#include "root_doc_map.h" /* leptris_element_get_document_mutation tiers */

#endif /* LEPTRIS_DOM_ELEMENT_H */
