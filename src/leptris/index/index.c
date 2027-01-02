/* src/leptris/index/index.c — structural index (flat, DOM-free parse).
 *
 * One pass over the input builds flat arrays instead of a DOM:
 *   - tags:   16-byte LeptrisIndexTag records, document (pre-order)
 *   - attrs:  LeptrisIndexAttr side table (owner ascending)
 *   - texts:  LeptrisIndexText side table (document order)
 *   - miscs:  LeptrisIndexMisc side table (XML decl / comment / PI /
 *             DOCTYPE, document order)
 *   - names:  interned distinct element qnames (LeptrisIndexName)
 * Every string view is an (off,len) range into one parser-owned copy
 * of the input. No per-node pointers, no per-node headers, no
 * per-node allocation.
 *
 * Full XML 1.0 document grammar is scanned: XML declaration, elements,
 * attributes (quoted, either quote char), character data, CDATA
 * sections, comments, processing instructions, DOCTYPE declarations
 * with an optional internal subset, entity/character references (left
 * raw in text/attribute values; decoded on demand by
 * leptris_index_string_value). Malformed input returns
 * LEPTRIS_ERROR_PARSE.
 *
 * Static helpers are prefixed idx_ so the amalgamated single-TU build
 * has no name collisions. */

/* glibc hides MAP_ANONYMOUS under -std=c99 (__STRICT_ANSI__), and the
 * build's _POSIX_C_SOURCE=200809L puts Apple's headers in strict mode;
 * restore the BSD/POSIX names before any system include (same pattern
 * as memory/arena.c). glibc < 2.19 (manylinux2014 is 2.17) predates
 * _DEFAULT_SOURCE: there the BSD feature macro is what exposes the BSD
 * names (MAP_ANON/MAP_ANONYMOUS), so define it too. Newer glibc
 * accepts both (the deprecation warning only fires when _BSD_SOURCE is
 * set without _DEFAULT_SOURCE). */
#if defined(__linux__) && !defined(_DEFAULT_SOURCE)
#define _DEFAULT_SOURCE 1
#endif
#if defined(__linux__) && !defined(_BSD_SOURCE)
#define _BSD_SOURCE 1
#endif
#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE 1
#endif

#include "../../include/leptris/index/index.h"
#include "../common/port.h"
#include <stdlib.h>
#include <string.h>

/* SIMD / threading feature detection for the phase-3/4 fast paths. The
 * scanner keeps a portable scalar fallback for every platform. */
#if defined(__AVX2__) && (defined(__x86_64__) || defined(_M_X64) || \
                          defined(__i386__) || defined(_M_IX86))
#  define IDX_SIMD_AVX2 1
#  include <immintrin.h>
#endif
#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86) && _M_IX86_FP >= 2)
#  define IDX_SIMD_SSE2 1
#  include <emmintrin.h>
#elif defined(__aarch64__) || defined(_M_ARM64)
#  define IDX_SIMD_NEON 1
#  include <arm_neon.h>
#endif

/* Phase 13: x86_64 AVX2 attribute/long-value fast paths. The kernels
 * live in this TU under __attribute__((target("avx2"))) so a plain
 * x86_64 build (no -mavx2 on this file) gets them; they are entered
 * only when the load-time cached leptris_cpu_detect() verdict reports
 * AVX2 — including the SIGILL execute-canary that guards Rosetta 2 /
 * QEMU CPUID masks (common/cpu.c, #2039). Toolchains without the target
 * attribute (MSVC), non-x86_64 targets, and builds that define
 * LEPTRIS_INDEX_DISABLE_AVX2 keep the SWAR/SSE2/NEON paths. */
#if (defined(__x86_64__) || defined(_M_X64)) && \
    (defined(__GNUC__) || defined(__clang__)) && \
    !defined(LEPTRIS_INDEX_DISABLE_AVX2)
#  define IDX_HAS_AVX2_ATTR 1
#  include <immintrin.h>
#  include "../common/cpu.h"
#  define IDX_AVX2_TARGET __attribute__((target("avx2")))
/* Bit range [lo, hi) as a 32-bit mask (0 <= lo, hi <= 32; never shifts
 * by 32 or more). */
static inline uint32_t idx_bits_range(unsigned lo, unsigned hi) {
    if (hi <= lo || lo >= 32u) return 0;
    if (hi > 32u) hi = 32u;
    return (uint32_t)((((uint64_t)1u << (hi - lo)) - 1u) << lo);
}
/* Cached runtime verdict, computed once at library load (the same
 * load-time init model as simd_text.c; a lazy first-use check would race
 * under the parallel scanner). LEPTRIS_INDEX_NO_AVX2 is a test /
 * differential hook to exercise the generic SWAR path on AVX2 hardware. */
static int idx_avx2_attr_runtime;
static int idx_avx2_attr_enabled;
static void idx_avx2_attr_init(void) {
    const char* off = getenv("LEPTRIS_INDEX_NO_AVX2");
    idx_avx2_attr_runtime = (!off || !*off) &&
        leptris_cpu_detect() >= LEPTRIS_CPU_AVX2;
    idx_avx2_attr_enabled = idx_avx2_attr_runtime;
}
LEPTRIS_CONSTRUCTOR(idx_avx2_attr_init)
/* Test hook: 0 forces the generic path, 1 restores the runtime verdict;
 * returns the effective state (1 = AVX2 attribute/long-value path active). */
int leptris_index_avx2_for_tests(int mode) {
    if (mode == 0) idx_avx2_attr_enabled = 0;
    else if (mode == 1) idx_avx2_attr_enabled = idx_avx2_attr_runtime;
    return idx_avx2_attr_enabled;
}
#else
int leptris_index_avx2_for_tests(int mode) {
    (void)mode;
    return 0;
}
#endif

#if defined(__EMSCRIPTEN__) || defined(__wasm__) || defined(__wasm32__) || \
    defined(__wasm64__)
/* Every wasm target (Emscripten, wasm32-unknown-unknown for wasm-pack /
 * Rust) has no pthread_create: the Rust wasm32 sysroot's <pthread.h>
 * stub declares no pthread_t/pthread_create/pthread_join, and
 * __EMSCRIPTEN__ is not defined there. Run the parts serially. */
#  define IDX_SERIAL_PARTS 1
#elif defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#  define IDX_WIN_THREADS 1
#else
#  include <pthread.h>
#  define IDX_PTHREADS 1
#endif

/* Large table-allocation backend (phase 12). The parallel parse builds
 * one table set per part and frees each part's tables as its slice is
 * copied into the destination; on macOS malloc keeps freed large blocks
 * in the process RSS, so the transient peak stayed ~2x the tables
 * (17.0 GB on the 5.1 GB shape). For parallel inputs at or above
 * IDX_BIG_ALLOC_INPUT_MIN, each part's table allocations at or above
 * IDX_BIG_ALLOC_MIN are mmap/VirtualAlloc-backed so releasing a part
 * actually returns its pages (and the copy phase munmaps consumed
 * prefixes). Smaller inputs keep malloc: its page reuse avoids fresh
 * zero-page faults on repeated in-process parses. Within a part the
 * backend is chosen by the byte size alone, so a free with the array's
 * capacity-sized bytes always matches the allocator that created it.
 * Stands down under ASAN (the malloc path keeps redzones/leak checks)
 * and on targets without mmap. */
#define IDX_BIG_ALLOC_MIN (1u * 1024u * 1024u)
/* Only parallel parses of inputs at or above this size use the mmap
 * backend for their part tables: that is where the 2x transient table
 * peak exceeds a gigabyte. Smaller inputs keep malloc's page reuse (no
 * fresh zero-page faulting on repeated in-process parses). */
#define IDX_BIG_ALLOC_INPUT_MIN (1024u * 1024u * 1024u)
#if defined(_WIN32)
#  define IDX_HAS_BIG_MMAP 0 /* handled below with VirtualAlloc */
#  define IDX_HAS_WIN_BIG 1
#elif defined(__unix__) || defined(__APPLE__) || defined(__MACH__)
#  if defined(__EMSCRIPTEN__) || defined(__wasm__) || defined(__wasm32__) || \
      defined(__wasm64__)
#    define IDX_HAS_BIG_MMAP 0
#  elif defined(__has_feature)
#    if __has_feature(address_sanitizer)
#      define IDX_HAS_BIG_MMAP 0
#    else
#      define IDX_HAS_BIG_MMAP 1
#    endif
#  elif defined(__SANITIZE_ADDRESS__)
#    define IDX_HAS_BIG_MMAP 0
#  else
#    define IDX_HAS_BIG_MMAP 1
#  endif
#else
#  define IDX_HAS_BIG_MMAP 0
#endif
#if !defined(IDX_HAS_WIN_BIG)
#  define IDX_HAS_WIN_BIG 0
#endif
#if defined(IDX_HAS_BIG_MMAP) && IDX_HAS_BIG_MMAP
#  include <sys/mman.h>
#  include <unistd.h>
#  if !defined(MAP_ANONYMOUS) && defined(MAP_ANON)
#    define MAP_ANONYMOUS MAP_ANON
#  endif
#endif

#ifdef __cplusplus
#error "index.c is C99"
#endif

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(LeptrisIndexTag) == 16, "LeptrisIndexTag must stay 16 bytes");
#endif

/* Large table-allocation backend (phase 12): see the block above.
 * bytes is the array's capacity-sized byte count, identical at alloc,
 * grow and free so the backend choice (mmap/VirtualAlloc vs malloc) is
 * always reproducible from the size alone. */
static void* idx_alloc_bytes(size_t bytes) {
    if (bytes == 0) return NULL;
#if IDX_HAS_WIN_BIG
    if (bytes >= IDX_BIG_ALLOC_MIN)
        return VirtualAlloc(NULL, bytes, MEM_COMMIT | MEM_RESERVE,
                            PAGE_READWRITE);
#elif defined(IDX_HAS_BIG_MMAP) && IDX_HAS_BIG_MMAP
    if (bytes >= IDX_BIG_ALLOC_MIN) {
        void* p = mmap(NULL, bytes, PROT_READ | PROT_WRITE,
                       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        return p == MAP_FAILED ? NULL : p;
    }
#endif
    return malloc(bytes);
}

static void idx_free_bytes(void* p, size_t bytes) {
    if (!p) return;
#if IDX_HAS_WIN_BIG
    if (bytes >= IDX_BIG_ALLOC_MIN) {
        VirtualFree(p, 0, MEM_RELEASE);
        return;
    }
#elif defined(IDX_HAS_BIG_MMAP) && IDX_HAS_BIG_MMAP
    if (bytes >= IDX_BIG_ALLOC_MIN) {
        munmap(p, bytes);
        return;
    }
#else
    (void)bytes;
#endif
    free(p);
}

#if defined(IDX_HAS_BIG_MMAP) && IDX_HAS_BIG_MMAP
/* Release source pages a merge copy has already consumed (phase 12).
 * The part tables are mmap-backed, so munmapping a consumed page-aligned
 * prefix returns those pages to the OS immediately (macOS keeps
 * madvise/freed large blocks in the process RSS). Released in 4 MiB
 * batches; the final partial page (and any unconsumed tail) is unmapped
 * by the table free. munmap over an already-unmapped prefix is harmless
 * (verified on macOS and Linux). */
static inline void idx_release_prefix(void* base, size_t cap_bytes,
                                      size_t* released, size_t upto) {
    size_t pagesz, end;
    if (cap_bytes < IDX_BIG_ALLOC_MIN) return;
    if (upto < *released + (4u * 1024u * 1024u)) return;
    pagesz = (size_t)sysconf(_SC_PAGESIZE);
    if (pagesz == 0) return;
    end = upto & ~(pagesz - 1u);
    if (end > *released) {
        munmap((char*)base + *released, end - *released);
        *released = end;
    }
}
#else
static inline void idx_release_prefix(void* base, size_t cap_bytes,
                                      size_t* released, size_t upto) {
    (void)base;
    (void)cap_bytes;
    (void)released;
    (void)upto;
}
#endif

static void* idx_realloc_bytes(void* p, size_t old_bytes, size_t new_bytes) {
    if (new_bytes == 0) {
        idx_free_bytes(p, old_bytes);
        return NULL;
    }
    if (!p) return idx_alloc_bytes(new_bytes);
#if IDX_HAS_WIN_BIG || (defined(IDX_HAS_BIG_MMAP) && IDX_HAS_BIG_MMAP)
    if (old_bytes < IDX_BIG_ALLOC_MIN && new_bytes < IDX_BIG_ALLOC_MIN)
        return realloc(p, new_bytes);
    {
        void* np = idx_alloc_bytes(new_bytes);
        if (!np) return NULL;
        memcpy(np, p, old_bytes < new_bytes ? old_bytes : new_bytes);
        idx_free_bytes(p, old_bytes);
        return np;
    }
#else
    (void)old_bytes;
    return realloc(p, new_bytes);
#endif
}

/* Narrow inputs (<= 4 GiB - 256, the historical ceiling) keep absolute
 * uint32 table offsets. Segmented inputs above it are cut into canonical
 * segments below the ceiling: a fixed 256 MiB target (scaled up only for
 * inputs above 255 * 256 MiB) snapped forward to the next markup-token
 * boundary, at most IDX_MAX_SEGMENTS segments (uint8 segment ids). The
 * canonical segmentation depends only on the input length, never on the
 * thread count, so single- and multi-thread parses produce byte-
 * identical tables and segment side tables. */
#define IDX_NARROW_MAX_LEN 0xFFFFFF00u
#define IDX_SEG_MIN_LEN (256u * 1024u * 1024u)
#define IDX_SEG_MAX_LEN 0xFFFFFF00u
#define IDX_MAX_SEGMENTS 255u

/* Fragment scanners (parallel parse). A chunk may start at ANY markup
 * token boundary — not only between the document element's children —
 * so the open-element stack at a chunk start is unknown to its
 * scanner. A reference to an element opened in an earlier chunk (or to
 * the document level) is encoded as a tagged 31-bit "inherited pop
 * count": IDX_INHERITED(c) means "the top of the inherited stack after
 * c inherited closes". The merge resolves it against the global stack
 * snapshot at the chunk start (H entries): start_stack[H - c - 1] when
 * c < H, and the document level (LEPTRIS_INDEX_NONE) when c == H. A
 * local tag index is always < IDX_INHERITED_FLAG. */
#define IDX_INHERITED_FLAG 0x80000000u
#define IDX_INHERITED(c) (IDX_INHERITED_FLAG | (uint32_t)(c))

/* One close tag in a fragment chunk that closes an element opened in an
 * earlier chunk (a "pop" off the inherited stack). The merge validates
 * the name against the global stack top and writes end_off into that
 * tag's record. */
typedef struct IdxPop {
    uint32_t name_off;
    uint32_t name_len;
    uint32_t end_off;
} IdxPop;

struct leptris_index {
    char* buf;              /* input bytes (owned copy, or the caller's borrowed buffer) */
    size_t buf_len;
    int buf_owned;          /* 0 when parsed with LEPTRIS_INDEX_BORROW_INPUT */
    LeptrisIndexTag* tags;  size_t ntags, ctags;
    LeptrisIndexAttr* attrs; size_t nattrs, cattrs;
    LeptrisIndexText* texts; size_t ntexts, ctexts;
    LeptrisIndexMisc* miscs; size_t nmiscs, cmiscs;
    LeptrisIndexName* names; size_t nnames, cnames;
    uint32_t* name_slots;   /* open addressing: id + 1, 0 = empty */
    size_t name_cap;
    uint32_t root;          /* root tag index, or LEPTRIS_INDEX_NONE */
    /* Recent-name cache for idx_intern (id + 1; 0 = empty slot): a
     * direct-mapped 32-slot table keyed by (first byte, length) — the
     * phase-3 4-slot linear ring only hit 32 % on the PubMed-like name
     * stream; this one hits ~71 % with a single probe. (Keep this block
     * before the fragment fields so the hot single-thread struct layout
     * stays identical to the pre-phase-10 one.) */
    uint32_t ring_off[32], ring_len[32], ring_id[32];
    /* Fragment-scan bookkeeping (parallel parse, IDX_PART_FRAG): the
     * inherited close tags in document order and the local tag indices
     * of the elements left open at the chunk end (bottom to top). */
    IdxPop* pops; size_t npops, cpops;
    uint32_t* opens; size_t nopens, copens;
    /* Segmented layout for inputs above the 32-bit offset ceiling (4 GiB
     * - 256): the document is cut at canonical markup-token boundaries
     * into segments below the ceiling; table .off fields stay uint32 but
     * are segment-relative, and these side tables map them back to
     * absolute offsets. All zero/NULL for a non-segmented index. */
    size_t nsegs;               /* 0 = non-segmented (absolute uint32 offsets) */
    uint64_t* seg_base;         /* nsegs entries: absolute segment start */
    size_t* seg_tag_base;       /* nsegs + 1: first global tag index per segment */
    uint8_t* tag_end_seg;       /* tags: segment holding end_off */
    uint8_t* text_seg;          /* texts: segment holding off */
    uint8_t* misc_seg;          /* miscs: segment holding off */
    uint8_t* name_seg;          /* names (cnames capacity): segment holding off */
    /* Append-mode scan context (single-thread segmented parse scans each
     * segment straight into these tables): absolute byte offset of the
     * segment being scanned and the full document length, used by the
     * scanner's growth projection. */
    size_t scan_off, scan_total;
    int big_alloc;          /* parallel parts: table arrays use the big
                             * mmap allocator so early release returns pages */
};

/* ------------------------------------------------------------------ */
/* Small helpers                                                       */
/* ------------------------------------------------------------------ */

/* ASCII character classes: bit 1 = NameStartChar, bit 2 = NameChar,
 * bit 4 = whitespace. Bytes >= 0x80 are NameStartChar (the scanner
 * treats them as name bytes; full Unicode classes are the strict-WF
 * pass's job). */
static const unsigned char idx_ascii_class[128] = {
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04, 0x04, 0x00, 0x00, 0x04, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x02, 0x00,
    0x02, 0x02, 0x02, 0x02, 0x02, 0x02, 0x02, 0x02, 0x02, 0x02, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x03, 0x03, 0x03, 0x03, 0x03, 0x03, 0x03, 0x03, 0x03, 0x03, 0x03, 0x03, 0x03, 0x03, 0x03,
    0x03, 0x03, 0x03, 0x03, 0x03, 0x03, 0x03, 0x03, 0x03, 0x03, 0x03, 0x00, 0x00, 0x00, 0x00, 0x03,
    0x00, 0x03, 0x03, 0x03, 0x03, 0x03, 0x03, 0x03, 0x03, 0x03, 0x03, 0x03, 0x03, 0x03, 0x03, 0x03,
    0x03, 0x03, 0x03, 0x03, 0x03, 0x03, 0x03, 0x03, 0x03, 0x03, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00,
};

/* Phase 7: 256-entry Name class table for the single-load short-attribute
 * fast loop: bit 0 = NameStartChar, bit 1 = NameChar (the ASCII rows are
 * idx_ascii_class & 3; bytes >= 0x80 are both, matching idx_name_start /
 * idx_name_char). Indexing by the raw byte removes the c >= 0x80 branch
 * from the per-byte name checks. */
static const unsigned char idx_name_class256[256] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 2, 0,
    2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 3, 0, 0, 0, 0, 0,
    0, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3,
    3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 0, 0, 0, 0, 3,
    0, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3,
    3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 0, 0, 0, 0, 0,
    3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3,
    3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3,
    3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3,
    3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3,
    3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3,
    3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3,
    3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3,
    3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3,
};

static inline int idx_ws(unsigned char c) {
    return c < 0x80 && (idx_ascii_class[c] & 0x04u) != 0;
}

static inline int idx_name_start(unsigned char c) {
    return c >= 0x80 || (idx_ascii_class[c] & 0x01u) != 0;
}

static inline int idx_name_char(unsigned char c) {
    return c >= 0x80 || (idx_ascii_class[c] & 0x03u) != 0;
}

/* Inline short-span equality: word loads at first and last 8 bytes for
 * spans >= 8 bytes (plus a middle loop for spans > 16 — the first and
 * last words alone would miss a difference in bytes 8..n-9), a byte
 * loop below 8. Every hot equality check (intern ring, hash probe,
 * end-tag match) compares spans whose length is only known at run time,
 * so a libc memcmp call per check would dominate; this stays inlined and
 * exact. */
static inline int idx_memeq(const char* a, const char* b, size_t n) {
    if (n >= 8) {
        uint64_t x, y;
        memcpy(&x, a, 8);
        memcpy(&y, b, 8);
        if (x != y) return 0;
        memcpy(&x, a + n - 8, 8);
        memcpy(&y, b + n - 8, 8);
        if (x != y) return 0;
        for (size_t i = 8; i + 8 < n; i++)
            if (a[i] != b[i]) return 0;
        return 1;
    }
    for (size_t i = 0; i < n; i++)
        if (a[i] != b[i]) return 0;
    return 1;
}

/* Wide equality: the caller guarantees at least 8 readable bytes at a
 * and b, so short names (the common case on tag-dense documents: 2–7
 * byte local names) compare with two word loads and a shift instead of
 * a per-byte loop. The shift is endian-aware: the first n memory bytes
 * are the low n bytes of the loaded word on little-endian hosts and the
 * high n bytes on big-endian ones. */
static inline int idx_memeq_w(const char* a, const char* b, size_t n) {
    if (n >= 8) return idx_memeq(a, b, n);
    if (n == 0) return 1;
    {
        uint64_t x, y;
        memcpy(&x, a, 8);
        memcpy(&y, b, 8);
        uint64_t d = x ^ y;
#if defined(__BYTE_ORDER__) && defined(__ORDER_BIG_ENDIAN__) && \
    __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
        return (d >> ((8 - n) * 8)) == 0;
#else
        return (d << ((8 - n) * 8)) == 0;
#endif
    }
}

/* ------------------------------------------------------------------ */
/* SWAR byte classification (8 bytes per word)                        */
/* ------------------------------------------------------------------ */

#define IDX_H8    0x8080808080808080ULL
#define IDX_ONES8 0x0101010101010101ULL

/* High bit set on every lane of x equal to byte c (exact for any byte
 * values: the classic zero-byte test on x ^ c). */
static inline uint64_t idx_swar_eq(uint64_t x, unsigned char c) {
    uint64_t v = x ^ (IDX_ONES8 * (uint64_t)c);
    return (v - IDX_ONES8) & ~v & IDX_H8;
}

/* ------------------------------------------------------------------ */
/* Quoted-value scan: closing quote + attribute flags in one pass     */
/* ------------------------------------------------------------------ */

#if defined(IDX_SIMD_SSE2)
static inline uint32_t idx_mask16(__m128i m) {
    return (uint32_t)_mm_movemask_epi8(m);
}
#elif defined(IDX_SIMD_NEON)
/* 16-byte lane mask (0xFF lanes -> bit set) to a 16-bit integer. */
static inline uint32_t idx_mask16(uint8x16_t m) {
    static const uint8_t w[8] = {1, 2, 4, 8, 16, 32, 64, 128};
    uint8x8_t wv = vld1_u8(w);
    uint32_t lo = (uint32_t)vaddv_u8(vand_u8(vget_low_u8(m), wv));
    uint32_t hi = (uint32_t)vaddv_u8(vand_u8(vget_high_u8(m), wv));
    return lo | (hi << 8);
}
#endif

/* ------------------------------------------------------------------ */
/* Name span: first byte that is not a name character (or len).       */
/* Phase 9: scalar 256-entry Name class loop (supersedes the phase-4  */
/* block SIMD classifier and the phase-8 SWAR prefix — see below).    */
/* ------------------------------------------------------------------ */

/* Name span: first byte that is not a name character (or len).
 * Phase 9: a plain table loop over the 256-entry Name class table
 * (idx_name_class256, bit 1 = NameChar, bytes >= 0x80 included — exact
 * match of idx_name_char). Measured faster than both the phase-8 SWAR
 * 8-byte prefix and the 16/32-byte SIMD block classifier on every
 * target shape: the SWAR prefix compiled to ~45 instructions (LLVM
 * SLP-vectorized the 64-bit lane adds with stack-reloaded constants)
 * and the SIMD setup + mask reduction + vector->GPR move cost more
 * than the 2-8 byte scalar loop it replaced. Names here are ASCII
 * attribute/element qnames of 1-20 bytes; the loop is ~2-3 cycles per
 * byte and is used at element, end-tag-adjacent and attribute names in
 * both the index and stream scanners. */
static inline size_t idx_scan_name_end(const char* buf, size_t len, size_t pos) {
    size_t i = pos;
    while (i < len &&
           (idx_name_class256[(unsigned char)buf[i]] & 0x02u))
        i++;
    return i;
}

/* Find the next '<' at or after pos (or len). The text-run boundary
 * scan: wide unrolled SIMD blocks beat the per-run memchr call on the
 * many short text runs of record-shaped documents, and stay within
 * memchr's league on long runs. */
static inline size_t idx_find_lt(const char* buf, size_t len, size_t pos) {
    size_t i = pos;
    /* Short text runs (record-shaped documents are full of them) end in
     * the first 8 bytes: one SWAR word test finds the '<' (or proves
     * none in the prefix); longer runs fall through to the unrolled
     * block loop. */
    if (pos + 8 <= len) {
        uint64_t w;
        memcpy(&w, buf + pos, 8);
        uint64_t z = idx_swar_eq(w, '<');
        if (z) return pos + (size_t)(LEPTRIS_CTZ64(z) >> 3);
        i = pos + 8;
    } else {
        while (i < len && i < pos + 8 && buf[i] != '<') i++;
    }
    if (i < pos + 8) return i;
#if defined(IDX_SIMD_AVX2)
    const __m256i vlt = _mm256_set1_epi8('<');
    while (i + 64 <= len) {
        __m256i a = _mm256_loadu_si256((const __m256i*)(buf + i));
        __m256i b = _mm256_loadu_si256((const __m256i*)(buf + i + 32));
        __m256i ma = _mm256_cmpeq_epi8(a, vlt);
        __m256i mb = _mm256_cmpeq_epi8(b, vlt);
        if (!_mm256_testz_si256(_mm256_or_si256(ma, mb),
                                _mm256_or_si256(ma, mb))) {
            uint32_t m1 = (uint32_t)_mm256_movemask_epi8(ma);
            if (m1) return i + (size_t)LEPTRIS_CTZ(m1);
            return i + 32 + (size_t)LEPTRIS_CTZ((uint32_t)_mm256_movemask_epi8(mb));
        }
        i += 64;
    }
    while (i + 32 <= len) {
        __m256i a = _mm256_loadu_si256((const __m256i*)(buf + i));
        uint32_t m = (uint32_t)_mm256_movemask_epi8(_mm256_cmpeq_epi8(a, vlt));
        if (m) return i + (size_t)LEPTRIS_CTZ(m);
        i += 32;
    }
#elif defined(IDX_SIMD_SSE2)
    const __m128i vlt = _mm_set1_epi8('<');
    while (i + 32 <= len) {
        __m128i a = _mm_loadu_si128((const __m128i*)(buf + i));
        __m128i b = _mm_loadu_si128((const __m128i*)(buf + i + 16));
        uint32_t m1 = idx_mask16(_mm_cmpeq_epi8(a, vlt));
        uint32_t m2 = idx_mask16(_mm_cmpeq_epi8(b, vlt));
        if (m1 | m2) {
            if (m1) return i + (size_t)LEPTRIS_CTZ(m1);
            return i + 16 + (size_t)LEPTRIS_CTZ(m2);
        }
        i += 32;
    }
    while (i + 16 <= len) {
        __m128i a = _mm_loadu_si128((const __m128i*)(buf + i));
        uint32_t m = idx_mask16(_mm_cmpeq_epi8(a, vlt)) & 0xFFFFu;
        if (m) return i + (size_t)LEPTRIS_CTZ(m);
        i += 16;
    }
#elif defined(IDX_SIMD_NEON)
    const uint8x16_t vlt = vdupq_n_u8('<');
    while (i + 64 <= len) {
        uint8x16_t a = vld1q_u8((const uint8_t*)(buf + i));
        uint8x16_t b = vld1q_u8((const uint8_t*)(buf + i + 16));
        uint8x16_t c = vld1q_u8((const uint8_t*)(buf + i + 32));
        uint8x16_t d = vld1q_u8((const uint8_t*)(buf + i + 48));
        uint8x16_t m = vorrq_u8(vorrq_u8(vceqq_u8(a, vlt), vceqq_u8(b, vlt)),
                                vorrq_u8(vceqq_u8(c, vlt), vceqq_u8(d, vlt)));
        if (vmaxvq_u8(m) != 0) {
            uint32_t q;
            if ((q = idx_mask16(vceqq_u8(a, vlt))) != 0)
                return i + (size_t)LEPTRIS_CTZ(q);
            if ((q = idx_mask16(vceqq_u8(b, vlt))) != 0)
                return i + 16 + (size_t)LEPTRIS_CTZ(q);
            if ((q = idx_mask16(vceqq_u8(c, vlt))) != 0)
                return i + 32 + (size_t)LEPTRIS_CTZ(q);
            return i + 48 + (size_t)LEPTRIS_CTZ(idx_mask16(vceqq_u8(d, vlt)));
        }
        i += 64;
    }
    while (i + 16 <= len) {
        uint8x16_t a = vld1q_u8((const uint8_t*)(buf + i));
        uint32_t m = idx_mask16(vceqq_u8(a, vlt));
        if (m) return i + (size_t)LEPTRIS_CTZ(m);
        i += 16;
    }
#endif
    while (i < len && buf[i] != '<') i++;
    return i;
}

/* Classify the ATTR_* flags over a (rare) span that the block masks
 * reported as containing an '&' or a literal whitespace byte. */
static inline uint32_t idx_attr_flags_span(const char* p, size_t n) {
    uint32_t fl = 0;
    for (size_t k = 0; k < n; k++) {
        unsigned char ch = (unsigned char)p[k];
        if (ch == '&') fl |= LEPTRIS_INDEX_ATTR_HAS_ENTITY;
        else if (ch == '\t' || ch == '\n' || ch == '\r')
            fl |= LEPTRIS_INDEX_ATTR_HAS_WS;
    }
    return fl;
}

/* Scan an attribute value starting at buf[pos] (the byte after the
 * opening quote). On success stores the offset of the closing quote in
 * *ve (the raw value is [pos, ve)) and the LEPTRIS_INDEX_ATTR_* flags
 * in *flags, returning 1; returns 0 when the quote is missing before
 * len. Phase 4: one block pass extracts two masks (the closing quote and
 * a combined "& or whitespace" mask); the per-flag classification runs
 * scalar only over the span the combined mask flagged, so the common
 * clean value pays two mask extractions instead of three per block.
 * Phase 5: always_inline — the per-attribute call + the two out-pointer
 * stack slots were ~15% of an attr-heavy parse (1.48 -> 1.27 ms on the
 * 1 MB record shape); inlined, the offsets stay in registers.
 * Phase 6: SWAR short-value fast path. Record-shaped values are 1-16
 * bytes and close inside the first two 8-byte words; the phase-5 NEON
 * scan paid a vector->GPR reduction (vminvq) latency chain on every
 * attribute, which was ~37% of the attr-heavy parse. Two 64-bit word
 * loads with the zero-byte idiom find the quote in integer ALU ops and
 * fold the '&'/control suspect flags into the same words; values that
 * do not close in the first 16 bytes fall through to the block SIMD
 * loop starting at pos + 16. */
#define IDX_SWAR_ONES 0x0101010101010101ULL
#define IDX_SWAR_HIGHS 0x8080808080808080ULL
/* Byte is zero: the lowest flagged byte of the result is a true zero
 * (a borrow can only raise bytes after a real zero, never before). */
#define IDX_SWAR_ZEROMASK(x) ((((x) - IDX_SWAR_ONES) & ~(x)) & IDX_SWAR_HIGHS)
/* Byte offset of the first genuine q byte flagged in a SWAR zero-mask
 * dm over the window at p (or -1). The lowest flag of a fresh zero-mask
 * is always a true match, but a borrow out of a real zero byte can raise
 * the following lane for a byte value of 0 (also a match) or 1 — e.g.
 * with q == '"' the byte '#' (0x22 ^ 0x23 == 0x01) placed directly
 * after an opening quote gets a spurious flag. Clearing the opening
 * quote leaves such false candidates behind, so each flagged byte is
 * confirmed against q before it is accepted. */
static inline long idx_swar_quote_off(uint64_t dm, const char* p,
                                      unsigned char q) {
    while (dm) {
        long off = (long)(LEPTRIS_CTZ64(dm) >> 3);
        if ((unsigned char)p[off] == q) return off;
        dm &= dm - 1;
    }
    return -1;
}

/* Phase 12: register-only variant of idx_swar_quote_off: confirms the
 * flagged bytes against the already-loaded 8-byte word instead of
 * reloading from the buffer, keeping the closing-quote check off the
 * memory-load critical path. */
static inline long idx_swar_quote_word_off(uint64_t dm, uint64_t w,
                                           unsigned char q) {
    while (dm) {
        long off = (long)(LEPTRIS_CTZ64(dm) >> 3);
        if ((unsigned char)((w >> (off * 8)) & 0xFFu) == q) return off;
        dm &= dm - 1;
    }
    return -1;
}
#if defined(IDX_HAS_AVX2_ATTR)
/* AVX2 32-byte quoted-value scan (same contract as the block loop of
 * idx_scan_quoted): starts at buf[pos], writes the closing-quote offset
 * to *ve and ORs LEPTRIS_INDEX_ATTR_* flags into *flags, returning 1;
 * returns 0 when no quote occurs before len. Suspect lanes ('&' or any
 * byte < 0x20) are an over-approximation — only flagged prefixes run
 * the exact scalar classifier. Never reads past buf + len. */
static IDX_AVX2_TARGET int idx_scan_quoted_avx2(const char* buf, size_t len,
                           size_t pos, unsigned char q, size_t* ve,
                           uint32_t* flags) {
    const __m256i vq = _mm256_set1_epi8((char)q);
    const __m256i vamp = _mm256_set1_epi8('&');
    const __m256i vlim = _mm256_set1_epi8(0x1f);
    size_t i = pos;
    uint32_t fl = *flags;
    while (len - i >= 32) {
        __m256i c = _mm256_loadu_si256((const __m256i*)(buf + i));
        uint32_t mq = (uint32_t)_mm256_movemask_epi8(
            _mm256_cmpeq_epi8(c, vq));
        uint32_t ms = (uint32_t)_mm256_movemask_epi8(_mm256_or_si256(
            _mm256_cmpeq_epi8(c, vamp),
            _mm256_cmpeq_epi8(_mm256_min_epu8(c, vlim), c)));
        if (mq) {
            uint32_t tz = (uint32_t)LEPTRIS_CTZ(mq);
            if (ms & idx_bits_range(0, tz))
                fl |= idx_attr_flags_span(buf + i, tz);
            *ve = i + tz;
            *flags = fl;
            return 1;
        }
        if (ms) fl |= idx_attr_flags_span(buf + i, 32);
        i += 32;
    }
    for (; i < len; i++) {
        unsigned char c = (unsigned char)buf[i];
        if (c == q) {
            *ve = i;
            *flags = fl;
            return 1;
        }
        if (c == '&') fl |= LEPTRIS_INDEX_ATTR_HAS_ENTITY;
        else if (c == '\t' || c == '\n' || c == '\r')
            fl |= LEPTRIS_INDEX_ATTR_HAS_WS;
    }
    return 0;
}
#endif

static LEPTRIS_ALWAYS_INLINE int idx_scan_quoted(const char* buf,
                           size_t len, size_t pos, unsigned char q,
                           size_t* ve, uint32_t* flags) {
    size_t i = pos;
    uint32_t fl = 0;
    if (len - pos >= 16) {
        uint64_t w0, w1;
        uint64_t qrep = (uint64_t)q * IDX_SWAR_ONES;
        uint64_t amp = 0x26ULL * IDX_SWAR_ONES;      /* '&' in every lane */
        uint64_t sp20 = 0x20ULL * IDX_SWAR_ONES;
        memcpy(&w0, buf + pos, 8);
        memcpy(&w1, buf + pos + 8, 8);
        {
            uint64_t x0 = w0 ^ qrep, x1 = w1 ^ qrep;
            uint64_t m0 = IDX_SWAR_ZEROMASK(x0);
            uint64_t m1 = IDX_SWAR_ZEROMASK(x1);
            /* Suspect lanes: '&' (entity) or byte < 0x20 (tab/LF/CR and
             * any control byte — an over-approximation; a flagged span
             * still runs the exact scalar classifier). */
            uint64_t s0 = IDX_SWAR_ZEROMASK(w0 ^ amp) |
                          ((w0 - sp20) & ~w0 & IDX_SWAR_HIGHS);
            uint64_t s1 = IDX_SWAR_ZEROMASK(w1 ^ amp) |
                          ((w1 - sp20) & ~w1 & IDX_SWAR_HIGHS);
            if (m0 | m1) {
                size_t tz;
                if (m0) {
                    tz = (size_t)(LEPTRIS_CTZ64(m0) >> 3);
                    if (tz) {
                        uint64_t lim = tz >= 8 ? ~(uint64_t)0
                                     : ((1ULL << (tz * 8)) - 1ULL);
                        if (s0 & lim) fl |= idx_attr_flags_span(buf + pos, tz);
                    }
                } else {
                    tz = 8 + (size_t)(LEPTRIS_CTZ64(m1) >> 3);
                    if (s0) fl |= idx_attr_flags_span(buf + pos, 8);
                    if (tz > 8) {
                        uint64_t lim = tz >= 16 ? ~(uint64_t)0
                                     : ((1ULL << ((tz - 8) * 8)) - 1ULL);
                        if (s1 & lim)
                            fl |= idx_attr_flags_span(buf + pos + 8, tz - 8);
                    }
                }
                *ve = pos + tz;
                *flags = fl;
                return 1;
            }
            if (s0 | s1) fl |= idx_attr_flags_span(buf + pos, 16);
            i = pos + 16;
        }
    }
#if defined(IDX_SIMD_AVX2)
    const __m256i vq = _mm256_set1_epi8((char)q);
    const __m256i vamp = _mm256_set1_epi8('&');
    const __m256i vtab = _mm256_set1_epi8('\t');
    const __m256i vnl = _mm256_set1_epi8('\n');
    const __m256i vcr = _mm256_set1_epi8('\r');
    while (i + 32 <= len) {
        __m256i c = _mm256_loadu_si256((const __m256i*)(buf + i));
        uint32_t mq = (uint32_t)_mm256_movemask_epi8(_mm256_cmpeq_epi8(c, vq));
        uint32_t mf = (uint32_t)_mm256_movemask_epi8(_mm256_or_si256(
            _mm256_or_si256(_mm256_cmpeq_epi8(c, vamp),
                            _mm256_cmpeq_epi8(c, vtab)),
            _mm256_or_si256(_mm256_cmpeq_epi8(c, vnl),
                            _mm256_cmpeq_epi8(c, vcr))));
        if (mq) {
            uint32_t tz = (uint32_t)LEPTRIS_CTZ(mq);
            uint32_t valid = tz ? ((1u << tz) - 1u) : 0u;
            if (mf & valid) fl |= idx_attr_flags_span(buf + i, tz);
            *ve = i + tz;
            *flags = fl;
            return 1;
        }
        if (mf) fl |= idx_attr_flags_span(buf + i, 32);
        i += 32;
    }
#else
#  if defined(IDX_HAS_AVX2_ATTR)
    if (idx_avx2_attr_enabled && len - i >= 32) {
        if (idx_scan_quoted_avx2(buf, len, i, q, ve, &fl)) {
            *flags = fl;
            return 1;
        }
        return 0;
    }
#  endif
#  if defined(IDX_SIMD_SSE2)
    const __m128i vq = _mm_set1_epi8((char)q);
    const __m128i vamp = _mm_set1_epi8('&');
    const __m128i vtab = _mm_set1_epi8('\t');
    const __m128i vnl = _mm_set1_epi8('\n');
    const __m128i vcr = _mm_set1_epi8('\r');
    while (i + 16 <= len) {
        __m128i c = _mm_loadu_si128((const __m128i*)(buf + i));
        uint32_t mq = idx_mask16(_mm_cmpeq_epi8(c, vq)) & 0xFFFFu;
        uint32_t mf = idx_mask16(_mm_or_si128(
            _mm_or_si128(_mm_cmpeq_epi8(c, vamp),
                         _mm_cmpeq_epi8(c, vtab)),
            _mm_or_si128(_mm_cmpeq_epi8(c, vnl),
                         _mm_cmpeq_epi8(c, vcr)))) & 0xFFFFu;
        if (mq) {
            uint32_t tz = (uint32_t)LEPTRIS_CTZ(mq);
            uint32_t valid = tz ? ((1u << tz) - 1u) : 0u;
            if (mf & valid) fl |= idx_attr_flags_span(buf + i, tz);
            *ve = i + tz;
            *flags = fl;
            return 1;
        }
        if (mf) fl |= idx_attr_flags_span(buf + i, 16);
        i += 16;
    }
#  elif defined(IDX_SIMD_NEON)
    const uint8x16_t vq = vdupq_n_u8(q);
    const uint8x16_t vamp = vdupq_n_u8('&');
    const uint8x16_t v32 = vdupq_n_u8(0x20);
    /* Phase 5: the first quote in a block is
     * vminvq(vbslq(quote_mask, lane, 255)) — one bsl + one min across
     * lanes instead of the two vaddv-based mask conversions the generic
     * idx_mask16 needs. Short record-shaped attribute values close in
     * the first block, so this is the per-attribute hot path. The
     * flag/suspect mask folds '&' and every control byte (c < 0x20
     * covers tab/LF/CR and only over-approximates: a flagged span still
     * runs the scalar classifier, so the flags recorded are exact). */
    static const uint8_t idx_lane_b[16] = {0, 1, 2, 3, 4, 5, 6, 7,
                                           8, 9, 10, 11, 12, 13, 14, 15};
    const uint8x16_t ilane = vld1q_u8(idx_lane_b);
    const uint8x16_t v255 = vdupq_n_u8(0xFF);
    while (i + 16 <= len) {
        uint8x16_t c = vld1q_u8((const uint8_t*)(buf + i));
        uint8x16_t uq = vceqq_u8(c, vq);
        uint8_t first = vminvq_u8(vbslq_u8(uq, ilane, v255));
        uint8x16_t fq = vorrq_u8(vceqq_u8(c, vamp), vcltq_u8(c, v32));
        if (first != 0xFF) {
            uint32_t tz = (uint32_t)first;
            if (tz && vmaxvq_u8(vandq_u8(
                          fq, vcltq_u8(ilane, vdupq_n_u8((uint8_t)tz)))) != 0)
                fl |= idx_attr_flags_span(buf + i, tz);
            *ve = i + tz;
            *flags = fl;
            return 1;
        }
        if (vmaxvq_u8(fq) != 0) fl |= idx_attr_flags_span(buf + i, 16);
        i += 16;
    }
#  endif
#endif
    for (; i < len; i++) {
        unsigned char c = (unsigned char)buf[i];
        if (c == q) {
            *ve = i;
            *flags = fl;
            return 1;
        }
        if (c == '&') fl |= LEPTRIS_INDEX_ATTR_HAS_ENTITY;
        else if (c == '\t' || c == '\n' || c == '\r')
            fl |= LEPTRIS_INDEX_ATTR_HAS_WS;
    }
    return 0;
}

/* Phase 7: single-load attribute run scanner. The phase-6 loop walks an
 * attribute through ~5 dependent loads (whitespace byte, name bytes,
 * '=', quote byte, then the SWAR value words) — a long serial
 * load-latency chain per attribute on the record shape. This scanner
 * starts at the attribute-loop dispatch point (the single space before
 * an attribute name) and, for each consecutive attribute, loads the
 * bytes at the name ONCE and derives every field from register-only
 * masks:
 *   [name: NameChars][=]["][value ...]["]      (double-quoted values)
 * Two window sizes:
 *   - short (16 bytes, hot loop): name 1..6 chars, closing quote in the
 *     same 16-byte window — every attribute of the record shape;
 *   - long (out of line, 32 bytes): name 7..14 chars, or a 1..6-char
 *     name whose value runs past 16 bytes, closing quote in the 32-byte
 *     window — covers the PubMed/DBLP-shaped names and values.
 * Field derivation:
 *   - the '=' is the first one in the window (names never contain '=';
 *     whitespace around '=' is left to the generic loop);
 *   - the value must be double-quoted (single-quoted values fall back):
 *     the opening quote is the lowest '"' bit after the '=', so clearing
 *     it leaves the closing quote;
 *   - name bytes are validated against the 256-entry Name class table
 *     (first byte NameStartChar, the rest NameChar);
 *   - any suspect byte ('&' or a byte < 0x20) anywhere in the window runs
 *     the exact scalar classifier over the value span only, so the
 *     recorded flags stay exact.
 * The run stops (returning the position after the last parsed attribute,
 * with ix->nattrs updated) on anything else: names > 14 chars, ws around
 * '=', values past the window, a full attribute array, a non-space
 * separator, or the end-of-tag bytes. The caller's generic attribute
 * loop takes over from the returned position. */
#if defined(_MSC_VER)
#define IDX_NOINLINE __declspec(noinline)
#elif defined(__GNUC__)
#define IDX_NOINLINE __attribute__((noinline))
#else
#define IDX_NOINLINE
#endif

/* Name bytes 1..eq-1 of the first word (1..6-char names) are NameChar. */
static LEPTRIS_ALWAYS_INLINE int idx_fast_name_ok(unsigned eq, uint64_t w0) {
    if (eq == 1) return 1;
    if (eq == 2)
        return (idx_name_class256[(unsigned)((w0 >> 8) & 0xFFu)] & 0x02u) != 0;
    for (unsigned k = 1; k < eq; k++)
        if (!(idx_name_class256[(unsigned)((w0 >> (k * 8)) & 0xFFu)] & 0x02u))
            return 0;
    return 1;
}

/* Phase 12: suspect check ('&' or a byte < 0x20) over the 16-byte
 * short-attribute window. Kept in GPR SWAR: a NEON compare + vmaxvq +
 * fmov per attribute measured slower on PubMed/DBLP-shaped streams
 * (vector->GPR reduction latency every attribute) and also cost the
 * exact-row path register pressure; the GPR mask overlaps the rest of
 * the short step. */
static LEPTRIS_ALWAYS_INLINE int idx_fast_attr_suspect16(uint64_t w0,
                                                         uint64_t w1) {
    const uint64_t amp = 0x26ULL * IDX_SWAR_ONES;
    const uint64_t sp20 = 0x20ULL * IDX_SWAR_ONES;
    return (IDX_SWAR_ZEROMASK(w0 ^ amp) |
            ((w0 - sp20) & ~w0 & IDX_SWAR_HIGHS) |
            IDX_SWAR_ZEROMASK(w1 ^ amp) |
            ((w1 - sp20) & ~w1 & IDX_SWAR_HIGHS)) != 0;
}

/* Closing quote of a short attribute whose opening quote bit is the
 * lowest '"' flag in qm0 (the w0 zero-mask) and whose value starts at
 * vs. Clears the opening quote and returns the closing quote offset
 * (relative to the name start) in *rel_out. A candidate exactly at vs
 * is the only one that can be a borrow artifact ('#' after the opening
 * quote, including a run of consecutive '#' bytes), so only that
 * candidate is confirmed against the register words; every later lowest
 * flag is a genuine quote. Returns 0 when no closing quote is in the
 * 16-byte window. */
static LEPTRIS_ALWAYS_INLINE int idx_short_close_quote(uint64_t w0,
                            uint64_t w1, uint64_t qm0, size_t vs,
                            size_t* rel_out) {
    uint64_t dm0 = qm0 & (qm0 - 1);
    size_t rel;
    if (dm0) {
        rel = (size_t)(LEPTRIS_CTZ64(dm0) >> 3);
        if (rel == vs) {
            long r0 = idx_swar_quote_word_off(dm0, w0, '"');
            if (r0 >= 0) {
                rel = (size_t)r0;
            } else {
                uint64_t dm1 =
                    IDX_SWAR_ZEROMASK(w1 ^ (0x22ULL * IDX_SWAR_ONES));
                long r1 = dm1 ? idx_swar_quote_word_off(dm1, w1, '"') : -1;
                if (r1 < 0) return 0;
                rel = 8 + (size_t)r1;
            }
        }
    } else {
        uint64_t dm1 = IDX_SWAR_ZEROMASK(w1 ^ (0x22ULL * IDX_SWAR_ONES));
        if (!dm1) return 0;
        rel = 8 + (size_t)(LEPTRIS_CTZ64(dm1) >> 3);
        if (rel == vs) {
            long r1 = idx_swar_quote_word_off(dm1, w1, '"');
            if (r1 < 0) return 0;
            rel = 8 + (size_t)r1;
        }
    }
    *rel_out = rel;
    return 1;
}

/* Short-attribute step: name 1..6 chars, double-quoted value closing in
 * the 16-byte window at the name. Fills *a, sets *pnext, returns 1;
 * returns 0 (nothing written) on any mismatch.
 *
 * Phase 12: the '='/opening-quote/closing-quote masks are derived in
 * parallel from the two loaded words (the opening-quote position no
 * longer waits for the '='-derived variable shift), the opening quote is
 * matched by comparing the first '"' position with eq+1, and the
 * closing-quote confirmation is decided from the words in registers.
 * A 2-character-name template (`ab="`) bypasses the '='/quote position
 * derivation entirely; it covers the record/table row shapes where every
 * attribute is `aN="..."` / `id="..."`. */
static LEPTRIS_ALWAYS_INLINE int idx_fast_attr_short(uint32_t tagidx,
                            const char* buf, size_t len, size_t p,
                            LeptrisIndexAttr* a, size_t* pnext) {
    if (len - p < 17 || buf[p] != ' ') return 0;
    size_t as = p + 1;
    uint64_t w0, w1;
    memcpy(&w0, buf + as, 8);
    memcpy(&w1, buf + as + 8, 8);
    unsigned eq;
    size_t vs, rel;
    if (((w0 >> 16) & 0xFFFFu) == 0x223Du) {
        /* Two-character name directly followed by '="' (bytes 2..3):
         * skip the '=' and opening-quote position masks. Bytes 0..1 are
         * still validated as a name (no quote can hide there). */
        if (!(idx_name_class256[(unsigned)(w0 & 0xFFu)] & 0x01u) ||
            !(idx_name_class256[(unsigned)((w0 >> 8) & 0xFFu)] & 0x02u))
            return 0;
        eq = 2;
        vs = 4;
#if defined(IDX_SIMD_NEON)
        /* Exact 16-byte row shape: ` name="<10 bytes>"` with the closing
         * quote at byte 14 (record/table rows). One 16-byte vector load
         * verifies "exactly two quotes" (bytes 3 and 14, so none inside
         * the value) and the suspect flags; the SWAR closing-quote scan
         * is skipped entirely. */
        if (((w1 >> 48) & 0xFFu) == '"') {
            uint8x16_t c = vld1q_u8((const uint8_t*)(buf + as));
            uint8x16_t qv = vceqq_u8(c, vdupq_n_u8('"'));
            if (vaddlvq_u8(qv) == (uint16_t)(2u * 255u)) {
                uint32_t fl = 0;
                uint8x16_t sv = vorrq_u8(vceqq_u8(c, vdupq_n_u8('&')),
                                         vcltq_u8(c, vdupq_n_u8(0x20)));
                if (vmaxvq_u8(sv))
                    fl = idx_attr_flags_span(buf + as + 4, 10);
                a->owner = tagidx;
                a->name_off = (uint32_t)as;
                a->name_len = 2;
                a->value_off = (uint32_t)(as + 4);
                a->value_len = 10;
                a->flags = fl;
                *pnext = as + 15;
                return 1;
            }
        }
#endif
        uint64_t qm0 = IDX_SWAR_ZEROMASK(w0 ^ (0x22ULL * IDX_SWAR_ONES));
        if (!idx_short_close_quote(w0, w1, qm0, vs, &rel)) return 0;
    } else {
        if (!(idx_name_class256[(unsigned)(w0 & 0xFFu)] & 0x01u)) return 0;
        /* First '=' in the first word ends the name (bytes [0, eq)). The
         * lowest flag of a fresh zero-mask is always genuine. */
        uint64_t eqm = IDX_SWAR_ZEROMASK(w0 ^ (0x3DULL * IDX_SWAR_ONES));
        if (!eqm) return 0;
        eq = (unsigned)(LEPTRIS_CTZ64(eqm) >> 3);
        if (eq > 6) return 0;            /* name length 1..6 */
        /* Double-quoted values only, with the opening quote directly
         * after '=': the first quote in the window (names and '=' are
         * never quotes) must sit at eq+1. */
        uint64_t qm0 = IDX_SWAR_ZEROMASK(w0 ^ (0x22ULL * IDX_SWAR_ONES));
        if (!qm0) return 0;
        if ((unsigned)(LEPTRIS_CTZ64(qm0) >> 3) != eq + 1) return 0;
        if (!idx_fast_name_ok(eq, w0)) return 0;
        vs = (size_t)eq + 2;             /* value start, relative to as */
        if (!idx_short_close_quote(w0, w1, qm0, vs, &rel)) return 0;
    }
    uint32_t fl = 0;
    if (idx_fast_attr_suspect16(w0, w1))
        fl = idx_attr_flags_span(buf + as + vs, rel - vs);
    a->owner = tagidx;
    a->name_off = (uint32_t)as;
    a->name_len = eq;
    a->value_off = (uint32_t)(as + vs);
    a->value_len = (uint32_t)(rel - vs);
    a->flags = fl;
    *pnext = as + rel + 1;
    return 1;
}

/* Long-attribute step (out of line — the record shape never needs it):
 * 7..14-char names, or a 1..6-char name whose value runs past 16 bytes;
 * double-quoted, closing quote inside the 32-byte window at the name.
 * Same derivation as the short step over four words. */
static IDX_NOINLINE int idx_fast_attr_long(uint32_t tagidx, const char* buf,
                            size_t len, size_t p, LeptrisIndexAttr* a,
                            size_t* pnext) {
    if (len - p < 33 || buf[p] != ' ') return 0;   /* ' ' + 32 bytes */
    size_t as = p + 1;
    uint64_t w0, w1, w2, w3;
    memcpy(&w0, buf + as, 8);
    memcpy(&w1, buf + as + 8, 8);
    memcpy(&w2, buf + as + 16, 8);
    memcpy(&w3, buf + as + 24, 8);
    if (!(idx_name_class256[(unsigned)(w0 & 0xFFu)] & 0x01u)) return 0;
    uint64_t e0 = IDX_SWAR_ZEROMASK(w0 ^ (0x3DULL * IDX_SWAR_ONES));
    uint64_t e1 = IDX_SWAR_ZEROMASK(w1 ^ (0x3DULL * IDX_SWAR_ONES));
    unsigned eq;
    if (e0) eq = (unsigned)(LEPTRIS_CTZ64(e0) >> 3);
    else if (e1) eq = 8 + (unsigned)(LEPTRIS_CTZ64(e1) >> 3);
    else return 0;
    if (eq > 14) return 0;
    const uint64_t dq = 0x22ULL * IDX_SWAR_ONES;
    size_t rel = 0;
    int beyond = 0;          /* closing quote past the 32-byte window */
    if (eq <= 6) {
        /* Short name whose value runs past the 16-byte window: the short
         * step already checked name and quote; the closing quote is in
         * w2 or w3. */
        if (((w0 >> ((eq + 1) * 8)) & 0xFFu) != '"') return 0;
        if (!idx_fast_name_ok(eq, w0)) return 0;
        uint64_t dm0 = IDX_SWAR_ZEROMASK(w0 ^ dq);
        dm0 &= dm0 - 1;
        uint64_t dm1 = IDX_SWAR_ZEROMASK(w1 ^ dq);
        if (idx_swar_quote_off(dm0, buf + as, '"') >= 0 ||
            idx_swar_quote_off(dm1, buf + as + 8, '"') >= 0)
            return 0;                    /* short step would have taken it */
        uint64_t dm2 = IDX_SWAR_ZEROMASK(w2 ^ dq);
        long r2 = idx_swar_quote_off(dm2, buf + as + 16, '"');
        if (r2 >= 0) {
            rel = 16 + (size_t)r2;
        } else {
            uint64_t dm3 = IDX_SWAR_ZEROMASK(w3 ^ dq);
            long r3 = idx_swar_quote_off(dm3, buf + as + 24, '"');
            if (r3 < 0) {
                beyond = 1;
            } else {
                rel = 24 + (size_t)r3;
            }
        }
    } else {
        /* 7..14-char name: '=' at eq, opening quote at eq+1 (in w1;
         * w0 bytes 0..7 are all name chars or '=', never '"'). */
        if (((w1 >> ((eq - 7) * 8)) & 0xFFu) != '"') return 0;
        unsigned ok = 1;
        for (unsigned k = 1; k < eq && k < 8; k++)
            if (!(idx_name_class256[(unsigned)((w0 >> (k * 8)) & 0xFFu)]
                  & 0x02u)) {
                ok = 0;
                break;
            }
        for (unsigned k = 8; ok && k < eq; k++)
            if (!(idx_name_class256[(unsigned)((w1 >> ((k - 8) * 8)) & 0xFFu)]
                  & 0x02u)) {
                ok = 0;
                break;
            }
        if (!ok) return 0;
        uint64_t dm1 = IDX_SWAR_ZEROMASK(w1 ^ dq);
        dm1 &= dm1 - 1;
        long r1 = idx_swar_quote_off(dm1, buf + as + 8, '"');
        if (r1 >= 0) {
            rel = 8 + (size_t)r1;
        } else {
            uint64_t dm2 = IDX_SWAR_ZEROMASK(w2 ^ dq);
            long r2 = idx_swar_quote_off(dm2, buf + as + 16, '"');
            if (r2 >= 0) {
                rel = 16 + (size_t)r2;
            } else {
                uint64_t dm3 = IDX_SWAR_ZEROMASK(w3 ^ dq);
                long r3 = idx_swar_quote_off(dm3, buf + as + 24, '"');
                if (r3 < 0) {
                    beyond = 1;
                } else {
                    rel = 24 + (size_t)r3;
                }
            }
        }
    }
    size_t vs = eq + 2;                  /* value start, relative to as */
    if (beyond) {
        /* Phase 12: value closes past the 32-byte window (SVG `d`,
         * `transform`, long text attributes). Continue with the quoted
         * value scanner instead of bouncing back to the generic loop,
         * which re-scanned the name and repeated the short/long probes. */
        size_t ve = 0;
        uint32_t afl = 0;
        size_t vstart = as + vs;
        if (!idx_scan_quoted(buf, len, vstart, '"', &ve, &afl)) return 0;
        a->owner = tagidx;
        a->name_off = (uint32_t)as;
        a->name_len = eq;
        a->value_off = (uint32_t)vstart;
        a->value_len = (uint32_t)(ve - vstart);
        a->flags = afl;
        *pnext = ve + 1;
        return 1;
    }
    uint32_t fl = 0;
    const uint64_t amp = 0x26ULL * IDX_SWAR_ONES;
    const uint64_t sp20 = 0x20ULL * IDX_SWAR_ONES;
    uint64_t s = IDX_SWAR_ZEROMASK(w0 ^ amp) |
                 ((w0 - sp20) & ~w0 & IDX_SWAR_HIGHS) |
                 IDX_SWAR_ZEROMASK(w1 ^ amp) |
                 ((w1 - sp20) & ~w1 & IDX_SWAR_HIGHS) |
                 IDX_SWAR_ZEROMASK(w2 ^ amp) |
                 ((w2 - sp20) & ~w2 & IDX_SWAR_HIGHS) |
                 IDX_SWAR_ZEROMASK(w3 ^ amp) |
                 ((w3 - sp20) & ~w3 & IDX_SWAR_HIGHS);
    if (s) fl = idx_attr_flags_span(buf + as + vs, rel - vs);
    a->owner = tagidx;
    a->name_off = (uint32_t)as;
    a->name_len = eq;
    a->value_off = (uint32_t)(as + vs);
    a->value_len = (uint32_t)(rel - vs);
    a->flags = fl;
    *pnext = as + rel + 1;
    return 1;
}

#if defined(IDX_HAS_AVX2_ATTR)
/* Phase 13: AVX2 attribute/long-value fast path. Mirrors the contracts
 * of idx_fast_attr_short / idx_fast_attr_long and the NEON exact-row
 * branch: name validation against idx_name_class256, double-quoted
 * values only, exact HAS_ENTITY/HAS_WS flags (suspect lanes over the
 * window are classified exactly over the value span by
 * idx_attr_flags_span), and the same hand-back position on any shape the
 * fast path does not take. AVX2 compare masks are exact (no SWAR borrow
 * artifacts), so the closing quote is simply the first '"' bit after the
 * opening quote. All 16-byte/32-byte loads use the same len - p bounds
 * as the scalar steps:
 *   short: len - p >= 17 -> 16 readable bytes at the name
 *   long:  len - p >= 33 -> 32 readable bytes at the name
 */
static IDX_AVX2_TARGET LEPTRIS_ALWAYS_INLINE int
idx_avx2_name_ok(const char* p, unsigned eq) {
    if (eq == 0 || eq > 14) return 0;
    if (!(idx_name_class256[(unsigned char)p[0]] & 0x01u)) return 0;
    if (eq == 1) return 1;
    if (eq == 2)
        return (idx_name_class256[(unsigned char)p[1]] & 0x02u) != 0;
    for (unsigned k = 1; k < eq; k++)
        if (!(idx_name_class256[(unsigned char)p[k]] & 0x02u)) return 0;
    return 1;
}

/* Suspect lanes over 16/32 bytes: '&' or any byte < 0x20 (tab/LF/CR
 * and other controls; an over-approximation — flagged spans run the
 * exact scalar classifier). The unsigned min() keeps bytes >= 0x80
 * (UTF-8) out of the suspect mask. */
static IDX_AVX2_TARGET unsigned idx_avx2_suspect16(__m128i c) {
    const __m128i vamp = _mm_set1_epi8('&');
    const __m128i vlim = _mm_set1_epi8(0x1f);
    __m128i s = _mm_or_si128(
        _mm_cmpeq_epi8(c, vamp),
        _mm_cmpeq_epi8(_mm_min_epu8(c, vlim), c));
    return (unsigned)_mm_movemask_epi8(s);
}

static IDX_AVX2_TARGET unsigned idx_avx2_suspect32(__m256i c) {
    const __m256i vamp = _mm256_set1_epi8('&');
    const __m256i vlim = _mm256_set1_epi8(0x1f);
    __m256i s = _mm256_or_si256(
        _mm256_cmpeq_epi8(c, vamp),
        _mm256_cmpeq_epi8(_mm256_min_epu8(c, vlim), c));
    return (unsigned)_mm256_movemask_epi8(s);
}

/* AVX2 short-attribute step (name 1..6 chars, double-quoted value closing
 * in the 16-byte window). The NEON exact-row shape ` aN="<10 bytes>"`
 * (quote mask exactly bits 3 and 14) takes the constant-fill branch;
 * every other short attribute derives the closing quote from the exact
 * quote mask after validating the name and the opening quote at eq+1. */
static IDX_AVX2_TARGET LEPTRIS_ALWAYS_INLINE int
idx_fast_attr_short_avx2(uint32_t tagidx, const char* buf, size_t len,
                         size_t p, LeptrisIndexAttr* a, size_t* pnext) {
    if (len - p < 17 || buf[p] != ' ') return 0;
    size_t as = p + 1;
    __m128i c = _mm_loadu_si128((const __m128i*)(buf + as));
    uint32_t eqm = (uint32_t)_mm_movemask_epi8(
        _mm_cmpeq_epi8(c, _mm_set1_epi8('=')));
    uint32_t qm = (uint32_t)_mm_movemask_epi8(
        _mm_cmpeq_epi8(c, _mm_set1_epi8('"')));
    if (!eqm) return 0;
    unsigned eq = (unsigned)LEPTRIS_CTZ(eqm);
    if (eq < 1u || eq > 6u) return 0;
    if (!idx_avx2_name_ok(buf + as, eq)) return 0;
    /* Opening quote directly after '=': no quote before it, bit eq+1 set. */
    if (qm & idx_bits_range(0, eq + 1)) return 0;
    if (!(qm & (1u << (eq + 1)))) return 0;
    unsigned sm = idx_avx2_suspect16(c);
    if (eq == 2u && qm == 0x4008u) {
        /* Exact 16-byte row: aN="<10 bytes>" (quotes only at 3 and 14). */
        uint32_t fl = 0;
        if (sm & idx_bits_range(4, 14))
            fl = idx_attr_flags_span(buf + as + 4, 10);
        a->owner = tagidx;
        a->name_off = (uint32_t)as;
        a->name_len = 2;
        a->value_off = (uint32_t)(as + 4);
        a->value_len = 10;
        a->flags = fl;
        *pnext = as + 15;
        return 1;
    }
    uint32_t after = qm & idx_bits_range(eq + 2, 16);
    if (!after) return 0;
    unsigned rel = (unsigned)LEPTRIS_CTZ(after);
    size_t vs = (size_t)eq + 2;
    uint32_t fl = 0;
    if (sm & idx_bits_range((unsigned)vs, rel))
        fl = idx_attr_flags_span(buf + as + vs, (size_t)rel - vs);
    a->owner = tagidx;
    a->name_off = (uint32_t)as;
    a->name_len = eq;
    a->value_off = (uint32_t)(as + vs);
    a->value_len = (uint32_t)((size_t)rel - vs);
    a->flags = fl;
    *pnext = as + rel + 1;
    return 1;
}

/* AVX2 long-attribute step (out of line): names 7..14, or a 1..6-char
 * name whose value closes past the short 16-byte window; closing quote
 * inside the 32-byte window at the name, else continue with the AVX2
 * quoted-value scan from as+32 (the value prefix's flags folded first). */
static IDX_NOINLINE IDX_AVX2_TARGET int
idx_fast_attr_long_avx2(uint32_t tagidx, const char* buf, size_t len,
                        size_t p, LeptrisIndexAttr* a, size_t* pnext) {
    if (len - p < 33 || buf[p] != ' ') return 0;
    size_t as = p + 1;
    __m256i c = _mm256_loadu_si256((const __m256i*)(buf + as));
    uint32_t eqm = (uint32_t)_mm256_movemask_epi8(
        _mm256_cmpeq_epi8(c, _mm256_set1_epi8('=')));
    if (!eqm) return 0;
    unsigned eq = (unsigned)LEPTRIS_CTZ(eqm);
    if (eq < 1u || eq > 14u) return 0;
    if (!idx_avx2_name_ok(buf + as, eq)) return 0;
    uint32_t qm = (uint32_t)_mm256_movemask_epi8(
        _mm256_cmpeq_epi8(c, _mm256_set1_epi8('"')));
    if (qm & idx_bits_range(0, eq + 1)) return 0;
    if (!(qm & (1u << (eq + 1)))) return 0;
    size_t vs = (size_t)eq + 2;
    uint32_t after = qm & idx_bits_range((unsigned)vs, 32);
    unsigned sm = idx_avx2_suspect32(c);
    if (after) {
        unsigned rel = (unsigned)LEPTRIS_CTZ(after);
        uint32_t fl = 0;
        if (sm & idx_bits_range((unsigned)vs, rel))
            fl = idx_attr_flags_span(buf + as + vs, (size_t)rel - vs);
        a->owner = tagidx;
        a->name_off = (uint32_t)as;
        a->name_len = eq;
        a->value_off = (uint32_t)(as + vs);
        a->value_len = (uint32_t)((size_t)rel - vs);
        a->flags = fl;
        *pnext = as + rel + 1;
        return 1;
    }
    /* No quote in bytes 0..31: bytes vs..31 are value. Fold their exact
     * flags and continue at as+32. */
    uint32_t fl = 0;
    if (sm & idx_bits_range((unsigned)vs, 32))
        fl = idx_attr_flags_span(buf + as + vs, 32 - vs);
    size_t ve = 0;
    if (!idx_scan_quoted_avx2(buf, len, as + 32, '"', &ve, &fl)) return 0;
    a->owner = tagidx;
    a->name_off = (uint32_t)as;
    a->name_len = eq;
    a->value_off = (uint32_t)(as + vs);
    a->value_len = (uint32_t)(ve - (as + vs));
    a->flags = fl;
    *pnext = ve + 1;
    return 1;
}

/* Run consecutive fast-path attributes from the space at pos; returns
 * the position after the last consumed attribute (or pos unchanged). */
static IDX_AVX2_TARGET size_t idx_fast_attr_run_avx2(uint32_t tagidx,
                            const char* buf, size_t len, size_t pos,
                            LeptrisIndex* ix) {
    size_t n = ix->nattrs;
    if (n >= ix->cattrs) return pos;
    LeptrisIndexAttr* a = ix->attrs + n;
    LeptrisIndexAttr* const aend = ix->attrs + ix->cattrs;
    size_t p = pos;
    for (;;) {
        while (len - p >= 17 && a < aend && buf[p] == ' ') {
            size_t np;
            if (!idx_fast_attr_short_avx2(tagidx, buf, len, p, a, &np)) break;
            a++;
            p = np;
        }
        if (len - p >= 33 && buf[p] == ' ' && a < aend) {
            size_t np;
            if (idx_fast_attr_long_avx2(tagidx, buf, len, p, a, &np)) {
                a++;
                p = np;
                continue;
            }
        }
        break;
    }
    ix->nattrs = (size_t)(a - ix->attrs);
    return p;
}
#endif /* IDX_HAS_AVX2_ATTR */

/* Phase 12: the run is split into a tight short-only loop (no call on
 * its back edge, so the constants stay in registers and the short step
 * needs no spills) and an outer loop that hands long attributes to the
 * out-of-line long step. The previous single loop interleaved the long
 * call with the short step, forcing the compiler to spill/rematerialize
 * loop invariants on every short attribute. */
static LEPTRIS_ALWAYS_INLINE size_t idx_fast_attr_short_run(LeptrisIndex* ix,
                            uint32_t tagidx, const char* buf, size_t len,
                            size_t pos) {
    LeptrisIndexAttr* a = ix->attrs + ix->nattrs;
    LeptrisIndexAttr* const aend = ix->attrs + ix->cattrs;
    size_t p = pos;
    while (len - p >= 17 && a < aend && buf[p] == ' ') {
        size_t np;
        if (!idx_fast_attr_short(tagidx, buf, len, p, a, &np)) break;
        a++;
        p = np;
    }
    ix->nattrs = (size_t)(a - ix->attrs);
    return p;
}

static LEPTRIS_ALWAYS_INLINE size_t idx_fast_attr_run(LeptrisIndex* ix,
                            uint32_t tagidx, const char* buf, size_t len,
                            size_t pos) {
#if defined(IDX_HAS_AVX2_ATTR)
    if (idx_avx2_attr_enabled)
        return idx_fast_attr_run_avx2(tagidx, buf, len, pos, ix);
#endif
    size_t p = pos;
    for (;;) {
        size_t n1 = idx_fast_attr_short_run(ix, tagidx, buf, len, p);
        if (n1 != p) p = n1;
        if (len - p >= 33 && buf[p] == ' ' && ix->nattrs < ix->cattrs) {
            size_t np;
            LeptrisIndexAttr* a = &ix->attrs[ix->nattrs];
            if (idx_fast_attr_long(tagidx, buf, len, p, a, &np)) {
                ix->nattrs++;
                p = np;
                continue;
            }
        }
        break;
    }
    return p;
}

/* Grow *arr (capacity *cap, element size elem) so need entries fit. */
static int idx_grow(void** arr, size_t* cap, size_t need, size_t elem) {
    if (need <= *cap) return 1;
    size_t ncap = *cap ? *cap : 16;
    while (ncap < need) {
        if (ncap > ((size_t)-1) / 2) return 0;
        ncap *= 2;
    }
    if (ncap > ((size_t)-1) / elem) return 0;
    void* p = realloc(*arr, ncap * elem);
    if (!p) return 0;
    *arr = p;
    *cap = ncap;
    return 1;
}

/* Projected final record count from the bytes consumed so far (phase 4:
 * a large scan should pay one realloc — the projection — instead of the
 * whole doubling ladder). Zero while less than 1/16 of the part has
 * been scanned, too early to extrapolate; 3% slack absorbs the
 * projection's truncation error. */
static inline size_t idx_project(size_t need, size_t rel_pos, size_t rel_len) {
    if (rel_pos < (rel_len >> 4)) return 0;
    double est = (double)need * (double)rel_len / (double)rel_pos * 1.03 + 16.0;
    if (est > 4294967295.0) return 0;
    return (size_t)est;
}

/* idx_grow with a projected final capacity: never smaller than the
 * doubling target, larger when `est` is (the projection replaces
 * several future doublings with one allocation). */
static int idx_grow_proj(void** arr, size_t* cap, size_t need, size_t elem,
                         size_t est, int big) {
    if (need <= *cap) return 1;
    size_t ncap = *cap ? *cap : 16;
    while (ncap < need) {
        if (ncap > ((size_t)-1) / 2) return 0;
        ncap *= 2;
    }
    if (est > ncap && est <= ((size_t)-1) / elem) ncap = est;
    if (ncap > ((size_t)-1) / elem) return 0;
    void* p = big ? idx_realloc_bytes(*arr, *cap * elem, ncap * elem)
                  : realloc(*arr, ncap * elem);
    if (!p) return 0;
    *arr = p;
    *cap = ncap;
    return 1;
}

/* Append-mode growth: the projection already includes the records from
 * earlier segments, so use it directly instead of doubling on top of
 * it (doubling every segment would over-allocate ~2x on long inputs).
 * Falls back to doubling only before the projection is meaningful. */
static int idx_grow_append(void** arr, size_t* cap, size_t need, size_t elem,
                           size_t est) {
    if (need <= *cap) return 1;
    size_t ncap;
    if (est >= need) {
        ncap = est;
    } else {
        ncap = *cap ? *cap : 16;
        while (ncap < need) {
            if (ncap > ((size_t)-1) / 2) return 0;
            ncap *= 2;
        }
    }
    if (ncap > ((size_t)-1) / elem) return 0;
    void* p = realloc(*arr, ncap * elem);
    if (!p) return 0;
    *arr = p;
    *cap = ncap;
    return 1;
}

/* Find pat (plen bytes) in buf[from..len); returns the offset of the
 * match or -1. Used for the "-->", "?>" and "]]>" terminators. int64_t
 * so offsets above 2 GiB never truncate on LLP64 hosts (Windows long is
 * 32-bit). */
static int64_t idx_find_seq(const char* buf, size_t len, size_t from,
                            const char* pat, size_t plen) {
    if (from >= len || plen == 0 || plen > len - from) return -1;
    const char* end = buf + len - plen;
    const char* p = buf + from;
    for (;;) {
        const char* hit = memchr(p, pat[0], (size_t)(end - p) + 1);
        if (!hit) return -1;
        if (memcmp(hit, pat, plen) == 0) return (int64_t)(hit - buf);
        if (hit == end) return -1;
        p = hit + 1;
    }
}

/* ------------------------------------------------------------------ */
/* Segmented-index offset resolution                                   */
/* ------------------------------------------------------------------ */

/* Absolute-offset helpers: identity for a non-segmented index (nsegs ==
 * 0, the uint32 fields are already absolute), segment base + local
 * offset for a segmented index. Query paths branch on nsegs once per
 * entry; the scanner and the narrow merge never call these. */

static inline const char* idx_name_ptr(const LeptrisIndex* ix, size_t id) {
    if (ix->nsegs)
        return ix->buf + ix->seg_base[ix->name_seg[id]] + ix->names[id].off;
    return ix->buf + ix->names[id].off;
}

/* Segment containing tag index `tag` (canonical segments hold contiguous
 * tag ranges; empty segments share a base with the next segment, so the
 * largest s with seg_tag_base[s] <= tag is the containing segment). */
static inline size_t idx_tag_seg(const LeptrisIndex* ix, size_t tag) {
    size_t lo = 0, hi = ix->nsegs;
    while (lo + 1 < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (ix->seg_tag_base[mid] <= tag) lo = mid;
        else hi = mid;
    }
    return lo;
}

static inline uint64_t idx_tag_open_off(const LeptrisIndex* ix, size_t tag) {
    if (!ix->nsegs) return ix->tags[tag].open_off;
    return ix->seg_base[idx_tag_seg(ix, tag)] + ix->tags[tag].open_off;
}

static inline uint64_t idx_tag_end_off(const LeptrisIndex* ix, size_t tag) {
    if (!ix->nsegs) return ix->tags[tag].end_off;
    return ix->seg_base[ix->tag_end_seg[tag]] + ix->tags[tag].end_off;
}

static inline uint64_t idx_text_off(const LeptrisIndex* ix, size_t i) {
    if (!ix->nsegs) return ix->texts[i].off;
    return ix->seg_base[ix->text_seg[i]] + ix->texts[i].off;
}

static inline const char* idx_text_ptr(const LeptrisIndex* ix, size_t i) {
    if (!ix->nsegs) return ix->buf + ix->texts[i].off;
    return ix->buf + ix->seg_base[ix->text_seg[i]] + ix->texts[i].off;
}

static inline uint64_t idx_misc_off(const LeptrisIndex* ix, size_t i) {
    if (!ix->nsegs) return ix->miscs[i].off;
    return ix->seg_base[ix->misc_seg[i]] + ix->miscs[i].off;
}

/* An attribute's bytes live inside its owner element's start tag, which
 * is never split across a segment boundary: its segment is the owner
 * tag's open-segment. */
static inline uint64_t idx_attr_name_off(const LeptrisIndex* ix, size_t i) {
    if (!ix->nsegs) return ix->attrs[i].name_off;
    return ix->seg_base[idx_tag_seg(ix, ix->attrs[i].owner)] +
           ix->attrs[i].name_off;
}

static inline uint64_t idx_attr_value_off(const LeptrisIndex* ix, size_t i) {
    if (!ix->nsegs) return ix->attrs[i].value_off;
    return ix->seg_base[idx_tag_seg(ix, ix->attrs[i].owner)] +
           ix->attrs[i].value_off;
}

static inline uint64_t idx_name_off(const LeptrisIndex* ix, size_t id) {
    if (!ix->nsegs) return ix->names[id].off;
    return ix->seg_base[ix->name_seg[id]] + ix->names[id].off;
}

/* ------------------------------------------------------------------ */
/* Name interning                                                      */
/* ------------------------------------------------------------------ */

/* Name hash (phase 4): word-mix over the first and last 8 bytes for
 * names >= 8 bytes, the FNV byte loop only for shorter ones. Both
 * intern and lookup call this one function; equality is always
 * confirmed by memcmp, so only the slot distribution depends on it. */
static inline uint64_t idx_hash(const char* p, size_t n) {
    uint64_t h = 1469598103934665603ULL ^ ((uint64_t)n * 0x9E3779B97F4A7C15ULL);
    if (n >= 8) {
        uint64_t a, b;
        memcpy(&a, p, 8);
        memcpy(&b, p + n - 8, 8);   /* last 8 bytes (overlaps for 8..15) */
        h ^= a;
        h *= 0x100000001B3ULL;
        h ^= b;
        h *= 0x100000001B3ULL;
    } else {
        for (size_t i = 0; i < n; i++) {
            h ^= (unsigned char)p[i];
            h *= 1099511628211ULL;
        }
    }
    h ^= h >> 33;
    h *= 0xff51afd7ed558ccdULL;
    h ^= h >> 33;
    return h;
}

static int idx_name_rehash(LeptrisIndex* ix) {
    size_t ncap = ix->name_cap ? ix->name_cap * 2 : 64;
    uint32_t* ns = (uint32_t*)calloc(ncap, sizeof(uint32_t));
    if (!ns) return 0;
    for (size_t i = 0; i < ix->nnames; i++) {
        uint64_t h = idx_hash(idx_name_ptr(ix, i), ix->names[i].len);
        size_t s = (size_t)(h & (ncap - 1));
        while (ns[s]) s = (s + 1) & (ncap - 1);
        ns[s] = (uint32_t)(i + 1);
    }
    free(ix->name_slots);
    ix->name_slots = ns;
    ix->name_cap = ncap;
    return 1;
}

/* Remember a recently interned name (the id is stored + 1; 0 = empty
 * slot) in the direct-mapped cache keyed by (first byte, length). */
static inline void idx_ring_put(LeptrisIndex* ix, uint32_t off, uint32_t len,
                                uint32_t id) {
    unsigned s = ((unsigned)(unsigned char)ix->buf[off] * 33u + (unsigned)len) & 31u;
    ix->ring_off[s] = off;
    ix->ring_len[s] = len;
    ix->ring_id[s] = id + 1u;
}

/* Phase 5: always_inline — the ring-hit fast path (the common case for
 * sibling runs) stays in registers at the element-name call site; the
 * call + spill traffic around it was ~10% of the 1 MB attr-heavy shape
 * (1.26 -> 1.13 ms). The rare hash-probe/insert arms are cold. */
static LEPTRIS_ALWAYS_INLINE int idx_intern(LeptrisIndex* ix, uint32_t off,
                      uint32_t len, uint32_t* out_id) {
    /* Recent-name cache: element names repeat in runs (siblings, DBLP
     * article/author patterns), so the last few names hit by comparison
     * before paying the hash + probe. */
    unsigned rslot = ((unsigned)(unsigned char)ix->buf[off] * 33u +
                      (unsigned)len) & 31u;
    if (ix->ring_id[rslot] && ix->ring_len[rslot] == len &&
        ((off + 8 <= ix->buf_len && ix->ring_off[rslot] + 8 <= ix->buf_len)
             ? idx_memeq_w(ix->buf + ix->ring_off[rslot], ix->buf + off, len)
             : idx_memeq(ix->buf + ix->ring_off[rslot], ix->buf + off, len))) {
        *out_id = ix->ring_id[rslot] - 1u;
        return 1;
    }
    if (ix->name_cap == 0 || (ix->nnames + 1) * 10 > ix->name_cap * 7) {
        if (!idx_name_rehash(ix)) return 0;
    }
    uint64_t h = idx_hash(ix->buf + off, len);
    size_t s = (size_t)(h & (ix->name_cap - 1));
    for (;;) {
        uint32_t v = ix->name_slots[s];
        if (!v) break;
        uint32_t id = v - 1;
        if (ix->names[id].len == len &&
            ((off + 8 <= ix->buf_len && ix->names[id].off + 8 <= ix->buf_len)
                 ? idx_memeq_w(ix->buf + ix->names[id].off, ix->buf + off, len)
                 : idx_memeq(ix->buf + ix->names[id].off, ix->buf + off, len))) {
            idx_ring_put(ix, off, len, id);
            *out_id = id;
            return 1;
        }
        s = (s + 1) & (ix->name_cap - 1);
    }
    if (!idx_grow((void**)&ix->names, &ix->cnames, ix->nnames + 1,
                  sizeof(LeptrisIndexName)))
        return 0;
    uint32_t id = (uint32_t)ix->nnames;
    ix->names[id].off = off;
    ix->names[id].len = len;
    ix->nnames++;
    ix->name_slots[s] = id + 1;
    idx_ring_put(ix, off, len, id);
    *out_id = id;
    return 1;
}

/* Lookup only (no insert). Returns 1 and *out_id, or 0 when absent. */
static int idx_lookup_name(const LeptrisIndex* ix, const char* q, size_t qlen,
                           uint32_t* out_id) {
    if (ix->name_cap == 0) return 0;
    uint64_t h = idx_hash(q, qlen);
    size_t s = (size_t)(h & (ix->name_cap - 1));
    for (;;) {
        uint32_t v = ix->name_slots[s];
        if (!v) return 0;
        uint32_t id = v - 1;
        if (ix->names[id].len == qlen &&
            idx_memeq(idx_name_ptr(ix, id), q, qlen)) {
            *out_id = id;
            return 1;
        }
        s = (s + 1) & (ix->name_cap - 1);
    }
}

/* Grow the name table + its segment side table together. Used only by
 * the segmented merge (cold path; the narrow hot intern keeps idx_grow
 * on names alone). */
static int idx_name_ensure_wide(LeptrisIndex* ix, size_t need) {
    if (need <= ix->cnames) return 1;
    if (!idx_grow((void**)&ix->names, &ix->cnames, need,
                  sizeof(LeptrisIndexName)))
        return 0;
    uint8_t* ns = (uint8_t*)realloc(ix->name_seg, ix->cnames);
    if (!ns) return 0;
    ix->name_seg = ns;
    return 1;
}

/* Intern a name that lives at `p` (part->buf + off) in segment `seg` for
 * the segmented merge. The global name id order follows document order
 * because the merge interns each part's names in part order; the stored
 * (seg, local off) is the first occurrence. No ring cache: the merge
 * calls this once per distinct name per segment. */
static int idx_wide_intern(LeptrisIndex* ix, const char* p, uint8_t seg,
                           uint32_t off, uint32_t len, uint32_t* out_id) {
    if (ix->name_cap == 0 || (ix->nnames + 1) * 10 > ix->name_cap * 7) {
        if (!idx_name_rehash(ix)) return 0;
    }
    uint64_t h = idx_hash(p, len);
    size_t s = (size_t)(h & (ix->name_cap - 1));
    for (;;) {
        uint32_t v = ix->name_slots[s];
        if (!v) break;
        uint32_t id = v - 1;
        if (ix->names[id].len == len &&
            idx_memeq(idx_name_ptr(ix, id), p, len)) {
            *out_id = id;
            return 1;
        }
        s = (s + 1) & (ix->name_cap - 1);
    }
    if (!idx_name_ensure_wide(ix, ix->nnames + 1)) return 0;
    {
        uint32_t id = (uint32_t)ix->nnames;
        ix->names[id].off = off;
        ix->names[id].len = len;
        ix->name_seg[id] = seg;
        ix->nnames++;
        ix->name_slots[s] = id + 1;
        *out_id = id;
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* DOCTYPE scan                                                        */
/* ------------------------------------------------------------------ */

/* Scan a <!DOCTYPE ...> declaration starting at pos ("<!DOCTYPE").
 * On success *after is the offset just past the closing '>'. Handles
 * the optional SYSTEM / PUBLIC external IDs and a bracketed internal
 * subset (quotes, comments, PIs and markup declarations inside it). */
static LeptrisStatus idx_scan_doctype(const char* buf, size_t len, size_t pos,
                                      size_t* after) {
    size_t p = pos + 9;
    if (p >= len || !idx_ws((unsigned char)buf[p])) return LEPTRIS_ERROR_PARSE;
    while (p < len && idx_ws((unsigned char)buf[p])) p++;
    if (p >= len || !idx_name_start((unsigned char)buf[p]))
        return LEPTRIS_ERROR_PARSE;
    p++;
    while (p < len && idx_name_char((unsigned char)buf[p])) p++;
    while (p < len && idx_ws((unsigned char)buf[p])) p++;

    if (p + 7 <= len && memcmp(buf + p, "SYSTEM", 6) == 0 &&
        idx_ws((unsigned char)buf[p + 6])) {
        p += 6;
        while (p < len && idx_ws((unsigned char)buf[p])) p++;
        if (p >= len || (buf[p] != '"' && buf[p] != '\''))
            return LEPTRIS_ERROR_PARSE;
        unsigned char q = (unsigned char)buf[p];
        const char* e = memchr(buf + p + 1, q, len - p - 1);
        if (!e) return LEPTRIS_ERROR_PARSE;
        p = (size_t)(e - buf) + 1;
    } else if (p + 7 <= len && memcmp(buf + p, "PUBLIC", 6) == 0 &&
               idx_ws((unsigned char)buf[p + 6])) {
        p += 6;
        while (p < len && idx_ws((unsigned char)buf[p])) p++;
        if (p >= len || (buf[p] != '"' && buf[p] != '\''))
            return LEPTRIS_ERROR_PARSE;
        unsigned char q = (unsigned char)buf[p];
        const char* e = memchr(buf + p + 1, q, len - p - 1);
        if (!e) return LEPTRIS_ERROR_PARSE;
        p = (size_t)(e - buf) + 1;
        while (p < len && idx_ws((unsigned char)buf[p])) p++;
        if (p >= len || (buf[p] != '"' && buf[p] != '\''))
            return LEPTRIS_ERROR_PARSE;
        q = (unsigned char)buf[p];
        e = memchr(buf + p + 1, q, len - p - 1);
        if (!e) return LEPTRIS_ERROR_PARSE;
        p = (size_t)(e - buf) + 1;
    }
    while (p < len && idx_ws((unsigned char)buf[p])) p++;

    if (p < len && buf[p] == '[') {
        p++;
        for (;;) {
            if (p >= len) return LEPTRIS_ERROR_PARSE;
            unsigned char c = (unsigned char)buf[p];
            if (c == '"' || c == '\'') {
                const char* e = memchr(buf + p + 1, c, len - p - 1);
                if (!e) return LEPTRIS_ERROR_PARSE;
                p = (size_t)(e - buf) + 1;
            } else if (c == '<' && p + 4 <= len &&
                       memcmp(buf + p, "<!--", 4) == 0) {
                int64_t e = idx_find_seq(buf, len, p + 4, "-->", 3);
                if (e < 0) return LEPTRIS_ERROR_PARSE;
                p = (size_t)e + 3;
            } else if (c == '<' && p + 2 <= len && buf[p + 1] == '?') {
                int64_t e = idx_find_seq(buf, len, p + 2, "?>", 2);
                if (e < 0) return LEPTRIS_ERROR_PARSE;
                p = (size_t)e + 2;
            } else if (c == ']') {
                p++;
                break;
            } else {
                p++;
            }
        }
        while (p < len && idx_ws((unsigned char)buf[p])) p++;
    }
    if (p >= len || buf[p] != '>') return LEPTRIS_ERROR_PARSE;
    *after = p + 1;
    return LEPTRIS_OK;
}

/* ------------------------------------------------------------------ */
/* The scanner                                                         */
/* ------------------------------------------------------------------ */

typedef struct IdxOpen {
    uint32_t tag;
    uint32_t name_off;
    uint32_t name_len;
} IdxOpen;

/* Scanner modes. FULL scans a whole document. FRAG scans a byte range
 * [start, end) of a document whose boundaries were chosen at markup
 * token boundaries (parallel parse): the open-element stack at `start`
 * is unknown to the scanner, so references to elements opened in an
 * earlier chunk / the document level use the IDX_INHERITED encoding,
 * inherited close tags are recorded in ix->pops and the elements left
 * open at `end` in ix->opens (resolved by the merge). MID is a FRAG
 * chunk that does not start at document offset 0 (segmented index
 * segments after the first: the local buffer starts at offset 0 of the
 * segment, but the XML declaration / BOM / document-start rules apply
 * only to the first segment). */
#define IDX_PART_FULL 0
#define IDX_PART_FRAG 1
#define IDX_PART_MID 2
/* APPEND_*: a fragment segment scanned straight into the segmented
 * destination tables (single-thread segmented parse); the number of
 * records already present in the destination is in ix->base_*, and
 * APPEND_DOC is the first segment (document-start rules apply). */
#define IDX_PART_APPEND_DOC 3
#define IDX_PART_APPEND_MID 4
#define IDX_APPEND_MODE(m) ((m) == IDX_PART_APPEND_DOC || \
                            (m) == IDX_PART_APPEND_MID)

/* Kept always-inline with a constant `mode` at both call sites (full
 * document scan, fragment chunk scan) so the compiler folds every
 * mode test away and the single-thread FULL codegen stays identical to
 * the pre-fragment scanner. */
static LEPTRIS_ALWAYS_INLINE LeptrisStatus idx_scan_range(
                                    LeptrisIndex* ix, size_t start, size_t end,
                                    int mode) {
    const char* buf = ix->buf;
    size_t len = end;   /* every scan is bounded by the part's end offset;
                         * all offsets stay absolute into buf */
    size_t pos = start;
    int at_doc_start = (mode == IDX_PART_FULL) ||
                       (mode == IDX_PART_FRAG && start == 0) ||
                       (mode == IDX_PART_APPEND_DOC);
    if (at_doc_start && len >= 3 && (unsigned char)buf[0] == 0xEF &&
        (unsigned char)buf[1] == 0xBB && (unsigned char)buf[2] == 0xBF)
        pos = 3;
    const size_t markup_start = at_doc_start ? pos : (size_t)-1;

    IdxOpen* stack = NULL;
    size_t depth = 0, scap = 0;
    size_t pops_count = 0;   /* FRAG: inherited close tags seen so far */

#define IDX_FAIL_(st) do { free(stack); return (st); } while (0)
#define IDX_OWNER_AT(d) ((d) ? stack[(d) - 1].tag :                                  \
    (mode != IDX_PART_FULL ? IDX_INHERITED(pops_count) : LEPTRIS_INDEX_NONE))
    const size_t rlen = end - start;
#define IDX_GROW_(arr, cap, need, elem) \
    (IDX_APPEND_MODE(mode) \
         ? idx_grow_append((void**)(arr), (cap), (need), (elem), \
                           idx_project((need), \
                                       ix->scan_off + (pos - start), \
                                       ix->scan_total)) \
         : idx_grow_proj((void**)(arr), (cap), (need), (elem), \
                         idx_project((need), pos - start, rlen), \
                         ix->big_alloc))
#define IDX_ENSURE_TAGS() do { \
    if (ix->ntags == ix->ctags && \
        !IDX_GROW_(&ix->tags, &ix->ctags, ix->ntags + 1, \
                   sizeof(LeptrisIndexTag))) \
        IDX_FAIL_(LEPTRIS_ERROR_MEMORY); \
} while (0)
#define IDX_ENSURE_TEXTS() do { \
    if (ix->ntexts == ix->ctexts && \
        !IDX_GROW_(&ix->texts, &ix->ctexts, ix->ntexts + 1, \
                   sizeof(LeptrisIndexText))) \
        IDX_FAIL_(LEPTRIS_ERROR_MEMORY); \
} while (0)
#define IDX_ENSURE_ATTRS() do { \
    if (ix->nattrs == ix->cattrs && \
        !IDX_GROW_(&ix->attrs, &ix->cattrs, ix->nattrs + 1, \
                   sizeof(LeptrisIndexAttr))) \
        IDX_FAIL_(LEPTRIS_ERROR_MEMORY); \
} while (0)
#define IDX_ENSURE_MISCS() do { \
    if (ix->nmiscs == ix->cmiscs && \
        !IDX_GROW_(&ix->miscs, &ix->cmiscs, ix->nmiscs + 1, \
                   sizeof(LeptrisIndexMisc))) \
        IDX_FAIL_(LEPTRIS_ERROR_MEMORY); \
} while (0)

    while (pos < len) {
        unsigned char c = (unsigned char)buf[pos];
        if (c != '<') {
            if (depth == 0 && mode == IDX_PART_FULL) {
                /* Document-level text: whitespace only, not recorded. */
                if (!idx_ws(c)) IDX_FAIL_(LEPTRIS_ERROR_PARSE);
                pos++;
                continue;
            }
            /* Inside an element, or a fragment's local depth 0 (the
             * owner may be an inherited element or the document level —
             * the merge validates and drops the document-level runs). */
            size_t tend = idx_find_lt(buf, len, pos);
            if (tend > pos) {
                IDX_ENSURE_TEXTS();
                LeptrisIndexText* t = &ix->texts[ix->ntexts++];
                t->owner = IDX_OWNER_AT(depth);
                t->off = (uint32_t)pos;
                t->len = (uint32_t)(tend - pos);
                t->kind = LEPTRIS_INDEX_TEXT_CHARACTER;
            }
            pos = tend;
            continue;
        }
        /* buf[pos] == '<' */
        if (pos + 1 >= len) IDX_FAIL_(LEPTRIS_ERROR_PARSE);
        unsigned char c1 = (unsigned char)buf[pos + 1];
        if (c1 == '?') {
            int64_t end = idx_find_seq(buf, len, pos + 2, "?>", 2);
            if (end < 0) IDX_FAIL_(LEPTRIS_ERROR_PARSE);
            size_t clen = (size_t)end - (pos + 2);
            uint32_t kind = LEPTRIS_INDEX_MISC_PI;
            if (pos == markup_start && clen >= 3 &&
                memcmp(buf + pos + 2, "xml", 3) == 0 &&
                (clen == 3 || idx_ws((unsigned char)buf[pos + 5])))
                kind = LEPTRIS_INDEX_MISC_XML_DECL;
            IDX_ENSURE_MISCS();
            LeptrisIndexMisc* m = &ix->miscs[ix->nmiscs++];
            m->kind = kind;
            m->owner = IDX_OWNER_AT(depth);
            m->off = (uint32_t)(pos + 2);
            m->len = (uint32_t)clen;
            pos = (size_t)end + 2;
        } else if (c1 == '!') {
            if (len - pos >= 4 && memcmp(buf + pos, "<!--", 4) == 0) {
                int64_t end = idx_find_seq(buf, len, pos + 4, "-->", 3);
                if (end < 0) IDX_FAIL_(LEPTRIS_ERROR_PARSE);
                IDX_ENSURE_MISCS();
                LeptrisIndexMisc* m = &ix->miscs[ix->nmiscs++];
                m->kind = LEPTRIS_INDEX_MISC_COMMENT;
                m->owner = IDX_OWNER_AT(depth);
                m->off = (uint32_t)(pos + 4);
                m->len = (uint32_t)((size_t)end - (pos + 4));
                pos = (size_t)end + 3;
            } else if (len - pos >= 9 &&
                       memcmp(buf + pos, "<![CDATA[", 9) == 0) {
                if (depth == 0 && mode == IDX_PART_FULL)
                    IDX_FAIL_(LEPTRIS_ERROR_PARSE);
                int64_t end = idx_find_seq(buf, len, pos + 9, "]]>", 3);
                if (end < 0) IDX_FAIL_(LEPTRIS_ERROR_PARSE);
                IDX_ENSURE_TEXTS();
                LeptrisIndexText* t = &ix->texts[ix->ntexts++];
                t->owner = IDX_OWNER_AT(depth);
                t->off = (uint32_t)(pos + 9);
                t->len = (uint32_t)((size_t)end - (pos + 9));
                t->kind = LEPTRIS_INDEX_TEXT_CDATA;
                pos = (size_t)end + 3;
            } else if (len - pos >= 9 &&
                       memcmp(buf + pos, "<!DOCTYPE", 9) == 0) {
                if (depth != 0)
                    IDX_FAIL_(LEPTRIS_ERROR_PARSE);
                size_t after = pos;
                LeptrisStatus st = idx_scan_doctype(buf, len, pos, &after);
                if (st != LEPTRIS_OK) IDX_FAIL_(st);
                IDX_ENSURE_MISCS();
                LeptrisIndexMisc* m = &ix->miscs[ix->nmiscs++];
                m->kind = LEPTRIS_INDEX_MISC_DOCTYPE;
                m->owner = IDX_OWNER_AT(0);
                m->off = (uint32_t)pos;
                m->len = (uint32_t)(after - pos);
                pos = after;
            } else {
                IDX_FAIL_(LEPTRIS_ERROR_PARSE);
            }
        } else if (c1 == '/') {
            size_t ns = pos + 2;
            if (depth == 0) {
                if (mode == IDX_PART_FULL)
                    IDX_FAIL_(LEPTRIS_ERROR_PARSE);
                /* Fragment: close tag of an element opened in an earlier
                 * chunk. Record the name + end offset; the merge matches
                 * it against the global open-element stack. */
                size_t ne = idx_scan_name_end(buf, len, ns);
                if (ne == ns) IDX_FAIL_(LEPTRIS_ERROR_PARSE);
                size_t p = ne;
                while (p < len && idx_ws((unsigned char)buf[p])) p++;
                if (p >= len || buf[p] != '>')
                    IDX_FAIL_(LEPTRIS_ERROR_PARSE);
                if (ix->npops == ix->cpops) {
                    size_t ncap = ix->cpops ? ix->cpops * 2 : 8;
                    IdxPop* np =
                        (IdxPop*)realloc(ix->pops, ncap * sizeof(IdxPop));
                    if (!np) IDX_FAIL_(LEPTRIS_ERROR_MEMORY);
                    ix->pops = np;
                    ix->cpops = ncap;
                }
                IdxPop* pop = &ix->pops[ix->npops++];
                pop->name_off = (uint32_t)ns;
                pop->name_len = (uint32_t)(ne - ns);
                pop->end_off = (uint32_t)(p + 1);
                pops_count++;
                pos = p + 1;
                continue;
            }
            /* Local end tag: compare the bytes directly against the
             * open-tag name on the stack instead of scanning the name
             * and then comparing — the close name must be byte-identical,
             * so a mismatch fails at the same place either way. The byte
             * after the expected name must not be a name character (a
             * longer close name is a mismatch). */
            uint32_t want_off = stack[depth - 1].name_off;
            uint32_t want_len = stack[depth - 1].name_len;
            if ((size_t)want_len > len - ns)
                IDX_FAIL_(LEPTRIS_ERROR_PARSE);
            if (!((ns + 8 <= len && (size_t)want_off + 8 <= len)
                      ? idx_memeq_w(buf + ns, buf + want_off, want_len)
                      : idx_memeq(buf + ns, buf + want_off, want_len)))
                IDX_FAIL_(LEPTRIS_ERROR_PARSE);
            size_t p = ns + want_len;
            if (p < len && idx_name_char((unsigned char)buf[p]))
                IDX_FAIL_(LEPTRIS_ERROR_PARSE);
            while (p < len && idx_ws((unsigned char)buf[p])) p++;
            if (p >= len || buf[p] != '>') IDX_FAIL_(LEPTRIS_ERROR_PARSE);
            ix->tags[stack[depth - 1].tag].end_off = (uint32_t)(p + 1);
            depth--;
            pos = p + 1;
        } else {
            /* start tag */
            if (!idx_name_start(c1)) IDX_FAIL_(LEPTRIS_ERROR_PARSE);
            if (depth == 0 && mode == IDX_PART_FULL &&
                ix->root != LEPTRIS_INDEX_NONE)
                IDX_FAIL_(LEPTRIS_ERROR_PARSE); /* second document element */
            size_t ns = pos + 1;
            size_t ne = idx_scan_name_end(buf, len, ns);
            uint32_t name_id = 0;
            if (!idx_intern(ix, (uint32_t)ns, (uint32_t)(ne - ns), &name_id))
                IDX_FAIL_(LEPTRIS_ERROR_MEMORY);
            uint32_t parent = depth ? stack[depth - 1].tag :
                (mode != IDX_PART_FULL ? IDX_INHERITED(pops_count)
                                       : LEPTRIS_INDEX_NONE);
            IDX_ENSURE_TAGS();
            uint32_t tagidx = (uint32_t)ix->ntags;
            {
                LeptrisIndexTag* tg = &ix->tags[ix->ntags++];
                tg->name_id = name_id;
                tg->parent = parent;
                tg->open_off = (uint32_t)pos;
                tg->end_off = 0;
            }
            if (depth == 0 && mode == IDX_PART_FULL) ix->root = tagidx;
            if (depth == scap &&
                !idx_grow((void**)&stack, &scap, depth + 1, sizeof(IdxOpen)))
                IDX_FAIL_(LEPTRIS_ERROR_MEMORY);
            stack[depth].tag = tagidx;
            stack[depth].name_off = (uint32_t)ns;
            stack[depth].name_len = (uint32_t)(ne - ns);
            depth++;
            pos = ne;
            /* attributes */
            for (;;) {
                /* Phase 7: consecutive short ` name="value"` attributes
                 * in one 16-byte load each. The call is guarded so
                 * attribute-less / self-closing tags (`>`, `/>`, ` >`)
                 * pay no call: only a space followed by a non-`>`/`/`
                 * byte can start a short attribute. */
                if (pos + 1 < len && buf[pos] == ' ' &&
                    buf[pos + 1] != '>' && buf[pos + 1] != '/') {
                    size_t np = idx_fast_attr_run(ix, tagidx, buf, len, pos);
                    if (np != pos) {
                        pos = np;
                        continue;
                    }
                }
                while (pos < len && idx_ws((unsigned char)buf[pos])) pos++;
                if (pos >= len) IDX_FAIL_(LEPTRIS_ERROR_PARSE);
                unsigned char tc = (unsigned char)buf[pos];
                if (tc == '>') {
                    pos++;
                    break;
                }
                if (tc == '/') {
                    if (pos + 1 >= len || buf[pos + 1] != '>')
                        IDX_FAIL_(LEPTRIS_ERROR_PARSE);
                    ix->tags[tagidx].end_off = (uint32_t)(pos + 2);
                    depth--;
                    pos += 2;
                    break;
                }
                if (!idx_name_start(tc)) IDX_FAIL_(LEPTRIS_ERROR_PARSE);
                size_t as = pos;
                size_t ae;
                /* Two-character attribute names (the record shape's `id`,
                 * `a0`..`a7`) end at as + 2: one combined test instead
                 * of the scalar name-char loop's three table steps. */
                if (as + 2 < len && idx_name_char((unsigned char)buf[as + 1]) &&
                    !idx_name_char((unsigned char)buf[as + 2]))
                    ae = as + 2;
                else
                    ae = idx_scan_name_end(buf, len, as);
                pos = ae;
                /* ws before '=': the record shape has none, so test the
                 * '=' directly and only enter the ws loop when absent. */
                if (pos < len && buf[pos] != '=') {
                    while (pos < len && idx_ws((unsigned char)buf[pos])) pos++;
                }
                if (pos >= len || buf[pos] != '=') IDX_FAIL_(LEPTRIS_ERROR_PARSE);
                pos++;
                /* ws after '=': same — common shape is an immediate quote */
                if (pos < len && buf[pos] != '"' && buf[pos] != '\'') {
                    while (pos < len && idx_ws((unsigned char)buf[pos])) pos++;
                }
                if (pos >= len || (buf[pos] != '"' && buf[pos] != '\''))
                    IDX_FAIL_(LEPTRIS_ERROR_PARSE);
                unsigned char q = (unsigned char)buf[pos];
                size_t vs = pos + 1;
                size_t ve = 0;
                uint32_t afl = 0;
                if (!idx_scan_quoted(buf, len, vs, q, &ve, &afl))
                    IDX_FAIL_(LEPTRIS_ERROR_PARSE);
                IDX_ENSURE_ATTRS();
                LeptrisIndexAttr* a = &ix->attrs[ix->nattrs++];
                a->owner = tagidx;
                a->name_off = (uint32_t)as;
                a->name_len = (uint32_t)(ae - as);
                a->value_off = (uint32_t)vs;
                a->value_len = (uint32_t)(ve - vs);
                a->flags = afl;
                pos = ve + 1;
            }
        }
    }
#undef IDX_OWNER_AT
#undef IDX_GROW_
#undef IDX_ENSURE_TAGS
#undef IDX_ENSURE_TEXTS
#undef IDX_ENSURE_ATTRS
#undef IDX_ENSURE_MISCS

    int bad = 0;
    if (mode == IDX_PART_FULL) {
        bad = (depth != 0 || ix->root == LEPTRIS_INDEX_NONE);
    } else if (depth) {
        /* Fragment: the local open elements form the pending-open list. */
        if (depth > ix->copens) {
            uint32_t* no =
                (uint32_t*)realloc(ix->opens, depth * sizeof(uint32_t));
            if (!no) IDX_FAIL_(LEPTRIS_ERROR_MEMORY);
            ix->opens = no;
            ix->copens = depth;
        }
        for (size_t k = 0; k < depth; k++)
            ix->opens[ix->nopens++] = stack[k].tag;
    }
#undef IDX_FAIL_
    free(stack);
    return bad ? LEPTRIS_ERROR_PARSE : LEPTRIS_OK;
}

static LeptrisStatus idx_scan(LeptrisIndex* ix, size_t len) {
    return idx_scan_range(ix, 0, len, IDX_PART_FULL);
}

/* ------------------------------------------------------------------ */
/* Parse / free                                                        */
/* ------------------------------------------------------------------ */

static LeptrisStatus idx_parse_segmented(const char* xml, size_t len,
                                         unsigned flags, unsigned n_threads,
                                         LeptrisIndex** out);

LEPTRIS_API LeptrisStatus leptris_index_parse(const char* xml, size_t len,
                                              unsigned flags,
                                              LeptrisIndex** out) {
    if (out) *out = NULL;
    if (!xml || !out) return LEPTRIS_ERROR_NULL_ARG;
    if (flags & ~(LEPTRIS_PARSE_SKIP_DUP_DETECTION |
                  LEPTRIS_PARSE_SKIP_SOURCE_POSITIONS |
                  LEPTRIS_INDEX_BORROW_INPUT))
        return LEPTRIS_ERROR_INVALID_ARG;
    if (len > IDX_NARROW_MAX_LEN) {
        if (sizeof(size_t) < sizeof(uint64_t)) return LEPTRIS_ERROR_NOT_SUPPORTED;
        return idx_parse_segmented(xml, len, flags, 1, out);
    }

    LeptrisIndex* ix = (LeptrisIndex*)calloc(1, sizeof(*ix));
    if (!ix) return LEPTRIS_ERROR_MEMORY;
    ix->root = LEPTRIS_INDEX_NONE;
    if (flags & LEPTRIS_INDEX_BORROW_INPUT) {
        ix->buf = (char*)xml;
        ix->buf_owned = 0;
    } else {
        ix->buf = (char*)malloc(len + 1);
        if (!ix->buf) {
            free(ix);
            return LEPTRIS_ERROR_MEMORY;
        }
        if (len) memcpy(ix->buf, xml, len);
        ix->buf[len] = '\0';
        ix->buf_owned = 1;
    }
    ix->buf_len = len;

    LeptrisStatus st = idx_scan(ix, len);
    if (st != LEPTRIS_OK) {
        leptris_index_free(ix);
        return st;
    }
    *out = ix;
    return LEPTRIS_OK;
}

LEPTRIS_API void leptris_index_free(LeptrisIndex* idx) {
    if (!idx) return;
    free(idx->tags);
    free(idx->attrs);
    free(idx->texts);
    free(idx->miscs);
    free(idx->names);
    free(idx->name_slots);
    free(idx->pops);
    free(idx->opens);
    free(idx->seg_base);
    free(idx->seg_tag_base);
    free(idx->tag_end_seg);
    free(idx->text_seg);
    free(idx->misc_seg);
    free(idx->name_seg);
    if (idx->buf_owned) free(idx->buf);
    free(idx);
}

/* ------------------------------------------------------------------ */
/* Parallel parse (leptris_index_parse_parallel)                      */
/* ------------------------------------------------------------------ */

/* Below this input size the thread hand-off + merge does not pay off;
 * the single-thread path runs instead. */
#define IDX_PARALLEL_MIN_LEN (64u * 1024u)
#define IDX_PARALLEL_MAX_THREADS 16u

/* Skip the rest of a start tag whose name ends at *ppos. A 16-byte
 * block SIMD state machine over the quote characters and '>' (only the
 * blocks' set bits are iterated): quote-aware end-of-tag scan in one
 * pass over the tag bytes. On success *ppos is just past the '>' and
 * *selfclose reports a "/>" ending. Returns 0 on an unterminated tag. */
static int idx_skip_tag(const char* buf, size_t len, size_t* ppos,
                        int* selfclose) {
    size_t start = *ppos;
    size_t p = *ppos;
    unsigned char quote = 0;
#if defined(IDX_SIMD_SSE2)
    const __m128i vdq = _mm_set1_epi8('"');
    const __m128i vsq = _mm_set1_epi8('\'');
    const __m128i vgt = _mm_set1_epi8('>');
    while (p + 16 <= len) {
        __m128i c = _mm_loadu_si128((const __m128i*)(buf + p));
        uint32_t dq = idx_mask16(_mm_cmpeq_epi8(c, vdq));
        uint32_t sq = idx_mask16(_mm_cmpeq_epi8(c, vsq));
        uint32_t gt = idx_mask16(_mm_cmpeq_epi8(c, vgt));
        uint32_t ev = dq | sq | gt;
        while (ev) {
            uint32_t b = (uint32_t)LEPTRIS_CTZ(ev);
            uint32_t bit = 1u << b;
            ev &= ev - 1u;
            if (quote) {
                if ((quote == '"' && (dq & bit)) ||
                    (quote == '\'' && (sq & bit)))
                    quote = 0;
            } else if (dq & bit) {
                quote = '"';
            } else if (sq & bit) {
                quote = '\'';
            } else {
                *selfclose = (p + b > start && buf[p + b - 1] == '/');
                *ppos = p + b + 1;
                return 1;
            }
        }
        p += 16;
    }
#elif defined(IDX_SIMD_NEON)
    const uint8x16_t vdq = vdupq_n_u8('"');
    const uint8x16_t vsq = vdupq_n_u8('\'');
    const uint8x16_t vgt = vdupq_n_u8('>');
    while (p + 16 <= len) {
        uint8x16_t c = vld1q_u8((const uint8_t*)(buf + p));
        uint32_t dq = idx_mask16(vceqq_u8(c, vdq));
        uint32_t sq = idx_mask16(vceqq_u8(c, vsq));
        uint32_t gt = idx_mask16(vceqq_u8(c, vgt));
        uint32_t ev = dq | sq | gt;
        while (ev) {
            uint32_t b = (uint32_t)LEPTRIS_CTZ(ev);
            uint32_t bit = 1u << b;
            ev &= ev - 1u;
            if (quote) {
                if ((quote == '"' && (dq & bit)) ||
                    (quote == '\'' && (sq & bit)))
                    quote = 0;
            } else if (dq & bit) {
                quote = '"';
            } else if (sq & bit) {
                quote = '\'';
            } else {
                *selfclose = (p + b > start && buf[p + b - 1] == '/');
                *ppos = p + b + 1;
                return 1;
            }
        }
        p += 16;
    }
#endif
    for (; p < len; p++) {
        unsigned char c = (unsigned char)buf[p];
        if (quote) {
            if (c == quote) quote = 0;
        } else if (c == '"' || c == '\'') {
            quote = c;
        } else if (c == '>') {
            *selfclose = (p > start && buf[p - 1] == '/');
            *ppos = p + 1;
            return 1;
        }
    }
    return 0;
}

/* End offset of the markup token starting at q (the byte at q is '<'),
 * or 0 when it is not a complete token before len. Covers every token
 * kind: start tag (quote-aware), end tag, PI, comment, CDATA, DOCTYPE.
 * A q that only looks like a token start (inside a comment/CDATA) is
 * resolved best-effort; a split chosen there makes that chunk's scan
 * fail and fall back to the single-thread parse, never a silent
 * difference. */
static size_t idx_token_end(const char* buf, size_t len, size_t q) {
    if (q + 1 >= len) return 0;
    unsigned char c1 = (unsigned char)buf[q + 1];
    if (c1 == '?') {
        int64_t e = idx_find_seq(buf, len, q + 2, "?>", 2);
        return e >= 0 ? (size_t)e + 2 : 0;
    }
    if (c1 == '!') {
        if (len - q >= 4 && memcmp(buf + q, "<!--", 4) == 0) {
            int64_t e = idx_find_seq(buf, len, q + 4, "-->", 3);
            return e >= 0 ? (size_t)e + 3 : 0;
        }
        if (len - q >= 9 && memcmp(buf + q, "<![CDATA[", 9) == 0) {
            int64_t e = idx_find_seq(buf, len, q + 9, "]]>", 3);
            return e >= 0 ? (size_t)e + 3 : 0;
        }
        if (len - q >= 9 && memcmp(buf + q, "<!DOCTYPE", 9) == 0) {
            size_t after = q;
            if (idx_scan_doctype(buf, len, q, &after) != LEPTRIS_OK) return 0;
            return after;
        }
        return 0;
    }
    if (c1 == '/') {
        int64_t e = idx_find_seq(buf, len, q + 2, ">", 1);
        return e >= 0 ? (size_t)e + 1 : 0;
    }
    if (!idx_name_start(c1)) return 0;
    {
        size_t p = q + 1;
        int selfclose = 0;
        if (!idx_skip_tag(buf, len, &p, &selfclose)) return 0;
        return p;
    }
}

/* Find a genuine markup-token boundary at/after target (and beyond
 * `from`): the first token end at/after target. The token containing
 * target (target inside a long tag/comment/CDATA) is tried first — its
 * end is the nearest boundary — then tokens are walked forward from
 * target with '<' jumps, so '>' bytes in text, attribute values,
 * comments or CDATA cost nothing extra and the search stays linear. */
static int idx_find_boundary(const char* buf, size_t len, size_t target,
                             size_t from, size_t* out) {
    if (target >= len) return 0;
    {
        size_t i = target;
        while (i > 0 && buf[i] != '<') i--;
        if (buf[i] == '<') {
            size_t e = idx_token_end(buf, len, i);
            if (e > target && e < len && e > from + 16) {
                *out = e;
                return 1;
            }
        }
    }
    {
        size_t q = target;
        for (;;) {
            const char* lt = (const char*)memchr(buf + q, '<', len - q);
            size_t sp, e;
            if (!lt) return 0;
            sp = (size_t)(lt - buf);
            e = idx_token_end(buf, len, sp);
            if (e && e < len && e > target && e > from + 16) {
                *out = e;
                return 1;
            }
            q = sp + 1;
        }
    }
}

typedef struct IdxPartJob {
    size_t start, end;
    const char* src;       /* non-NULL when the job also copies the input slice */
    char* dst;
    size_t total_len;
    LeptrisIndex* part;
    LeptrisStatus st;
    unsigned seg;          /* segmented path: canonical segment index */
} IdxPartJob;

static void idx_run_job(IdxPartJob* j) {
    if (j->src) {
        if (j->end > j->start)
            memcpy(j->dst + j->start, j->src + j->start, j->end - j->start);
        if (j->end == j->total_len) j->dst[j->total_len] = '\0';
    }
    j->st = idx_scan_range(j->part, j->start, j->end, IDX_PART_FRAG);
}

#if defined(IDX_PTHREADS)
static void* idx_part_main(void* arg) {
    idx_run_job((IdxPartJob*)arg);
    return NULL;
}
#elif defined(IDX_WIN_THREADS)
static DWORD WINAPI idx_part_main(LPVOID arg) {
    idx_run_job((IdxPartJob*)arg);
    return 0;
}
#endif

static void idx_free_part_tables(LeptrisIndex* part);

static void idx_free_parts(LeptrisIndex** parts, unsigned nparts) {
    for (unsigned i = 0; i < nparts; i++) {
        if (parts[i]) {
            /* Parts use the big (mmap/VirtualAlloc) table allocator; free
             * the tables through it before the generic teardown. */
            idx_free_part_tables(parts[i]);
            parts[i]->buf_owned = 0;   /* dst owns the shared buffer */
            leptris_index_free(parts[i]);
        }
    }
}

/* Free one part table array through the allocator that created it (the
 * big mmap backend for large parallel inputs, malloc otherwise). */
static void idx_free_part_table(LeptrisIndex* part, void* p, size_t bytes) {
    if (!p) return;
    if (part->big_alloc) idx_free_bytes(p, bytes);
    else free(p);
}

/* Release a part's table arrays as soon as its destination copy is done
 * (parallel merge): destination pages are faulted in while the part's
 * pages are returned, so the transient peak stays near one table set
 * instead of two. The part struct itself is freed later by
 * idx_free_parts (NULL pointers are no-ops there). */
static void idx_free_part_tables(LeptrisIndex* part) {
    if (!part) return;
    idx_free_part_table(part, part->tags, part->ctags * sizeof(LeptrisIndexTag));
    part->tags = NULL;
    part->ntags = part->ctags = 0;
    idx_free_part_table(part, part->attrs, part->cattrs * sizeof(LeptrisIndexAttr));
    part->attrs = NULL;
    part->nattrs = part->cattrs = 0;
    idx_free_part_table(part, part->texts, part->ctexts * sizeof(LeptrisIndexText));
    part->texts = NULL;
    part->ntexts = part->ctexts = 0;
    idx_free_part_table(part, part->miscs, part->cmiscs * sizeof(LeptrisIndexMisc));
    part->miscs = NULL;
    part->nmiscs = part->cmiscs = 0;
    free(part->names);
    part->names = NULL;
    part->nnames = part->cnames = 0;
    free(part->name_slots);
    part->name_slots = NULL;
    part->name_cap = 0;
    free(part->pops);
    part->pops = NULL;
    part->npops = part->cpops = 0;
    free(part->opens);
    part->opens = NULL;
    part->nopens = part->copens = 0;
}

/* ---- merge ----
 *
 * The fragment chunks tile the document at markup-token boundaries in
 * document order, so their tables concatenate in chunk order. A
 * fragment tag's parent / attribute / text / misc owner is either a
 * local tag index or an IDX_INHERITED(c) reference; the sequential
 * metadata pass replays the global open-element stack across the part
 * boundaries to snapshot each part's start stack (H entries) and
 * validate every inherited close tag; the parallel phases then resolve
 * the references and copy the tables into exact-size arrays. Any
 * mismatch (malformed input, a boundary that only coincidentally
 * parsed, ...) lets the exact single-thread scanner decide. */

typedef struct IdxGEntry {
    uint32_t gtag;
    uint32_t name_off;
    uint32_t name_len;
} IdxGEntry;

typedef struct IdxPopFix {
    uint32_t gtag;
    uint32_t end_off;
    uint8_t seg;        /* closing segment (segmented merge only) */
} IdxPopFix;

typedef struct IdxPartMeta {
    size_t base;           /* global tag index of this part's first tag */
    uint32_t H;            /* global open-stack depth at the part start */
    uint32_t* start_stack; /* H global tag indices (bottom to top) */
    uint32_t* nmap;        /* local name id -> global name id */
    size_t attr_dst;
    size_t text_dst;
    size_t misc_dst;
    size_t kept_texts;
    uint8_t seg;           /* segment index of this part (segmented only) */
} IdxPartMeta;

typedef struct IdxMergeCtx {
    LeptrisIndex* dst;
    LeptrisIndex** parts;
    IdxPartMeta* meta;
    unsigned nparts;
    int wide;              /* segmented (> 4 GiB) merge path */
} IdxMergeCtx;

static void idx_free_meta(IdxPartMeta* meta, unsigned nparts) {
    for (unsigned i = 0; i < nparts; i++) {
        free(meta[i].start_stack);
        free(meta[i].nmap);
    }
}

/* Resolve a fragment reference to a global tag index (LEPTRIS_INDEX_NONE
 * = document level when allow_none). Returns 0 on an invalid reference. */
static inline int idx_resolve_ref(uint32_t ref, const IdxPartMeta* m,
                                  int allow_none, uint32_t* out) {
    if (ref & IDX_INHERITED_FLAG) {
        if (ref == LEPTRIS_INDEX_NONE) return 0;
        uint32_t c = ref & ~IDX_INHERITED_FLAG;
        if (c > m->H) return 0;
        if (c == m->H) {
            if (!allow_none) return 0;
            *out = LEPTRIS_INDEX_NONE;
        } else {
            *out = m->start_stack[m->H - c - 1];
        }
        return 1;
    }
    *out = (uint32_t)(m->base + ref);
    return 1;
}

/* A document-level text run must be character data that is all
 * whitespace (it is dropped; the single-thread scanner skips it). CDATA
 * and non-whitespace text at the document level are parse errors. */
static int idx_text_doc_level_ok(const char* buf, const LeptrisIndexText* t) {
    if (t->kind != LEPTRIS_INDEX_TEXT_CHARACTER) return 0;
    const char* p = buf + t->off;
    for (uint32_t i = 0; i < t->len; i++)
        if (!idx_ws((unsigned char)p[i])) return 0;
    return 1;
}

/* Sequential metadata pass: intern the parts' names in document order,
 * replay the global open-element stack across the chunk boundaries
 * (matching every inherited close tag against the tag it closes and
 * recording its end offset), snapshot each part's start stack, and
 * compute the tag/attr/misc destination offsets. Returns 0 on any
 * structural mismatch. */
static int idx_merge_meta(IdxMergeCtx* c, IdxPopFix** out_fix,
                          size_t* out_nfix, size_t* out_ntags,
                          size_t* out_nattrs, size_t* out_nmiscs) {
    LeptrisIndex* dst = c->dst;
    unsigned nparts = c->nparts;
    IdxGEntry* stack = NULL;
    size_t nst = 0, cst = 0;
    IdxPopFix* fix = NULL;
    size_t nfix = 0, cfix = 0;
    size_t base = 0, attr_dst = 0, misc_dst = 0;
    int ok = 0;

    for (unsigned p = 0; p < nparts; p++) {
        LeptrisIndex* part = c->parts[p];
        IdxPartMeta* m = &c->meta[p];
        if (part->ntags > 0xFFFFFFFFu - base) goto done;
        m->base = base;
        m->attr_dst = attr_dst;
        m->misc_dst = misc_dst;
        m->H = (uint32_t)nst;
        if (nst) {
            m->start_stack = (uint32_t*)malloc(nst * sizeof(uint32_t));
            if (!m->start_stack) goto done;
            for (size_t i = 0; i < nst; i++)
                m->start_stack[i] = stack[i].gtag;
        }
        if (part->nnames) {
            m->nmap = (uint32_t*)malloc(part->nnames * sizeof(uint32_t));
            if (!m->nmap) goto done;
            for (size_t i = 0; i < part->nnames; i++) {
                uint32_t gid = 0;
                if (!idx_intern(dst, part->names[i].off, part->names[i].len,
                                &gid))
                    goto done;
                m->nmap[i] = gid;
            }
        }
        for (size_t k = 0; k < part->npops; k++) {
            const IdxPop* pop = &part->pops[k];
            IdxGEntry e;
            if (nst == 0) goto done;
            e = stack[--nst];
            if (e.name_len != pop->name_len ||
                !idx_memeq(dst->buf + e.name_off, dst->buf + pop->name_off,
                           pop->name_len))
                goto done;
            if (nfix == cfix) {
                size_t ncap = cfix ? cfix * 2 : 8;
                IdxPopFix* nf =
                    (IdxPopFix*)realloc(fix, ncap * sizeof(IdxPopFix));
                if (!nf) goto done;
                fix = nf;
                cfix = ncap;
            }
            fix[nfix].gtag = e.gtag;
            fix[nfix].end_off = pop->end_off;
            nfix++;
        }
        for (size_t k = 0; k < part->nopens; k++) {
            uint32_t t = part->opens[k];
            uint32_t nid;
            if (t >= part->ntags) goto done;
            nid = part->tags[t].name_id;
            if (nid >= part->nnames) goto done;
            if (nst == cst) {
                size_t ncap = cst ? cst * 2 : 16;
                IdxGEntry* ns =
                    (IdxGEntry*)realloc(stack, ncap * sizeof(IdxGEntry));
                if (!ns) goto done;
                stack = ns;
                cst = ncap;
            }
            stack[nst].gtag = (uint32_t)(base + t);
            stack[nst].name_off = part->names[nid].off;
            stack[nst].name_len = part->names[nid].len;
            nst++;
        }
        base += part->ntags;
        attr_dst += part->nattrs;
        misc_dst += part->nmiscs;
        if (base > 0xFFFFFFFFu || attr_dst > 0xFFFFFFFFu ||
            misc_dst > 0xFFFFFFFFu)
            goto done;
    }
    if (nst != 0 || base == 0) goto done;   /* unclosed root / no root */
    if (out_fix) *out_fix = fix;
    *out_nfix = nfix;
    *out_ntags = base;
    *out_nattrs = attr_dst;
    *out_nmiscs = misc_dst;
    fix = NULL;
    ok = 1;
done:
    free(stack);
    free(fix);
    return ok;
}

/* Count (and validate) the text runs kept per part: a text whose
 * placeholder resolves to the document level is dropped (and must be
 * whitespace-only character data). */
static void idx_count_texts_part(IdxMergeCtx* c, unsigned p, int* ok) {
    const LeptrisIndex* part = c->parts[p];
    const IdxPartMeta* m = &c->meta[p];
    const char* buf = part->buf;
    size_t kept = 0;
    for (size_t i = 0; i < part->ntexts; i++) {
        const LeptrisIndexText* t = &part->texts[i];
        uint32_t cc;
        if (!(t->owner & IDX_INHERITED_FLAG)) {
            kept++;
            continue;
        }
        if (t->owner == LEPTRIS_INDEX_NONE) { *ok = 0; return; }
        cc = t->owner & ~IDX_INHERITED_FLAG;
        if (cc > m->H) { *ok = 0; return; }
        if (cc == m->H) {
            if (!idx_text_doc_level_ok(buf, t)) { *ok = 0; return; }
            continue;   /* document-level whitespace: dropped */
        }
        kept++;
    }
    c->meta[p].kept_texts = kept;
}

/* Copy + resolve one part's tables into the destination arrays. */
/* Copy loops release a part's consumed source pages every batch of
 * records (idx_release_prefix then munmaps 4 MiB-aligned chunks). */
#define IDX_COPY_BATCH 4096u

static int idx_copy_part(IdxMergeCtx* c, unsigned p) {
    LeptrisIndex* dst = c->dst;
    const LeptrisIndex* part = c->parts[p];
    const IdxPartMeta* m = &c->meta[p];
    size_t base = m->base;

    {
        size_t released = 0;
        size_t capb = part->ctags * sizeof(LeptrisIndexTag);
        for (size_t t0 = 0; t0 < part->ntags; t0 += IDX_COPY_BATCH) {
            size_t t1 = t0 + IDX_COPY_BATCH;
            if (t1 > part->ntags) t1 = part->ntags;
            for (size_t t = t0; t < t1; t++) {
                const LeptrisIndexTag* s = &part->tags[t];
                LeptrisIndexTag* d = &dst->tags[base + t];
                uint32_t par;
                if (!idx_resolve_ref(s->parent, m, 1, &par)) return 0;
                if (par == LEPTRIS_INDEX_NONE && base + t != 0) return 0;
                d->name_id = m->nmap ? m->nmap[s->name_id] : 0;
                d->parent = par;
                d->open_off = s->open_off;
                d->end_off = s->end_off;
            }
            if (part->big_alloc)
                idx_release_prefix((void*)part->tags, capb, &released,
                                   t1 * sizeof(LeptrisIndexTag));
        }
        idx_free_part_table((LeptrisIndex*)part, (void*)part->tags, capb);
        ((LeptrisIndex*)part)->tags = NULL;
        ((LeptrisIndex*)part)->ctags = 0;
    }
    {
        size_t released = 0;
        size_t capb = part->cattrs * sizeof(LeptrisIndexAttr);
        for (size_t a0 = 0; a0 < part->nattrs; a0 += IDX_COPY_BATCH) {
            size_t a1 = a0 + IDX_COPY_BATCH;
            if (a1 > part->nattrs) a1 = part->nattrs;
            for (size_t a = a0; a < a1; a++) {
                const LeptrisIndexAttr* s = &part->attrs[a];
                LeptrisIndexAttr* d = &dst->attrs[m->attr_dst + a];
                if (s->owner >= part->ntags) return 0;
                *d = *s;
                d->owner = (uint32_t)(base + s->owner);
            }
            if (part->big_alloc)
                idx_release_prefix((void*)part->attrs, capb, &released,
                                   a1 * sizeof(LeptrisIndexAttr));
        }
        idx_free_part_table((LeptrisIndex*)part, (void*)part->attrs, capb);
        ((LeptrisIndex*)part)->attrs = NULL;
        ((LeptrisIndex*)part)->cattrs = 0;
    }
    {
        const LeptrisIndexText* xs = part->texts;
        LeptrisIndexText* xd = dst->texts + m->text_dst;
        size_t released = 0;
        size_t capb = part->ctexts * sizeof(LeptrisIndexText);
        for (size_t i0 = 0; i0 < part->ntexts; i0 += IDX_COPY_BATCH) {
            size_t i1 = i0 + IDX_COPY_BATCH;
            if (i1 > part->ntexts) i1 = part->ntexts;
            for (size_t i = i0; i < i1; i++) {
                const LeptrisIndexText* s = &xs[i];
                uint32_t o;
                if (!idx_resolve_ref(s->owner, m, 1, &o)) return 0;
                if (o != LEPTRIS_INDEX_NONE) {   /* doc-level: dropped */
                    *xd = *s;
                    xd->owner = o;
                    xd++;
                }
            }
            if (part->big_alloc)
                idx_release_prefix((void*)part->texts, capb, &released,
                                   i1 * sizeof(LeptrisIndexText));
        }
        idx_free_part_table((LeptrisIndex*)part, (void*)part->texts, capb);
        ((LeptrisIndex*)part)->texts = NULL;
        ((LeptrisIndex*)part)->ctexts = 0;
    }
    for (size_t i = 0; i < part->nmiscs; i++) {
        const LeptrisIndexMisc* s = &part->miscs[i];
        LeptrisIndexMisc* d = &dst->miscs[m->misc_dst + i];
        uint32_t o;
        if (!idx_resolve_ref(s->owner, m, 1, &o)) return 0;
        if (s->kind == LEPTRIS_INDEX_MISC_DOCTYPE &&
            o != LEPTRIS_INDEX_NONE)
            return 0;
        *d = *s;
        d->owner = o;
    }
    /* The part's tables are no longer needed: release them now so the
     * destination's page faults replace the part's pages instead of
     * stacking on top of them. */
    idx_free_part_tables((LeptrisIndex*)part);
    return 1;
}

/* ---- segmented merge (> 4 GiB inputs) ----
 *
 * Parts are canonical segments (one part per segment); their tables hold
 * segment-local offsets in the same compact records. The metadata pass
 * replays the global open-element stack across all segments (comparing
 * close-tag names via part->buf pointers), interns names with their
 * first-occurrence segment, records the segment of every inherited close
 * fix, and snapshots segment tag bases. The parallel copy pass copies
 * tags/attrs/texts/miscs as-is (offsets already segment-local), resolves
 * owners/parents to global tag indices, and stamps the segment side
 * bytes; pop fixes then replace end_off + end segment for tags closed in
 * a later part/segment. Every result is independent of thread count
 * because the canonical segments and document-order table concatenation
 * are fixed by the input alone. */

typedef struct IdxGEntryW {
    uint32_t gtag;
    const char* name;
    uint32_t name_len;
} IdxGEntryW;

static LeptrisStatus idx_seg_merge_meta(IdxMergeCtx* c, IdxPopFix** out_fix,
                                        size_t* out_nfix, size_t* out_ntags,
                                        size_t* out_nattrs, size_t* out_nmiscs) {
    LeptrisIndex* dst = c->dst;
    unsigned nparts = c->nparts;
    IdxGEntryW* stack = NULL;
    size_t nst = 0, cst = 0;
    IdxPopFix* fix = NULL;
    size_t nfix = 0, cfix = 0;
    size_t base = 0, attr_dst = 0, misc_dst = 0;
    LeptrisStatus st = LEPTRIS_ERROR_PARSE;

    for (unsigned p = 0; p < nparts; p++) {
        LeptrisIndex* part = c->parts[p];
        IdxPartMeta* m = &c->meta[p];
        if (p >= dst->nsegs) goto done;
        dst->seg_tag_base[p] = base;
        if (part->ntags > 0xFFFFFFFFu - base) goto done;
        m->base = base;
        m->attr_dst = attr_dst;
        m->misc_dst = misc_dst;
        m->seg = (uint8_t)p;
        m->H = (uint32_t)nst;
        if (nst) {
            m->start_stack = (uint32_t*)malloc(nst * sizeof(uint32_t));
            if (!m->start_stack) { st = LEPTRIS_ERROR_MEMORY; goto done; }
            for (size_t i = 0; i < nst; i++)
                m->start_stack[i] = stack[i].gtag;
        }
        if (part->nnames) {
            m->nmap = (uint32_t*)malloc(part->nnames * sizeof(uint32_t));
            if (!m->nmap) { st = LEPTRIS_ERROR_MEMORY; goto done; }
            for (size_t i = 0; i < part->nnames; i++) {
                uint32_t gid = 0;
                if (!idx_wide_intern(dst,
                                     part->buf + part->names[i].off,
                                     (uint8_t)p, part->names[i].off,
                                     part->names[i].len, &gid)) {
                    st = LEPTRIS_ERROR_MEMORY;
                    goto done;
                }
                m->nmap[i] = gid;
            }
        }
        for (size_t k = 0; k < part->npops; k++) {
            const IdxPop* pop = &part->pops[k];
            IdxGEntryW e;
            if (nst == 0) goto done;
            e = stack[--nst];
            if (e.name_len != pop->name_len ||
                !idx_memeq(e.name, part->buf + pop->name_off,
                           pop->name_len))
                goto done;
            if (nfix == cfix) {
                size_t ncap = cfix ? cfix * 2 : 8;
                IdxPopFix* nf =
                    (IdxPopFix*)realloc(fix, ncap * sizeof(IdxPopFix));
                if (!nf) { st = LEPTRIS_ERROR_MEMORY; goto done; }
                fix = nf;
                cfix = ncap;
            }
            fix[nfix].gtag = e.gtag;
            fix[nfix].end_off = pop->end_off;
            fix[nfix].seg = (uint8_t)p;
            nfix++;
        }
        for (size_t k = 0; k < part->nopens; k++) {
            uint32_t t = part->opens[k];
            uint32_t nid;
            if (t >= part->ntags) goto done;
            nid = part->tags[t].name_id;
            if (nid >= part->nnames) goto done;
            if (nst == cst) {
                size_t ncap = cst ? cst * 2 : 16;
                IdxGEntryW* ns =
                    (IdxGEntryW*)realloc(stack, ncap * sizeof(IdxGEntryW));
                if (!ns) { st = LEPTRIS_ERROR_MEMORY; goto done; }
                stack = ns;
                cst = ncap;
            }
            stack[nst].gtag = (uint32_t)(base + t);
            stack[nst].name = part->buf + part->names[nid].off;
            stack[nst].name_len = part->names[nid].len;
            nst++;
        }
        base += part->ntags;
        attr_dst += part->nattrs;
        misc_dst += part->nmiscs;
        if (base > 0xFFFFFFFFu || attr_dst > 0xFFFFFFFFu ||
            misc_dst > 0xFFFFFFFFu)
            goto done;
    }
    dst->seg_tag_base[nparts] = base;
    if (nst != 0 || base == 0) goto done;   /* unclosed root / no root */
    if (out_fix) *out_fix = fix;
    *out_nfix = nfix;
    *out_ntags = base;
    *out_nattrs = attr_dst;
    *out_nmiscs = misc_dst;
    fix = NULL;
    st = LEPTRIS_OK;
done:
    free(stack);
    free(fix);
    return st;
}

/* Copy + resolve one segment part into the destination arrays. Same
 * contract as idx_copy_part, plus segment side bytes and the source
 * offsets are already segment-local. */
static int idx_seg_copy_part(IdxMergeCtx* c, unsigned p) {
    LeptrisIndex* dst = c->dst;
    const LeptrisIndex* part = c->parts[p];
    const IdxPartMeta* m = &c->meta[p];
    size_t base = m->base;
    size_t seg = m->seg;

    {
        size_t released = 0;
        size_t capb = part->ctags * sizeof(LeptrisIndexTag);
        for (size_t t0 = 0; t0 < part->ntags; t0 += IDX_COPY_BATCH) {
            size_t t1 = t0 + IDX_COPY_BATCH;
            if (t1 > part->ntags) t1 = part->ntags;
            for (size_t t = t0; t < t1; t++) {
                const LeptrisIndexTag* s = &part->tags[t];
                LeptrisIndexTag* d = &dst->tags[base + t];
                uint32_t par;
                if (!idx_resolve_ref(s->parent, m, 1, &par)) return 0;
                if (par == LEPTRIS_INDEX_NONE && base + t != 0) return 0;
                d->name_id = m->nmap ? m->nmap[s->name_id] : 0;
                d->parent = par;
                d->open_off = s->open_off;
                d->end_off = s->end_off;
                dst->tag_end_seg[base + t] = (uint8_t)seg;
            }
            if (part->big_alloc)
                idx_release_prefix((void*)part->tags, capb, &released,
                                   t1 * sizeof(LeptrisIndexTag));
        }
        idx_free_part_table((LeptrisIndex*)part, (void*)part->tags, capb);
        ((LeptrisIndex*)part)->tags = NULL;
        ((LeptrisIndex*)part)->ctags = 0;
    }
    {
        size_t released = 0;
        size_t capb = part->cattrs * sizeof(LeptrisIndexAttr);
        for (size_t a0 = 0; a0 < part->nattrs; a0 += IDX_COPY_BATCH) {
            size_t a1 = a0 + IDX_COPY_BATCH;
            if (a1 > part->nattrs) a1 = part->nattrs;
            for (size_t a = a0; a < a1; a++) {
                const LeptrisIndexAttr* s = &part->attrs[a];
                LeptrisIndexAttr* d = &dst->attrs[m->attr_dst + a];
                if (s->owner >= part->ntags) return 0;
                *d = *s;
                d->owner = (uint32_t)(base + s->owner);
            }
            if (part->big_alloc)
                idx_release_prefix((void*)part->attrs, capb, &released,
                                   a1 * sizeof(LeptrisIndexAttr));
        }
        idx_free_part_table((LeptrisIndex*)part, (void*)part->attrs, capb);
        ((LeptrisIndex*)part)->attrs = NULL;
        ((LeptrisIndex*)part)->cattrs = 0;
    }
    {
        const LeptrisIndexText* xs = part->texts;
        LeptrisIndexText* xd = dst->texts + m->text_dst;
        size_t oi = m->text_dst;
        size_t released = 0;
        size_t capb = part->ctexts * sizeof(LeptrisIndexText);
        for (size_t i0 = 0; i0 < part->ntexts; i0 += IDX_COPY_BATCH) {
            size_t i1 = i0 + IDX_COPY_BATCH;
            if (i1 > part->ntexts) i1 = part->ntexts;
            for (size_t i = i0; i < i1; i++) {
                const LeptrisIndexText* s = &xs[i];
                uint32_t o;
                if (!idx_resolve_ref(s->owner, m, 1, &o)) return 0;
                if (o != LEPTRIS_INDEX_NONE) {   /* doc-level: dropped */
                    *xd = *s;
                    xd->owner = o;
                    dst->text_seg[oi] = (uint8_t)seg;
                    xd++;
                    oi++;
                }
            }
            if (part->big_alloc)
                idx_release_prefix((void*)part->texts, capb, &released,
                                   i1 * sizeof(LeptrisIndexText));
        }
        idx_free_part_table((LeptrisIndex*)part, (void*)part->texts, capb);
        ((LeptrisIndex*)part)->texts = NULL;
        ((LeptrisIndex*)part)->ctexts = 0;
    }
    for (size_t i = 0; i < part->nmiscs; i++) {
        const LeptrisIndexMisc* s = &part->miscs[i];
        LeptrisIndexMisc* d = &dst->miscs[m->misc_dst + i];
        uint32_t o;
        if (!idx_resolve_ref(s->owner, m, 1, &o)) return 0;
        if (s->kind == LEPTRIS_INDEX_MISC_DOCTYPE &&
            o != LEPTRIS_INDEX_NONE)
            return 0;
        *d = *s;
        d->owner = o;
        dst->misc_seg[m->misc_dst + i] = (uint8_t)seg;
    }
    idx_free_part_tables((LeptrisIndex*)part);
    return 1;
}

typedef struct IdxMergeJob {
    IdxMergeCtx* ctx;
    unsigned p;
    int ok;
    int count_only;
} IdxMergeJob;

static void idx_merge_run(IdxMergeJob* j) {
    if (j->count_only) {
        int ok = 1;
        idx_count_texts_part(j->ctx, j->p, &ok);
        j->ok = ok;
    } else if (j->ctx->wide) {
        j->ok = idx_seg_copy_part(j->ctx, j->p);
    } else {
        j->ok = idx_copy_part(j->ctx, j->p);
    }
}

#if defined(IDX_PTHREADS)
static void* idx_merge_main(void* arg) {
    idx_merge_run((IdxMergeJob*)arg);
    return NULL;
}
#elif defined(IDX_WIN_THREADS)
static DWORD WINAPI idx_merge_main(LPVOID arg) {
    idx_merge_run((IdxMergeJob*)arg);
    return 0;
}
#endif

static int idx_run_merge_phase(IdxMergeCtx* c, int count_only) {
    IdxMergeJob jobs[IDX_PARALLEL_MAX_THREADS];
    unsigned nparts = c->nparts;
    int ok = 1;
    for (unsigned i = 0; i < nparts; i++) {
        jobs[i].ctx = c;
        jobs[i].p = i;
        jobs[i].ok = 1;
        jobs[i].count_only = count_only;
    }
#if defined(IDX_PTHREADS)
    {
        pthread_t tids[IDX_PARALLEL_MAX_THREADS];
        int spawned[IDX_PARALLEL_MAX_THREADS];
        memset(spawned, 0, sizeof(spawned));
        for (unsigned i = 1; i < nparts; i++) {
            if (pthread_create(&tids[i], NULL, idx_merge_main, &jobs[i]) == 0)
                spawned[i] = 1;
        }
        idx_merge_run(&jobs[0]);
        for (unsigned i = 1; i < nparts; i++) {
            if (spawned[i]) pthread_join(tids[i], NULL);
            else idx_merge_run(&jobs[i]);
        }
    }
#elif defined(IDX_WIN_THREADS)
    {
        HANDLE hs[IDX_PARALLEL_MAX_THREADS];
        for (unsigned i = 1; i < nparts; i++)
            hs[i] = CreateThread(NULL, 0, idx_merge_main, &jobs[i], 0, NULL);
        idx_merge_run(&jobs[0]);
        for (unsigned i = 1; i < nparts; i++) {
            if (hs[i]) {
                WaitForSingleObject(hs[i], INFINITE);
                CloseHandle(hs[i]);
            } else {
                idx_merge_run(&jobs[i]);
            }
        }
    }
#else
    for (unsigned i = 0; i < nparts; i++) idx_merge_run(&jobs[i]);
#endif
    for (unsigned i = 0; i < nparts; i++)
        if (!jobs[i].ok) ok = 0;
    return ok;
}

LEPTRIS_API LeptrisStatus leptris_index_parse_parallel(const char* xml,
                                                       size_t len,
                                                       unsigned flags,
                                                       unsigned n_threads,
                                                       LeptrisIndex** out) {
    if (out) *out = NULL;
    if (!xml || !out) return LEPTRIS_ERROR_NULL_ARG;
    if (flags & ~(LEPTRIS_PARSE_SKIP_DUP_DETECTION |
                  LEPTRIS_PARSE_SKIP_SOURCE_POSITIONS |
                  LEPTRIS_INDEX_BORROW_INPUT))
        return LEPTRIS_ERROR_INVALID_ARG;
    if (len > IDX_NARROW_MAX_LEN) {
        if (sizeof(size_t) < sizeof(uint64_t)) return LEPTRIS_ERROR_NOT_SUPPORTED;
        return idx_parse_segmented(xml, len, flags, n_threads, out);
    }
    if (n_threads <= 1 || len < IDX_PARALLEL_MIN_LEN)
        return leptris_index_parse(xml, len, flags, out);
    if (n_threads > IDX_PARALLEL_MAX_THREADS)
        n_threads = IDX_PARALLEL_MAX_THREADS;

    /* Split at up to n_threads-1 even-ish byte targets, snapping each
     * target forward to the next genuine markup-token boundary. Any
     * boundary works: the fragment scanners resolve the open-element
     * context across the chunk boundary in the merge (no pre-scan). */
    size_t bounds[IDX_PARALLEL_MAX_THREADS];
    size_t nb = 0, prev = 0;
    for (unsigned j = 1; j < n_threads; j++) {
        size_t target =
            (size_t)(((double)len * (double)j) / (double)n_threads);
        size_t b = 0;
        if (target <= prev + 16) continue;
        if (!idx_find_boundary(xml, len, target, prev, &b)) continue;
        bounds[nb++] = b;
        prev = b;
    }
    if (nb == 0) return leptris_index_parse(xml, len, flags, out);
    unsigned nparts = (unsigned)nb + 1u;

    LeptrisIndex* dst = (LeptrisIndex*)calloc(1, sizeof(*dst));
    if (!dst) return LEPTRIS_ERROR_MEMORY;
    dst->root = LEPTRIS_INDEX_NONE;
    if (flags & LEPTRIS_INDEX_BORROW_INPUT) {
        dst->buf = (char*)xml;
        dst->buf_owned = 0;
    } else {
        dst->buf = (char*)malloc(len + 1);
        if (!dst->buf) {
            free(dst);
            return LEPTRIS_ERROR_MEMORY;
        }
        dst->buf_owned = 1;
    }
    dst->buf_len = len;

    IdxPartJob jobs[IDX_PARALLEL_MAX_THREADS];
    LeptrisIndex* parts[IDX_PARALLEL_MAX_THREADS];
    IdxPartMeta meta[IDX_PARALLEL_MAX_THREADS];
    memset(jobs, 0, sizeof(jobs));
    memset(parts, 0, sizeof(parts));
    memset(meta, 0, sizeof(meta));
    int oom = 0;
    for (unsigned i = 0; i < nparts; i++) {
        LeptrisIndex* part = (LeptrisIndex*)calloc(1, sizeof(*part));
        if (!part) {
            oom = 1;
            break;
        }
        /* Workers scan the caller's bytes (same offsets as the copy
         * dst->buf receives) and copy their slice while scanning. */
        part->buf = (char*)xml;
        part->buf_len = len;
        part->buf_owned = 0;
        part->root = LEPTRIS_INDEX_NONE;
        part->big_alloc = len >= IDX_BIG_ALLOC_INPUT_MIN;
        parts[i] = part;
        jobs[i].start = (i == 0) ? 0 : bounds[i - 1];
        jobs[i].end = (i == nparts - 1) ? len : bounds[i];
        jobs[i].src = dst->buf_owned ? xml : NULL;
        jobs[i].dst = dst->buf_owned ? dst->buf : NULL;
        jobs[i].total_len = len;
        jobs[i].part = part;
        jobs[i].st = LEPTRIS_OK;
    }
    if (oom) {
        idx_free_parts(parts, nparts);
        leptris_index_free(dst);
        return LEPTRIS_ERROR_MEMORY;
    }

#if defined(IDX_PTHREADS)
    pthread_t tids[IDX_PARALLEL_MAX_THREADS];
    int spawned[IDX_PARALLEL_MAX_THREADS];
    memset(spawned, 0, sizeof(spawned));
    for (unsigned i = 1; i < nparts; i++) {
        if (pthread_create(&tids[i], NULL, idx_part_main, &jobs[i]) == 0)
            spawned[i] = 1;
    }
    idx_run_job(&jobs[0]);
    for (unsigned i = 1; i < nparts; i++) {
        if (spawned[i]) pthread_join(tids[i], NULL);
        else idx_run_job(&jobs[i]);
    }
#elif defined(IDX_WIN_THREADS)
    HANDLE hs[IDX_PARALLEL_MAX_THREADS];
    for (unsigned i = 1; i < nparts; i++)
        hs[i] = CreateThread(NULL, 0, idx_part_main, &jobs[i], 0, NULL);
    idx_run_job(&jobs[0]);
    for (unsigned i = 1; i < nparts; i++) {
        if (hs[i]) {
            WaitForSingleObject(hs[i], INFINITE);
            CloseHandle(hs[i]);
        } else {
            idx_run_job(&jobs[i]);
        }
    }
#else
    for (unsigned i = 0; i < nparts; i++) idx_run_job(&jobs[i]);
#endif

    int scan_ok = 1;
    for (unsigned i = 0; i < nparts; i++)
        if (jobs[i].st != LEPTRIS_OK) scan_ok = 0;

    IdxMergeCtx ctx;
    ctx.dst = dst;
    ctx.parts = parts;
    ctx.meta = meta;
    ctx.nparts = nparts;
    ctx.wide = 0;

    int merged = 0;
    IdxPopFix* fix = NULL;
    size_t nfix = 0, ntags = 0, nattrs = 0, nmiscs = 0;
    if (scan_ok &&
        idx_merge_meta(&ctx, &fix, &nfix, &ntags, &nattrs, &nmiscs) &&
        idx_run_merge_phase(&ctx, 1)) {
        size_t ntexts = 0;
        for (unsigned i = 0; i < nparts; i++) {
            meta[i].text_dst = ntexts;
            ntexts += meta[i].kept_texts;
        }
        int alloc_ok = 1;
        dst->tags =
            (LeptrisIndexTag*)malloc(ntags * sizeof(LeptrisIndexTag));
        if (!dst->tags) alloc_ok = 0;
        if (alloc_ok && nattrs) {
            dst->attrs =
                (LeptrisIndexAttr*)malloc(nattrs * sizeof(LeptrisIndexAttr));
            if (!dst->attrs) alloc_ok = 0;
        }
        if (alloc_ok && ntexts) {
            dst->texts =
                (LeptrisIndexText*)malloc(ntexts * sizeof(LeptrisIndexText));
            if (!dst->texts) alloc_ok = 0;
        }
        if (alloc_ok && nmiscs) {
            dst->miscs =
                (LeptrisIndexMisc*)malloc(nmiscs * sizeof(LeptrisIndexMisc));
            if (!dst->miscs) alloc_ok = 0;
        }
        if (alloc_ok) {
            dst->ctags = ntags;
            dst->cattrs = nattrs;
            dst->ctexts = ntexts;
            dst->cmiscs = nmiscs;
            if (idx_run_merge_phase(&ctx, 0)) {
                for (size_t k = 0; k < nfix; k++)
                    dst->tags[fix[k].gtag].end_off = fix[k].end_off;
                if (ntags > 0 &&
                    dst->tags[0].parent == LEPTRIS_INDEX_NONE) {
                    dst->ntags = ntags;
                    dst->nattrs = nattrs;
                    dst->ntexts = ntexts;
                    dst->nmiscs = nmiscs;
                    dst->root = 0;
                    merged = 1;
                }
            }
        }
    }
    free(fix);
    if (merged) {
        idx_free_meta(meta, nparts);
        idx_free_parts(parts, nparts);
        *out = dst;
        return LEPTRIS_OK;
    }
    /* Any mismatch (malformed input, an unlucky boundary, ...): the exact
     * single-thread scanner decides the result and reports the error. */
    idx_free_meta(meta, nparts);
    idx_free_parts(parts, nparts);
    leptris_index_free(dst);
    return leptris_index_parse(xml, len, flags, out);
}

/* ------------------------------------------------------------------ */
/* Segmented parse (> 4 GiB inputs)                                    */
/* ------------------------------------------------------------------ */

/* Worker pool for the segmented merge phases (up to 255 parts, at most
 * nworkers threads; narrow merge keeps its 1-part-per-thread runner). */
typedef struct IdxMergeWorker {
    IdxMergeJob* jobs;
    unsigned nparts;
    unsigned worker;
    unsigned nworkers;
} IdxMergeWorker;

static void idx_merge_worker_run(IdxMergeWorker* w) {
    for (unsigned i = w->worker; i < w->nparts; i += w->nworkers)
        idx_merge_run(&w->jobs[i]);
}

#if defined(IDX_PTHREADS)
static void* idx_merge_worker_main(void* arg) {
    idx_merge_worker_run((IdxMergeWorker*)arg);
    return NULL;
}
#elif defined(IDX_WIN_THREADS)
static DWORD WINAPI idx_merge_worker_main(LPVOID arg) {
    idx_merge_worker_run((IdxMergeWorker*)arg);
    return 0;
}
#endif

static int idx_run_merge_phase_wide(IdxMergeCtx* c, int count_only,
                                    unsigned nworkers) {
    IdxMergeJob jobs[IDX_MAX_SEGMENTS];
    IdxMergeWorker ws[IDX_PARALLEL_MAX_THREADS];
    unsigned nparts = c->nparts;
    int ok = 1;
    if (nworkers < 1) nworkers = 1;
    if (nworkers > nparts) nworkers = nparts;
    if (nworkers > IDX_PARALLEL_MAX_THREADS) nworkers = IDX_PARALLEL_MAX_THREADS;
    for (unsigned i = 0; i < nparts; i++) {
        jobs[i].ctx = c;
        jobs[i].p = i;
        jobs[i].ok = 1;
        jobs[i].count_only = count_only;
    }
    for (unsigned w = 0; w < nworkers; w++) {
        ws[w].jobs = jobs;
        ws[w].nparts = nparts;
        ws[w].worker = w;
        ws[w].nworkers = nworkers;
    }
#if defined(IDX_PTHREADS)
    if (nworkers > 1) {
        pthread_t tids[IDX_PARALLEL_MAX_THREADS];
        int spawned[IDX_PARALLEL_MAX_THREADS];
        memset(spawned, 0, sizeof(spawned));
        for (unsigned w = 1; w < nworkers; w++) {
            if (pthread_create(&tids[w], NULL, idx_merge_worker_main,
                               &ws[w]) == 0)
                spawned[w] = 1;
        }
        idx_merge_worker_run(&ws[0]);
        for (unsigned w = 1; w < nworkers; w++) {
            if (spawned[w]) pthread_join(tids[w], NULL);
            else idx_merge_worker_run(&ws[w]);
        }
    } else {
        idx_merge_worker_run(&ws[0]);
    }
#elif defined(IDX_WIN_THREADS)
    if (nworkers > 1) {
        HANDLE hs[IDX_PARALLEL_MAX_THREADS];
        for (unsigned w = 1; w < nworkers; w++)
            hs[w] = CreateThread(NULL, 0, idx_merge_worker_main, &ws[w], 0,
                                 NULL);
        idx_merge_worker_run(&ws[0]);
        for (unsigned w = 1; w < nworkers; w++) {
            if (hs[w]) {
                WaitForSingleObject(hs[w], INFINITE);
                CloseHandle(hs[w]);
            } else {
                idx_merge_worker_run(&ws[w]);
            }
        }
    } else {
        idx_merge_worker_run(&ws[0]);
    }
#else
    for (unsigned w = 0; w < nworkers; w++) idx_merge_worker_run(&ws[w]);
#endif
    for (unsigned i = 0; i < nparts; i++)
        if (!jobs[i].ok) ok = 0;
    return ok;
}

/* Canonical segment target length: 256 MiB, scaled up only when the
 * input would need more than IDX_MAX_SEGMENTS segments. Returns 0 when
 * the input exceeds the segmented maximum (255 * IDX_SEG_MAX_LEN). */
static size_t idx_seg_target_len(size_t len) {
    uint64_t minspan = (uint64_t)IDX_SEG_MIN_LEN * IDX_MAX_SEGMENTS;
    uint64_t t;
    if ((uint64_t)len <= minspan) return IDX_SEG_MIN_LEN;
    t = ((uint64_t)len + IDX_MAX_SEGMENTS - 1) / IDX_MAX_SEGMENTS;
    if (t > IDX_SEG_MAX_LEN) return 0;
    return (size_t)t;
}

/* Token-boundary search for a segment cut: like idx_find_boundary, but
 * a token ending exactly at len is a valid end of the final segment. */
static int idx_find_seg_boundary(const char* buf, size_t len, size_t target,
                                 size_t from, size_t* out) {
    if (target >= len) return 0;
    {
        size_t i = target;
        while (i > 0 && buf[i] != '<') i--;
        if (buf[i] == '<') {
            size_t e = idx_token_end(buf, len, i);
            if (e > target && e <= len && e > from + 16) {
                *out = e;
                return 1;
            }
        }
    }
    {
        size_t q = target;
        for (;;) {
            const char* lt = (const char*)memchr(buf + q, '<', len - q);
            size_t sp, e;
            if (!lt) return 0;
            sp = (size_t)(lt - buf);
            e = idx_token_end(buf, len, sp);
            if (e && e > target && e <= len && e > from + 16) {
                *out = e;
                return 1;
            }
            q = sp + 1;
        }
    }
}

/* Safe token-boundary walk: from a known boundary, step token by token
 * (quote-aware tags, comments, CDATA, PI, DOCTYPE; text skipped via
 * memchr '<') until the next boundary at/after p + seg_target. Unlike
 * the fast backward heuristic this can never land inside comment/CDATA
 * look-alike markup; it is only used as the retry after a segment scan
 * parse failure (a look-alike boundary on valid input, or malformed
 * input, where the extra pass does not matter). */
static LeptrisStatus idx_plan_segments_safe(const char* xml, size_t len,
                                            uint64_t* base,
                                            size_t* out_nsegs) {
    size_t seg_target;
    size_t n = 0;
    size_t p = 0;
    if ((uint64_t)len > (uint64_t)IDX_MAX_SEGMENTS * IDX_SEG_MAX_LEN)
        return LEPTRIS_ERROR_NOT_SUPPORTED;
    seg_target = idx_seg_target_len(len);
    if (!seg_target) return LEPTRIS_ERROR_NOT_SUPPORTED;
    base[0] = 0;
    while (p < len) {
        size_t q = p;
        if (len - p <= seg_target) {
            q = len;
        } else {
            int found = 0;
            while (q < len) {
                if (xml[q] == '<') {
                    size_t e = idx_token_end(xml, len, q);
                    if (!e) return LEPTRIS_ERROR_PARSE;
                    q = e;
                } else {
                    const char* lt =
                        (const char*)memchr(xml + q, '<', len - q);
                    if (!lt) return LEPTRIS_ERROR_PARSE;
                    q = (size_t)(lt - xml);
                }
                if (q - p >= seg_target || q >= len) {
                    found = 1;
                    break;
                }
            }
            if (!found) return LEPTRIS_ERROR_PARSE;
        }
        if (q <= p) return LEPTRIS_ERROR_PARSE;
        if (q - p > IDX_SEG_MAX_LEN) return LEPTRIS_ERROR_NOT_SUPPORTED;
        if (n >= IDX_MAX_SEGMENTS) return LEPTRIS_ERROR_NOT_SUPPORTED;
        n++;
        base[n] = q;
        p = q;
    }
    if (n == 0) return LEPTRIS_ERROR_PARSE;
    *out_nsegs = n;
    return LEPTRIS_OK;
}

/* Compute canonical segment bases (base[0] = 0, base[nsegs] = len).
 * safe == 0 uses the fast backward-heuristic boundary search; safe != 0
 * uses the verified token walk. */
static LeptrisStatus idx_plan_segments(const char* xml, size_t len, int safe,
                                       uint64_t* base, size_t* out_nsegs) {
    size_t n = 0;
    uint64_t cur = 0;
    size_t seg_target;
    if (safe) return idx_plan_segments_safe(xml, len, base, out_nsegs);
    if ((uint64_t)len > (uint64_t)IDX_MAX_SEGMENTS * IDX_SEG_MAX_LEN)
        return LEPTRIS_ERROR_NOT_SUPPORTED;
    seg_target = idx_seg_target_len(len);
    if (!seg_target) return LEPTRIS_ERROR_NOT_SUPPORTED;
    base[0] = 0;
    while (cur < len) {
        uint64_t nxt;
        if ((uint64_t)len - cur <= seg_target) {
            nxt = len;
        } else {
            size_t b = 0;
            size_t target = (size_t)(cur + seg_target);
            if (!idx_find_seg_boundary(xml, len, target, (size_t)cur, &b))
                return LEPTRIS_ERROR_PARSE;
            nxt = b;
        }
        if (nxt <= cur) return LEPTRIS_ERROR_PARSE;
        if (nxt - cur > IDX_SEG_MAX_LEN) return LEPTRIS_ERROR_NOT_SUPPORTED;
        if (n >= IDX_MAX_SEGMENTS) return LEPTRIS_ERROR_NOT_SUPPORTED;
        n++;
        base[n] = nxt;
        cur = nxt;
    }
    if (n == 0) return LEPTRIS_ERROR_PARSE;
    *out_nsegs = n;
    return LEPTRIS_OK;
}

static void idx_run_job_wide(IdxPartJob* j) {
    if (j->src && j->end > j->start)
        memcpy(j->dst + j->start, j->src + j->start, j->end - j->start);
    if (j->seg == 0)
        j->st = idx_scan_range(j->part, j->start, j->end, IDX_PART_FRAG);
    else
        j->st = idx_scan_range(j->part, j->start, j->end, IDX_PART_MID);
}

typedef struct IdxWideWorker {
    IdxPartJob* jobs;
    unsigned nparts;
    unsigned worker;
    unsigned nworkers;
} IdxWideWorker;

static void idx_wide_worker_run(IdxWideWorker* w) {
    for (unsigned i = w->worker; i < w->nparts; i += w->nworkers)
        idx_run_job_wide(&w->jobs[i]);
}

#if defined(IDX_PTHREADS)
static void* idx_wide_worker_main(void* arg) {
    idx_wide_worker_run((IdxWideWorker*)arg);
    return NULL;
}
#elif defined(IDX_WIN_THREADS)
static DWORD WINAPI idx_wide_worker_main(LPVOID arg) {
    idx_wide_worker_run((IdxWideWorker*)arg);
    return 0;
}
#endif

/* Single-thread segmented parse: scan each canonical segment straight
 * into the destination tables (append mode) instead of building part
 * tables and copying them. Same scanner, same segment-relative offsets,
 * same merge rules as the parallel merge applied incrementally per
 * segment, so the resulting tables and side tables are byte-identical
 * to the parallel (parts + merge) path for every thread count — without
 * the transient second table set or the copy. */
static LeptrisStatus idx_parse_segmented_append(const char* xml, size_t len,
                                                unsigned flags,
                                                LeptrisIndex** out) {
    uint64_t plan[IDX_MAX_SEGMENTS + 1];
    size_t nsegs = 0;
    int use_safe = 0;
    LeptrisStatus st = idx_plan_segments(xml, len, 0, plan, &nsegs);
    if (st == LEPTRIS_ERROR_PARSE) {
        use_safe = 1;
        st = idx_plan_segments(xml, len, 1, plan, &nsegs);
    }
    if (st != LEPTRIS_OK) return st;

    for (;;) {
        LeptrisIndex* dst = (LeptrisIndex*)calloc(1, sizeof(*dst));
        if (!dst) return LEPTRIS_ERROR_MEMORY;
        dst->root = LEPTRIS_INDEX_NONE;
        dst->nsegs = nsegs;
        dst->buf_len = len;
        dst->seg_base = (uint64_t*)malloc(nsegs * sizeof(uint64_t));
        dst->seg_tag_base = (size_t*)malloc((nsegs + 1) * sizeof(size_t));
        if (!dst->seg_base || !dst->seg_tag_base) {
            leptris_index_free(dst);
            return LEPTRIS_ERROR_MEMORY;
        }
        for (size_t i = 0; i < nsegs; i++) dst->seg_base[i] = plan[i];
        if (flags & LEPTRIS_INDEX_BORROW_INPUT) {
            dst->buf = (char*)xml;
            dst->buf_owned = 0;
        } else {
            dst->buf = (char*)malloc(len + 1);
            if (!dst->buf) {
                leptris_index_free(dst);
                return LEPTRIS_ERROR_MEMORY;
            }
            memcpy(dst->buf, xml, len);
            dst->buf[len] = '\0';
            dst->buf_owned = 1;
        }

        IdxGEntryW* gstack = NULL;
        size_t nst = 0, cst = 0;
        uint32_t* snap = NULL;
        size_t cap_snap = 0;
        size_t cap_tag_seg = 0, cap_text_seg = 0, cap_misc_seg = 0;
        LeptrisStatus fst = LEPTRIS_OK;
        int scan_parse_fail = 0;

        for (size_t p = 0; p < nsegs && fst == LEPTRIS_OK; p++) {
            size_t bt = dst->ntags, bx = dst->ntexts, bm = dst->nmiscs;
            size_t sb = (size_t)plan[p];
            size_t sl = (size_t)(plan[p + 1] - plan[p]);
            const char* seg_buf = dst->buf + sb;
            size_t H = nst;

            dst->seg_tag_base[p] = bt;
            dst->scan_off = sb;
            dst->scan_total = len;

            /* Inherited-reference snapshot (global tags, bottom to top). */
            if (H) {
                if (H > cap_snap) {
                    uint32_t* ns =
                        (uint32_t*)realloc(snap, H * sizeof(uint32_t));
                    if (!ns) { fst = LEPTRIS_ERROR_MEMORY; break; }
                    snap = ns;
                    cap_snap = H;
                }
                for (size_t i = 0; i < H; i++) snap[i] = gstack[i].gtag;
            }

            /* Save the global name state; give the scanner a fresh local
             * name table over the segment buffer (local name ids/offsets,
             * exactly like a fragment part). */
            LeptrisIndexName* gnames = dst->names;
            size_t gnnames = dst->nnames, gcnames = dst->cnames;
            uint32_t* gslots = dst->name_slots;
            size_t gcap = dst->name_cap;
            uint32_t gring_off[32], gring_len[32], gring_id[32];
            memcpy(gring_off, dst->ring_off, sizeof(gring_off));
            memcpy(gring_len, dst->ring_len, sizeof(gring_len));
            memcpy(gring_id, dst->ring_id, sizeof(gring_id));
            char* gbuf = dst->buf;
            size_t gbuf_len = dst->buf_len;
            size_t gnsegs = dst->nsegs;

            dst->names = NULL;
            dst->nnames = 0;
            dst->cnames = 0;
            dst->name_slots = NULL;
            dst->name_cap = 0;
            memset(dst->ring_id, 0, sizeof(dst->ring_id));
            dst->buf = (char*)seg_buf;
            dst->buf_len = sl;
            dst->nsegs = 0;
            dst->npops = 0;
            dst->nopens = 0;

            LeptrisStatus sst = (p == 0)
                ? idx_scan_range(dst, 0, sl, IDX_PART_APPEND_DOC)
                : idx_scan_range(dst, 0, sl, IDX_PART_APPEND_MID);

            LeptrisIndexName* lnames = dst->names;
            size_t lnnames = dst->nnames;
            uint32_t* lslots = dst->name_slots;

            dst->names = gnames;
            dst->nnames = gnnames;
            dst->cnames = gcnames;
            dst->name_slots = gslots;
            dst->name_cap = gcap;
            memcpy(dst->ring_off, gring_off, sizeof(gring_off));
            memcpy(dst->ring_len, gring_len, sizeof(gring_len));
            memcpy(dst->ring_id, gring_id, sizeof(gring_id));
            dst->buf = gbuf;
            dst->buf_len = gbuf_len;
            dst->nsegs = gnsegs;

            if (sst != LEPTRIS_OK) {
                free(lnames);
                free(lslots);
                fst = sst;
                if (sst == LEPTRIS_ERROR_PARSE) scan_parse_fail = 1;
                break;
            }

            size_t nt = dst->ntags, nx = dst->ntexts, nm = dst->nmiscs;

            /* Side-table capacities for the appended records. */
            if (dst->ctags > cap_tag_seg) {
                uint8_t* ns =
                    (uint8_t*)realloc(dst->tag_end_seg, dst->ctags);
                if (!ns) {
                    free(lnames);
                    free(lslots);
                    fst = LEPTRIS_ERROR_MEMORY;
                    break;
                }
                dst->tag_end_seg = ns;
                cap_tag_seg = dst->ctags;
            }
            if (dst->ctexts > cap_text_seg) {
                uint8_t* ns = (uint8_t*)realloc(dst->text_seg, dst->ctexts);
                if (!ns) {
                    free(lnames);
                    free(lslots);
                    fst = LEPTRIS_ERROR_MEMORY;
                    break;
                }
                dst->text_seg = ns;
                cap_text_seg = dst->ctexts;
            }
            if (dst->cmiscs > cap_misc_seg) {
                uint8_t* ns = (uint8_t*)realloc(dst->misc_seg, dst->cmiscs);
                if (!ns) {
                    free(lnames);
                    free(lslots);
                    fst = LEPTRIS_ERROR_MEMORY;
                    break;
                }
                dst->misc_seg = ns;
                cap_misc_seg = dst->cmiscs;
            }
            for (size_t t = bt; t < nt; t++)
                dst->tag_end_seg[t] = (uint8_t)p;

            /* Remap segment-local name ids to global ids (document order). */
            if (lnnames) {
                uint32_t* nmap =
                    (uint32_t*)malloc(lnnames * sizeof(uint32_t));
                if (!nmap) {
                    fst = LEPTRIS_ERROR_MEMORY;
                } else {
                    for (size_t i = 0; i < lnnames && fst == LEPTRIS_OK; i++) {
                        uint32_t gid = 0;
                        if (!idx_wide_intern(dst, seg_buf + lnames[i].off,
                                             (uint8_t)p, lnames[i].off,
                                             lnames[i].len, &gid)) {
                            fst = LEPTRIS_ERROR_MEMORY;
                            break;
                        }
                        nmap[i] = gid;
                    }
                    if (fst == LEPTRIS_OK) {
                        for (size_t t = bt; t < nt; t++) {
                            uint32_t lid = dst->tags[t].name_id;
                            if (lid >= lnnames) {
                                fst = LEPTRIS_ERROR_PARSE;
                                break;
                            }
                            dst->tags[t].name_id = nmap[lid];
                        }
                    }
                    free(nmap);
                }
            } else if (nt > bt) {
                fst = LEPTRIS_ERROR_PARSE;
            }
            free(lnames);
            free(lslots);
            if (fst != LEPTRIS_OK) break;

            /* Resolve the new tags' parents against the segment-start
             * snapshot; local parents are already global tag indices. */
            for (size_t t = bt; t < nt; t++) {
                uint32_t ref = dst->tags[t].parent;
                if (ref & IDX_INHERITED_FLAG) {
                    if (ref == LEPTRIS_INDEX_NONE) {
                        fst = LEPTRIS_ERROR_PARSE;
                        break;
                    }
                    uint32_t c = ref & ~IDX_INHERITED_FLAG;
                    if (c > H) {
                        fst = LEPTRIS_ERROR_PARSE;
                        break;
                    }
                    if (c == H) {
                        if (t != 0) {
                            fst = LEPTRIS_ERROR_PARSE;
                            break;
                        }
                        dst->tags[t].parent = LEPTRIS_INDEX_NONE;
                    } else {
                        dst->tags[t].parent = snap[H - c - 1];
                    }
                } else if (ref < bt || ref >= t) {
                    fst = LEPTRIS_ERROR_PARSE;
                    break;
                }
            }
            if (fst != LEPTRIS_OK) break;

            /* Inherited close tags: match against the global open stack. */
            for (size_t k = 0; k < dst->npops; k++) {
                const IdxPop* pop = &dst->pops[k];
                IdxGEntryW e;
                if (nst == 0) {
                    fst = LEPTRIS_ERROR_PARSE;
                    break;
                }
                e = gstack[--nst];
                if (e.name_len != pop->name_len ||
                    !idx_memeq(e.name, seg_buf + pop->name_off,
                               pop->name_len) ||
                    e.gtag >= nt) {
                    fst = LEPTRIS_ERROR_PARSE;
                    break;
                }
                dst->tags[e.gtag].end_off = pop->end_off;
                dst->tag_end_seg[e.gtag] = (uint8_t)p;
            }
            if (fst != LEPTRIS_OK) break;

            /* Text owners; drop document-level whitespace character data. */
            {
                size_t oi = bx;
                for (size_t i = bx; i < nx; i++) {
                    LeptrisIndexText* t = &dst->texts[i];
                    uint32_t ref = t->owner, o;
                    if (ref & IDX_INHERITED_FLAG) {
                        if (ref == LEPTRIS_INDEX_NONE) {
                            fst = LEPTRIS_ERROR_PARSE;
                            break;
                        }
                        uint32_t c = ref & ~IDX_INHERITED_FLAG;
                        if (c > H) {
                            fst = LEPTRIS_ERROR_PARSE;
                            break;
                        }
                        if (c == H) {
                            if (!idx_text_doc_level_ok(seg_buf, t)) {
                                fst = LEPTRIS_ERROR_PARSE;
                                break;
                            }
                            continue;   /* doc-level: dropped */
                        }
                        o = snap[H - c - 1];
                    } else {
                        if (ref < bt || ref >= nt) {
                            fst = LEPTRIS_ERROR_PARSE;
                            break;
                        }
                        o = ref;
                    }
                    t->owner = o;
                    if (oi != i) dst->texts[oi] = *t;
                    dst->text_seg[oi] = (uint8_t)p;
                    oi++;
                }
                if (fst != LEPTRIS_OK) break;
                dst->ntexts = oi;
            }

            /* Misc owners (XML declaration, comments, PIs, DOCTYPE). */
            for (size_t i = bm; i < nm; i++) {
                LeptrisIndexMisc* m = &dst->miscs[i];
                uint32_t ref = m->owner, o;
                if (ref & IDX_INHERITED_FLAG) {
                    if (ref == LEPTRIS_INDEX_NONE) {
                        fst = LEPTRIS_ERROR_PARSE;
                        break;
                    }
                    uint32_t c = ref & ~IDX_INHERITED_FLAG;
                    if (c > H) {
                        fst = LEPTRIS_ERROR_PARSE;
                        break;
                    }
                    o = (c == H) ? LEPTRIS_INDEX_NONE : snap[H - c - 1];
                } else {
                    if (ref < bt || ref >= nt) {
                        fst = LEPTRIS_ERROR_PARSE;
                        break;
                    }
                    o = ref;
                }
                if (m->kind == LEPTRIS_INDEX_MISC_DOCTYPE &&
                    o != LEPTRIS_INDEX_NONE) {
                    fst = LEPTRIS_ERROR_PARSE;
                    break;
                }
                m->owner = o;
                dst->misc_seg[i] = (uint8_t)p;
            }
            if (fst != LEPTRIS_OK) break;

            /* Push elements left open at the segment end. */
            for (size_t k = 0; k < dst->nopens; k++) {
                uint32_t t = dst->opens[k];
                uint32_t nid;
                if (t < bt || t >= nt) {
                    fst = LEPTRIS_ERROR_PARSE;
                    break;
                }
                nid = dst->tags[t].name_id;
                if (nid >= dst->nnames) {
                    fst = LEPTRIS_ERROR_PARSE;
                    break;
                }
                if (nst == cst) {
                    size_t ncap = cst ? cst * 2 : 16;
                    IdxGEntryW* ns =
                        (IdxGEntryW*)realloc(gstack,
                                             ncap * sizeof(IdxGEntryW));
                    if (!ns) {
                        fst = LEPTRIS_ERROR_MEMORY;
                        break;
                    }
                    gstack = ns;
                    cst = ncap;
                }
                gstack[nst].gtag = t;
                gstack[nst].name = idx_name_ptr(dst, nid);
                gstack[nst].name_len = dst->names[nid].len;
                nst++;
            }
            if (fst != LEPTRIS_OK) break;
            dst->npops = 0;
            dst->nopens = 0;
        }

        free(snap);
        free(gstack);
        if (fst == LEPTRIS_OK) {
            dst->seg_tag_base[nsegs] = dst->ntags;
            if (nst != 0 || dst->ntags == 0 ||
                dst->tags[0].parent != LEPTRIS_INDEX_NONE)
                fst = LEPTRIS_ERROR_PARSE;
            if (fst == LEPTRIS_OK) {
                dst->root = 0;
                *out = dst;
                return LEPTRIS_OK;
            }
        }
        if (scan_parse_fail && !use_safe) {
            /* Unlucky fast boundary (comment/CDATA look-alike): retry
             * once with the verified token walk. */
            leptris_index_free(dst);
            use_safe = 1;
            st = idx_plan_segments(xml, len, 1, plan, &nsegs);
            if (st != LEPTRIS_OK) return st;
            continue;
        }
        leptris_index_free(dst);
        return fst;
    }
}

/* Segmented parse entry: canonical segments are fixed by the input, one
 * part per segment; up to n_threads workers scan the segments in
 * parallel, then the standard merge phases copy the tables into the
 * destination. Single-thread (n_threads <= 1) runs the same parts and
 * merge sequentially, so the tables and side tables are byte-identical
 * for every thread count. */
static LeptrisStatus idx_parse_segmented(const char* xml, size_t len,
                                         unsigned flags, unsigned n_threads,
                                         LeptrisIndex** out) {
    if (n_threads <= 1)
        return idx_parse_segmented_append(xml, len, flags, out);
    uint64_t plan[IDX_MAX_SEGMENTS + 1];
    size_t nsegs = 0;
    int use_safe = 0;
    LeptrisStatus st = idx_plan_segments(xml, len, 0, plan, &nsegs);
    if (st == LEPTRIS_ERROR_PARSE) {
        use_safe = 1;
        st = idx_plan_segments(xml, len, 1, plan, &nsegs);
    }
    if (st != LEPTRIS_OK) return st;
    if (n_threads > IDX_PARALLEL_MAX_THREADS)
        n_threads = IDX_PARALLEL_MAX_THREADS;

    LeptrisIndex* dst = (LeptrisIndex*)calloc(1, sizeof(*dst));
    if (!dst) return LEPTRIS_ERROR_MEMORY;
    dst->root = LEPTRIS_INDEX_NONE;
    dst->buf_len = len;
    if (flags & LEPTRIS_INDEX_BORROW_INPUT) {
        dst->buf = (char*)xml;
        dst->buf_owned = 0;
    } else {
        dst->buf = (char*)malloc(len + 1);
        if (!dst->buf) {
            leptris_index_free(dst);
            return LEPTRIS_ERROR_MEMORY;
        }
        dst->buf_owned = 1;
    }

    IdxPartJob jobs[IDX_MAX_SEGMENTS];
    LeptrisIndex* parts[IDX_MAX_SEGMENTS];
    IdxPartMeta meta[IDX_MAX_SEGMENTS];
    unsigned nworkers = 1;
    for (;;) {
        free(dst->seg_base);
        free(dst->seg_tag_base);
        dst->seg_base = (uint64_t*)malloc(nsegs * sizeof(uint64_t));
        dst->seg_tag_base = (size_t*)malloc((nsegs + 1) * sizeof(size_t));
        if (!dst->seg_base || !dst->seg_tag_base) {
            leptris_index_free(dst);
            return LEPTRIS_ERROR_MEMORY;
        }
        dst->nsegs = nsegs;
        for (size_t i = 0; i < nsegs; i++) dst->seg_base[i] = plan[i];
        memset(jobs, 0, sizeof(jobs));
        memset(parts, 0, sizeof(parts));
        memset(meta, 0, sizeof(meta));
        int oom = 0;
        for (size_t i = 0; i < nsegs; i++) {
            LeptrisIndex* part = (LeptrisIndex*)calloc(1, sizeof(*part));
            if (!part) {
                oom = 1;
                break;
            }
            size_t sb = (size_t)plan[i];
            size_t sl = (size_t)(plan[i + 1] - plan[i]);
            part->buf = (char*)(xml + sb);
            part->buf_len = sl;
            part->buf_owned = 0;
            part->root = LEPTRIS_INDEX_NONE;
            part->big_alloc = len >= IDX_BIG_ALLOC_INPUT_MIN;
            parts[i] = part;
            jobs[i].start = 0;
            jobs[i].end = sl;
            jobs[i].src = dst->buf_owned ? xml + sb : NULL;
            jobs[i].dst = dst->buf_owned ? dst->buf + sb : NULL;
            jobs[i].total_len = (size_t)-1;   /* NUL written after the scan */
            jobs[i].part = part;
            jobs[i].st = LEPTRIS_OK;
            jobs[i].seg = (unsigned)i;
        }
        if (oom) {
            idx_free_parts(parts, (unsigned)nsegs);
            leptris_index_free(dst);
            return LEPTRIS_ERROR_MEMORY;
        }

        nworkers = (unsigned)nsegs;
        if (n_threads <= 1) nworkers = 1;
        else if (nworkers > n_threads) nworkers = n_threads;
        {
            IdxWideWorker ws[IDX_PARALLEL_MAX_THREADS];
            for (unsigned w = 0; w < nworkers; w++) {
                ws[w].jobs = jobs;
                ws[w].nparts = (unsigned)nsegs;
                ws[w].worker = w;
                ws[w].nworkers = nworkers;
            }
#if defined(IDX_PTHREADS)
            if (nworkers > 1) {
                pthread_t tids[IDX_PARALLEL_MAX_THREADS];
                int spawned[IDX_PARALLEL_MAX_THREADS];
                memset(spawned, 0, sizeof(spawned));
                for (unsigned w = 1; w < nworkers; w++) {
                    if (pthread_create(&tids[w], NULL, idx_wide_worker_main,
                                       &ws[w]) == 0)
                        spawned[w] = 1;
                }
                idx_wide_worker_run(&ws[0]);
                for (unsigned w = 1; w < nworkers; w++) {
                    if (spawned[w]) pthread_join(tids[w], NULL);
                    else idx_wide_worker_run(&ws[w]);
                }
            } else {
                idx_wide_worker_run(&ws[0]);
            }
#elif defined(IDX_WIN_THREADS)
            if (nworkers > 1) {
                HANDLE hs[IDX_PARALLEL_MAX_THREADS];
                for (unsigned w = 1; w < nworkers; w++)
                    hs[w] = CreateThread(NULL, 0, idx_wide_worker_main, &ws[w],
                                         0, NULL);
                idx_wide_worker_run(&ws[0]);
                for (unsigned w = 1; w < nworkers; w++) {
                    if (hs[w]) {
                        WaitForSingleObject(hs[w], INFINITE);
                        CloseHandle(hs[w]);
                    } else {
                        idx_wide_worker_run(&ws[w]);
                    }
                }
            } else {
                idx_wide_worker_run(&ws[0]);
            }
#else
            for (unsigned w = 0; w < nworkers; w++)
                idx_wide_worker_run(&ws[w]);
#endif
        }
        if (dst->buf_owned) dst->buf[len] = '\0';

        int scan_mem = 0, scan_parse = 0;
        for (size_t i = 0; i < nsegs; i++) {
            if (jobs[i].st == LEPTRIS_ERROR_MEMORY) scan_mem = 1;
            else if (jobs[i].st != LEPTRIS_OK) scan_parse = 1;
        }
        if (scan_mem) {
            idx_free_parts(parts, (unsigned)nsegs);
            leptris_index_free(dst);
            return LEPTRIS_ERROR_MEMORY;
        }
        if (!scan_parse) break;
        idx_free_parts(parts, (unsigned)nsegs);
        if (use_safe) {
            leptris_index_free(dst);
            return LEPTRIS_ERROR_PARSE;
        }
        /* A segment scan failed: the fast boundary heuristic can land
         * inside comment/CDATA look-alike markup on valid input. Retry
         * once with the verified token walk; malformed input fails it
         * too and is reported as a parse error. */
        use_safe = 1;
        st = idx_plan_segments(xml, len, 1, plan, &nsegs);
        if (st != LEPTRIS_OK) {
            leptris_index_free(dst);
            return st;
        }
    }

    IdxMergeCtx ctx;
    ctx.dst = dst;
    ctx.parts = parts;
    ctx.meta = meta;
    ctx.nparts = (unsigned)nsegs;
    ctx.wide = 1;
    IdxPopFix* fix = NULL;
    size_t nfix = 0, ntags = 0, nattrs = 0, nmiscs = 0;
    st = idx_seg_merge_meta(&ctx, &fix, &nfix, &ntags, &nattrs, &nmiscs);
    if (st == LEPTRIS_OK && !idx_run_merge_phase_wide(&ctx, 1, nworkers))
        st = LEPTRIS_ERROR_PARSE;
    size_t ntexts = 0;
    if (st == LEPTRIS_OK) {
        for (size_t i = 0; i < nsegs; i++) {
            meta[i].text_dst = ntexts;
            ntexts += meta[i].kept_texts;
        }
        dst->tags = (LeptrisIndexTag*)malloc(ntags * sizeof(LeptrisIndexTag));
        dst->tag_end_seg = (uint8_t*)malloc(ntags);
        if (!dst->tags || !dst->tag_end_seg) st = LEPTRIS_ERROR_MEMORY;
        if (st == LEPTRIS_OK && nattrs) {
            dst->attrs =
                (LeptrisIndexAttr*)malloc(nattrs * sizeof(LeptrisIndexAttr));
            if (!dst->attrs) st = LEPTRIS_ERROR_MEMORY;
        }
        if (st == LEPTRIS_OK && ntexts) {
            dst->texts =
                (LeptrisIndexText*)malloc(ntexts * sizeof(LeptrisIndexText));
            dst->text_seg = (uint8_t*)malloc(ntexts);
            if (!dst->texts || !dst->text_seg) st = LEPTRIS_ERROR_MEMORY;
        }
        if (st == LEPTRIS_OK && nmiscs) {
            dst->miscs =
                (LeptrisIndexMisc*)malloc(nmiscs * sizeof(LeptrisIndexMisc));
            dst->misc_seg = (uint8_t*)malloc(nmiscs);
            if (!dst->miscs || !dst->misc_seg) st = LEPTRIS_ERROR_MEMORY;
        }
        if (st == LEPTRIS_OK) {
            dst->ctags = ntags;
            dst->cattrs = nattrs;
            dst->ctexts = ntexts;
            dst->cmiscs = nmiscs;
            if (!idx_run_merge_phase_wide(&ctx, 0, nworkers)) {
                st = LEPTRIS_ERROR_PARSE;
            } else {
                for (size_t k = 0; k < nfix; k++) {
                    if (fix[k].gtag >= ntags) {
                        st = LEPTRIS_ERROR_PARSE;
                        break;
                    }
                    dst->tags[fix[k].gtag].end_off = fix[k].end_off;
                    dst->tag_end_seg[fix[k].gtag] = fix[k].seg;
                }
            }
            if (st == LEPTRIS_OK &&
                (ntags == 0 ||
                 dst->tags[0].parent != LEPTRIS_INDEX_NONE))
                st = LEPTRIS_ERROR_PARSE;
            if (st == LEPTRIS_OK) {
                dst->ntags = ntags;
                dst->nattrs = nattrs;
                dst->ntexts = ntexts;
                dst->nmiscs = nmiscs;
                dst->root = 0;
            }
        }
    }
    free(fix);
    idx_free_meta(meta, (unsigned)nsegs);
    idx_free_parts(parts, (unsigned)nsegs);
    if (st != LEPTRIS_OK) {
        leptris_index_free(dst);
        return st;
    }
    *out = dst;
    return LEPTRIS_OK;
}

/* ------------------------------------------------------------------ */
/* Accessors                                                           */
/* ------------------------------------------------------------------ */

LEPTRIS_API size_t leptris_index_tag_count(const LeptrisIndex* idx) {
    return idx ? idx->ntags : 0;
}

LEPTRIS_API uint32_t leptris_index_root(const LeptrisIndex* idx) {
    return idx ? idx->root : LEPTRIS_INDEX_NONE;
}

LEPTRIS_API const LeptrisIndexTag* leptris_index_tags(const LeptrisIndex* idx) {
    return idx ? idx->tags : NULL;
}

LEPTRIS_API const LeptrisIndexAttr* leptris_index_attrs(const LeptrisIndex* idx,
                                                        size_t* out_count) {
    if (out_count) *out_count = idx ? idx->nattrs : 0;
    return idx ? idx->attrs : NULL;
}

LEPTRIS_API const LeptrisIndexText* leptris_index_texts(const LeptrisIndex* idx,
                                                        size_t* out_count) {
    if (out_count) *out_count = idx ? idx->ntexts : 0;
    return idx ? idx->texts : NULL;
}

LEPTRIS_API const LeptrisIndexMisc* leptris_index_miscs(const LeptrisIndex* idx,
                                                        size_t* out_count) {
    if (out_count) *out_count = idx ? idx->nmiscs : 0;
    return idx ? idx->miscs : NULL;
}

LEPTRIS_API const LeptrisIndexName* leptris_index_names(const LeptrisIndex* idx,
                                                        size_t* out_count) {
    if (out_count) *out_count = idx ? idx->nnames : 0;
    return idx ? idx->names : NULL;
}

LEPTRIS_API const char* leptris_index_buffer(const LeptrisIndex* idx) {
    return idx ? idx->buf : NULL;
}

LEPTRIS_API const char* leptris_index_name_str(const LeptrisIndex* idx,
                                               uint32_t name_id,
                                               size_t* out_len) {
    if (out_len) *out_len = 0;
    if (!idx || name_id >= idx->nnames) return NULL;
    if (out_len) *out_len = idx->names[name_id].len;
    return idx_name_ptr(idx, name_id);
}

LEPTRIS_API uint32_t leptris_index_name_id(const LeptrisIndex* idx,
                                           const char* qname) {
    uint32_t id;
    if (!idx || !qname) return LEPTRIS_INDEX_NONE;
    if (!idx_lookup_name(idx, qname, strlen(qname), &id))
        return LEPTRIS_INDEX_NONE;
    return id;
}

LEPTRIS_API const LeptrisIndexAttr* leptris_index_element_attrs(
    const LeptrisIndex* idx, uint32_t tag, size_t* out_count) {
    if (out_count) *out_count = 0;
    if (!idx || tag >= idx->ntags) return NULL;
    size_t lo = 0, hi = idx->nattrs;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (idx->attrs[mid].owner < tag) lo = mid + 1;
        else hi = mid;
    }
    size_t start = lo, k = start;
    while (k < idx->nattrs && idx->attrs[k].owner == tag) k++;
    if (k == start) return NULL;
    if (out_count) *out_count = k - start;
    return &idx->attrs[start];
}

/* First tag index just past the subtree of tag (pre-order + open_off
 * binary search; open_off is strictly increasing). Segmented indexes
 * compare absolute offsets (open/end may live in different segments). */
static size_t idx_subtree_end(const LeptrisIndex* idx, uint32_t tag) {
    size_t lo = (size_t)tag + 1, hi = idx->ntags;
    if (!idx->nsegs) {
        uint32_t end = idx->tags[tag].end_off;
        while (lo < hi) {
            size_t mid = lo + (hi - lo) / 2;
            if (idx->tags[mid].open_off < end) lo = mid + 1;
            else hi = mid;
        }
        return lo;
    }
    {
        uint64_t end = idx_tag_end_off(idx, tag);
        while (lo < hi) {
            size_t mid = lo + (hi - lo) / 2;
            if (idx_tag_open_off(idx, mid) < end) lo = mid + 1;
            else hi = mid;
        }
        return lo;
    }
}

LEPTRIS_API uint32_t leptris_index_depth(const LeptrisIndex* idx, uint32_t tag) {
    if (!idx || tag >= idx->ntags) return 0;
    uint32_t d = 0;
    uint32_t cur = tag;
    while (cur != LEPTRIS_INDEX_NONE && cur < idx->ntags) {
        d++;
        cur = idx->tags[cur].parent;
    }
    return d ? d - 1 : 0;
}

LEPTRIS_API uint32_t leptris_index_next_sibling(const LeptrisIndex* idx,
                                                uint32_t tag) {
    if (!idx || tag >= idx->ntags) return LEPTRIS_INDEX_NONE;
    size_t j = idx_subtree_end(idx, tag);
    if (j < idx->ntags &&
        idx->tags[j].parent == idx->tags[tag].parent)
        return (uint32_t)j;
    return LEPTRIS_INDEX_NONE;
}

LEPTRIS_API size_t leptris_index_memory_bytes(const LeptrisIndex* idx) {
    if (!idx) return 0;
    size_t b = sizeof(struct leptris_index);
    b += idx->ctags * sizeof(LeptrisIndexTag);
    b += idx->cattrs * sizeof(LeptrisIndexAttr);
    b += idx->ctexts * sizeof(LeptrisIndexText);
    b += idx->cmiscs * sizeof(LeptrisIndexMisc);
    b += idx->cnames * sizeof(LeptrisIndexName);
    b += idx->name_cap * sizeof(uint32_t);
    if (idx->nsegs) {
        b += idx->nsegs * sizeof(uint64_t);
        b += (idx->nsegs + 1) * sizeof(size_t);
        b += idx->ctags;
        b += idx->ctexts;
        b += idx->cmiscs;
        b += idx->cnames;
    }
    if (idx->buf_owned) b += idx->buf_len + 1;
    return b;
}

/* ------------------------------------------------------------------ */
/* Segmented layout accessors (absolute offsets for both layouts)     */
/* ------------------------------------------------------------------ */

LEPTRIS_API int leptris_index_is_segmented(const LeptrisIndex* idx) {
    return idx ? (idx->nsegs != 0) : 0;
}

LEPTRIS_API size_t leptris_index_segment_count(const LeptrisIndex* idx) {
    if (!idx) return 0;
    return idx->nsegs ? idx->nsegs : 1;
}

LEPTRIS_API uint64_t leptris_index_segment_base(const LeptrisIndex* idx,
                                                size_t seg) {
    if (!idx || !idx->nsegs || seg >= idx->nsegs) return 0;
    return idx->seg_base[seg];
}

LEPTRIS_API uint64_t leptris_index_tag_open_offset(const LeptrisIndex* idx,
                                                   uint32_t tag) {
    if (!idx || tag >= idx->ntags) return 0;
    return idx_tag_open_off(idx, tag);
}

LEPTRIS_API uint64_t leptris_index_tag_end_offset(const LeptrisIndex* idx,
                                                  uint32_t tag) {
    if (!idx || tag >= idx->ntags) return 0;
    return idx_tag_end_off(idx, tag);
}

LEPTRIS_API uint64_t leptris_index_attr_name_offset(const LeptrisIndex* idx,
                                                    size_t attr_index) {
    if (!idx || attr_index >= idx->nattrs ||
        idx->attrs[attr_index].owner >= idx->ntags)
        return 0;
    return idx_attr_name_off(idx, attr_index);
}

LEPTRIS_API uint64_t leptris_index_attr_value_offset(const LeptrisIndex* idx,
                                                     size_t attr_index) {
    if (!idx || attr_index >= idx->nattrs ||
        idx->attrs[attr_index].owner >= idx->ntags)
        return 0;
    return idx_attr_value_off(idx, attr_index);
}

LEPTRIS_API uint64_t leptris_index_text_offset(const LeptrisIndex* idx,
                                               size_t text_index) {
    if (!idx || text_index >= idx->ntexts) return 0;
    return idx_text_off(idx, text_index);
}

LEPTRIS_API uint64_t leptris_index_misc_offset(const LeptrisIndex* idx,
                                               size_t misc_index) {
    if (!idx || misc_index >= idx->nmiscs) return 0;
    return idx_misc_off(idx, misc_index);
}

LEPTRIS_API uint64_t leptris_index_name_offset(const LeptrisIndex* idx,
                                               uint32_t name_id) {
    if (!idx || name_id >= idx->nnames) return 0;
    return idx_name_off(idx, name_id);
}

/* ------------------------------------------------------------------ */
/* String value (text runs + reference decoding)                      */
/* ------------------------------------------------------------------ */

typedef struct IdxStr {
    char* p;
    size_t len, cap;
    int oom;
} IdxStr;

static int idx_str_reserve(IdxStr* s, size_t add) {
    if (s->oom) return 0;
    if (s->len + add + 1 <= s->cap) return 1;
    size_t ncap = s->cap ? s->cap : 64;
    while (ncap < s->len + add + 1) {
        if (ncap > ((size_t)-1) / 2) { s->oom = 1; return 0; }
        ncap *= 2;
    }
    char* np = (char*)realloc(s->p, ncap);
    if (!np) { s->oom = 1; return 0; }
    s->p = np;
    s->cap = ncap;
    return 1;
}

static void idx_str_putc(IdxStr* s, char c) {
    if (idx_str_reserve(s, 1)) s->p[s->len++] = c;
}

static size_t idx_utf8_enc(char* out, uint32_t cp) {
    if (cp < 0x80) {
        out[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    out[0] = (char)(0xF0 | (cp >> 18));
    out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

static int idx_lit_at(const char* s, size_t n, const char* lit, size_t l) {
    return n >= l && memcmp(s, lit, l) == 0;
}

/* Append text bytes with the five predefined entities and numeric
 * character references decoded; anything else after '&' is verbatim. */
static void idx_append_decoded(IdxStr* s, const char* p, size_t n) {
    size_t i = 0;
    while (i < n && !s->oom) {
        if (p[i] != '&') {
            idx_str_putc(s, p[i]);
            i++;
            continue;
        }
        const char* rest = p + i;
        size_t rn = n - i;
        if (idx_lit_at(rest, rn, "&amp;", 5)) { idx_str_putc(s, '&'); i += 5; }
        else if (idx_lit_at(rest, rn, "&lt;", 4)) { idx_str_putc(s, '<'); i += 4; }
        else if (idx_lit_at(rest, rn, "&gt;", 4)) { idx_str_putc(s, '>'); i += 4; }
        else if (idx_lit_at(rest, rn, "&quot;", 6)) { idx_str_putc(s, '"'); i += 6; }
        else if (idx_lit_at(rest, rn, "&apos;", 6)) { idx_str_putc(s, '\''); i += 6; }
        else if (rn > 3 && rest[1] == '#') {
            size_t j = 2;
            uint32_t cp = 0;
            int hex = 0, ok = 0;
            size_t digits = 0;
            if (rest[j] == 'x' || rest[j] == 'X') { hex = 1; j++; }
            while (j < rn && digits < 8) {
                char ch = rest[j];
                int dv;
                if (ch >= '0' && ch <= '9') dv = ch - '0';
                else if (hex && ch >= 'a' && ch <= 'f') dv = ch - 'a' + 10;
                else if (hex && ch >= 'A' && ch <= 'F') dv = ch - 'A' + 10;
                else break;
                cp = cp * (hex ? 16u : 10u) + (uint32_t)dv;
                digits++;
                j++;
            }
            if (digits > 0 && j < rn && rest[j] == ';' && cp < 0x110000) {
                char tmp[4];
                size_t k = idx_utf8_enc(tmp, cp);
                for (size_t x = 0; x < k; x++) idx_str_putc(s, tmp[x]);
                i += j + 1;
                ok = 1;
            }
            if (!ok) { idx_str_putc(s, '&'); i++; }
        } else {
            idx_str_putc(s, '&');
            i++;
        }
    }
}

LEPTRIS_API char* leptris_index_string_value(const LeptrisIndex* idx,
                                             uint32_t tag,
                                             size_t* out_len) {
    if (out_len) *out_len = 0;
    if (!idx || tag >= idx->ntags) return NULL;
    size_t end = idx_subtree_end(idx, tag);
    IdxStr s;
    s.p = NULL;
    s.len = 0;
    s.cap = 0;
    s.oom = 0;
    if (!idx_str_reserve(&s, 0)) return NULL;
    for (size_t i = 0; i < idx->ntexts && !s.oom; i++) {
        const LeptrisIndexText* t = &idx->texts[i];
        const char* tp;
        if (t->owner < tag || t->owner >= end) continue;
        tp = idx_text_ptr(idx, i);
        if (t->kind == LEPTRIS_INDEX_TEXT_CDATA) {
            for (size_t k = 0; k < t->len; k++) idx_str_putc(&s, tp[k]);
        } else {
            idx_append_decoded(&s, tp, t->len);
        }
    }
    if (s.oom) { free(s.p); return NULL; }
    s.p[s.len] = '\0';
    if (out_len) *out_len = s.len;
    return s.p;
}

/* ------------------------------------------------------------------ */
/* Query facade                                                        */
/* ------------------------------------------------------------------ */

LEPTRIS_API size_t leptris_index_count_name(const LeptrisIndex* idx,
                                            const char* qname) {
    uint32_t id;
    if (!idx || !qname) return 0;
    if (!idx_lookup_name(idx, qname, strlen(qname), &id)) return 0;
    size_t n = 0;
    for (size_t i = 0; i < idx->ntags; i++)
        if (idx->tags[i].name_id == id) n++;
    return n;
}

LEPTRIS_API size_t leptris_index_find_name(const LeptrisIndex* idx,
                                           const char* qname,
                                           uint32_t* out_tags,
                                           size_t cap) {
    uint32_t id;
    size_t total = 0;
    if (!idx || !qname) return 0;
    if (!idx_lookup_name(idx, qname, strlen(qname), &id)) return 0;
    for (size_t i = 0; i < idx->ntags; i++) {
        if (idx->tags[i].name_id == id) {
            if (out_tags && total < cap) out_tags[total] = (uint32_t)i;
            total++;
        }
    }
    return total;
}

static const char* idx_skip_ws(const char* p) {
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    return p;
}

typedef struct IdxPath {
    const char* name;   /* points into the expression (when !wildcard) */
    size_t len;
    int wildcard;
    size_t nth;         /* 1-based match position from an optional "[N]" */
} IdxPath;

/* Parse a descendant path — "//NAME", or "//" followed by "*" as the
 * any-element wildcard — with an optional "[N]" predicate (1-based,
 * allowed when allow_pred1). Returns the offset after the path, or
 * NULL. */
static const char* idx_parse_path(const char* p, int allow_pred1,
                                  IdxPath* out) {
    p = idx_skip_ws(p);
    if (p[0] != '/' || p[1] != '/') return NULL;
    p += 2;
    out->wildcard = 0;
    out->nth = 1;
    out->name = p;
    out->len = 0;
    if (*p == '*') {
        out->wildcard = 1;
        p++;
    } else {
        if (!idx_name_start((unsigned char)*p)) return NULL;
        const char* s = p;
        while (idx_name_char((unsigned char)*p)) p++;
        out->name = s;
        out->len = (size_t)(p - s);
    }
    p = idx_skip_ws(p);
    if (allow_pred1 && *p == '[') {
        const char* q = idx_skip_ws(p + 1);
        size_t nth = 0;
        if (*q < '0' || *q > '9') return NULL;
        while (*q >= '0' && *q <= '9') {
            if (nth > ((size_t)-1 - 9) / 10) return NULL;
            nth = nth * 10 + (size_t)(*q - '0');
            q++;
        }
        if (nth == 0) return NULL;
        q = idx_skip_ws(q);
        if (*q != ']') return NULL;
        out->nth = nth;
        p = q + 1;
    }
    return p;
}

/* Nth (1-based, path->nth) tag whose name matches the path, in
 * document order. Returns 1 and *out_tag when it exists. */
static int idx_nth_match(const LeptrisIndex* idx, const IdxPath* path,
                         uint32_t* out_tag) {
    size_t want = path->nth ? path->nth : 1;
    if (path->wildcard) {
        if (want <= idx->ntags) {
            *out_tag = (uint32_t)(want - 1);
            return 1;
        }
        return 0;
    }
    uint32_t id;
    if (!idx_lookup_name(idx, path->name, path->len, &id)) return 0;
    size_t seen = 0;
    for (size_t i = 0; i < idx->ntags; i++) {
        if (idx->tags[i].name_id == id) {
            seen++;
            if (seen == want) {
                *out_tag = (uint32_t)i;
                return 1;
            }
        }
    }
    return 0;
}

LEPTRIS_API LeptrisStatus leptris_index_eval(const LeptrisIndex* idx,
                                             const char* xpath,
                                             uint32_t* out_tags,
                                             size_t out_cap,
                                             LeptrisIndexValue* out) {
    if (!idx || !xpath || !out) return LEPTRIS_ERROR_NULL_ARG;
    memset(out, 0, sizeof(*out));
    const char* p = idx_skip_ws(xpath);
    IdxPath path;
    const char* q;

    /* count( PATH ) */
    if (strncmp(p, "count(", 6) == 0) {
        q = idx_parse_path(p + 6, 0, &path);
        if (!q) return LEPTRIS_ERROR_NOT_SUPPORTED;
        q = idx_skip_ws(q);
        if (*q != ')') return LEPTRIS_ERROR_NOT_SUPPORTED;
        q = idx_skip_ws(q + 1);
        if (*q != '\0') return LEPTRIS_ERROR_NOT_SUPPORTED;
        out->type = LEPTRIS_INDEX_VALUE_NUMBER;
        if (path.wildcard) {
            out->number = (double)idx->ntags;
        } else {
            uint32_t id;
            size_t n = 0;
            if (idx_lookup_name(idx, path.name, path.len, &id))
                for (size_t i = 0; i < idx->ntags; i++)
                    if (idx->tags[i].name_id == id) n++;
            out->number = (double)n;
        }
        return LEPTRIS_OK;
    }

    /* string( PATH[1]? ) */
    if (strncmp(p, "string(", 7) == 0) {
        q = idx_parse_path(p + 7, 1, &path);
        if (!q) return LEPTRIS_ERROR_NOT_SUPPORTED;
        q = idx_skip_ws(q);
        if (*q != ')') return LEPTRIS_ERROR_NOT_SUPPORTED;
        q = idx_skip_ws(q + 1);
        if (*q != '\0') return LEPTRIS_ERROR_NOT_SUPPORTED;
        out->type = LEPTRIS_INDEX_VALUE_STRING;
        uint32_t tag;
        if (idx_nth_match(idx, &path, &tag)) {
            out->string = leptris_index_string_value(idx, tag,
                                                     &out->string_len);
            if (!out->string) return LEPTRIS_ERROR_MEMORY;
        } else {
            out->string = (char*)malloc(1);
            if (!out->string) return LEPTRIS_ERROR_MEMORY;
            out->string[0] = '\0';
            out->string_len = 0;
        }
        return LEPTRIS_OK;
    }

    /* contains( string( PATH[1]? ), 'lit' ) */
    if (strncmp(p, "contains(", 9) == 0) {
        p = idx_skip_ws(p + 9);
        if (strncmp(p, "string(", 7) != 0) return LEPTRIS_ERROR_NOT_SUPPORTED;
        q = idx_parse_path(p + 7, 1, &path);
        if (!q) return LEPTRIS_ERROR_NOT_SUPPORTED;
        q = idx_skip_ws(q);
        if (*q != ')') return LEPTRIS_ERROR_NOT_SUPPORTED;
        q = idx_skip_ws(q + 1);
        if (*q != ',') return LEPTRIS_ERROR_NOT_SUPPORTED;
        q = idx_skip_ws(q + 1);
        if (*q != '\'' && *q != '"') return LEPTRIS_ERROR_NOT_SUPPORTED;
        char lq = *q++;
        const char* lit = q;
        while (*q && *q != lq) q++;
        if (*q != lq) return LEPTRIS_ERROR_NOT_SUPPORTED;
        size_t lit_len = (size_t)(q - lit);
        q = idx_skip_ws(q + 1);
        if (*q != ')') return LEPTRIS_ERROR_NOT_SUPPORTED;
        q = idx_skip_ws(q + 1);
        if (*q != '\0') return LEPTRIS_ERROR_NOT_SUPPORTED;
        out->type = LEPTRIS_INDEX_VALUE_BOOLEAN;
        char* val = NULL;
        size_t vlen = 0;
        uint32_t tag;
        if (idx_nth_match(idx, &path, &tag)) {
            val = leptris_index_string_value(idx, tag, &vlen);
            if (!val) return LEPTRIS_ERROR_MEMORY;
        }
        if (lit_len == 0) {
            out->boolean = 1;
        } else if (val) {
            for (size_t i = 0; i + lit_len <= vlen; i++) {
                if (memcmp(val + i, lit, lit_len) == 0) {
                    out->boolean = 1;
                    break;
                }
            }
        }
        free(val);
        return LEPTRIS_OK;
    }

    /* bare PATH -> NODESET */
    q = idx_parse_path(p, 0, &path);
    if (!q) return LEPTRIS_ERROR_NOT_SUPPORTED;
    q = idx_skip_ws(q);
    if (*q != '\0') return LEPTRIS_ERROR_NOT_SUPPORTED;
    out->type = LEPTRIS_INDEX_VALUE_NODESET;
    size_t total = 0;
    if (path.wildcard) {
        for (size_t i = 0; i < idx->ntags; i++) {
            if (out_tags && total < out_cap) out_tags[total] = (uint32_t)i;
            total++;
        }
    } else {
        uint32_t id;
        if (idx_lookup_name(idx, path.name, path.len, &id)) {
            for (size_t i = 0; i < idx->ntags; i++) {
                if (idx->tags[i].name_id == id) {
                    if (out_tags && total < out_cap)
                        out_tags[total] = (uint32_t)i;
                    total++;
                }
            }
        }
    }
    out->count = total;
    out->written = (out_tags && total < out_cap) ? total : (out_tags ? out_cap : 0);
    return LEPTRIS_OK;
}

/* ------------------------------------------------------------------ */
/* Streaming scalar pushdown (leptris_index_stream_eval)              */
/* ------------------------------------------------------------------ */

typedef struct IdxStreamRes {
    size_t matches;
    int found;
} IdxStreamRes;

static void idx_str_putn(IdxStr* s, const char* p, size_t n) {
    if (s->oom || n == 0) return;
    if (!idx_str_reserve(s, n)) return;
    memcpy(s->p + s->len, p, n);
    s->len += n;
}

/* One scanning pass for the streaming scalar pushdown: same grammar
 * validation as the index scanner (matching close tags, attribute
 * syntax, comments/CDATA/PI/DOCTYPE, prolog/epilog rules) without
 * writing any table. count mode counts every matching element and
 * validates the whole document; collect mode gathers the nth match's
 * string-value (decoded text + literal CDATA of its subtree) and stops
 * at the subtree close (empty subtree for a self-closing match). */
static LeptrisStatus idx_stream_scan(const char* buf, size_t len,
                                     const char* name, size_t nlen,
                                     int wildcard, size_t nth, int collect,
                                     IdxStr* text, IdxStreamRes* res) {
    /* Narrow (<= 4 GiB - 256): 8-byte stack entries. The > 4 GiB twin
     * below uses size_t offsets; keeping this hot loop's stack entry
     * compact avoids a measured ~5-7 % stream-count regression. */
    typedef struct IdxSOpen {
        uint32_t off, len;
    } IdxSOpen;
    size_t pos = 0;
    if (len >= 3 && (unsigned char)buf[0] == 0xEF &&
        (unsigned char)buf[1] == 0xBB && (unsigned char)buf[2] == 0xBF)
        pos = 3;
    IdxSOpen* stack = NULL;
    size_t depth = 0, scap = 0, target_depth = 0;
    int root_seen = 0;
    res->matches = 0;
    res->found = 0;

#define STR_FAIL_(st) do { free(stack); return (st); } while (0)

    while (pos < len) {
        unsigned char c = (unsigned char)buf[pos];
        if (c != '<') {
            if (depth == 0) {
                if (!idx_ws(c)) STR_FAIL_(LEPTRIS_ERROR_PARSE);
                pos++;
                continue;
            }
            size_t tend = idx_find_lt(buf, len, pos);
            if (collect && res->found && depth >= target_depth && tend > pos)
                idx_append_decoded(text, buf + pos, tend - pos);
            pos = tend;
            continue;
        }
        if (pos + 1 >= len) STR_FAIL_(LEPTRIS_ERROR_PARSE);
        unsigned char c1 = (unsigned char)buf[pos + 1];
        if (c1 == '?') {
            int64_t end = idx_find_seq(buf, len, pos + 2, "?>", 2);
            if (end < 0) STR_FAIL_(LEPTRIS_ERROR_PARSE);
            pos = (size_t)end + 2;
        } else if (c1 == '!') {
            if (len - pos >= 4 && memcmp(buf + pos, "<!--", 4) == 0) {
                int64_t end = idx_find_seq(buf, len, pos + 4, "-->", 3);
                if (end < 0) STR_FAIL_(LEPTRIS_ERROR_PARSE);
                pos = (size_t)end + 3;
            } else if (len - pos >= 9 && memcmp(buf + pos, "<![CDATA[", 9) == 0) {
                if (depth == 0) STR_FAIL_(LEPTRIS_ERROR_PARSE);
                int64_t end = idx_find_seq(buf, len, pos + 9, "]]>", 3);
                if (end < 0) STR_FAIL_(LEPTRIS_ERROR_PARSE);
                if (collect && res->found && depth >= target_depth)
                    idx_str_putn(text, buf + pos + 9,
                                 (size_t)end - (pos + 9));
                pos = (size_t)end + 3;
            } else if (len - pos >= 9 && memcmp(buf + pos, "<!DOCTYPE", 9) == 0) {
                if (depth != 0) STR_FAIL_(LEPTRIS_ERROR_PARSE);
                size_t after = pos;
                LeptrisStatus st = idx_scan_doctype(buf, len, pos, &after);
                if (st != LEPTRIS_OK) STR_FAIL_(st);
                pos = after;
            } else {
                STR_FAIL_(LEPTRIS_ERROR_PARSE);
            }
        } else if (c1 == '/') {
            if (depth == 0) STR_FAIL_(LEPTRIS_ERROR_PARSE);
            /* Fused end-tag check: compare the bytes against the open
             * name on the stack (see idx_scan_range). */
            size_t ns = pos + 2;
            IdxSOpen top = stack[depth - 1];
            if (top.len == 0 || (size_t)top.len > len - ns ||
                !idx_memeq(buf + ns, buf + top.off, top.len))
                STR_FAIL_(LEPTRIS_ERROR_PARSE);
            size_t p = ns + top.len;
            if (p < len && idx_name_char((unsigned char)buf[p]))
                STR_FAIL_(LEPTRIS_ERROR_PARSE);
            while (p < len && idx_ws((unsigned char)buf[p])) p++;
            if (p >= len || buf[p] != '>') STR_FAIL_(LEPTRIS_ERROR_PARSE);
            depth--;
            pos = p + 1;
            if (collect && res->found && depth < target_depth) break;
        } else {
            /* start tag */
            if (!idx_name_start(c1)) STR_FAIL_(LEPTRIS_ERROR_PARSE);
            if (depth == 0) {
                if (root_seen) STR_FAIL_(LEPTRIS_ERROR_PARSE);
                root_seen = 1;
            }
            size_t ns = pos + 1;
            size_t ne = idx_scan_name_end(buf, len, ns);
            if (ne == ns) STR_FAIL_(LEPTRIS_ERROR_PARSE);
            pos = ne;
            int selfclose = 0;
            for (;;) {
                while (pos < len && idx_ws((unsigned char)buf[pos])) pos++;
                if (pos >= len) STR_FAIL_(LEPTRIS_ERROR_PARSE);
                if (buf[pos] == '>') {
                    pos++;
                    break;
                }
                if (buf[pos] == '/' && pos + 1 < len && buf[pos + 1] == '>') {
                    selfclose = 1;
                    pos += 2;
                    break;
                }
                if (!idx_name_start((unsigned char)buf[pos]))
                    STR_FAIL_(LEPTRIS_ERROR_PARSE);
                size_t ae = idx_scan_name_end(buf, len, pos);
                pos = ae;
                while (pos < len && idx_ws((unsigned char)buf[pos])) pos++;
                if (pos >= len || buf[pos] != '=') STR_FAIL_(LEPTRIS_ERROR_PARSE);
                pos++;
                while (pos < len && idx_ws((unsigned char)buf[pos])) pos++;
                if (pos >= len || (buf[pos] != '"' && buf[pos] != '\''))
                    STR_FAIL_(LEPTRIS_ERROR_PARSE);
                unsigned char q = (unsigned char)buf[pos];
                size_t ve = 0;
                uint32_t afl = 0;
                if (!idx_scan_quoted(buf, len, pos + 1, q, &ve, &afl))
                    STR_FAIL_(LEPTRIS_ERROR_PARSE);
                pos = ve + 1;
            }
            int match = wildcard ||
                ((size_t)(ne - ns) == nlen &&
                 idx_memeq(buf + ns, name, nlen));
            if (!selfclose) {
                if (depth == scap &&
                    !idx_grow((void**)&stack, &scap, depth + 1,
                              sizeof(IdxSOpen)))
                    STR_FAIL_(LEPTRIS_ERROR_MEMORY);
                stack[depth].off = (uint32_t)ns;
                stack[depth].len = (uint32_t)(ne - ns);
                depth++;
            }
            if (match) res->matches++;
            if (collect && !res->found && match && res->matches == nth) {
                res->found = 1;
                if (selfclose) break;   /* empty subtree */
                target_depth = depth;
            }
        }
    }
#undef STR_FAIL_
    free(stack);
    if (collect) {
        if (!res->found && (depth != 0 || !root_seen))
            return LEPTRIS_ERROR_PARSE;
        return text->oom ? LEPTRIS_ERROR_MEMORY : LEPTRIS_OK;
    }
    if (depth != 0 || !root_seen) return LEPTRIS_ERROR_PARSE;
    return LEPTRIS_OK;
}

/* Wide (> 4 GiB - 256) twin of idx_stream_scan: identical grammar and
 * counting/collecting logic with size_t name offsets on the open-element
 * stack. Kept as a separate function so the narrow hot path above keeps
 * its compact uint32 stack entries. */
static LeptrisStatus idx_stream_scan_wide(const char* buf, size_t len,
                                          const char* name, size_t nlen,
                                          int wildcard, size_t nth,
                                          int collect, IdxStr* text,
                                          IdxStreamRes* res) {
    typedef struct IdxSOpenW {
        size_t off, len;
    } IdxSOpenW;
    size_t pos = 0;
    if (len >= 3 && (unsigned char)buf[0] == 0xEF &&
        (unsigned char)buf[1] == 0xBB && (unsigned char)buf[2] == 0xBF)
        pos = 3;
    IdxSOpenW* stack = NULL;
    size_t depth = 0, scap = 0, target_depth = 0;
    int root_seen = 0;
    res->matches = 0;
    res->found = 0;

#define STRW_FAIL_(st) do { free(stack); return (st); } while (0)

    while (pos < len) {
        unsigned char c = (unsigned char)buf[pos];
        if (c != '<') {
            if (depth == 0) {
                if (!idx_ws(c)) STRW_FAIL_(LEPTRIS_ERROR_PARSE);
                pos++;
                continue;
            }
            size_t tend = idx_find_lt(buf, len, pos);
            if (collect && res->found && depth >= target_depth && tend > pos)
                idx_append_decoded(text, buf + pos, tend - pos);
            pos = tend;
            continue;
        }
        if (pos + 1 >= len) STRW_FAIL_(LEPTRIS_ERROR_PARSE);
        unsigned char c1 = (unsigned char)buf[pos + 1];
        if (c1 == '?') {
            int64_t end = idx_find_seq(buf, len, pos + 2, "?>", 2);
            if (end < 0) STRW_FAIL_(LEPTRIS_ERROR_PARSE);
            pos = (size_t)end + 2;
        } else if (c1 == '!') {
            if (len - pos >= 4 && memcmp(buf + pos, "<!--", 4) == 0) {
                int64_t end = idx_find_seq(buf, len, pos + 4, "-->", 3);
                if (end < 0) STRW_FAIL_(LEPTRIS_ERROR_PARSE);
                pos = (size_t)end + 3;
            } else if (len - pos >= 9 && memcmp(buf + pos, "<![CDATA[", 9) == 0) {
                if (depth == 0) STRW_FAIL_(LEPTRIS_ERROR_PARSE);
                int64_t end = idx_find_seq(buf, len, pos + 9, "]]>", 3);
                if (end < 0) STRW_FAIL_(LEPTRIS_ERROR_PARSE);
                if (collect && res->found && depth >= target_depth)
                    idx_str_putn(text, buf + pos + 9,
                                 (size_t)end - (pos + 9));
                pos = (size_t)end + 3;
            } else if (len - pos >= 9 && memcmp(buf + pos, "<!DOCTYPE", 9) == 0) {
                if (depth != 0) STRW_FAIL_(LEPTRIS_ERROR_PARSE);
                size_t after = pos;
                LeptrisStatus st = idx_scan_doctype(buf, len, pos, &after);
                if (st != LEPTRIS_OK) STRW_FAIL_(st);
                pos = after;
            } else {
                STRW_FAIL_(LEPTRIS_ERROR_PARSE);
            }
        } else if (c1 == '/') {
            if (depth == 0) STRW_FAIL_(LEPTRIS_ERROR_PARSE);
            size_t ns = pos + 2;
            IdxSOpenW top = stack[depth - 1];
            if (top.len == 0 || top.len > len - ns ||
                !idx_memeq(buf + ns, buf + top.off, top.len))
                STRW_FAIL_(LEPTRIS_ERROR_PARSE);
            size_t p = ns + top.len;
            if (p < len && idx_name_char((unsigned char)buf[p]))
                STRW_FAIL_(LEPTRIS_ERROR_PARSE);
            while (p < len && idx_ws((unsigned char)buf[p])) p++;
            if (p >= len || buf[p] != '>') STRW_FAIL_(LEPTRIS_ERROR_PARSE);
            depth--;
            pos = p + 1;
            if (collect && res->found && depth < target_depth) break;
        } else {
            if (!idx_name_start(c1)) STRW_FAIL_(LEPTRIS_ERROR_PARSE);
            if (depth == 0) {
                if (root_seen) STRW_FAIL_(LEPTRIS_ERROR_PARSE);
                root_seen = 1;
            }
            size_t ns = pos + 1;
            size_t ne = idx_scan_name_end(buf, len, ns);
            if (ne == ns) STRW_FAIL_(LEPTRIS_ERROR_PARSE);
            pos = ne;
            int selfclose = 0;
            for (;;) {
                while (pos < len && idx_ws((unsigned char)buf[pos])) pos++;
                if (pos >= len) STRW_FAIL_(LEPTRIS_ERROR_PARSE);
                if (buf[pos] == '>') {
                    pos++;
                    break;
                }
                if (buf[pos] == '/' && pos + 1 < len && buf[pos + 1] == '>') {
                    selfclose = 1;
                    pos += 2;
                    break;
                }
                if (!idx_name_start((unsigned char)buf[pos]))
                    STRW_FAIL_(LEPTRIS_ERROR_PARSE);
                size_t ae = idx_scan_name_end(buf, len, pos);
                pos = ae;
                while (pos < len && idx_ws((unsigned char)buf[pos])) pos++;
                if (pos >= len || buf[pos] != '=') STRW_FAIL_(LEPTRIS_ERROR_PARSE);
                pos++;
                while (pos < len && idx_ws((unsigned char)buf[pos])) pos++;
                if (pos >= len || (buf[pos] != '"' && buf[pos] != '\''))
                    STRW_FAIL_(LEPTRIS_ERROR_PARSE);
                unsigned char q = (unsigned char)buf[pos];
                size_t ve = 0;
                uint32_t afl = 0;
                if (!idx_scan_quoted(buf, len, pos + 1, q, &ve, &afl))
                    STRW_FAIL_(LEPTRIS_ERROR_PARSE);
                pos = ve + 1;
            }
            int match = wildcard ||
                ((size_t)(ne - ns) == nlen &&
                 idx_memeq(buf + ns, name, nlen));
            if (!selfclose) {
                if (depth == scap &&
                    !idx_grow((void**)&stack, &scap, depth + 1,
                              sizeof(IdxSOpenW)))
                    STRW_FAIL_(LEPTRIS_ERROR_MEMORY);
                stack[depth].off = ns;
                stack[depth].len = ne - ns;
                depth++;
            }
            if (match) res->matches++;
            if (collect && !res->found && match && res->matches == nth) {
                res->found = 1;
                if (selfclose) break;   /* empty subtree */
                target_depth = depth;
            }
        }
    }
#undef STRW_FAIL_
    free(stack);
    if (collect) {
        if (!res->found && (depth != 0 || !root_seen))
            return LEPTRIS_ERROR_PARSE;
        return text->oom ? LEPTRIS_ERROR_MEMORY : LEPTRIS_OK;
    }
    if (depth != 0 || !root_seen) return LEPTRIS_ERROR_PARSE;
    return LEPTRIS_OK;
}

static LeptrisStatus idx_stream_scan_any(const char* buf, size_t len,
                                         const char* name, size_t nlen,
                                         int wildcard, size_t nth,
                                         int collect, IdxStr* text,
                                         IdxStreamRes* res) {
    if (len > IDX_NARROW_MAX_LEN)
        return idx_stream_scan_wide(buf, len, name, nlen, wildcard, nth,
                                    collect, text, res);
    return idx_stream_scan(buf, len, name, nlen, wildcard, nth, collect,
                           text, res);
}

LEPTRIS_API LeptrisStatus leptris_index_stream_eval(const char* xml,
                                                    size_t len,
                                                    const char* xpath,
                                                    LeptrisIndexValue* out) {
    if (!xml || !xpath || !out) return LEPTRIS_ERROR_NULL_ARG;
    memset(out, 0, sizeof(*out));
    const char* p = idx_skip_ws(xpath);
    IdxPath path;
    const char* q;

    if (strncmp(p, "count(", 6) == 0) {
        q = idx_parse_path(p + 6, 0, &path);
        if (!q) return LEPTRIS_ERROR_NOT_SUPPORTED;
        q = idx_skip_ws(q);
        if (*q != ')') return LEPTRIS_ERROR_NOT_SUPPORTED;
        q = idx_skip_ws(q + 1);
        if (*q != '\0') return LEPTRIS_ERROR_NOT_SUPPORTED;
        IdxStreamRes res;
        res.matches = 0;
        res.found = 0;
        LeptrisStatus st = idx_stream_scan_any(xml, len, path.name, path.len,
                                           path.wildcard, 0, 0, NULL, &res);
        if (st != LEPTRIS_OK) return st;
        out->type = LEPTRIS_INDEX_VALUE_NUMBER;
        out->number = (double)res.matches;
        return LEPTRIS_OK;
    }

    if (strncmp(p, "string(", 7) == 0) {
        q = idx_parse_path(p + 7, 1, &path);
        if (!q) return LEPTRIS_ERROR_NOT_SUPPORTED;
        q = idx_skip_ws(q);
        if (*q != ')') return LEPTRIS_ERROR_NOT_SUPPORTED;
        q = idx_skip_ws(q + 1);
        if (*q != '\0') return LEPTRIS_ERROR_NOT_SUPPORTED;
        IdxStr text;
        memset(&text, 0, sizeof(text));
        IdxStreamRes res;
        res.matches = 0;
        res.found = 0;
        LeptrisStatus st = idx_stream_scan_any(xml, len, path.name, path.len,
                                           path.wildcard, path.nth ? path.nth : 1,
                                           1, &text, &res);
        if (st != LEPTRIS_OK) {
            free(text.p);
            return st;
        }
        if (!text.p) {
            text.p = (char*)malloc(1);
            if (!text.p) return LEPTRIS_ERROR_MEMORY;
            text.len = 0;
        }
        text.p[text.len] = '\0';
        out->type = LEPTRIS_INDEX_VALUE_STRING;
        out->string = text.p;
        out->string_len = text.len;
        return LEPTRIS_OK;
    }

    if (strncmp(p, "contains(", 9) == 0) {
        p = idx_skip_ws(p + 9);
        if (strncmp(p, "string(", 7) != 0) return LEPTRIS_ERROR_NOT_SUPPORTED;
        q = idx_parse_path(p + 7, 1, &path);
        if (!q) return LEPTRIS_ERROR_NOT_SUPPORTED;
        q = idx_skip_ws(q);
        if (*q != ')') return LEPTRIS_ERROR_NOT_SUPPORTED;
        q = idx_skip_ws(q + 1);
        if (*q != ',') return LEPTRIS_ERROR_NOT_SUPPORTED;
        q = idx_skip_ws(q + 1);
        if (*q != '\'' && *q != '"') return LEPTRIS_ERROR_NOT_SUPPORTED;
        char lq = *q++;
        const char* lit = q;
        while (*q && *q != lq) q++;
        if (*q != lq) return LEPTRIS_ERROR_NOT_SUPPORTED;
        size_t lit_len = (size_t)(q - lit);
        q = idx_skip_ws(q + 1);
        if (*q != ')') return LEPTRIS_ERROR_NOT_SUPPORTED;
        q = idx_skip_ws(q + 1);
        if (*q != '\0') return LEPTRIS_ERROR_NOT_SUPPORTED;
        IdxStr text;
        memset(&text, 0, sizeof(text));
        IdxStreamRes res;
        res.matches = 0;
        res.found = 0;
        LeptrisStatus st = idx_stream_scan_any(xml, len, path.name, path.len,
                                           path.wildcard, path.nth ? path.nth : 1,
                                           1, &text, &res);
        if (st != LEPTRIS_OK) {
            free(text.p);
            return st;
        }
        out->type = LEPTRIS_INDEX_VALUE_BOOLEAN;
        if (lit_len == 0) {
            out->boolean = 1;
        } else if (text.p) {
            for (size_t i = 0; i + lit_len <= text.len; i++) {
                if (memcmp(text.p + i, lit, lit_len) == 0) {
                    out->boolean = 1;
                    break;
                }
            }
        }
        free(text.p);
        return LEPTRIS_OK;
    }

    return LEPTRIS_ERROR_NOT_SUPPORTED;
}

