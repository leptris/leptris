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

#ifdef __cplusplus
#error "index.c is C99"
#endif

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(LeptrisIndexTag) == 16, "LeptrisIndexTag must stay 16 bytes");
#endif

/* Sentinel owner used by the fragment scanners (parallel parse): the
 * owner is the document root, which a non-head chunk does not contain.
 * Remapped to the global root tag index during the merge. */
#define IDX_OWNER_ROOT 0xFFFFFFFEu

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
    uint32_t root_end_off;  /* TAIL part: offset past the root close tag */
    /* Recent-name cache for idx_intern (id + 1; 0 = empty slot): a
     * direct-mapped 32-slot table keyed by (first byte, length) — the
     * phase-3 4-slot linear ring only hit 32 % on the PubMed-like name
     * stream; this one hits ~71 % with a single probe. */
    uint32_t ring_off[32], ring_len[32], ring_id[32];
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

/* Inline short-span equality: word loads at both ends for spans >= 8
 * bytes, a byte loop below that. Every hot equality check (intern ring,
 * hash probe, end-tag match) compares spans whose length is only known
 * at run time, so a libc memcmp call per check would dominate; this
 * stays inlined and exact. */
static inline int idx_memeq(const char* a, const char* b, size_t n) {
    if (n >= 8) {
        uint64_t x, y;
        memcpy(&x, a, 8);
        memcpy(&y, b, 8);
        if (x != y) return 0;
        memcpy(&x, a + n - 8, 8);
        memcpy(&y, b + n - 8, 8);
        return x == y;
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

/* High bit set on every 7-bit lane of x in [lo, hi] (x must have every
 * lane <= 0x7F so the additions cannot carry across lanes). */
static inline uint64_t idx_swar_between(uint64_t x, unsigned char lo,
                                        unsigned char hi) {
    uint64_t ge = (x + IDX_ONES8 * (uint64_t)(0x80 - lo)) & IDX_H8;
    uint64_t le = ~(x + IDX_ONES8 * (uint64_t)(0x7F - hi)) & IDX_H8;
    return ge & le;
}

/* High bit set on every lane of w that is NOT an XML NameChar
 * (ASCII letters, digits, '-', '.', ':', '_'; bytes >= 0x80 count as
 * name bytes, matching idx_name_char). */
static inline uint64_t idx_name_nonmask(uint64_t w) {
    uint64_t hi = w & IDX_H8;
    uint64_t x = w & ~IDX_H8;
    uint64_t dig = idx_swar_between(x, '0', '9');
    uint64_t let = idx_swar_between(x, 'A', 'Z') |
                   idx_swar_between(x, 'a', 'z');
    uint64_t pun = idx_swar_eq(x, '-') | idx_swar_eq(x, '.') |
                   idx_swar_eq(x, ':') | idx_swar_eq(x, '_');
    return ~(hi | dig | let | pun) & IDX_H8;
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
/* Phase 4: a block SIMD classification of the NameChar set           */
/* (letters, digits, '_', ':', '-', '.', bytes >= 0x80) replaces the  */
/* per-byte table loop at every element / attribute / end-tag name.  */
/* ------------------------------------------------------------------ */

static inline size_t idx_scan_name_end(const char* buf, size_t len, size_t pos) {
    size_t i = pos;
    /* Short names (the common case: 2-8 byte local names) end inside the
     * first 8 bytes; classify that word with SWAR masks (one branch-free
     * test for the whole prefix) and only names longer than this prefix
     * reach the block classifier below. */
    if (pos + 8 <= len) {
        uint64_t w;
        memcpy(&w, buf + pos, 8);
        uint64_t nm = idx_name_nonmask(w);
        if (nm) return pos + (size_t)(LEPTRIS_CTZ64(nm) >> 3);
        i = pos + 8;
    } else {
        while (i < len && i < pos + 8 && idx_name_char((unsigned char)buf[i])) i++;
    }
    if (i < pos + 8 || i >= len) return i;
#if defined(IDX_SIMD_AVX2)
    const __m256i zero = _mm256_setzero_si256();
    const __m256i c0 = _mm256_set1_epi8('0' - 1);
    const __m256i c9 = _mm256_set1_epi8('9' + 1);
    const __m256i ca = _mm256_set1_epi8('a' - 1);
    const __m256i cz = _mm256_set1_epi8('z' + 1);
    const __m256i cu = _mm256_set1_epi8('_');
    const __m256i cc = _mm256_set1_epi8(':');
    const __m256i cd = _mm256_set1_epi8('-');
    const __m256i cp = _mm256_set1_epi8('.');
    const __m256i v20 = _mm256_set1_epi8(0x20);
    while (i + 32 <= len) {
        __m256i c = _mm256_loadu_si256((const __m256i*)(buf + i));
        __m256i l = _mm256_or_si256(c, v20);
        __m256i hi = _mm256_cmpgt_epi8(zero, c);
        __m256i dg = _mm256_and_si256(_mm256_cmpgt_epi8(c, c0),
                                      _mm256_cmpgt_epi8(c9, c));
        __m256i al = _mm256_and_si256(_mm256_cmpgt_epi8(l, ca),
                                      _mm256_cmpgt_epi8(cz, l));
        __m256i sp = _mm256_or_si256(
            _mm256_or_si256(_mm256_cmpeq_epi8(c, cu), _mm256_cmpeq_epi8(c, cc)),
            _mm256_or_si256(_mm256_cmpeq_epi8(c, cd), _mm256_cmpeq_epi8(c, cp)));
        __m256i m = _mm256_or_si256(_mm256_or_si256(hi, dg),
                                    _mm256_or_si256(al, sp));
        uint32_t mask = (uint32_t)_mm256_movemask_epi8(m);
        if (mask != 0xFFFFFFFFu) return i + (size_t)LEPTRIS_CTZ(~mask);
        i += 32;
    }
#elif defined(IDX_SIMD_SSE2)
    const __m128i zero = _mm_setzero_si128();
    const __m128i c0 = _mm_set1_epi8('0' - 1);
    const __m128i c9 = _mm_set1_epi8('9' + 1);
    const __m128i ca = _mm_set1_epi8('a' - 1);
    const __m128i cz = _mm_set1_epi8('z' + 1);
    const __m128i cu = _mm_set1_epi8('_');
    const __m128i cc = _mm_set1_epi8(':');
    const __m128i cd = _mm_set1_epi8('-');
    const __m128i cp = _mm_set1_epi8('.');
    const __m128i v20 = _mm_set1_epi8(0x20);
    while (i + 16 <= len) {
        __m128i c = _mm_loadu_si128((const __m128i*)(buf + i));
        __m128i l = _mm_or_si128(c, v20);
        __m128i hi = _mm_cmpgt_epi8(zero, c);
        __m128i dg = _mm_and_si128(_mm_cmpgt_epi8(c, c0), _mm_cmpgt_epi8(c9, c));
        __m128i al = _mm_and_si128(_mm_cmpgt_epi8(l, ca), _mm_cmpgt_epi8(cz, l));
        __m128i sp = _mm_or_si128(
            _mm_or_si128(_mm_cmpeq_epi8(c, cu), _mm_cmpeq_epi8(c, cc)),
            _mm_or_si128(_mm_cmpeq_epi8(c, cd), _mm_cmpeq_epi8(c, cp)));
        __m128i m = _mm_or_si128(_mm_or_si128(hi, dg), _mm_or_si128(al, sp));
        uint32_t mask = idx_mask16(m) & 0xFFFFu;
        if (mask != 0xFFFFu) return i + (size_t)LEPTRIS_CTZ((~mask) & 0xFFFFu);
        i += 16;
    }
#elif defined(IDX_SIMD_NEON)
    const uint8x16_t v0 = vdupq_n_u8('0');
    const uint8x16_t v9 = vdupq_n_u8('9');
    const uint8x16_t va = vdupq_n_u8('a');
    const uint8x16_t vz = vdupq_n_u8('z');
    const uint8x16_t vu = vdupq_n_u8('_');
    const uint8x16_t vc = vdupq_n_u8(':');
    const uint8x16_t vd = vdupq_n_u8('-');
    const uint8x16_t vp = vdupq_n_u8('.');
    const uint8x16_t v80 = vdupq_n_u8(0x80);
    const uint8x16_t v20 = vdupq_n_u8(0x20);
    while (i + 16 <= len) {
        uint8x16_t c = vld1q_u8((const uint8_t*)(buf + i));
        uint8x16_t l = vorrq_u8(c, v20);
        uint8x16_t hi = vcgeq_u8(c, v80);
        uint8x16_t dg = vandq_u8(vcgeq_u8(c, v0), vcleq_u8(c, v9));
        uint8x16_t al = vandq_u8(vcgeq_u8(l, va), vcleq_u8(l, vz));
        uint8x16_t sp = vorrq_u8(
            vorrq_u8(vceqq_u8(c, vu), vceqq_u8(c, vc)),
            vorrq_u8(vceqq_u8(c, vd), vceqq_u8(c, vp)));
        uint8x16_t m = vorrq_u8(vorrq_u8(hi, dg), vorrq_u8(al, sp));
        uint32_t mask = idx_mask16(m);
        if (mask != 0xFFFFu) return i + (size_t)LEPTRIS_CTZ((~mask) & 0xFFFFu);
        i += 16;
    }
#endif
    while (i < len && idx_name_char((unsigned char)buf[i])) i++;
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
#elif defined(IDX_SIMD_SSE2)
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
#elif defined(IDX_SIMD_NEON)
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

/* Short-attribute step: name 1..6 chars, double-quoted value closing in
 * the 16-byte window at the name. Fills *a, sets *pnext, returns 1;
 * returns 0 (nothing written) on any mismatch. */
static LEPTRIS_ALWAYS_INLINE int idx_fast_attr_short(uint32_t tagidx,
                            const char* buf, size_t len, size_t p,
                            LeptrisIndexAttr* a, size_t* pnext) {
    if (len - p < 17 || buf[p] != ' ') return 0;
    size_t as = p + 1;
    uint64_t w0, w1;
    memcpy(&w0, buf + as, 8);
    memcpy(&w1, buf + as + 8, 8);
    if (!(idx_name_class256[(unsigned)(w0 & 0xFFu)] & 0x01u)) return 0;
    /* First '=' in the first word ends the name (bytes [0, eq)). */
    uint64_t eqm = IDX_SWAR_ZEROMASK(w0 ^ (0x3DULL * IDX_SWAR_ONES));
    if (!eqm) return 0;
    unsigned eq = (unsigned)(LEPTRIS_CTZ64(eqm) >> 3);
    if (eq > 6) return 0;                /* name length 1..6 */
    /* Fast path handles double-quoted values only; a single-quoted value
     * (or ws after '=') falls back to the generic loop. */
    if (((w0 >> ((eq + 1) * 8)) & 0xFFu) != '"') return 0;
    if (!idx_fast_name_ok(eq, w0)) return 0;
    size_t vs = eq + 2;                  /* value start, relative to as */
    /* Closing double quote: the opening quote at eq+1 is the lowest '"'
     * bit in the first word (names and '=' are never '"'), so clearing
     * it leaves the closing quote when that is in w0; the second word's
     * '"' mask otherwise. The mask constant is fixed, so this chain does
     * not depend on the opening-quote byte. */
    uint64_t dm0 = IDX_SWAR_ZEROMASK(w0 ^ (0x22ULL * IDX_SWAR_ONES));
    dm0 &= dm0 - 1;
    size_t rel;
    if (dm0) {
        rel = (size_t)(LEPTRIS_CTZ64(dm0) >> 3);
    } else {
        uint64_t dm1 = IDX_SWAR_ZEROMASK(w1 ^ (0x22ULL * IDX_SWAR_ONES));
        if (!dm1) return 0;
        rel = 8 + (size_t)(LEPTRIS_CTZ64(dm1) >> 3);
    }
    uint32_t fl = 0;
    const uint64_t amp = 0x26ULL * IDX_SWAR_ONES;
    const uint64_t sp20 = 0x20ULL * IDX_SWAR_ONES;
    uint64_t s = IDX_SWAR_ZEROMASK(w0 ^ amp) |
                 ((w0 - sp20) & ~w0 & IDX_SWAR_HIGHS) |
                 IDX_SWAR_ZEROMASK(w1 ^ amp) |
                 ((w1 - sp20) & ~w1 & IDX_SWAR_HIGHS);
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
    size_t rel;
    if (eq <= 6) {
        /* Short name whose value runs past the 16-byte window: the short
         * step already checked name and quote; the closing quote is in
         * w2 or w3. */
        if (((w0 >> ((eq + 1) * 8)) & 0xFFu) != '"') return 0;
        if (!idx_fast_name_ok(eq, w0)) return 0;
        uint64_t dm0 = IDX_SWAR_ZEROMASK(w0 ^ dq);
        dm0 &= dm0 - 1;
        uint64_t dm1 = IDX_SWAR_ZEROMASK(w1 ^ dq);
        if (dm0 || dm1) return 0;        /* short step would have taken it */
        uint64_t dm2 = IDX_SWAR_ZEROMASK(w2 ^ dq);
        if (dm2) {
            rel = 16 + (size_t)(LEPTRIS_CTZ64(dm2) >> 3);
        } else {
            uint64_t dm3 = IDX_SWAR_ZEROMASK(w3 ^ dq);
            if (!dm3) return 0;
            rel = 24 + (size_t)(LEPTRIS_CTZ64(dm3) >> 3);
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
        if (dm1) {
            rel = 8 + (size_t)(LEPTRIS_CTZ64(dm1) >> 3);
        } else {
            uint64_t dm2 = IDX_SWAR_ZEROMASK(w2 ^ dq);
            if (dm2) {
                rel = 16 + (size_t)(LEPTRIS_CTZ64(dm2) >> 3);
            } else {
                uint64_t dm3 = IDX_SWAR_ZEROMASK(w3 ^ dq);
                if (!dm3) return 0;
                rel = 24 + (size_t)(LEPTRIS_CTZ64(dm3) >> 3);
            }
        }
    }
    size_t vs = eq + 2;                  /* value start, relative to as */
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

static LEPTRIS_ALWAYS_INLINE size_t idx_fast_attr_run(LeptrisIndex* ix,
                            uint32_t tagidx, const char* buf, size_t len,
                            size_t pos) {
    LeptrisIndexAttr* a = ix->attrs + ix->nattrs;
    LeptrisIndexAttr* const aend = ix->attrs + ix->cattrs;
    size_t p = pos;
    while (len - p >= 17 && a < aend && buf[p] == ' ') {
        size_t np;
        if (idx_fast_attr_short(tagidx, buf, len, p, a, &np)) {
            a++;
            p = np;
            continue;
        }
        if (len - p >= 33 && idx_fast_attr_long(tagidx, buf, len, p, a, &np)) {
            a++;
            p = np;
            continue;
        }
        break;
    }
    ix->nattrs = (size_t)(a - ix->attrs);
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
                         size_t est) {
    if (need <= *cap) return 1;
    size_t ncap = *cap ? *cap : 16;
    while (ncap < need) {
        if (ncap > ((size_t)-1) / 2) return 0;
        ncap *= 2;
    }
    if (est > ncap && est <= ((size_t)-1) / elem) ncap = est;
    if (ncap > ((size_t)-1) / elem) return 0;
    void* p = realloc(*arr, ncap * elem);
    if (!p) return 0;
    *arr = p;
    *cap = ncap;
    return 1;
}

/* Find pat (plen bytes) in buf[from..len); returns the offset of the
 * match or -1. Used for the "-->", "?>" and "]]>" terminators. */
static long idx_find_seq(const char* buf, size_t len, size_t from,
                         const char* pat, size_t plen) {
    if (from >= len || plen == 0 || plen > len - from) return -1;
    const char* end = buf + len - plen;
    const char* p = buf + from;
    for (;;) {
        const char* hit = memchr(p, pat[0], (size_t)(end - p) + 1);
        if (!hit) return -1;
        if (memcmp(hit, pat, plen) == 0) return (long)(hit - buf);
        if (hit == end) return -1;
        p = hit + 1;
    }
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
        uint64_t h = idx_hash(ix->buf + ix->names[i].off, ix->names[i].len);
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
            idx_memeq(ix->buf + ix->names[id].off, q, qlen)) {
            *out_id = id;
            return 1;
        }
        s = (s + 1) & (ix->name_cap - 1);
    }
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
                long e = idx_find_seq(buf, len, p + 4, "-->", 3);
                if (e < 0) return LEPTRIS_ERROR_PARSE;
                p = (size_t)e + 3;
            } else if (c == '<' && p + 2 <= len && buf[p + 1] == '?') {
                long e = idx_find_seq(buf, len, p + 2, "?>", 2);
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

/* Scanner modes. FULL is the whole-document single-thread scan; the
 * three part modes scan a byte range of the document for the parallel
 * parser (see leptris_index_parse_parallel): */
#define IDX_PART_FULL 0  /* full document */
#define IDX_PART_HEAD 1  /* prolog + root start tag + children; root left open */
#define IDX_PART_MID  2  /* a run of complete root children */
#define IDX_PART_TAIL 3  /* a run of complete root children + root close + epilog */

static LeptrisStatus idx_scan_range(LeptrisIndex* ix, size_t start, size_t end,
                                    int mode, uint32_t rn_off, uint32_t rn_len) {
    const char* buf = ix->buf;
    size_t len = end;   /* every scan is bounded by the part's end offset;
                         * all offsets stay absolute into buf */
    size_t pos = start;
    int epilog = 0;     /* TAIL: the root close tag has been consumed */
    int is_full_head = (mode == IDX_PART_FULL || mode == IDX_PART_HEAD);
    if (is_full_head && len >= 3 && (unsigned char)buf[0] == 0xEF &&
        (unsigned char)buf[1] == 0xBB && (unsigned char)buf[2] == 0xBF)
        pos = 3;
    const size_t markup_start = is_full_head ? pos : (size_t)-1;

    IdxOpen* stack = NULL;
    size_t depth = 0, scap = 0;

#define IDX_FAIL_(st) do { free(stack); return (st); } while (0)
#define IDX_OWNER_AT(d) ((d) ? stack[(d) - 1].tag :                                   \
    ((mode == IDX_PART_MID || (mode == IDX_PART_TAIL && !epilog))                     \
         ? IDX_OWNER_ROOT : LEPTRIS_INDEX_NONE))
    const size_t rlen = end - start;
#define IDX_ENSURE_TAGS() do { \
    if (ix->ntags == ix->ctags && \
        !idx_grow_proj((void**)&ix->tags, &ix->ctags, ix->ntags + 1, \
                       sizeof(LeptrisIndexTag), \
                       idx_project(ix->ntags + 1, pos - start, rlen))) \
        IDX_FAIL_(LEPTRIS_ERROR_MEMORY); \
} while (0)
#define IDX_ENSURE_TEXTS() do { \
    if (ix->ntexts == ix->ctexts && \
        !idx_grow_proj((void**)&ix->texts, &ix->ctexts, ix->ntexts + 1, \
                       sizeof(LeptrisIndexText), \
                       idx_project(ix->ntexts + 1, pos - start, rlen))) \
        IDX_FAIL_(LEPTRIS_ERROR_MEMORY); \
} while (0)
#define IDX_ENSURE_ATTRS() do { \
    if (ix->nattrs == ix->cattrs && \
        !idx_grow_proj((void**)&ix->attrs, &ix->cattrs, ix->nattrs + 1, \
                       sizeof(LeptrisIndexAttr), \
                       idx_project(ix->nattrs + 1, pos - start, rlen))) \
        IDX_FAIL_(LEPTRIS_ERROR_MEMORY); \
} while (0)
#define IDX_ENSURE_MISCS() do { \
    if (ix->nmiscs == ix->cmiscs && \
        !idx_grow_proj((void**)&ix->miscs, &ix->cmiscs, ix->nmiscs + 1, \
                       sizeof(LeptrisIndexMisc), \
                       idx_project(ix->nmiscs + 1, pos - start, rlen))) \
        IDX_FAIL_(LEPTRIS_ERROR_MEMORY); \
} while (0)

    while (pos < len) {
        unsigned char c = (unsigned char)buf[pos];
        if (c != '<') {
            if (depth == 0) {
                if (is_full_head || (mode == IDX_PART_TAIL && epilog)) {
                    if (!idx_ws(c)) IDX_FAIL_(LEPTRIS_ERROR_PARSE);
                    pos++;
                    continue;
                }
                /* MID / TAIL before the root close: character data
                 * inside the root whose owner is the root (outside this
                 * chunk) — recorded with the root sentinel. */
                size_t tend = idx_find_lt(buf, len, pos);
                if (tend > pos) {
                    IDX_ENSURE_TEXTS();
                    LeptrisIndexText* t = &ix->texts[ix->ntexts++];
                    t->owner = IDX_OWNER_ROOT;
                    t->off = (uint32_t)pos;
                    t->len = (uint32_t)(tend - pos);
                    t->kind = LEPTRIS_INDEX_TEXT_CHARACTER;
                }
                pos = tend;
                continue;
            }
            size_t tend = idx_find_lt(buf, len, pos);
            if (tend > pos) {
                IDX_ENSURE_TEXTS();
                LeptrisIndexText* t = &ix->texts[ix->ntexts++];
                t->owner = stack[depth - 1].tag;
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
            long end = idx_find_seq(buf, len, pos + 2, "?>", 2);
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
                long end = idx_find_seq(buf, len, pos + 4, "-->", 3);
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
                if (depth == 0 &&
                    (is_full_head || (mode == IDX_PART_TAIL && epilog)))
                    IDX_FAIL_(LEPTRIS_ERROR_PARSE);
                long end = idx_find_seq(buf, len, pos + 9, "]]>", 3);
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
                if (depth != 0 || !is_full_head)
                    IDX_FAIL_(LEPTRIS_ERROR_PARSE);
                size_t after = pos;
                LeptrisStatus st = idx_scan_doctype(buf, len, pos, &after);
                if (st != LEPTRIS_OK) IDX_FAIL_(st);
                IDX_ENSURE_MISCS();
                LeptrisIndexMisc* m = &ix->miscs[ix->nmiscs++];
                m->kind = LEPTRIS_INDEX_MISC_DOCTYPE;
                m->owner = LEPTRIS_INDEX_NONE;
                m->off = (uint32_t)pos;
                m->len = (uint32_t)(after - pos);
                pos = after;
            } else {
                IDX_FAIL_(LEPTRIS_ERROR_PARSE);
            }
        } else if (c1 == '/') {
            /* End tag: compare the bytes directly against the expected
             * open-tag name (the stack top, or the pre-scanned root name
             * in the TAIL part) instead of scanning the name and then
             * comparing — the close name must be byte-identical, so a
             * mismatch fails at the same place either way. The byte
             * after the expected name must not be a name character (a
             * longer close name is a mismatch). */
            size_t ns = pos + 2;
            uint32_t want_off, want_len;
            if (depth == 0) {
                if (mode != IDX_PART_TAIL || epilog || rn_len == 0)
                    IDX_FAIL_(LEPTRIS_ERROR_PARSE);
                want_off = rn_off;
                want_len = rn_len;
            } else {
                want_off = stack[depth - 1].name_off;
                want_len = stack[depth - 1].name_len;
            }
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
            if (depth == 0) {
                ix->root_end_off = (uint32_t)(p + 1);
                epilog = 1;
                pos = p + 1;
                continue;
            }
            ix->tags[stack[depth - 1].tag].end_off = (uint32_t)(p + 1);
            depth--;
            pos = p + 1;
        } else {
            /* start tag */
            if (!idx_name_start(c1)) IDX_FAIL_(LEPTRIS_ERROR_PARSE);
            if (depth == 0) {
                if (is_full_head) {
                    if (ix->root != LEPTRIS_INDEX_NONE)
                        IDX_FAIL_(LEPTRIS_ERROR_PARSE); /* second document element */
                } else if (epilog) {
                    IDX_FAIL_(LEPTRIS_ERROR_PARSE); /* content after root close */
                }
            }
            size_t ns = pos + 1;
            size_t ne = idx_scan_name_end(buf, len, ns);
            uint32_t name_id = 0;
            if (!idx_intern(ix, (uint32_t)ns, (uint32_t)(ne - ns), &name_id))
                IDX_FAIL_(LEPTRIS_ERROR_MEMORY);
            uint32_t parent = depth ? stack[depth - 1].tag : LEPTRIS_INDEX_NONE;
            IDX_ENSURE_TAGS();
            uint32_t tagidx = (uint32_t)ix->ntags;
            {
                LeptrisIndexTag* tg = &ix->tags[ix->ntags++];
                tg->name_id = name_id;
                tg->parent = parent;
                tg->open_off = (uint32_t)pos;
                tg->end_off = 0;
            }
            if (depth == 0 && is_full_head) ix->root = tagidx;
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
#undef IDX_ENSURE_TAGS
#undef IDX_ENSURE_TEXTS
#undef IDX_ENSURE_ATTRS
#undef IDX_ENSURE_MISCS
#undef IDX_FAIL_

    int bad;
    switch (mode) {
    case IDX_PART_HEAD:
        bad = (depth != 1 || ix->root != 0);
        break;
    case IDX_PART_MID:
        bad = (depth != 0);
        break;
    case IDX_PART_TAIL:
        bad = (depth != 0 || !epilog);
        break;
    default:
        bad = (depth != 0 || ix->root == LEPTRIS_INDEX_NONE);
        break;
    }
    free(stack);
    return bad ? LEPTRIS_ERROR_PARSE : LEPTRIS_OK;
}

static LeptrisStatus idx_scan(LeptrisIndex* ix, size_t len) {
    return idx_scan_range(ix, 0, len, IDX_PART_FULL, 0, 0);
}

/* ------------------------------------------------------------------ */
/* Parse / free                                                        */
/* ------------------------------------------------------------------ */

LEPTRIS_API LeptrisStatus leptris_index_parse(const char* xml, size_t len,
                                              unsigned flags,
                                              LeptrisIndex** out) {
    if (out) *out = NULL;
    if (!xml || !out) return LEPTRIS_ERROR_NULL_ARG;
    if (flags & ~(LEPTRIS_PARSE_SKIP_DUP_DETECTION |
                  LEPTRIS_PARSE_SKIP_SOURCE_POSITIONS |
                  LEPTRIS_INDEX_BORROW_INPUT))
        return LEPTRIS_ERROR_INVALID_ARG;
    if (len > 0xFFFFFF00u) return LEPTRIS_ERROR_NOT_SUPPORTED;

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
    if (idx->buf_owned) free(idx->buf);
    free(idx);
}

/* ------------------------------------------------------------------ */
/* Parallel parse (leptris_index_parse_parallel)                      */
/* ------------------------------------------------------------------ */

/* Below this input size the pre-scan + thread hand-off does not pay
 * off; the single-thread path runs instead. */
#define IDX_PARALLEL_MIN_LEN (64u * 1024u)
#define IDX_PARALLEL_MAX_THREADS 16u

typedef struct IdxSplit {
    size_t* bounds;       /* offsets between document-element children */
    size_t nbounds, cbounds;
    uint32_t root_name_off, root_name_len;
    int root_selfclosed;
} IdxSplit;

static int idx_split_push(IdxSplit* sp, size_t off) {
    if (sp->nbounds == sp->cbounds) {
        size_t ncap = sp->cbounds ? sp->cbounds * 2 : 64;
        size_t* nb = (size_t*)realloc(sp->bounds, ncap * sizeof(size_t));
        if (!nb) return 0;
        sp->bounds = nb;
        sp->cbounds = ncap;
    }
    sp->bounds[sp->nbounds++] = off;
    return 1;
}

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

/* Lightweight pre-scan (no tables): finds the document element's name
 * and the offsets at which a depth-1 child element ends — the only
 * positions the parallel parser splits at, so every chunk boundary
 * falls between complete root children. Returns 1 when the document is
 * splittable enough to report (even with zero boundaries / self-closed
 * root); 0 means "fall back to the single-thread scan", which is also
 * how malformed input is reported. */
/* Root-content structural scan for the parallel pre-scan: 16-byte SIMD
 * blocks carry a tiny state machine (in-tag / quote / close-vs-open
 * tag); only the '<' '>' quote events of a block are iterated, so the
 * pre-scan's per-token cost is a bit-test rather than a libc call.
 * Records the depth-1 child boundaries and returns 1 when the root
 * closed cleanly (0 = fall back to the single-thread scan). */
static int idx_prescan_content(const char* buf, size_t len, size_t pos,
                               IdxSplit* sp) {
    size_t level = 1;
    int in_tag = 0, close_tag = 0;
    unsigned char quote = 0;
    size_t tag_start = 0;

    while (pos < len) {
        if (pos + 16 <= len) {
            const uint8_t* bp = (const uint8_t*)(buf + pos);
            uint32_t lt, gt, dq, sq;
#if defined(IDX_SIMD_SSE2)
            __m128i c = _mm_loadu_si128((const __m128i*)bp);
            lt = idx_mask16(_mm_cmpeq_epi8(c, _mm_set1_epi8('<')));
            gt = idx_mask16(_mm_cmpeq_epi8(c, _mm_set1_epi8('>')));
            dq = idx_mask16(_mm_cmpeq_epi8(c, _mm_set1_epi8('"')));
            sq = idx_mask16(_mm_cmpeq_epi8(c, _mm_set1_epi8('\'')));
#elif defined(IDX_SIMD_NEON)
            uint8x16_t c = vld1q_u8(bp);
            lt = idx_mask16(vceqq_u8(c, vdupq_n_u8('<')));
            gt = idx_mask16(vceqq_u8(c, vdupq_n_u8('>')));
            dq = idx_mask16(vceqq_u8(c, vdupq_n_u8('"')));
            sq = idx_mask16(vceqq_u8(c, vdupq_n_u8('\'')));
#else
            lt = gt = dq = sq = 0;
            for (uint32_t k = 0; k < 16; k++) {
                unsigned char ch = bp[k];
                if (ch == '<') lt |= 1u << k;
                else if (ch == '>') gt |= 1u << k;
                else if (ch == '"') dq |= 1u << k;
                else if (ch == '\'') sq |= 1u << k;
            }
#endif
            uint32_t ev = lt | gt | dq | sq;
            int jumped = 0;
            while (ev) {
                uint32_t b = (uint32_t)LEPTRIS_CTZ(ev);
                uint32_t bit = 1u << b;
                size_t q = pos + b;
                ev &= ev - 1u;
                if (!in_tag) {
                    if (!(lt & bit)) continue;
                    if (q + 1 >= len) return 0;
                    unsigned char c1 = (unsigned char)buf[q + 1];
                    if (c1 == '?') {
                        long e = idx_find_seq(buf, len, q + 2, "?>", 2);
                        if (e < 0) return 0;
                        pos = (size_t)e + 2;
                        jumped = 1;
                        break;
                    }
                    if (c1 == '!') {
                        if (len - q >= 4 && memcmp(buf + q, "<!--", 4) == 0) {
                            long e = idx_find_seq(buf, len, q + 4, "-->", 3);
                            if (e < 0) return 0;
                            pos = (size_t)e + 3;
                            jumped = 1;
                            break;
                        }
                        if (len - q >= 9 && memcmp(buf + q, "<![CDATA[", 9) == 0) {
                            long e = idx_find_seq(buf, len, q + 9, "]]>", 3);
                            if (e < 0) return 0;
                            pos = (size_t)e + 3;
                            jumped = 1;
                            break;
                        }
                        if (len - q >= 9 && memcmp(buf + q, "<!DOCTYPE", 9) == 0) {
                            size_t after = q;
                            if (idx_scan_doctype(buf, len, q, &after) != LEPTRIS_OK)
                                return 0;
                            pos = after;
                            jumped = 1;
                            break;
                        }
                        return 0;
                    }
                    if (c1 == '/') {
                        in_tag = 1;
                        close_tag = 1;
                        quote = 0;
                        tag_start = q;
                    } else {
                        if (!idx_name_start(c1)) return 0;
                        in_tag = 1;
                        close_tag = 0;
                        quote = 0;
                        tag_start = q;
                    }
                    continue;
                }
                if (dq & bit) {
                    if (quote == '"') quote = 0;
                    else if (!quote) quote = '"';
                } else if (sq & bit) {
                    if (quote == '\'') quote = 0;
                    else if (!quote) quote = '\'';
                } else if ((gt & bit) && !quote) {
                    in_tag = 0;
                    size_t after = q + 1;
                    if (close_tag) {
                        level--;
                        if (level == 0) return 1;   /* root closed */
                        if (level == 1 && !idx_split_push(sp, after)) return 0;
                    } else {
                        int selfclose = (q > tag_start && buf[q - 1] == '/');
                        if (selfclose) {
                            if (level == 1 && !idx_split_push(sp, after)) return 0;
                        } else {
                            level++;
                        }
                    }
                }
            }
            if (jumped) {
                in_tag = 0;
                close_tag = 0;
                quote = 0;
                continue;
            }
            pos += 16;
            continue;
        }
        /* scalar tail (and the portable path) */
        {
            unsigned char c = (unsigned char)buf[pos];
            if (!in_tag) {
                if (c != '<') {
                    pos++;
                    continue;
                }
                if (pos + 1 >= len) return 0;
                unsigned char c1 = (unsigned char)buf[pos + 1];
                if (c1 == '?') {
                    long e = idx_find_seq(buf, len, pos + 2, "?>", 2);
                    if (e < 0) return 0;
                    pos = (size_t)e + 2;
                    continue;
                }
                if (c1 == '!') {
                    if (len - pos >= 4 && memcmp(buf + pos, "<!--", 4) == 0) {
                        long e = idx_find_seq(buf, len, pos + 4, "-->", 3);
                        if (e < 0) return 0;
                        pos = (size_t)e + 3;
                        continue;
                    }
                    if (len - pos >= 9 && memcmp(buf + pos, "<![CDATA[", 9) == 0) {
                        long e = idx_find_seq(buf, len, pos + 9, "]]>", 3);
                        if (e < 0) return 0;
                        pos = (size_t)e + 3;
                        continue;
                    }
                    if (len - pos >= 9 && memcmp(buf + pos, "<!DOCTYPE", 9) == 0) {
                        size_t after = pos;
                        if (idx_scan_doctype(buf, len, pos, &after) != LEPTRIS_OK)
                            return 0;
                        pos = after;
                        continue;
                    }
                    return 0;
                }
                if (c1 == '/') {
                    in_tag = 1;
                    close_tag = 1;
                    quote = 0;
                    tag_start = pos;
                } else {
                    if (!idx_name_start(c1)) return 0;
                    in_tag = 1;
                    close_tag = 0;
                    quote = 0;
                    tag_start = pos;
                }
                pos++;
                continue;
            }
            if (quote) {
                if (c == quote) quote = 0;
            } else if (c == '"' || c == '\'') {
                quote = c;
            } else if (c == '>') {
                in_tag = 0;
                size_t after = pos + 1;
                if (close_tag) {
                    level--;
                    if (level == 0) return 1;
                    if (level == 1 && !idx_split_push(sp, after)) return 0;
                } else {
                    int selfclose = (pos > tag_start && buf[pos - 1] == '/');
                    if (selfclose) {
                        if (level == 1 && !idx_split_push(sp, after)) return 0;
                    } else {
                        level++;
                    }
                }
            }
            pos++;
        }
    }
    return 0;
}

static int idx_prescan(const char* buf, size_t len, IdxSplit* sp) {
    size_t pos = 0;
    if (len >= 3 && (unsigned char)buf[0] == 0xEF &&
        (unsigned char)buf[1] == 0xBB && (unsigned char)buf[2] == 0xBF)
        pos = 3;
    /* prolog: find the root start tag */
    for (;;) {
        if (pos >= len) return 0;
        unsigned char c = (unsigned char)buf[pos];
        if (c != '<') {
            if (!idx_ws(c)) return 0;
            pos++;
            continue;
        }
        if (pos + 1 >= len) return 0;
        unsigned char c1 = (unsigned char)buf[pos + 1];
        if (c1 == '?') {
            long e = idx_find_seq(buf, len, pos + 2, "?>", 2);
            if (e < 0) return 0;
            pos = (size_t)e + 2;
            continue;
        }
        if (c1 == '!') {
            if (len - pos >= 4 && memcmp(buf + pos, "<!--", 4) == 0) {
                long e = idx_find_seq(buf, len, pos + 4, "-->", 3);
                if (e < 0) return 0;
                pos = (size_t)e + 3;
                continue;
            }
            if (len - pos >= 9 && memcmp(buf + pos, "<!DOCTYPE", 9) == 0) {
                size_t after = pos;
                if (idx_scan_doctype(buf, len, pos, &after) != LEPTRIS_OK)
                    return 0;
                pos = after;
                continue;
            }
            return 0;
        }
        if (c1 == '/' || !idx_name_start(c1)) return 0;
        {
            size_t ns = pos + 1, ne = ns;
            while (ne < len && idx_name_char((unsigned char)buf[ne])) ne++;
            if (ne == ns) return 0;
            sp->root_name_off = (uint32_t)ns;
            sp->root_name_len = (uint32_t)(ne - ns);
            size_t p = ne;
            int selfclose = 0;
            if (!idx_skip_tag(buf, len, &p, &selfclose)) return 0;
            if (selfclose) {
                sp->root_selfclosed = 1;
                return 1;   /* empty root: nothing to split */
            }
            pos = p;
        }
        break;
    }
    return idx_prescan_content(buf, len, pos, sp);
}

/* Choose up to want-1 split boundaries closest to even byte targets. */
static size_t idx_pick_bounds(const IdxSplit* sp, size_t len, unsigned want,
                              size_t* out) {
    size_t chosen = 0, prev = 0, k = 0;
    for (unsigned j = 1; j < want; j++) {
        size_t target = (size_t)(((double)len * (double)j) / (double)want);
        while (k < sp->nbounds && sp->bounds[k] < target) k++;
        size_t idx = (k < sp->nbounds) ? k : sp->nbounds - 1;
        if (k > 0 && k < sp->nbounds &&
            (target - sp->bounds[k - 1]) < (sp->bounds[k] - target))
            idx = k - 1;
        while (idx < sp->nbounds && sp->bounds[idx] <= prev) idx++;
        if (idx >= sp->nbounds) break;
        out[chosen++] = sp->bounds[idx];
        prev = sp->bounds[idx];
        k = idx + 1;
    }
    return chosen;
}

typedef struct IdxPartJob {
    size_t start, end;
    int mode;
    uint32_t root_name_off, root_name_len;
    LeptrisIndex* part;
    LeptrisStatus st;
} IdxPartJob;

static void idx_run_job(IdxPartJob* j) {
    j->st = idx_scan_range(j->part, j->start, j->end, j->mode,
                           j->root_name_off, j->root_name_len);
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

static void idx_free_parts(LeptrisIndex** parts, unsigned nparts) {
    for (unsigned i = 0; i < nparts; i++) {
        if (parts[i]) {
            parts[i]->buf_owned = 0;   /* dst owns the shared buffer */
            leptris_index_free(parts[i]);
        }
    }
}

/* Concatenate the chunk tables into dst (exact-size arrays): tag
 * indices shift by the chunk base, chunk-local name ids remap through
 * a shared interner (document first-encounter order preserved), the
 * root sentinel / NONE parents resolve against the global root (tag 0,
 * the HEAD chunk's local root). */
static int idx_merge_parts(LeptrisIndex* dst, LeptrisIndex** parts,
                           unsigned nparts) {
    size_t ntags = 0, nattrs = 0, ntexts = 0, nmiscs = 0;
    for (unsigned p = 0; p < nparts; p++) {
        ntags += parts[p]->ntags;
        nattrs += parts[p]->nattrs;
        ntexts += parts[p]->ntexts;
        nmiscs += parts[p]->nmiscs;
    }
    if (ntags == 0 || ntags > 0xFFFFFFFFu || nattrs > 0xFFFFFFFFu ||
        ntexts > 0xFFFFFFFFu || nmiscs > 0xFFFFFFFFu)
        return 0;
    dst->tags = (LeptrisIndexTag*)malloc(ntags * sizeof(LeptrisIndexTag));
    if (!dst->tags) return 0;
    if (nattrs) {
        dst->attrs = (LeptrisIndexAttr*)malloc(nattrs * sizeof(LeptrisIndexAttr));
        if (!dst->attrs) return 0;
    }
    if (ntexts) {
        dst->texts = (LeptrisIndexText*)malloc(ntexts * sizeof(LeptrisIndexText));
        if (!dst->texts) return 0;
    }
    if (nmiscs) {
        dst->miscs = (LeptrisIndexMisc*)malloc(nmiscs * sizeof(LeptrisIndexMisc));
        if (!dst->miscs) return 0;
    }
    dst->ctags = ntags;
    dst->cattrs = nattrs;
    dst->ctexts = ntexts;
    dst->cmiscs = nmiscs;
    dst->ntags = dst->nattrs = dst->ntexts = dst->nmiscs = 0;
    dst->root = 0;
    const uint32_t root_tag = 0;
    uint32_t base = 0;
    for (unsigned p = 0; p < nparts; p++) {
        LeptrisIndex* part = parts[p];
        uint32_t* nmap = NULL;
        if (part->nnames) {
            nmap = (uint32_t*)malloc(part->nnames * sizeof(uint32_t));
            if (!nmap) return 0;
            for (size_t i = 0; i < part->nnames; i++) {
                uint32_t gid = 0;
                if (!idx_intern(dst, part->names[i].off, part->names[i].len,
                                &gid)) {
                    free(nmap);
                    return 0;
                }
                nmap[i] = gid;
            }
        }
        for (size_t t = 0; t < part->ntags; t++) {
            const LeptrisIndexTag* s = &part->tags[t];
            LeptrisIndexTag* d = &dst->tags[base + t];
            d->name_id = nmap ? nmap[s->name_id] : 0;
            if (s->parent == LEPTRIS_INDEX_NONE)
                d->parent = (p == 0) ? LEPTRIS_INDEX_NONE : root_tag;
            else
                d->parent = base + s->parent;
            d->open_off = s->open_off;
            d->end_off = s->end_off;
        }
        for (size_t a = 0; a < part->nattrs; a++) {
            LeptrisIndexAttr* d = &dst->attrs[dst->nattrs++];
            *d = part->attrs[a];
            d->owner = base + part->attrs[a].owner;
        }
        for (size_t x = 0; x < part->ntexts; x++) {
            LeptrisIndexText* d = &dst->texts[dst->ntexts++];
            *d = part->texts[x];
            if (d->owner == IDX_OWNER_ROOT) d->owner = root_tag;
            else d->owner = base + d->owner;
        }
        for (size_t m = 0; m < part->nmiscs; m++) {
            LeptrisIndexMisc* d = &dst->miscs[dst->nmiscs++];
            *d = part->miscs[m];
            if (d->owner == IDX_OWNER_ROOT) d->owner = root_tag;
            else if (d->owner != LEPTRIS_INDEX_NONE) d->owner = base + d->owner;
        }
        free(nmap);
        base += (uint32_t)part->ntags;
    }
    dst->ntags = ntags;
    /* The document element's end offset comes from the TAIL part's root
     * close tag (the HEAD part leaves the root open). */
    if (parts[nparts - 1]->root_end_off)
        dst->tags[root_tag].end_off = parts[nparts - 1]->root_end_off;
    return 1;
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
    if (len > 0xFFFFFF00u) return LEPTRIS_ERROR_NOT_SUPPORTED;
    if (n_threads <= 1 || len < IDX_PARALLEL_MIN_LEN)
        return leptris_index_parse(xml, len, flags, out);
    if (n_threads > IDX_PARALLEL_MAX_THREADS)
        n_threads = IDX_PARALLEL_MAX_THREADS;

    IdxSplit sp;
    memset(&sp, 0, sizeof(sp));
    int ok = idx_prescan(xml, len, &sp);
    if (!ok || sp.root_selfclosed || sp.nbounds == 0) {
        free(sp.bounds);
        return leptris_index_parse(xml, len, flags, out);
    }
    size_t bounds[IDX_PARALLEL_MAX_THREADS];
    size_t nb = idx_pick_bounds(&sp, len, n_threads, bounds);
    free(sp.bounds);
    if (nb == 0) return leptris_index_parse(xml, len, flags, out);
    unsigned nparts = (unsigned)nb + 1u;

    LeptrisIndex* dst = (LeptrisIndex*)calloc(1, sizeof(*dst));
    if (!dst) return LEPTRIS_ERROR_MEMORY;
    dst->root = LEPTRIS_INDEX_NONE;
    if (flags & LEPTRIS_INDEX_BORROW_INPUT) {
        dst->buf = (char*)xml;
        dst->buf_owned = 0;
    } else {
        /* Allocated now; the copy itself runs on the calling thread after
         * the workers are launched — they scan the caller's bytes (same
         * offsets), so the copy overlaps the chunk scans. */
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
    memset(jobs, 0, sizeof(jobs));
    memset(parts, 0, sizeof(parts));
    int oom = 0;
    for (unsigned i = 0; i < nparts; i++) {
        LeptrisIndex* part = (LeptrisIndex*)calloc(1, sizeof(*part));
        if (!part) {
            oom = 1;
            break;
        }
        /* Workers scan the caller's bytes (identical offsets to the copy
         * dst->buf receives on the calling thread); merge interns names
         * against dst->buf once the copy is complete. */
        part->buf = (char*)xml;
        part->buf_len = len;
        part->buf_owned = 0;
        part->root = LEPTRIS_INDEX_NONE;
        parts[i] = part;
        jobs[i].start = (i == 0) ? 0 : bounds[i - 1];
        jobs[i].end = (i == nparts - 1) ? len : bounds[i];
        jobs[i].mode = (i == 0) ? IDX_PART_HEAD
                                : (i == nparts - 1 ? IDX_PART_TAIL
                                                   : IDX_PART_MID);
        jobs[i].root_name_off = sp.root_name_off;
        jobs[i].root_name_len = sp.root_name_len;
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
    if (dst->buf_owned) {
        if (len) memcpy(dst->buf, xml, len);
        dst->buf[len] = '\0';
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
    if (dst->buf_owned) {
        if (len) memcpy(dst->buf, xml, len);
        dst->buf[len] = '\0';
    }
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
    if (dst->buf_owned) {
        if (len) memcpy(dst->buf, xml, len);
        dst->buf[len] = '\0';
    }
    for (unsigned i = 0; i < nparts; i++) idx_run_job(&jobs[i]);
#endif

    LeptrisStatus st = LEPTRIS_OK;
    for (unsigned i = 1; i < nparts; i++) {
        if (jobs[i].st != LEPTRIS_OK) {
            st = jobs[i].st;
            break;
        }
    }
    if (st == LEPTRIS_OK && jobs[0].st != LEPTRIS_OK) st = jobs[0].st;
    if (st != LEPTRIS_OK) {
        idx_free_parts(parts, nparts);
        leptris_index_free(dst);
        return st;
    }
    if (!idx_merge_parts(dst, parts, nparts)) {
        idx_free_parts(parts, nparts);
        leptris_index_free(dst);
        return LEPTRIS_ERROR_MEMORY;
    }
    idx_free_parts(parts, nparts);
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
    return idx->buf + idx->names[name_id].off;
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
 * binary search; open_off is strictly increasing). */
static size_t idx_subtree_end(const LeptrisIndex* idx, uint32_t tag) {
    uint32_t end = idx->tags[tag].end_off;
    size_t lo = (size_t)tag + 1, hi = idx->ntags;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (idx->tags[mid].open_off < end) lo = mid + 1;
        else hi = mid;
    }
    return lo;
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
    if (idx->buf_owned) b += idx->buf_len + 1;
    return b;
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
        if (t->owner < tag || t->owner >= end) continue;
        if (t->kind == LEPTRIS_INDEX_TEXT_CDATA) {
            for (size_t k = 0; k < t->len; k++)
                idx_str_putc(&s, idx->buf[t->off + k]);
        } else {
            idx_append_decoded(&s, idx->buf + t->off, t->len);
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
            long end = idx_find_seq(buf, len, pos + 2, "?>", 2);
            if (end < 0) STR_FAIL_(LEPTRIS_ERROR_PARSE);
            pos = (size_t)end + 2;
        } else if (c1 == '!') {
            if (len - pos >= 4 && memcmp(buf + pos, "<!--", 4) == 0) {
                long end = idx_find_seq(buf, len, pos + 4, "-->", 3);
                if (end < 0) STR_FAIL_(LEPTRIS_ERROR_PARSE);
                pos = (size_t)end + 3;
            } else if (len - pos >= 9 && memcmp(buf + pos, "<![CDATA[", 9) == 0) {
                if (depth == 0) STR_FAIL_(LEPTRIS_ERROR_PARSE);
                long end = idx_find_seq(buf, len, pos + 9, "]]>", 3);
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

LEPTRIS_API LeptrisStatus leptris_index_stream_eval(const char* xml,
                                                    size_t len,
                                                    const char* xpath,
                                                    LeptrisIndexValue* out) {
    if (!xml || !xpath || !out) return LEPTRIS_ERROR_NULL_ARG;
    memset(out, 0, sizeof(*out));
    if (len > 0xFFFFFF00u) return LEPTRIS_ERROR_NOT_SUPPORTED;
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
        LeptrisStatus st = idx_stream_scan(xml, len, path.name, path.len,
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
        LeptrisStatus st = idx_stream_scan(xml, len, path.name, path.len,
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
        LeptrisStatus st = idx_stream_scan(xml, len, path.name, path.len,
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

