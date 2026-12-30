/* common/simd_text.c — scalar implementations + dispatch (TODO 175).
 *
 * The scalar path is always compiled and is the fallback. ISA-specific
 * implementations live in simd_text_avx2.c (compiled with -mavx2 on
 * x86) and simd_text_neon.c (compiled on aarch64 where NEON is
 * baseline). Dispatch happens once per call site chain via the
 * resolved function pointers below.
 */
#include "simd_text.h"
#include "cpu.h"

#include <string.h>

/* ---- Scalar implementations ------------------------------------------- */

static int contains_scalar(const char* s, size_t len, char c) {
    /* Short inputs: inline loop beats memchr's ~10ns call setup
     * (finding from TODO 174). Long inputs: libc memchr is
     * vectorized and unbeatable. */
    if (len <= 16) {
        const char* p = s;
        const char* end = s + len;
        while (p < end) {
            if (*p == c) return 1;
            p++;
        }
        return 0;
    }
    return memchr(s, c, len) != NULL;
}

static ptrdiff_t find_scalar(const char* s, size_t len, char c) {
    const char* hit = (const char*)memchr(s, c, len);
    return hit ? (hit - s) : -1;
}

static ptrdiff_t find3_scalar(const char* s, size_t len,
                               char c0, char c1, char c2) {
    if (len < 3) return -1;
    /* Anchor on first char via memchr, verify the pair. */
    size_t i = 0;
    while (i + 2 < len) {
        const char* hit = (const char*)memchr(s + i, c0, len - 2 - i);
        if (!hit) return -1;
        size_t pos = (size_t)(hit - s);
        if (s[pos + 1] == c1 && s[pos + 2] == c2) return (ptrdiff_t)pos;
        i = pos + 1;
    }
    return -1;
}

/* Scalar UTF-8 DFA — the always-available fallback (and the oracle
 * the SIMD cores are pinned against). Moved from the parser's
 * dp_utf8_valid (#1842 A5). The core reports WHERE: the byte offset
 * of the lead byte of the first malformed sequence, or (size_t)-1
 * when the whole run is valid (#2293 — the reject's diagnostic needs
 * the offset; the verdict wrappers below keep the accept/reject
 * contract the cores and the specs pin). */
#define LEPTRIS_UTF8_BAD_OFFSET_NONE ((size_t)-1)

static size_t utf8_bad_offset(const unsigned char* p, size_t len) {
    size_t i = 0;
    /* ASCII fast path: 8 bytes per iteration. The DFA below runs
     * only when a high byte is present; ordinary documents pay one
     * memory-bandwidth pass. */
    while (i + 8 <= len) {
        uint64_t w;
        memcpy(&w, p + i, 8);
        if (w & UINT64_C(0x8080808080808080)) break;
        i += 8;
    }
    while (i < len && p[i] < 0x80) i++;
    while (i < len) {
        unsigned c = p[i];
        if (c < 0x80) {
            i++;
            continue;
        }
        size_t n;
        unsigned lo = 0x80;
        unsigned hi = 0xBF;
        if (c >= 0xC2 && c <= 0xDF) {
            n = 1;
        } else if (c >= 0xE0 && c <= 0xEF) {
            n = 2;
            if (c == 0xE0) lo = 0xA0;
            else if (c == 0xED) hi = 0x9F;
        } else if (c >= 0xF0 && c <= 0xF4) {
            n = 3;
            if (c == 0xF0) lo = 0x90;
            else if (c == 0xF4) hi = 0x8F;
        } else {
            return i;   /* stray continuation, overlong lead, > U+10FFFF */
        }
        /* A truncated tail: the lead byte is where the sequence broke. */
        if (len - i <= n) return i;
        if (p[i + 1] < lo || p[i + 1] > hi) return i;
        for (size_t k = 2; k <= n; k++) {
            if (p[i + k] < 0x80 || p[i + k] > 0xBF) return i;
        }
        i += n + 1;
    }
    return LEPTRIS_UTF8_BAD_OFFSET_NONE;
}

int leptris_utf8_valid_scalar(const char* s_, size_t len) {
    return utf8_bad_offset((const unsigned char*)s_, len) ==
           LEPTRIS_UTF8_BAD_OFFSET_NONE;
}

/* #2293: the offset of the first malformed UTF-8 sequence — the
 * scalar oracle's answer, for the diagnostic of a reject any core
 * issued. (size_t)-1 when the run validates (a caller that reaches
 * this only after a reject treats that as "offset unknown"). Cold by
 * construction: it runs once per FAILED parse, never on the happy
 * path. */
size_t leptris_utf8_invalid_offset(const char* s, size_t len) {
    return utf8_bad_offset((const unsigned char*)s, len);
}

/* #2132 scalar census anchor: copy + the three ANY-flags. Same
 * conservative control rule as the ISA cores (any byte < 0x20 — no
 * false negatives for the tab/LF/CR trio the parser keys on). Also
 * the exported oracle the cross-arch equivalence specs pin against. */
void leptris_copy_census_scalar(char* dst, const char* src, size_t len,
                                int* saw_high, int* amp_any,
                                int* ctlws_any) {
    int h = 0, a = 0, w = 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char ch = (unsigned char)src[i];
        dst[i] = (char)ch;
        if (ch >= 0x80) h = 1;
        if (ch == '&') a = 1;
        if (ch < 0x20) w = 1;
    }
    *saw_high = h;
    *amp_any = a;
    *ctlws_any = w;
}

void leptris_copy_census_cr_scalar(char* dst, const char* src, size_t len,
                                   int* saw_high, int* amp_any,
                                   int* ctlws_any, int* cr_any) {
    int h = 0, a = 0, w = 0, cr = 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char ch = (unsigned char)src[i];
        dst[i] = (char)ch;
        if (ch >= 0x80) h = 1;
        if (ch == '&') a = 1;
        if (ch < 0x20) {
            w = 1;
            if (ch == '\r') cr = 1;
        }
    }
    *saw_high = h;
    *amp_any = a;
    *ctlws_any = w;
    *cr_any = cr;
}

/* #2569 scalar oracle (and tail anchor of the ISA cores): copy and
 * report whether the span is clean of the text-mode escapes. On a
 * hit the copy stops — dst is unspecified on return 0 (callers
 * overwrite the span with the escape emitter). */
int leptris_copy_text_clean_scalar(char* dst, const char* src, size_t len) {
    for (size_t i = 0; i < len; i++) {
        char ch = src[i];
        dst[i] = ch;
        if (ch == '&' || ch == '<' || ch == '>' || ch == '\r') return 0;
    }
    return 1;
}

/* ---- Dispatch ---------------------------------------------------------- */

/* Resolved pointer — initialized on first use (thread-safe enough:
 * racing threads write identical values; the store is idempotent). */
static int (*g_contains_fn)(const char*, size_t, char) = NULL;
static ptrdiff_t (*g_find3_fn)(const char*, size_t, char, char, char) = NULL;
static size_t (*g_count_fn)(const char*, size_t, char) = NULL;
static void (*g_count3_fn)(const char*, size_t, char, char, char,
                           size_t*, size_t*, size_t*) = NULL;
static void (*g_count3_high_fn)(const char*, size_t, char, char, char,
                                size_t*, size_t*, size_t*,
                                int*, size_t*, size_t*) = NULL;
static void (*g_copy3_fn)(char*, const char*, size_t, char, char, char,
                          size_t*, size_t*, size_t*) = NULL;
static void (*g_copy_census_fn)(char*, const char*, size_t,
                                int*, int*, int*) = NULL;
static void (*g_copy_census_cr_fn)(char*, const char*, size_t,
                                   int*, int*, int*, int*) = NULL;
static int (*g_copy_text_clean_fn)(char*, const char*, size_t) = NULL;
static int (*g_utf8_fn)(const char*, size_t) = NULL;
static ptrdiff_t (*g_scan_run_fn)(const char*, size_t, char, char, char,
                                  int*, int*, int*) = NULL;
static ptrdiff_t (*g_pristine_fn)(const char*, size_t, char,
                                  int*, int*, int*) = NULL;

/* #1842: one pass, three byte classes — the direct parser's text path
 * (find '<', flag '&'/CR) drops its 48-byte inline loop and up to
 * three per-run memchr calls for this. #2545: the same pass reports
 * whether ']' occurs before the term (saw_rb), the ']]>' WFC probe's
 * presence gate. */
static ptrdiff_t scan_run_scalar(const char* s, size_t len, char term,
                                 char f1, char f2,
                                 int* saw_f1, int* saw_f2, int* saw_rb) {
    int a = 0, b = 0, c = 0;
    const char* p = s;
    const char* end = s + len;
    while (p < end) {
        char ch = *p;
        if (ch == term) break;
        a |= (ch == f1);
        b |= (ch == f2);
        c |= (ch == ']');
        p++;
    }
    *saw_f1 = a;
    *saw_f2 = b;
    if (saw_rb) *saw_rb = c;
    return (p < end) ? (ptrdiff_t)(p - s) : -1;
}

static size_t count_scalar(const char* s, size_t len, char c) {
    size_t n = 0;
    const char* p = s;
    const char* end = s + len;
    while (p < end) {
        const char* hit = (const char*)memchr(p, c, (size_t)(end - p));
        if (!hit) break;
        n++;
        p = hit + 1;
    }
    return n;
}

/* TODO.concurrency/08: resolved at library load (constructors are
 * supported by ELF, Mach-O and MSVC) — the old lazy "if (!fn)
 * dispatch_init()" pattern raced when two threads hit the same
 * entry point on first call. */
static void dispatch_init(void);
int leptris_utf8_valid_scalar(const char* s, size_t len);
int leptris_utf8_valid_avx2(const char* s, size_t len);
int leptris_utf8_valid_neon(const char* s, size_t len);
void leptris_text_count3_high_avx2(const char* s, size_t len,
                                   char c0, char c1, char c2,
                                   size_t* n0, size_t* n1, size_t* n2,
                                   int* saw_high, size_t* amp_count,
                                   size_t* valws_count);
static void count3_high_scalar(const char* s, size_t len,
                               char c0, char c1, char c2,
                               size_t* n0, size_t* n1, size_t* n2,
                               int* saw_high, size_t* amp_count,
                               size_t* valws_count);
static ptrdiff_t pristine_scalar(const char* s, size_t len, char term,
                                 int* saw_f1, int* saw_f2, int* saw_rb);

#if defined(_MSC_VER)
#  pragma section(".CRT$XCU", read)
static void leptris_simd_dispatch_ctor(void);
__declspec(allocate(".CRT$XCU")) void (*leptris_simd_dispatch_ctor_ptr)(void) = leptris_simd_dispatch_ctor;
static void leptris_simd_dispatch_ctor(void)
#else
__attribute__((constructor))
static void leptris_simd_dispatch_ctor(void)
#endif
{
    dispatch_init();
}

static void dispatch_init(void) {
    leptris_cpu_level lvl = leptris_cpu_detect();
#if defined(LEPTRIS_ARCH_X86) && defined(LEPTRIS_HAS_AVX2_BUILD)
    if (lvl >= LEPTRIS_CPU_AVX2) {
        g_contains_fn = leptris_text_contains_avx2;
        g_find3_fn = leptris_text_find3_avx2;
        g_count_fn = leptris_text_count_char_avx2;
        g_count3_high_fn = leptris_text_count3_high_avx2;
        g_copy_census_fn = leptris_copy_census_avx2;
        g_copy_census_cr_fn = leptris_copy_census_cr_avx2;
        g_copy_text_clean_fn = leptris_copy_text_clean_avx2;
        g_scan_run_fn = leptris_text_scan_run_avx2;
        g_pristine_fn = leptris_text_scan_run_pristine_avx2;
        g_utf8_fn = leptris_utf8_valid_avx2;
        return;
    }
#endif
#if defined(LEPTRIS_ARCH_ARM) && defined(__aarch64__)
    if (lvl >= LEPTRIS_CPU_NEON) {
        g_contains_fn = leptris_text_contains_neon;
        g_find3_fn = leptris_text_find3_neon;
        g_count_fn = leptris_text_count_char_neon;
        g_count3_fn = leptris_text_count3_neon;
        g_count3_high_fn = leptris_text_count3_high_neon;
        g_copy3_fn = leptris_copy_count3_neon;
        g_copy_census_fn = leptris_copy_census_neon;
        g_copy_census_cr_fn = leptris_copy_census_cr_neon;
        g_copy_text_clean_fn = leptris_copy_text_clean_neon;
        g_scan_run_fn = leptris_text_scan_run_neon;
        g_pristine_fn = leptris_text_scan_run_pristine_neon;
        g_utf8_fn = leptris_utf8_valid_neon;
        return;
    }
#endif
    (void)lvl;
    g_contains_fn = contains_scalar;
    g_find3_fn = find3_scalar;
    g_count_fn = count_scalar;
    g_count3_high_fn = count3_high_scalar;
    g_copy_census_fn = leptris_copy_census_scalar;
    g_copy_census_cr_fn = leptris_copy_census_cr_scalar;
    g_copy_text_clean_fn = leptris_copy_text_clean_scalar;
    g_scan_run_fn = scan_run_scalar;
    g_pristine_fn = pristine_scalar;
    g_utf8_fn = leptris_utf8_valid_scalar;
}

/* Scalar kernel: one byte loop counts all three chars and detects
 * high bytes (host shapes without a count3 SIMD kernel — x86/AVX2
 * builds have none today). Assigned by dispatch_init so the
 * constructor fully initializes the slot on every arch: the lazy
 * if-NULL re-dispatch raced under TSan when two threads hit the
 * same entry on first call (TODO.concurrency/08 discipline). */
static void count3_high_scalar(const char* s, size_t len,
                               char c0, char c1, char c2,
                               size_t* n0, size_t* n1, size_t* n2,
                               int* saw_high, size_t* amp_count,
                               size_t* valws_count) {
    size_t a = 0, b = 0, c = 0;
    int h = 0;
    size_t amp = 0, vws = 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char ch = (unsigned char)s[i];
        if (ch == (unsigned char)c0) a++;
        if (ch == (unsigned char)c1) b++;
        if (ch == (unsigned char)c2) c++;
        if (ch & 0x80) h = 1;
        if (ch == '&') amp++;
        if (ch == 9 || ch == 10 || ch == 13) vws++;
    }
    *n0 = a;
    *n1 = b;
    *n2 = c;
    *saw_high = h;
    *amp_count = amp;
    *valws_count = vws;
}

void leptris_text_count3_high(const char* s, size_t len,
                              char c0, char c1, char c2,
                              size_t* n0, size_t* n1, size_t* n2,
                              int* saw_high, size_t* amp_count,
                              size_t* valws_count) {
    if (!g_count3_high_fn) dispatch_init();
    if (!g_count3_high_fn) g_count3_high_fn = count3_high_scalar;
    g_count3_high_fn(s, len, c0, c1, c2, n0, n1, n2, saw_high,
                     amp_count, valws_count);
}

int leptris_text_contains(const char* s, size_t len, char c) {
    if (!g_contains_fn) dispatch_init();
    return g_contains_fn(s, len, c);
}

ptrdiff_t leptris_text_find(const char* s, size_t len, char c) {
    return find_scalar(s, len, c);
}

ptrdiff_t leptris_text_find3(const char* s, size_t len,
                             char c0, char c1, char c2) {
    if (!g_find3_fn) dispatch_init();
    return g_find3_fn(s, len, c0, c1, c2);
}

size_t leptris_text_count_char(const char* s, size_t len, char c) {
    if (!g_count_fn) dispatch_init();
    return g_count_fn(s, len, c);
}

void leptris_text_count3(const char* s, size_t len,
                        char c0, char c1, char c2,
                        size_t* n0, size_t* n1, size_t* n2) {
    /* Single memory pass, three counters — the parser's sizing
     * pre-scan walks the document once instead of three times
     * (TODO 184: at 884 KB that is 1.7 MB of avoided L2/DRAM
     * traffic per parse). Falls back to three count_char calls
     * where no SIMD path is compiled. */
    if (g_count3_fn) {
        g_count3_fn(s, len, c0, c1, c2, n0, n1, n2);
        return;
    }
    *n0 = leptris_text_count_char(s, len, c0);
    *n1 = leptris_text_count_char(s, len, c1);
    *n2 = leptris_text_count_char(s, len, c2);
}

void leptris_copy_count3(char* dst, const char* src, size_t len,
                        char c0, char c1, char c2,
                        size_t* n0, size_t* n1, size_t* n2) {
    if (!g_copy3_fn) dispatch_init();
    if (g_copy3_fn) {
        g_copy3_fn(dst, src, len, c0, c1, c2, n0, n1, n2);
        return;
    }
    /* Fallback = exactly the pre-fusion behavior: memcpy + count. */
    memcpy(dst, src, len);
    leptris_text_count3(src, len, c0, c1, c2, n0, n1, n2);
}

int leptris_utf8_valid(const char* s, size_t len) {
    if (!g_utf8_fn) dispatch_init();
    if (!g_utf8_fn) g_utf8_fn = leptris_utf8_valid_scalar;
    return g_utf8_fn(s, len);
}

void leptris_copy_census(char* dst, const char* src, size_t len,
                         int* saw_high, int* amp_any, int* ctlws_any) {
    if (!g_copy_census_fn) dispatch_init();
    if (!g_copy_census_fn) g_copy_census_fn = leptris_copy_census_scalar;
    g_copy_census_fn(dst, src, len, saw_high, amp_any, ctlws_any);
}

void leptris_copy_census_cr(char* dst, const char* src, size_t len,
                            int* saw_high, int* amp_any, int* ctlws_any,
                            int* cr_any) {
    if (!g_copy_census_cr_fn) dispatch_init();
    if (!g_copy_census_cr_fn) g_copy_census_cr_fn = leptris_copy_census_cr_scalar;
    g_copy_census_cr_fn(dst, src, len, saw_high, amp_any, ctlws_any, cr_any);
}

int leptris_copy_text_clean(char* dst, const char* src, size_t len) {
    if (!g_copy_text_clean_fn) dispatch_init();
    if (!g_copy_text_clean_fn)
        g_copy_text_clean_fn = leptris_copy_text_clean_scalar;
    return g_copy_text_clean_fn(dst, src, len);
}

ptrdiff_t leptris_text_scan_run(const char* s, size_t len, char term,
                                char f1, char f2,
                                int* saw_f1, int* saw_f2, int* saw_rb) {
    if (!g_scan_run_fn) dispatch_init();
    return g_scan_run_fn(s, len, term, f1, f2, saw_f1, saw_f2, saw_rb);
}

/* leptris#2033 round 2: the census-gated term-only scan. For
 * documents whose count3_high pre-scan proved zero '&' and zero
 * tab/LF/CR, the f1/f2 accumulator chains are dead weight — the
 * flags are constant 0 by census, so the vector loop carries ONLY
 * the term compare and the no-term tail returns immediately (the
 * round-1 rescan penalty cannot occur: the census answered the
 * flags). Arch kernels live in their own TUs. #2545: the ']'
 * presence gate (saw_rb) rides the same loop — one branch-free
 * compare against the term compare, no per-run memchr. */
static ptrdiff_t pristine_scalar(const char* s, size_t len, char term,
                                 int* saw_f1, int* saw_f2, int* saw_rb) {
    const char* p = s;
    const char* end = s + len;
    int c = 0;
    while (p < end) {
        if (*p == term) {
            *saw_f1 = 0;
            *saw_f2 = 0;
            if (saw_rb) *saw_rb = c;
            return (ptrdiff_t)(p - s);
        }
        c |= (*p == ']');
        p++;
    }
    *saw_f1 = 0;
    *saw_f2 = 0;
    if (saw_rb) *saw_rb = c;
    return -1;
}

/* #2039: routed through the RUNTIME cpu level like every other
 * kernel — the compile-time-only gate ran the AVX2 binary on CPUs
 * that cannot execute it (Rosetta/QEMU report AVX2 in CPUID and
 * SIGILL on first use; pre-Haswell x86_64 has none at all). The
 * dispatch verdict already carries the execute-canary verdict from
 * cpu.c. */
ptrdiff_t leptris_text_scan_run_pristine(const char* s, size_t len,
                                         char term,
                                         int* saw_f1, int* saw_f2,
                                         int* saw_rb) {
    if (!g_pristine_fn) dispatch_init();
    if (!g_pristine_fn) g_pristine_fn = pristine_scalar;
    return g_pristine_fn(s, len, term, saw_f1, saw_f2, saw_rb);
}

/* ---- Structural span scan (TODO 193 Phase 1) ---- */

unsigned char leptris_dp_class_table[256];
/* One-time fill (no constructor attribute — MSVC rejects it):
 * explicit markers for the structural bytes, WS for the whole
 * c <= ' ' range (controls included — pass 2 treats non-whitespace
 * controls as ordinary scan bytes, matching the single-pass
 * parser), 0 elsewhere. Benign duplicate fills write identical
 * values; the flag keeps it one-pass in practice. */
void leptris_dp_class_table_init(void) {
    static volatile int done = 0;
    if (done) return;
    for (int i = 0; i <= ' '; i++) leptris_dp_class_table[i] = DPSCAN_WS;
    leptris_dp_class_table['<']  = DPSCAN_LT;
    leptris_dp_class_table['>']  = DPSCAN_GT;
    leptris_dp_class_table['/']  = DPSCAN_SLASH;
    leptris_dp_class_table['=']  = DPSCAN_EQ;
    leptris_dp_class_table['\''] = DPSCAN_QUOTE_S;
    leptris_dp_class_table['"']  = DPSCAN_QUOTE_D;
    leptris_dp_class_table['&']  = DPSCAN_AMP;
    done = 1;
}

static size_t scan_events_scalar(const char* buf, size_t len,
                                 LeptrisScanEvent* out, size_t max) {
    leptris_dp_class_table_init();
    size_t n = 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char cls = leptris_dp_class_table[(unsigned char)buf[i]];
        if (cls) {
            if (n >= max) return max;
            out[n].offset = (uint32_t)i;
            out[n].cls = cls;
            n++;
        }
    }
    return n;
}

static size_t (*g_scan_fn)(const char*, size_t, LeptrisScanEvent*, size_t) = NULL;

size_t leptris_text_scan_events(const char* buf, size_t len,
                               LeptrisScanEvent* out, size_t max) {
    leptris_dp_class_table_init();
    if (!g_scan_fn) {
        g_scan_fn = scan_events_scalar;
#if defined(LEPTRIS_ARCH_ARM) && defined(__aarch64__)
        if (leptris_cpu_detect() >= LEPTRIS_CPU_NEON) {
            g_scan_fn = leptris_text_scan_events_neon;
        }
#endif
    }
    return g_scan_fn(buf, len, out, max);
}
