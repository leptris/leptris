// test/common/test_simd_text.cpp — AOT SIMD text scan specs (TODO 175).
//
// Exercises leptris_text_contains / find / find3 across lengths 0..80
// (straddling the 16/32-byte SIMD chunk boundaries and the scalar
// fallback thresholds), plus the CPU-level detection.

#include <gtest/gtest.h>

extern "C" {
#include "simd_text.h"
#include "cpu.h"
}

/* leptris#2279: the direct parser's SWAR word helpers (header inline;
 * C++ linkage is fine — nothing here needs its symbol). */
#include "../../src/leptris/flat/dp_swar.h"

#include <cstring>
#include <string>
#include <vector>

namespace {

/* Load 16 bytes into four words exactly as memcpy would on a machine of
 * the given byte order — the big-endian arm is what the s390x leg's
 * words look like, so the boundary conversion runs on every host. */
static void load_words(const unsigned char* s, int be, uint32_t* w) {
    for (int i = 0; i < 4; i++) {
        const unsigned char* p = s + 4 * i;
        w[i] = be ? ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
                      ((uint32_t)p[2] << 8) | (uint32_t)p[3]
                  : (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
                      ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
    }
}

static uint32_t scalar_lanes(const unsigned char* s, int n, uint8_t c) {
    uint32_t m = 0;
    for (int i = 0; i < n; i++) m |= (uint32_t)(s[i] == c) << i;
    return m;
}

static int scalar_first(uint32_t m, size_t len) {
    for (size_t i = 0; i < len; i++)
        if (m & (1u << i)) return (int)i;
    return -1;
}

/* The colon lane probe (dp_colon_probe) in the direct parser rests on
 * these: every byte at every position, in both loading orders, with the
 * first-within-len derivation checked for every len. The first cut
 * hand-reversed the big-endian nibble and broke every prefixed name on
 * the s390x leg while green on every little-endian host. */
TEST(SwarLanes, ColonLanesMatchTheScalarOracleInBothByteOrders) {
    for (int be = 0; be <= 1; be++) {
        for (int b = 0; b < 256; b++) {
            for (int k = 0; k < 16; k++) {
                unsigned char s[32];
                memset(s, 'a', sizeof s);
                s[k] = (unsigned char)b;
                uint32_t w[4];
                load_words(s, be, w);
                for (int n : {2, 4}) {
                    uint32_t lanes = dp_swar_lanes(w, n, ':', be);
                    uint32_t want = scalar_lanes(s, n * 4, ':');
                    ASSERT_EQ(lanes, want)
                        << "be=" << be << " byte=" << b << " at " << k
                        << " n=" << n;
                    for (size_t len = 0; len <= (size_t)(n * 4); len++) {
                        EXPECT_EQ(dp_swar_lane_first(lanes, len),
                                  scalar_first(lanes, len))
                            << "first: be=" << be << " byte=" << b
                            << " at " << k << " len=" << len;
                    }
                }
            }
        }
    }
}

TEST(SwarLanes, SeveralColonsPickTheFirstWithinTheName) {
    for (int be = 0; be <= 1; be++) {
        unsigned char s[32];
        memset(s, 'a', sizeof s);
        s[1] = ':'; s[5] = ':'; s[9] = ':'; s[14] = ':';
        uint32_t w[4];
        load_words(s, be, w);
        uint32_t lanes = dp_swar_lanes(w, 4, ':', be);
        EXPECT_EQ(lanes, (1u << 1) | (1u << 5) | (1u << 9) | (1u << 14));
        /* len 0..16: the answer moves with the name's extent */
        for (size_t len = 0; len <= 16; len++) {
            EXPECT_EQ(dp_swar_lane_first(lanes, len), scalar_first(lanes, len))
                << "be=" << be << " len=" << len;
        }
        /* a colon only PAST the name is no colon of the name */
        EXPECT_EQ(dp_swar_lane_first(lanes, 1), -1);
        EXPECT_EQ(dp_swar_lane_first(lanes, 2), 1);
        EXPECT_EQ(dp_swar_lane_first(lanes, 6), 1);
        /* The mask still reports every colon; the split takes the FIRST
         * (leptris#2284) and a second one stays in the local part. */
        EXPECT_EQ(dp_swar_lane_first(lanes & ~3u, 16), 5);
    }
}

/* The hits identity's contract: EXACT as an "any byte equals c"
 * verdict for every byte tuple; exact PER LANE whenever no byte equal
 * to c ^ 0x01 follows a hit (the subtract's borrow chain lights such a
 * byte too — bytes {'y','x'} probed for 'y' light both). For the ':'
 * probe that byte is ';', not a name char, so the lane mask is exact
 * over a name, and dp_swar_lane_first restricts the answer to the
 * name's extent anyway. The spec below pins the per-lane exactness on
 * the probe's own domain; this one pins the any-verdict universally. */
TEST(SwarLanes, HitsAnyVerdictIsExactForEveryBytePair) {
    for (int b = 0; b < 256; b++) {
        unsigned char s[4] = {(unsigned char)b, 0x01, 0xC3, 0x3A};
        uint32_t w;
        memcpy(&w, s, 4);
        for (int c = 0; c < 256; c++) {
            int any = (s[0] == c) || (s[1] == c) || (s[2] == c) || (s[3] == c);
            EXPECT_EQ(dp_swar_hits(w, (uint8_t)c) != 0, any)
                << "bytes {" << b << ",01,C3,3A} probe " << c;
        }
    }
    /* The compile-time verdict follows the host's loading order. */
    int host_be = 0;
#if defined(__BYTE_ORDER__) && defined(__ORDER_BIG_ENDIAN__) && \
    (__BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)
    host_be = 1;
#endif
    EXPECT_EQ(LEPTRIS_HOST_BIG_ENDIAN, host_be);
}

TEST(SwarLanes, ColonLanesAreExactOverTheNameAlphabet) {
    /* Every name-char byte (and the high bytes) at every position, over
     * a background of cycling name chars so borrows cross every
     * adjacent pair, with a real colon planted at a second position:
     * the per-lane mask and the first-within-len answers equal the
     * scalar oracle in both loading orders. */
    static unsigned char alpha[64 + 6 + 8];
    int na = 0;
    for (int c = 'a'; c <= 'z'; c++) alpha[na++] = (unsigned char)c;
    for (int c = 'A'; c <= 'Z'; c++) alpha[na++] = (unsigned char)c;
    for (int c = '0'; c <= '9'; c++) alpha[na++] = (unsigned char)c;
    alpha[na++] = '_'; alpha[na++] = '-'; alpha[na++] = '.';
    alpha[na++] = ':'; alpha[na++] = 0xC3; alpha[na++] = 0xA9;
    alpha[na++] = 0xFF; alpha[na++] = 0x80;
    for (int be = 0; be <= 1; be++) {
        for (size_t k = 0; k < 16; k++) {
            for (int a = 0; a < na; a++) {
                unsigned char s[32];
                for (size_t i = 0; i < 16; i++) s[i] = alpha[(i * 7) % na];
                s[k] = alpha[a];
                if (k != 11) s[11] = ':';   /* a real hit elsewhere */
                uint32_t w[4];
                load_words(s, be, w);
                uint32_t lanes = dp_swar_lanes(w, 4, ':', be);
                uint32_t want = scalar_lanes(s, 16, ':');
                ASSERT_EQ(lanes, want) << "be=" << be << " at " << k
                                       << " byte " << (int)alpha[a];
                for (size_t len = 0; len <= 16; len++) {
                    EXPECT_EQ(dp_swar_lane_first(lanes, len),
                              scalar_first(lanes, len));
                }
            }
        }
    }
}

/* The first-hit law (#2298): the haszero subtraction's borrow chain can
 * light a 0x01 lane on the side the borrow runs toward — toward LATER
 * lanes in LE lane order, toward EARLIER memory bytes when a
 * big-endian-loaded word is probed raw. Converting the word to LE lane
 * order at the load boundary (LEPTRIS_BSWAP32) makes the LOWEST set lane
 * the FIRST matching byte in memory order on every host. The s390x
 * phase-4 page-loop hang was a raw big-endian load: '=' directly before
 * '<' marked the '=' lane, the scan stopped before the '<' and the loop
 * stalled on itself. */
TEST(SwarLanes, ConvertedWordLowestLaneIsTheFirstHitInMemoryOrder) {
    static const unsigned char alpha[] = {'<', '=', 'A', 0x3C, 0x3D, 0x01,
                                          0x00, 0xFF, 0x80, 0xBC};
    const int na = (int)sizeof(alpha);
    for (int be = 0; be <= 1; be++) {
        for (int a = 0; a < na; a++)
            for (int b = 0; b < na; b++)
                for (int c = 0; c < na; c++)
                    for (int d = 0; d < na; d++) {
                        unsigned char s[4] = {alpha[a], alpha[b], alpha[c],
                                              alpha[d]};
                        uint32_t raw =
                            be ? ((uint32_t)s[0] << 24) |
                                     ((uint32_t)s[1] << 16) |
                                     ((uint32_t)s[2] << 8) | (uint32_t)s[3]
                               : (uint32_t)s[0] | ((uint32_t)s[1] << 8) |
                                     ((uint32_t)s[2] << 16) |
                                     ((uint32_t)s[3] << 24);
                        uint32_t v = be ? LEPTRIS_BSWAP32(raw) : raw;
                        uint32_t m = dp_swar_hits(v, '<');
                        int lane = m ? (int)(LEPTRIS_CTZ(m) >> 3) : -1;
                        int want = -1;
                        for (int i = 0; i < 4; i++)
                            if (s[i] == '<') { want = i; break; }
                        ASSERT_EQ(lane, want)
                            << "be=" << be << " bytes " << (int)s[0] << ","
                            << (int)s[1] << "," << (int)s[2] << ","
                            << (int)s[3];
                    }
    }
}

TEST(SimdText, CpuDetectReturnsValidLevel) {
    leptris_cpu_level lvl = leptris_cpu_detect();
    EXPECT_GE(lvl, LEPTRIS_CPU_SCALAR);
    EXPECT_LE(lvl, LEPTRIS_CPU_NEON);
    EXPECT_STRNE(leptris_cpu_level_name(lvl), nullptr);
}

TEST(SimdText, ContainsAcrossLengths) {
    std::string base = "abcdefghijklmnopqrstuvwxyz";
    for (size_t len = 0; len <= 80; len++) {
        std::string s;
        for (size_t i = 0; i < len; i++) s += base[i % base.size()];
        /* needle present at every position */
        for (size_t pos = 0; pos < len; pos++) {
            std::string t = s;
            t[pos] = '&';
            EXPECT_EQ(leptris_text_contains(t.data(), t.size(), '&'), 1)
                << "len=" << len << " pos=" << pos;
        }
        /* needle absent */
        EXPECT_EQ(leptris_text_contains(s.data(), s.size(), '&'), 0)
            << "len=" << len;
    }
}

TEST(SimdText, ContainsZeroLength) {
    EXPECT_EQ(leptris_text_contains("", 0, '&'), 0);
}

TEST(SimdText, ContainsSingleChar) {
    EXPECT_EQ(leptris_text_contains("&", 1, '&'), 1);
    EXPECT_EQ(leptris_text_contains("x", 1, '&'), 0);
}

TEST(SimdText, ContainsBoundaryCrossing) {
    /* '&' at the last byte of each SIMD chunk width (16/32) */
    for (int w : {15, 16, 17, 31, 32, 33, 63, 64, 65}) {
        std::string s(w, 'x');
        s[s.size() - 1] = '&';
        EXPECT_EQ(leptris_text_contains(s.data(), s.size(), '&'), 1) << "w=" << w;
        std::string t(w, 'x');
        EXPECT_EQ(leptris_text_contains(t.data(), t.size(), '&'), 0) << "w=" << w;
    }
}

TEST(SimdText, FindAcrossLengths) {
    for (int w : {1, 5, 15, 16, 17, 31, 32, 33, 63, 64, 65}) {
        std::string s(w, 'x');
        EXPECT_EQ(leptris_text_find(s.data(), s.size(), '&'), -1) << "w=" << w;
        s[w / 2] = '&';
        EXPECT_EQ(leptris_text_find(s.data(), s.size(), '&'), w / 2) << "w=" << w;
    }
}

TEST(SimdText, Find3AcrossLengths) {
    /* "->" style triple search used by comment/CDATA end detection */
    for (int w : {3, 5, 15, 16, 17, 31, 32, 33, 63, 64, 65, 100}) {
        std::string s(w, 'x');
        EXPECT_EQ(leptris_text_find3(s.data(), s.size(), '-', '-', '>'), -1)
            << "w=" << w;
        if (w >= 3) {
            s[w - 3] = '-';
            s[w - 2] = '-';
            s[w - 1] = '>';
            EXPECT_EQ(leptris_text_find3(s.data(), s.size(), '-', '-', '>'), w - 3)
                << "w=" << w;
        }
    }
}

TEST(SimdText, Find3OverlappingAnchors) {
    /* "a--->b" — anchors at 1 and 2; only index 2 completes the
     * triple ("-->"): s[2..4]. Index 1 is a false anchor. */
    const char* s = "a--->b";
    EXPECT_EQ(leptris_text_find3(s, 6, '-', '-', '>'), 2);
    /* "--x-->" — false anchor at 0, real match at 3. */
    const char* t = "--x-->";
    EXPECT_EQ(leptris_text_find3(t, 6, '-', '-', '>'), 3);
}

TEST(SimdText, Find3TooShort) {
    const char* s = "--";
    EXPECT_EQ(leptris_text_find3(s, 2, '-', '-', '>'), -1);
    EXPECT_EQ(leptris_text_find3(s, 0, '-', '-', '>'), -1);
}

TEST(SimdText, Find3LongBodyEveryPosition) {
    /* Exercise the vector loop (len >= 16), the 14-byte chunk advance,
     * and boundary-straddling triples. A match must be found at every
     * possible start offset in a comment-like body. */
    std::string body(80, 'x');
    for (size_t pos = 0; pos + 3 <= body.size(); pos++) {
        std::string t = body;
        t[pos] = '-';
        t[pos + 1] = '-';
        t[pos + 2] = '>';
        EXPECT_EQ(leptris_text_find3(t.data(), t.size(), '-', '-', '>'),
                  (ptrdiff_t)pos)
            << "pos=" << pos;
    }
    /* No match in a long body. */
    EXPECT_EQ(leptris_text_find3(body.data(), body.size(), '-', '-', '>'), -1);
}

TEST(SimdText, Find3DashRunHeavyBody) {
    /* Adoc-style separator comment: long dash runs starve the old
     * memchr-anchor verify loop. The SIMD path must find the real
     * terminator. */
    std::string t(200, '-');
    t += "-->";
    t.append(50, 'x');
    EXPECT_EQ(leptris_text_find3(t.data(), t.size(), '-', '-', '>'), 200);
}

TEST(SimdText, Find3TerminatorAtVeryEnd) {
    std::string t(40, 'y');
    t += "-->";
    EXPECT_EQ(leptris_text_find3(t.data(), t.size(), '-', '-', '>'), 40);
    /* "--" at the end without '>' is not a match. */
    std::string u(40, 'y');
    u += "--";
    EXPECT_EQ(leptris_text_find3(u.data(), u.size(), '-', '-', '>'), -1);
}

/* ---- leptris_text_scan_run (#1842): one-pass text-run scan ----
 *
 * Parser contract: find the first `term` byte and report whether f1/f2
 * occur strictly BEFORE it. Replaces the 48-byte inline loop plus up to
 * three per-run memchr calls in the direct parser's text path. */

TEST(SimdText, ScanRunFindsTermEveryPosition) {
    std::string base = "abcdefghijklmnopqrstuvwxyz";
    for (size_t len = 1; len <= 80; len++) {
        std::string s;
        for (size_t i = 0; i < len; i++) s += base[i % base.size()];
        for (size_t pos = 0; pos < len; pos++) {
            std::string t = s;
            t[pos] = '<';
            int saw_amp = -1, saw_cr = -1;
            ptrdiff_t off = leptris_text_scan_run(
                t.data(), t.size(), '<', '&', '\r', &saw_amp, &saw_cr,
                nullptr);
            EXPECT_EQ(off, (ptrdiff_t)pos)
                << "len=" << len << " pos=" << pos;
            EXPECT_EQ(saw_amp, 0) << "len=" << len << " pos=" << pos;
            EXPECT_EQ(saw_cr, 0) << "len=" << len << " pos=" << pos;
        }
    }
}

TEST(SimdText, ScanRunFlagsCountPrefixOnly) {
    /* '&'/CR before the term set the flags; the same bytes after it
     * must NOT (the parser's entity/CR handling only covers the run
     * it carves). */
    {
        std::string t = "ab&cd<ef&gh";
        int saw_amp = -1, saw_cr = -1;
        ptrdiff_t off = leptris_text_scan_run(
            t.data(), t.size(), '<', '&', '\r', &saw_amp, &saw_cr, nullptr);
        EXPECT_EQ(off, 5);
        EXPECT_EQ(saw_amp, 1);
        EXPECT_EQ(saw_cr, 0);
    }
    {
        std::string t = "ab<cd&";  /* flag byte after the term is skipped */
        int saw_amp = -1, saw_cr = -1;
        ptrdiff_t off = leptris_text_scan_run(
            t.data(), t.size(), '<', '&', '\r', &saw_amp, &saw_cr, nullptr);
        EXPECT_EQ(off, 2);
        EXPECT_EQ(saw_amp, 0);
        EXPECT_EQ(saw_cr, 0);
    }
    {
        std::string t = "a\r\rb<c\r";
        int saw_amp = -1, saw_cr = -1;
        ptrdiff_t off = leptris_text_scan_run(
            t.data(), t.size(), '<', '&', '\r', &saw_amp, &saw_cr, nullptr);
        EXPECT_EQ(off, 4);
        EXPECT_EQ(saw_amp, 0);
        EXPECT_EQ(saw_cr, 1);
    }
    {
        std::string t = "&x\ry<z";
        int saw_amp = -1, saw_cr = -1;
        ptrdiff_t off = leptris_text_scan_run(
            t.data(), t.size(), '<', '&', '\r', &saw_amp, &saw_cr, nullptr);
        EXPECT_EQ(off, 4);
        EXPECT_EQ(saw_amp, 1);
        EXPECT_EQ(saw_cr, 1);
    }
}

TEST(SimdText, ScanRunNoTermFlagsWholeSpan) {
    std::string base = "The quick brown fox jumps over the lazy dog ";
    for (size_t len = 0; len <= 200; len++) {
        std::string s;
        for (size_t i = 0; i < len; i++) s += base[i % base.size()];
        int saw_amp = -1, saw_cr = -1;
        ptrdiff_t off = leptris_text_scan_run(
            s.data(), s.size(), '<', '&', '\r', &saw_amp, &saw_cr,
            nullptr);
        EXPECT_EQ(off, -1) << "len=" << len;
        EXPECT_EQ(saw_amp, 0) << "len=" << len;
        EXPECT_EQ(saw_cr, 0) << "len=" << len;
    }
    /* Flags fire across chunk boundaries when the term is absent. */
    std::string t(15, 'x');
    t += '&';
    t.append(20, 'x');
    t += '\r';
    t.append(40, 'x');
    int saw_amp = -1, saw_cr = -1;
    EXPECT_EQ(leptris_text_scan_run(t.data(), t.size(), '<', '&', '\r',
                                    &saw_amp, &saw_cr, nullptr),
              -1);
    EXPECT_EQ(saw_amp, 1);
    EXPECT_EQ(saw_cr, 1);
}

TEST(SimdText, ScanRunTermAtVeryEnd) {
    std::string t(40, 'y');
    t += '<';
    int saw_amp = -1, saw_cr = -1;
    EXPECT_EQ(leptris_text_scan_run(t.data(), t.size(), '<', '&', '\r',
                                    &saw_amp, &saw_cr, nullptr),
              40);
    EXPECT_EQ(saw_amp, 0);
    EXPECT_EQ(saw_cr, 0);
}

TEST(SimdText, ScanRunEmptySpan) {
    int saw_amp = -1, saw_cr = -1;
    EXPECT_EQ(leptris_text_scan_run("", 0, '<', '&', '\r', &saw_amp,
                                    &saw_cr, nullptr),
              -1);
    EXPECT_EQ(saw_amp, 0);
    EXPECT_EQ(saw_cr, 0);
}

TEST(SimdText, ScanRunLongBodyEveryPosition) {
    /* Vector-loop coverage: term at every offset of a 300-byte body,
     * with flag bytes seeded before and after each position. */
    std::string body(300, 'x');
    for (size_t pos = 0; pos < body.size(); pos++) {
        std::string t = body;
        if (pos > 0) t[pos / 2] = '&';
        if (pos > 2) t[pos / 3] = '\r';
        t[pos] = '<';
        /* Expected flags derive from the final seeded string. */
        int e_amp = 0, e_cr = 0;
        for (size_t i = 0; i < pos; i++) {
            e_amp |= (t[i] == '&');
            e_cr |= (t[i] == '\r');
        }
        int saw_amp = -1, saw_cr = -1;
        ptrdiff_t off = leptris_text_scan_run(
            t.data(), t.size(), '<', '&', '\r', &saw_amp, &saw_cr, nullptr);
        ASSERT_EQ(off, (ptrdiff_t)pos) << "pos=" << pos;
        EXPECT_EQ(saw_amp, e_amp) << "pos=" << pos;
        EXPECT_EQ(saw_cr, e_cr) << "pos=" << pos;
    }
}

/* #2545: the scan_run family's ']' presence gate (saw_rb) — reported
 * only for bytes strictly before the term; optional (NULL) out-param
 * stays supported for non-parser callers. */
TEST(SimdText, ScanRunReportsBracketBeforeTermOnly) {
    {
        std::string t = "ab]cd<ef]gh";
        int saw_amp = -1, saw_cr = -1, saw_rb = -1;
        ptrdiff_t off = leptris_text_scan_run(
            t.data(), t.size(), '<', '&', '\r', &saw_amp, &saw_cr,
            &saw_rb);
        EXPECT_EQ(off, 5);
        EXPECT_EQ(saw_amp, 0);
        EXPECT_EQ(saw_cr, 0);
        EXPECT_EQ(saw_rb, 1);
    }
    {
        /* ']' after the term is not part of the run */
        std::string t = "ab<cd]";
        int saw_amp = -1, saw_cr = -1, saw_rb = -1;
        ptrdiff_t off = leptris_text_scan_run(
            t.data(), t.size(), '<', '&', '\r', &saw_amp, &saw_cr,
            &saw_rb);
        EXPECT_EQ(off, 2);
        EXPECT_EQ(saw_rb, 0);
    }
    {
        std::string t = "no brackets here";
        int saw_amp = -1, saw_cr = -1, saw_rb = -1;
        EXPECT_EQ(leptris_text_scan_run(t.data(), t.size(), '<', '&', '\r',
                                        &saw_amp, &saw_cr, &saw_rb),
                  -1);
        EXPECT_EQ(saw_rb, 0);
    }
    {
        /* no term: the flag covers the whole span */
        std::string t(40, 'x');
        t += "]";
        int saw_amp = -1, saw_cr = -1, saw_rb = -1;
        EXPECT_EQ(leptris_text_scan_run(t.data(), t.size(), '<', '&', '\r',
                                        &saw_amp, &saw_cr, &saw_rb),
                  -1);
        EXPECT_EQ(saw_rb, 1);
    }
    {
        /* NULL saw_rb stays optional */
        int a = -1, b = -1;
        EXPECT_EQ(leptris_text_scan_run("a]b<c", 5, '<', '&', '\r', &a,
                                        &b, nullptr),
                  3);
    }
}

TEST(SimdText, ScanRunBracketEveryPosition) {
    std::string body(300, 'x');
    for (size_t pos = 0; pos < body.size(); pos += 17) {
        for (int seed = 0; seed < 2; seed++) {
            std::string t = body;
            if (seed == 0 && pos > 0) t[pos - 1] = ']';
            if (seed == 1) t[(pos + 100 < body.size()) ? pos + 100 : pos] = ']';
            t[pos] = '<';
            int e_rb = 0;
            for (size_t i = 0; i < pos; i++) e_rb |= (t[i] == ']');
            int a = -1, b = -1, rb = -1;
            ptrdiff_t off = leptris_text_scan_run(
                t.data(), t.size(), '<', '&', '\r', &a, &b, &rb);
            ASSERT_EQ(off, (ptrdiff_t)pos);
            EXPECT_EQ(rb, e_rb) << "pos=" << pos << " seed=" << seed;
        }
    }
}

TEST(SimdText, ScanRunPristineReportsBracket) {
    {
        std::string t = "ab]cd<ef]gh";
        int a = -1, b = -1, rb = -1;
        ptrdiff_t off = leptris_text_scan_run_pristine(
            t.data(), t.size(), '<', &a, &b, &rb);
        EXPECT_EQ(off, 5);
        EXPECT_EQ(a, 0);
        EXPECT_EQ(b, 0);
        EXPECT_EQ(rb, 1);
    }
    {
        std::string t = "ab<cd]";
        int a = -1, b = -1, rb = -1;
        EXPECT_EQ(leptris_text_scan_run_pristine(t.data(), t.size(), '<',
                                                 &a, &b, &rb),
                  2);
        EXPECT_EQ(rb, 0);
    }
    {
        std::string t(300, 'x');
        t[200] = ']';
        t[250] = '<';
        t[280] = ']';
        int a = -1, b = -1, rb = -1;
        EXPECT_EQ(leptris_text_scan_run_pristine(t.data(), t.size(), '<',
                                                 &a, &b, &rb),
                  250);
        EXPECT_EQ(rb, 1);
    }
    {
        /* bracket after the term only: not flagged */
        std::string t(300, 'x');
        t[250] = '<';
        t[280] = ']';
        int a = -1, b = -1, rb = -1;
        EXPECT_EQ(leptris_text_scan_run_pristine(t.data(), t.size(), '<',
                                                 &a, &b, &rb),
                  250);
        EXPECT_EQ(rb, 0);
    }
    {
        /* no term: whole-span flag */
        std::string t(200, 'y');
        t[150] = ']';
        int a = -1, b = -1, rb = -1;
        EXPECT_EQ(leptris_text_scan_run_pristine(t.data(), t.size(), '<',
                                                 &a, &b, &rb),
                  -1);
        EXPECT_EQ(rb, 1);
    }
}

/* #2569: fused clean-text copy kernel (serializer long-text path). The
 * scalar oracle and the dispatched ISA kernel must agree on the clean
 * verdict (no '&' '<' '>' '\r') and produce the exact copy on every
 * clean input; every special at every chunk position must return 0. */
static int text_clean_oracle(const char* s, size_t len) {
    for (size_t i = 0; i < len; i++) {
        char c = s[i];
        if (c == '&' || c == '<' || c == '>' || c == '\r') return 0;
    }
    return 1;
}

TEST(SimdText, CopyTextCleanCleanSpansExact) {
    for (size_t len = 0; len <= 600; len++) {
        std::string src(len, 'x');
        if (len > 200)
            for (size_t i = 0; i < len; i++)
                src[i] = (char)('a' + (int)(i % 26));
        if (len > 61) {
            src[10] = '\n';
            src[40] = '\t';
            src[60] = (char)0xC3;
            src[61] = (char)0xA9;
        }
        std::vector<char> dst(len + 32, (char)0x7F);
        int clean = leptris_copy_text_clean(dst.data(), src.data(), len);
        ASSERT_EQ(clean, 1) << "len=" << len;
        if (len >= 1)
            EXPECT_EQ(memcmp(dst.data(), src.data(), len), 0) << "len=" << len;
        std::vector<char> d1(len + 32, (char)0x7F);
        EXPECT_EQ(leptris_copy_text_clean_scalar(d1.data(), src.data(), len),
                  1) << "len=" << len;
        if (len >= 1)
            EXPECT_EQ(memcmp(d1.data(), src.data(), len), 0) << "len=" << len;
#if defined(__aarch64__)
        {
            std::vector<char> d2(len + 32, (char)0x7F);
            EXPECT_EQ(leptris_copy_text_clean_neon(d2.data(), src.data(),
                                                   len), 1) << "len=" << len;
            if (len >= 1)
                EXPECT_EQ(memcmp(d2.data(), src.data(), len), 0)
                    << "len=" << len;
        }
#endif
#if defined(__AVX2__)
        {
            std::vector<char> d2(len + 32, (char)0x7F);
            EXPECT_EQ(leptris_copy_text_clean_avx2(d2.data(), src.data(),
                                                   len), 1) << "len=" << len;
            if (len >= 1)
                EXPECT_EQ(memcmp(d2.data(), src.data(), len), 0)
                    << "len=" << len;
        }
#endif
    }
}

TEST(SimdText, CopyTextCleanDetectsEverySpecialAtEveryPosition) {
    const char specials[] = {'&', '<', '>', '\r'};
    const size_t lens[] = {1, 15, 16, 17, 31, 32, 33, 47, 64, 257, 259};
    for (size_t li = 0; li < sizeof(lens) / sizeof(lens[0]); li++) {
        size_t len = lens[li];
        for (size_t si = 0; si < sizeof(specials); si++) {
            char sp = specials[si];
            for (size_t pos = 0; pos < len; pos++) {
                std::string src(len, 'y');
                src[pos] = sp;
                std::vector<char> dst(len + 32, 0);
                EXPECT_EQ(leptris_copy_text_clean(dst.data(), src.data(), len),
                          0)
                    << "len=" << len << " pos=" << pos
                    << " sp=" << (int)sp;
                std::vector<char> d2(len + 32, 0);
                EXPECT_EQ(leptris_copy_text_clean_scalar(d2.data(),
                                                         src.data(), len),
                          0)
                    << "len=" << len << " pos=" << pos
                    << " sp=" << (int)sp;
            }
        }
    }
}

TEST(SimdText, CopyTextCleanRandomCrossCheck) {
    uint32_t seed = 0x2569u;
    const char alphabet[] = "ab&\r<>xy \t\n\xC3\xA9[";
    const size_t alpha_n = sizeof(alphabet) - 1;
    for (int iter = 0; iter < 300; iter++) {
        seed = seed * 1664525u + 1013904223u;
        size_t len = (size_t)((seed >> 16) % 700u);
        std::string src(len, 'a');
        for (size_t i = 0; i < len; i++) {
            seed = seed * 1664525u + 1013904223u;
            src[i] = alphabet[(seed >> 16) % alpha_n];
        }
        int want = text_clean_oracle(src.data(), len);
        std::vector<char> d1(len + 32, 0x5A);
        int got = leptris_copy_text_clean(d1.data(), src.data(), len);
        ASSERT_EQ(got, want) << "iter=" << iter << " len=" << len;
        if (got && len)
            ASSERT_EQ(memcmp(d1.data(), src.data(), len), 0)
                << "iter=" << iter;
        std::vector<char> d2(len + 32, 0x5A);
        int got_s = leptris_copy_text_clean_scalar(d2.data(), src.data(), len);
        ASSERT_EQ(got_s, want) << "iter=" << iter << " len=" << len;
        if (got_s && len)
            ASSERT_EQ(memcmp(d2.data(), src.data(), len), 0)
                << "iter=" << iter;
    }
}

}  // namespace
