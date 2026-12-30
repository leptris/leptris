// test_census_copy — the copy-fused parse census (#2132 attrparse lever).
//
// The direct-parse entry used to run a standalone whole-document
// text_count3_high pre-scan (arena sizing + UTF-8 gate + Track D
// copy-source census) before the parse re-walked the buffer. The
// bounded lane folds the census INTO the mandatory scratch copy
// (leptris_copy_census) and sizes the arena from len-derived upper
// bounds, so small documents are traversed once for the copy instead
// of twice (copy + pre-scan).
//
// Two contracts are pinned here:
//   1. The kernel: leptris_copy_census must agree with its scalar
//      oracle on every input (the cross-arch law — same protocol as
//      test_utf8_simd.cpp) and the copy must be byte-exact.
//   2. The lane: documents that ride the bounded lane (small, IL-
//      ineligible) must parse with behavior identical to the classic
//      exact-count lane — attribute views, encoding gate, census
//      semantics (pristine skip, value normalization), recover and
//      flag parity.
#include "../../src/leptris/common/simd_text.h"

#include <gtest/gtest.h>
#include <cstring>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

extern "C" {
#include "leptris.h"
}

namespace {

/* Scalar oracle: copy + the census ANY-flags. The ws/control class is
 * deliberately the conservative "< 0x20" rule (the parser only needs
 * no-false-negatives for {'&', tab, LF, CR}; valid XML carries no
 * other control bytes, so the conservatism is unobservable on
 * parseable documents). The SIMD cores and this oracle must agree
 * exactly. */
void copy_census_oracle(char* dst, const char* src, size_t len,
                        int* saw_high, int* amp_any, int* ctlws_any) {
    int h = 0, a = 0, w = 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char ch = (unsigned char)src[i];
        dst[i] = src[i];
        if (ch >= 0x80) h = 1;
        if (ch == '&') a = 1;
        if (ch < 0x20) w = 1;
    }
    *saw_high = h;
    *amp_any = a;
    *ctlws_any = w;
}

void expect_copy_census(const char* s, size_t len) {
    std::vector<char> got(len + 64, 0xAA);
    std::vector<char> want(len + 64, 0xAA);
    int hi = -1, amp = -1, ws = -1;
    leptris_copy_census(got.data(), s, len, &hi, &amp, &ws);
    int ehi = 0, eamp = 0, ews = 0;
    copy_census_oracle(want.data(), s, len, &ehi, &eamp, &ews);
    EXPECT_EQ(hi, ehi) << "saw_high len=" << len;
    EXPECT_EQ(amp, eamp) << "amp_any len=" << len;
    EXPECT_EQ(ws, ews) << "ctlws_any len=" << len;
    EXPECT_EQ(0, memcmp(got.data(), want.data(), len))
        << "copy mismatch len=" << len;
    /* the guard byte past the copy must stay untouched */
    EXPECT_EQ(got[len], '\xAA') << "tail guard clobbered len=" << len;
}

/* Deterministic PRNG (no <random> — keep the seed stable across
 * platforms so a failure reproduces byte-for-byte). */
uint32_t lcg_next(uint32_t* st) {
    *st = (uint32_t)(1103515245u * (uint64_t)*st + 12345u);
    return *st;
}

std::string make_attr_fixture(int elems, int attrs) {
    std::string xml = "<r>";
    for (int e = 0; e < elems; e++) {
        xml += "<e";
        for (int a = 0; a < attrs; a++)
            xml += " a" + std::to_string(a) + "='value-" +
                   std::to_string(a) + "-xyz'";
        xml += "/>";
    }
    xml += "</r>";
    return xml;
}

/* MSVC has no setenv/unsetenv (the interleaved suite's pattern):
 * _putenv_s(k, "") is the only "unset" the CRT offers, and it
 * leaves an empty value the memo treats as unset. */
extern "C" void leptris_dp_env_cache_reset(void);
#ifdef _WIN32
static void set_env(const char* k, const char* v) { _putenv_s(k, v); leptris_dp_env_cache_reset(); }
static void unset_env(const char* k) { _putenv_s(k, ""); leptris_dp_env_cache_reset(); }
#else
static void set_env(const char* k, const char* v) { setenv(k, v, 1); leptris_dp_env_cache_reset(); }
static void unset_env(const char* k) { unsetenv(k); leptris_dp_env_cache_reset(); }
#endif

/* #2459 test hooks (flat/direct_parse.c): the arena span the last
 * direct parse RESERVED, and whether that span was exhausted
 * mid-parse (the growth chain / extension-block lane answered a
 * request). Both are written only on the LEPTRIS_DEBUG_PARSE path, so
 * the ambient parse stores nothing — the hook itself costs the C row
 * nothing. The arena-pin specs below arm that path. */
extern "C" {
size_t leptris_dp_last_arena_cap(void);
int leptris_dp_last_arena_spilled(void);
}

/* The lane specs pin the CLASSIC-parse census family (the bounded
 * lane and the exact-count lane — the interleaved lane never
 * consults the census and, being env-gated, is otherwise covered by
 * test_interleaved). The fixture pins that family regardless of the
 * ambient environment a CI leg may force (LEPTRIS_INTERLEAVED=1,
 * LEPTRIS_IL_MIN=0), saving and restoring the ambient IL_MIN so the
 * leg's own setting survives these tests. */
class CensusCopyLane : public ::testing::Test {
protected:
    void SetUp() override {
        const char* cur = std::getenv("LEPTRIS_IL_MIN");
        had_min_ = (cur != NULL);
        old_min_ = had_min_ ? std::string(cur) : std::string();
        set_env("LEPTRIS_IL_MIN", "2147483647");
    }
    void TearDown() override {
        if (had_min_)
            set_env("LEPTRIS_IL_MIN", old_min_.c_str());
        else
            unset_env("LEPTRIS_IL_MIN");
    }
    bool had_min_;
    std::string old_min_;
};

/* #2459: the arena-pin specs need the debug-record path armed (the
 * hooks live behind LEPTRIS_DEBUG_PARSE). Derived from the lane
 * fixture so the bounded lane stays forced. */
class CensusCopyArena : public CensusCopyLane {
protected:
    void SetUp() override {
        CensusCopyLane::SetUp();
        set_env("LEPTRIS_DEBUG_PARSE", "1");
    }
    void TearDown() override {
        unset_env("LEPTRIS_DEBUG_PARSE");
        CensusCopyLane::TearDown();
    }
};

}  // namespace

/* ---- Kernel: SIMD core vs scalar oracle (cross-arch law) ---- */

TEST(CensusCopyKernel, MatchesOracleAtEveryLength) {
    std::string pattern = "<a b=\"c\" d='e' --> &amp;\n\t\x80\xc3\xa9\r";
    for (size_t len = 0; len <= 200; len++) {
        std::string s;
        for (size_t i = 0; i < len; i++) s += pattern[i % pattern.size()];
        expect_copy_census(s.data(), s.size());
    }
}

TEST(CensusCopyKernel, SpecialBytesWalkEveryBoundary) {
    /* '&', tab, LF, CR and high bytes walked across the 16/32-byte
     * chunk edges (the NEON core advances 32/iter, the scalar oracle
     * is byte-wise). */
    const char inserts[] = {'&', '\t', '\n', '\r', '\x80',
                            '\xc3', '\x01', '\x1f'};
    for (char ins : inserts) {
        for (size_t pad = 0; pad < 80; pad++) {
            std::string s(pad, 'y');
            s += ins;
            s += "<x a='1' b=\"2\">t</x>";
            expect_copy_census(s.data(), s.size());
        }
    }
}

TEST(CensusCopyKernel, AllClassesDense) {
    std::string amp(5000, '&');
    expect_copy_census(amp.data(), amp.size());
    std::string nl(70000, '\n');   /* > 32B chunk scale */
    expect_copy_census(nl.data(), nl.size());
    std::string hi(5000, '\xff');
    expect_copy_census(hi.data(), hi.size());
    std::string ctrl(5000, '\x01'); /* conservative class only */
    expect_copy_census(ctrl.data(), ctrl.size());
}

TEST(CensusCopyKernel, CleanMachineGeneratedShapeIsAllZero) {
    /* the class the bounded lane exists for: pure-ASCII, no '&', no
     * controls — all three census flags must come back 0 */
    std::string s = make_attr_fixture(4, 16);
    std::vector<char> dst(s.size() + 64, 0xAA);
    int hi = -1, amp = -1, ws = -1;
    leptris_copy_census(dst.data(), s.data(), s.size(), &hi, &amp, &ws);
    EXPECT_EQ(hi, 0);
    EXPECT_EQ(amp, 0);
    EXPECT_EQ(ws, 0);
}

TEST(CensusCopyKernel, RandomizedCrossCheck) {
    const char pool[] = {'<', '>', '"', '\'', 'a', ' ', '/', '=',
                         '&', '\t', '\n', '\r', '\x80', '\xc3',
                         '\x9f', '\x01', '\x1f', 'z'};
    const size_t lens[] = {0, 1, 15, 16, 17, 31, 32, 33, 63, 64, 65,
                           1023, 1024, 1025, 4096, 70001};
    for (size_t li = 0; li < sizeof(lens) / sizeof(lens[0]); li++) {
        uint32_t st = 0x12345u + (uint32_t)li * 7919u;
        size_t len = lens[li];
        std::string s(len, ' ');
        for (size_t i = 0; i < len; i++)
            s[i] = pool[lcg_next(&st) % (sizeof(pool) / sizeof(pool[0]))];
        expect_copy_census(s.data(), s.size());
    }
}

/* ---- Lane: bounded-census parse behavior (public API) ---- */

TEST_F(CensusCopyLane, AttrFixtureParityBothEntries) {
    std::string xml = make_attr_fixture(4, 16);
    const LeptrisParseFlags door_a = static_cast<LeptrisParseFlags>(
        LEPTRIS_PARSE_SKIP_DUP_DETECTION |
        LEPTRIS_PARSE_SKIP_SOURCE_POSITIONS);
    const LeptrisParseFlags entries[] = {LEPTRIS_PARSE_DEFAULT, door_a};
    for (int ei = 0; ei < 2; ei++) {
        LeptrisDocument d =
            (ei == 0) ? leptris_parse_string(xml.data(), xml.size(), NULL)
                      : leptris_parse_string_flags(xml.data(), xml.size(),
                                                   entries[ei], NULL);
        ASSERT_NE(d, nullptr) << "entry " << ei;
        LeptrisElement r = leptris_document_root(d);
        ASSERT_NE(r, nullptr);
        EXPECT_STREQ(leptris_element_name(r), "r");
        int eidx = 0;
        for (LeptrisElement c = leptris_element_first_child_any(r); c;
             c = leptris_element_next_sibling_any(c), eidx++) {
            EXPECT_STREQ(leptris_element_name(c), "e") << "elem " << eidx;
            const char* names[32];
            const char* vals[32];
            size_t na = leptris_element_attributes_raw(c, names, vals, 32);
            ASSERT_EQ(na, 16u) << "elem " << eidx;
            for (size_t k = 0; k < na; k++) {
                std::string want_name = "a" + std::to_string(k);
                std::string want_val =
                    "value-" + std::to_string(k) + "-xyz";
                EXPECT_STREQ(names[k], want_name.c_str());
                EXPECT_STREQ(vals[k], want_val.c_str());
            }
        }
        EXPECT_EQ(eidx, 4);
        leptris_document_free(d);
    }
}

TEST_F(CensusCopyLane, InvalidUtf8SmallDocStillFails) {
    /* The encoding gate moved inside the bounded lane — the verdict
     * must not move: truncated sequence and stray continuation both
     * reject. */
    const char* bad[] = {
        "<r>\xc3</r>",              /* truncated 2-byte */
        "<r a='\x80'>t</r>",        /* stray continuation */
        "<r>\xe0\x9f\xbf</r>",      /* overlong 3-byte */
        "<r>\xf4\x90\x80\x80</r>",  /* > U+10FFFF */
    };
    for (int i = 0; i < 4; i++) {
        std::string s = bad[i];
        LeptrisDocument d =
            leptris_parse_string(s.data(), s.size(), NULL);
        EXPECT_EQ(d, nullptr) << "case " << i;
    }
}

TEST_F(CensusCopyLane, ValidMultibyteUtf8ParsesAndRoundTrips) {
    std::string s = "<r a=\"caf\xc3\xa9\">na\xc3\xa9ve</r>";
    LeptrisDocument d = leptris_parse_string(s.data(), s.size(), NULL);
    ASSERT_NE(d, nullptr);
    LeptrisElement r = leptris_document_root(d);
    ASSERT_NE(r, nullptr);
    EXPECT_STREQ(leptris_element_attribute(r, "a"), "caf\xc3\xa9");
    char* out = leptris_document_serialize(d, NULL);
    ASSERT_NE(out, nullptr);
    EXPECT_NE(std::strstr(out, "caf\xc3\xa9"), nullptr);
    leptris_free_string(out);
    leptris_document_free(d);
}

TEST_F(CensusCopyLane, TagDenseDocNearElementBound) {
    /* `<a/>` is 4 bytes — the len/4 element density the sizing bound
     * must hold for. All elements must carve (no arena exhaustion,
     * no silent loss). */
    std::string xml = "<r>";
    for (int i = 0; i < 5000; i++) xml += "<a/>";
    xml += "</r>";
    LeptrisDocument d = leptris_parse_string(xml.data(), xml.size(), NULL);
    ASSERT_NE(d, nullptr);
    LeptrisElement r = leptris_document_root(d);
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(leptris_element_child_count(r), 5000u);
    leptris_document_free(d);
}

TEST_F(CensusCopyLane, SubKBDocRefillsTheTinyFirstElementPage) {
    /* #2459: the bounded lane sizes a sub-KB document's first element
     * page at 32 slots instead of the len/3 worst case (~117 for 1 KB),
     * so a dense tiny document refills at the steady cap mid-parse.
     * Every element past the first page must carve and wire exactly —
     * the densest shape that still fits the lane (250 x `<a/>`). */
    std::string xml = "<r>";
    for (int i = 0; i < 250; i++) xml += "<a/>";
    xml += "</r>";
    ASSERT_LT(xml.size(), 1024u);
    LeptrisDocument d = leptris_parse_string(xml.data(), xml.size(), NULL);
    ASSERT_NE(d, nullptr);
    LeptrisElement r = leptris_document_root(d);
    ASSERT_NE(r, nullptr);
    ASSERT_EQ(leptris_element_child_count(r), 250u);
    size_t n = 0;
    for (LeptrisElement c = leptris_element_first_child_any(r); c;
         c = leptris_element_next_sibling_any(c), n++) {
        ASSERT_STREQ(leptris_element_name(c), "a") << "child " << n;
        ASSERT_EQ(leptris_element_parent(c), r) << "child " << n;
    }
    EXPECT_EQ(n, 250u);
    char* out = leptris_document_serialize(d, NULL);
    ASSERT_NE(out, nullptr);
    EXPECT_EQ(std::string(out), xml);
    leptris_free_string(out);
    leptris_document_free(d);
}

TEST_F(CensusCopyLane, AttrDenseDocAtQuoteBound) {
    /* `a=''` is 4 bytes per attribute carrying 2 quotes — the quote
     * density the attr-capacity bound keys on. */
    std::string xml = "<r>";
    for (int i = 0; i < 2000; i++) xml += "<b a=''/>";
    xml += "</r>";
    LeptrisDocument d = leptris_parse_string(xml.data(), xml.size(), NULL);
    ASSERT_NE(d, nullptr);
    LeptrisElement r = leptris_document_root(d);
    ASSERT_NE(r, nullptr);
    ASSERT_EQ(leptris_element_child_count(r), 2000u);
    LeptrisElement c = leptris_element_first_child_any(r);
    ASSERT_NE(c, nullptr);
    const char* names[8];
    const char* vals[8];
    const size_t na = leptris_element_attributes_raw(c, names, vals, 8);
    EXPECT_EQ(na, 1u);
    /* never read the out-slots when the accessor returned none */
    if (na >= 1u) {
        EXPECT_STREQ(names[0], "a");
        EXPECT_STREQ(vals[0], "");
    }
    leptris_document_free(d);
}

TEST_F(CensusCopyLane, CommentHeavyLtByteDensity) {
    /* '<' bytes inside comments inflate the count3 '<' census without
     * creating elements — the bounded lane sizes markup from len
     * bounds instead; comment nodes must still all carve. (Comments
     * are invisible to the element-only child walk — count them in
     * the serialized tree.) */
    std::string xml = "<r>";
    for (int i = 0; i < 500; i++) xml += "<!--<<<<<<-->";
    xml += "</r>";
    LeptrisDocument d = leptris_parse_string(xml.data(), xml.size(), NULL);
    ASSERT_NE(d, nullptr);
    char* out = leptris_document_serialize(d, NULL);
    ASSERT_NE(out, nullptr);
    int n = 0;
    for (const char* p = out; (p = std::strstr(p, "<!--")) != NULL; p += 4)
        n++;
    leptris_free_string(out);
    EXPECT_EQ(n, 500);
    leptris_document_free(d);
}

TEST_F(CensusCopyLane, CdataWithLtBytesParses) {
    std::string xml = "<r><![CDATA[<<<< && ''\"]]><t/></r>";
    LeptrisDocument d = leptris_parse_string(xml.data(), xml.size(), NULL);
    ASSERT_NE(d, nullptr);
    char* out = leptris_document_serialize(d, NULL);
    ASSERT_NE(out, nullptr);
    EXPECT_NE(std::strstr(out, "<<<<"), nullptr) << out;
    leptris_free_string(out);
    leptris_document_free(d);
}

TEST_F(CensusCopyLane, CopySourceDocsKeepValueSemantics) {
    /* '&' and literal tab/LF arm the copy-source census: entity text
     * decodes, attribute values normalize tab/LF/CR to one space
     * (XML 1.0 §3.3.3, CRLF as one break). */
    std::string s =
        "<r a='x\ty' b='p\r\nq'>v&amp;w</r>";
    LeptrisDocument d = leptris_parse_string(s.data(), s.size(), NULL);
    ASSERT_NE(d, nullptr);
    LeptrisElement r = leptris_document_root(d);
    ASSERT_NE(r, nullptr);
    EXPECT_STREQ(leptris_element_attribute(r, "a"), "x y");
    EXPECT_STREQ(leptris_element_attribute(r, "b"), "p q");
    EXPECT_STREQ(leptris_element_text(r), "v&w");
    leptris_document_free(d);
}

TEST_F(CensusCopyLane, MultilineDocRoundTrips) {
    /* valws > 0 keeps the pristine carve alive; the document must
     * round-trip through serialize (quotes normalize to doubles,
     * document-tail newline is not tree content). */
    std::string s = "<r>\n  <a x='1'/>\n  <b/>\n</r>\n";
    LeptrisDocument d = leptris_parse_string(s.data(), s.size(), NULL);
    ASSERT_NE(d, nullptr);
    char* out = leptris_document_serialize(d, NULL);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out, "<r>\n  <a x=\"1\"/>\n  <b/>\n</r>");
    leptris_free_string(out);
    leptris_document_free(d);
}

TEST_F(CensusCopyLane, LineBreaksExactOnBoundedLaneWithValws) {
    /* The bounded lane with valws > 0 keeps the pristine carve
     * (doc->xml_buffer must stay byte-identical: dp_nul clobbers the
     * newline that terminates a name/value — the
     * NewlineTerminatedNameNeedsPristine shape — and the lazy line
     * table reads xml_buffer). This spec pins that contract on the
     * valws > 0 class: an LF inside an attribute value arms the
     * census, the pristine carve stays, and every line resolves
     * against the INPUT's newline set. #2279 wave 11 measured the
     * census-time recorder that would have removed the carve at
     * +7.2% (reverted) — this contract is why the carve exists. */
    const char xml[] =
        "<r>\n<e a\n='1'>text</e>\n<t/>\n</r>\n";
    LeptrisDocument d = leptris_parse_string(xml, std::strlen(xml), NULL);
    ASSERT_NE(d, nullptr);
    LeptrisElement r = leptris_document_root(d);
    LeptrisElement e = leptris_element_first_child_any(r);
    ASSERT_NE(e, nullptr);
    EXPECT_EQ(leptris_node_line(leptris_element_as_node(r)), 1);
    EXPECT_EQ(leptris_node_line(leptris_element_as_node(e)), 2);
    LeptrisNodeRef text = leptris_node_first_child(
        leptris_element_as_node(e));
    ASSERT_NE(text, nullptr);
    EXPECT_EQ(leptris_node_line(text), 3)
        << "the clobbered newline (@6) must still end line 2";
    LeptrisElement t = leptris_element_next_sibling_any(e);
    ASSERT_NE(t, nullptr);
    EXPECT_EQ(leptris_node_line(leptris_element_as_node(t)), 4);
    leptris_document_free(d);
}

TEST_F(CensusCopyLane, LineParityWithLfInAttrValues) {
    /* LF inside attribute VALUES (valws > 0) + many lines: the
     * recorded table must answer exactly what the classic lane's
     * lazy scan answers. Same content, two sizes — the small parse
     * rides the census table, the large parse (>1MB) rides the
     * classic lane; corresponding nodes must agree. */
    std::string unit = "<e a='p\nq' b='r\ns'>t\nu</e>\n";
    std::string small = "<r>\n" + unit + "</r>\n";
    std::string big = "<r>";
    while (big.size() < 1100u * 1024u) big += "<z/>";
    big += "\n" + unit + "</r>\n";
    LeptrisDocument ds =
        leptris_parse_string(small.data(), small.size(), NULL);
    LeptrisDocument db = leptris_parse_string(big.data(), big.size(), NULL);
    ASSERT_NE(ds, nullptr);
    ASSERT_NE(db, nullptr);
    LeptrisElement rs = leptris_document_root(ds);
    LeptrisElement rb = leptris_document_root(db);
    LeptrisElement es = leptris_element_first_child_any(rs);
    ASSERT_NE(es, nullptr);
    /* the classic lane's <e> is the LAST child (after 60k <z/>) */
    LeptrisElement eb = nullptr;
    for (LeptrisElement c = leptris_element_first_child_any(rb); c;
         c = leptris_element_next_sibling_any(c))
        if (leptris_element_next_sibling_any(c) == NULL) eb = c;
    ASSERT_NE(eb, nullptr);
    /* True lines of the unit (the z-pad adds no newlines):
     *   1 <r> | 2 <e a='p | 3 q' b='r | 4 s'>t | 5 u</e>
     * The element's line is its '<' (2); the text starts at `t`
     * (4) — past the two in-value newlines. The census table
     * (small) and the lazy scan (large) must agree on both. */
    int ls_elem = leptris_node_line(leptris_element_as_node(es));
    int lb_elem = leptris_node_line(leptris_element_as_node(eb));
    ASSERT_EQ(ls_elem, 2);
    ASSERT_EQ(lb_elem, 2);
    LeptrisNodeRef ts = leptris_node_first_child(
        leptris_element_as_node(es));
    LeptrisNodeRef tb = leptris_node_first_child(
        leptris_element_as_node(eb));
    ASSERT_NE(ts, nullptr);
    ASSERT_NE(tb, nullptr);
    EXPECT_EQ(leptris_node_line(ts), 4)
        << "text past the two in-value newlines (census table)";
    EXPECT_EQ(leptris_node_line(tb), 4) << "classic lane agrees";
    /* The element column contract is the START TAG'S END column:
     * <e a='p\nq' b='r\ns'> closes on line 4 (`s'>` — the `>` is
     * column 3, reported 1-based-after = 4). Identical on both lanes
     * (text nodes carry no column by contract). */
    LeptrisSourcePosition ps, pb;
    leptris_node_source_position(leptris_element_as_node(es), &ps);
    leptris_node_source_position(leptris_element_as_node(eb), &pb);
    EXPECT_EQ(ps.col_start, 4) << "the start tag's end column";
    EXPECT_EQ(ps.col_start, pb.col_start) << "column parity";
    leptris_document_free(ds);
    leptris_document_free(db);
}

TEST_F(CensusCopyLane, EntityInAttrValueLazilyExpands) {
    std::string s = "<r a='x&amp;y&amp;z'/>";
    LeptrisDocument d = leptris_parse_string(s.data(), s.size(), NULL);
    ASSERT_NE(d, nullptr);
    LeptrisElement r = leptris_document_root(d);
    ASSERT_NE(r, nullptr);
    EXPECT_STREQ(leptris_element_attribute(r, "a"), "x&y&z");
    leptris_document_free(d);
}

TEST_F(CensusCopyLane, DifferentialSmallVsLargeSerialize) {
    /* Lane selection is by the document's own size, so the same
     * content cannot ride both lanes. Instead: serialize the fast
     * lane's per-element unit, then verify the classic lane's tree
     * over 10000 of the SAME units reproduces exactly that unit
     * output repeated — per-node parity across the lane boundary. */
    std::string small = make_attr_fixture(1, 16);
    std::string large = make_attr_fixture(10000, 16);
    ASSERT_LT(small.size(), 128u * 1024u);
    ASSERT_GT(large.size(), 128u * 1024u);
    LeptrisDocument ds =
        leptris_parse_string(small.data(), small.size(), NULL);
    LeptrisDocument dl =
        leptris_parse_string(large.data(), large.size(), NULL);
    ASSERT_NE(ds, nullptr);
    ASSERT_NE(dl, nullptr);
    char* os = leptris_document_serialize(ds, NULL);
    char* ol = leptris_document_serialize(dl, NULL);
    ASSERT_NE(os, nullptr);
    ASSERT_NE(ol, nullptr);
    /* unit = the small tree's root children serialization */
    const char* head = "<r>";
    ASSERT_EQ(std::strncmp(os, head, 3), 0);
    const char* tail = "</r>";
    size_t os_len = std::strlen(os);
    ASSERT_GT(os_len, 7u);
    std::string unit(os + 3, os_len - 7);   /* strip <r> and </r> */
    std::string want;
    want.reserve(5 + unit.size() * 10000 + 5);
    want += head;
    for (int i = 0; i < 10000; i++) want += unit;
    want += tail;
    size_t ll = std::strlen(ol);
    ASSERT_EQ(ll, want.size());
    size_t diff = ll;
    for (size_t i = 0; i < ll; i++) {
        if (ol[i] != want[i]) { diff = i; break; }
    }
    EXPECT_EQ(diff, ll)
        << "first divergence at byte " << diff
        << " got['" << std::string(ol + diff, 60).c_str()
        << "'] want['" << std::string(want.c_str() + diff, 60).c_str()
        << "']";
    leptris_free_string(os);
    leptris_free_string(ol);
    leptris_document_free(ds);
    leptris_document_free(dl);
}

TEST_F(CensusCopyLane, RecoverFlagNeverNullOnSmallDoc) {
    std::string s = "<r><a><b></r>";
    LeptrisDocument d = leptris_parse_string_flags(
        s.data(), s.size(), LEPTRIS_PARSE_RECOVER, NULL);
    EXPECT_NE(d, nullptr);
    if (d) leptris_document_free(d);
}

TEST_F(CensusCopyLane, DropWsTextFlagParity) {
    /* Boundary whitespace of NON-blank text is data under
     * DROP_WS_TEXT; whitespace-only runs drop. Assert the fast lane
     * matches the classic lane's verdict on the same content. */
    std::string small_s = "<r>\n  <a/>text  <b/>  </r>";
    LeptrisDocument d = leptris_parse_string_flags(
        small_s.data(), small_s.size(), LEPTRIS_PARSE_DROP_WS_TEXT, NULL);
    ASSERT_NE(d, nullptr);
    LeptrisElement r = leptris_document_root(d);
    ASSERT_NE(r, nullptr);
    /* classic-lane reference: the same content padded past the lane
     * boundary (240KB of empty elements inside the root) */
    std::string big = "<r>";
    for (int i = 0; i < 60000; i++) big += "<z/>";
    big += "\n  <a/>text  <b/>  </r>";
    ASSERT_GT(big.size(), 128u * 1024u);
    LeptrisDocument dbig = leptris_parse_string_flags(
        big.data(), big.size(), LEPTRIS_PARSE_DROP_WS_TEXT, NULL);
    ASSERT_NE(dbig, nullptr);
    LeptrisElement rbig = leptris_document_root(dbig);
    ASSERT_NE(rbig, nullptr);
    EXPECT_STREQ(leptris_element_text(r), leptris_element_text(rbig));
    leptris_document_free(d);
    leptris_document_free(dbig);
}

TEST_F(CensusCopyLane, InplaceSmallDocParses) {
    /* leptris_parse_string_inplace keeps its own entry (no copy pass
     * to fuse with) — behavior must be unchanged. */
    std::string xml = make_attr_fixture(4, 16);
    std::vector<char> buf(xml.begin(), xml.end());
    LeptrisDocument d =
        leptris_parse_string_inplace(buf.data(), buf.size(), NULL);
    ASSERT_NE(d, nullptr);
    LeptrisElement r = leptris_document_root(d);
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(leptris_element_child_count(r), 4u);
    leptris_document_free(d);
}

TEST_F(CensusCopyLane, DeclarationAndNamespacesRoundTrip) {
    std::string s =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<r xmlns:p=\"urn:t\"><p:a p:x='1'/></r>";
    LeptrisDocument d = leptris_parse_string(s.data(), s.size(), NULL);
    ASSERT_NE(d, nullptr);
    char* out = leptris_document_serialize(d, NULL);
    ASSERT_NE(out, nullptr);
    EXPECT_NE(std::strstr(out, "urn:t"), nullptr) << out;
    EXPECT_NE(std::strstr(out, "p:a"), nullptr) << out;
    leptris_free_string(out);
    leptris_document_free(d);
}

TEST_F(CensusCopyLane, MultiPageCarveAndCrossPageAttrLinkOver256KB) {
    /* #2352 phase 1: exercise per-kind bump-page refills across all four
     * regions (>256 elems, >256 texts, >128 attrs, >32 comments/PIs/CDATA)
     * plus a single element whose attribute list straddles an attr-page
     * refill separated by >256 KB of pool-normalized attribute data
     * (forces cp16 next_cp overflow encoding between attr 127 and 128). */
    std::string xml = "<root>";
    xml += "<wide";
    std::string big_val(280 * 1024, 'x');
    big_val[10] = '\n'; /* forces §3.3.3 pool-copy normalization into arena */
    for (int i = 0; i < 140; i++) {
        xml += " a" + std::to_string(i) + "=\"";
        if (i == 127) xml += big_val;
        else xml += "v" + std::to_string(i);
        xml += "\"";
    }
    xml += "/>";
    for (int i = 0; i < 300; i++) {
        xml += "<n>t" + std::to_string(i) + "</n>";
        if (i < 40) xml += "<!--c" + std::to_string(i) + "-->";
        if (i < 10) xml += "<?p" + std::to_string(i) + " d?>";
        if (i < 10) xml += "<![CDATA[cd" + std::to_string(i) + "]]>";
    }
    xml += "</root>";

    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument d = leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(st, LEPTRIS_OK);

    LeptrisElement root = leptris_document_root(d);
    ASSERT_NE(root, nullptr);
    LeptrisElement wide = leptris_element_first_child_any(root);
    ASSERT_NE(wide, nullptr);
    EXPECT_EQ(leptris_element_attribute_count(wide), 140u);
    EXPECT_STREQ(leptris_element_attribute(wide, "a0"), "v0");
    EXPECT_STREQ(leptris_element_attribute(wide, "a128"), "v128");
    EXPECT_STREQ(leptris_element_attribute(wide, "a139"), "v139");
    const char* v127 = leptris_element_attribute(wide, "a127");
    ASSERT_NE(v127, nullptr);
    EXPECT_EQ(std::strlen(v127), big_val.size());
    EXPECT_EQ(v127[10], ' ');

    /* Verify element handles remain intact across all 300 elements. */
    size_t n_count = 0;
    for (LeptrisElement c = leptris_element_next_sibling_any(wide); c;
         c = leptris_element_next_sibling_any(c)) {
        n_count++;
    }
    EXPECT_EQ(n_count, 300u);
    leptris_document_free(d);
}

/* ---- #2459: the sub-KB arena span vs the macOS allocator cliff ---- */

/* The serialbench `small` fixture verbatim (281 B): the config shape —
 * 10 elements, 5 text nodes, 0 attributes, no namespaces. */
static const char kConfigShapeXml[] =
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
    "<config>\n"
    "  <database>\n"
    "    <host>localhost</host>\n"
    "    <port>5432</port>\n"
    "    <name>myapp</name>\n"
    "    <user>admin</user>\n"
    "    <password>secret</password>\n"
    "  </database>\n"
    "  <cache>\n"
    "    <enabled>true</enabled>\n"
    "    <ttl>3600</ttl>\n"
    "  </cache>\n"
    "</config>\n";

/* macOS libmalloc serves a span of 32 KB or more from its vm-backed
 * large zone: 2,000 live-then-freed spans cost 4.2-5.4 us each at
 * >= 33 KB against 1.1-1.6 us at 15-32 KB (measured in C on this
 * engine, Apple Silicon). A GC-batched runtime (Ruby, JS/WASM) holds
 * thousands of documents at once, so every parse touches a FRESH span
 * and pays that bill — the small-document row is bounded by arena
 * bytes per document, not by engine time. The bounded lane used to
 * reserve 61 KB for the 281-byte config shape (18 KB of use), i.e. the
 * expensive side of the cliff. */
#define DP_MACOS_ALLOCATOR_CLIFF (32u * 1024u)

/* Assert one sub-KB shape: it parses, the whole parse stayed inside the
 * span it reserved, and that span is under the allocator cliff. */
static void expect_small_span_under_cliff(const char* xml, size_t len) {
    SCOPED_TRACE(std::string("len=") + std::to_string(len));
    LeptrisDocument d = leptris_parse_string(xml, len, NULL);
    ASSERT_NE(d, nullptr);
    const size_t cap = leptris_dp_last_arena_cap();
    ASSERT_GT(cap, 0u) << "the arena hook did not record (LEPTRIS_DEBUG_PARSE)";
    EXPECT_LT(cap, DP_MACOS_ALLOCATOR_CLIFF)
        << "a " << len << "-byte document reserved " << cap << " bytes";
    EXPECT_EQ(leptris_dp_last_arena_spilled(), 0)
        << "the " << cap << "-byte span was exhausted mid-parse";
    leptris_document_free(d);
}

TEST_F(CensusCopyArena, SmallDocArenaStaysUnderMacosAllocatorCliff) {
    ASSERT_EQ(sizeof(kConfigShapeXml) - 1u, 281u);
    expect_small_span_under_cliff(kConfigShapeXml, sizeof(kConfigShapeXml) - 1u);
    expect_small_span_under_cliff("<a/>", 4u);
    expect_small_span_under_cliff(
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?><a/>", 42u);
}

TEST_F(CensusCopyArena, DenseTinyDocStillParsesAfterBoundTightening) {
    /* Every tightened bound rides a legal-density claim; each shape
     * below sits AT its bound inside the sub-KB class and must still
     * carve every node inside the reserved span (no spill, no loss).
     * `leptris_dp_last_arena_spilled` is the falsifiable half: a bound
     * that is too tight shows up as a span the parse outgrew. */

    /* 1. Element bound: `<a/>` is the 4-byte element. */
    {
        std::string xml = "<r>";
        for (int i = 0; i < 250; i++) xml += "<a/>";
        xml += "</r>";
        ASSERT_LT(xml.size(), 1024u);
        LeptrisDocument d = leptris_parse_string(xml.data(), xml.size(), NULL);
        ASSERT_NE(d, nullptr);
        LeptrisElement r = leptris_document_root(d);
        ASSERT_NE(r, nullptr);
        EXPECT_EQ(leptris_element_child_count(r), 250u);
        char* out = leptris_document_serialize(d, NULL);
        ASSERT_NE(out, nullptr);
        EXPECT_EQ(std::string(out), xml);
        leptris_free_string(out);
        EXPECT_EQ(leptris_dp_last_arena_spilled(), 0) << "element-bound shape";
        leptris_document_free(d);
    }

    /* 2. Attribute bound: `a=""` is the 4-byte attribute (2 quotes). */
    {
        std::string xml = "<r>";
        for (int i = 0; i < 100; i++) xml += "<b a=\"\"/>";
        xml += "</r>";
        ASSERT_LT(xml.size(), 1024u);
        LeptrisDocument d = leptris_parse_string(xml.data(), xml.size(), NULL);
        ASSERT_NE(d, nullptr);
        LeptrisElement r = leptris_document_root(d);
        ASSERT_NE(r, nullptr);
        ASSERT_EQ(leptris_element_child_count(r), 100u);
        size_t seen = 0;
        for (LeptrisElement c = leptris_element_first_child_any(r); c;
             c = leptris_element_next_sibling_any(c), seen++) {
            const char* names[2];
            const char* vals[2];
            ASSERT_EQ(leptris_element_attributes_raw(c, names, vals, 2), 1u)
                << "child " << seen;
            EXPECT_STREQ(names[0], "a") << "child " << seen;
            EXPECT_STREQ(vals[0], "") << "child " << seen;
        }
        EXPECT_EQ(seen, 100u);
        EXPECT_EQ(leptris_dp_last_arena_spilled(), 0) << "attr-bound shape";
        leptris_document_free(d);
    }

    /* 3. Text bound: one text node per element (the node_overhead and
     * text-page reservations). */
    {
        std::string xml = "<r>";
        for (int i = 0; i < 120; i++) xml += "<a>x</a>";
        xml += "</r>";
        ASSERT_LT(xml.size(), 1024u);
        LeptrisDocument d = leptris_parse_string(xml.data(), xml.size(), NULL);
        ASSERT_NE(d, nullptr);
        LeptrisElement r = leptris_document_root(d);
        ASSERT_NE(r, nullptr);
        EXPECT_EQ(leptris_element_child_count(r), 120u);
        char* out = leptris_document_serialize(d, NULL);
        ASSERT_NE(out, nullptr);
        EXPECT_EQ(std::string(out), xml);
        leptris_free_string(out);
        EXPECT_EQ(leptris_dp_last_arena_spilled(), 0) << "text-bound shape";
        leptris_document_free(d);
    }

    /* 4. Comment/PI nodes: no element, no text — the cpi lane. */
    {
        std::string xml = "<r>";
        for (int i = 0; i < 70; i++) xml += "<!--<<<<<<-->";
        xml += "</r>";
        ASSERT_LT(xml.size(), 1024u);
        LeptrisDocument d = leptris_parse_string(xml.data(), xml.size(), NULL);
        ASSERT_NE(d, nullptr);
        char* out = leptris_document_serialize(d, NULL);
        ASSERT_NE(out, nullptr);
        EXPECT_EQ(std::string(out), xml);
        leptris_free_string(out);
        EXPECT_EQ(leptris_dp_last_arena_spilled(), 0) << "comment shape";
        leptris_document_free(d);
    }

    /* 5. Namespace activity: every element carries a prefix and an
     * xmlns declaration, so each one claims an ns_cache slot and a
     * raw-attr journal entry. */
    {
        std::string xml = "<r>";
        for (int i = 0; i < 40; i++) xml += "<a xmlns:n=\"u\" n:b=\"c\"/>";
        xml += "</r>";
        ASSERT_LT(xml.size(), 1024u);
        LeptrisDocument d = leptris_parse_string(xml.data(), xml.size(), NULL);
        ASSERT_NE(d, nullptr);
        LeptrisElement r = leptris_document_root(d);
        ASSERT_NE(r, nullptr);
        ASSERT_EQ(leptris_element_child_count(r), 40u);
        LeptrisElement c = leptris_element_first_child_any(r);
        ASSERT_NE(c, nullptr);
        const char* names[4];
        const char* vals[4];
        const size_t na = leptris_element_attributes_raw(c, names, vals, 4);
        EXPECT_GE(na, 1u);
        if (na >= 1u) {
            EXPECT_STREQ(names[na - 1], "n:b");
            EXPECT_STREQ(vals[na - 1], "c");
        }
        EXPECT_EQ(leptris_dp_last_arena_spilled(), 0) << "namespace shape";
        leptris_document_free(d);
    }

    /* No entity-expansion shape here: an internal-subset `<!ENTITY e
     * "<a/>">` expands to TEXT in this engine (the tree keeps a text
     * run, not an `<a/>` element), so `&e;` at 3 bytes cannot beat the
     * 4-byte element density. `len/4` is therefore an exact upper
     * bound on the element count for every document this parser
     * accepts on the strict lane. */
}

/* ---- #2473: the RECOVER and attribute-bearing sub-KB shapes ---- */

/* The two "config with attributes" rows of #2473's table: 429 B /
 * 21 elements / 20 attributes (39,447 B on the #2472 build) and
 * 839 B / 31 / 60 (65,782 B). Both are the bounded lane's own
 * arithmetic — the reservation depends on the length alone — so the
 * byte counts are pinned and the tree is verified. */
static std::string make_config_attrs_429() {
    std::string xml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<config v=\"1\">\n"
        "  <database k=\"v\">\n";
    for (int i = 0; i < 16; i++)
        xml += "    <e" + std::to_string(i) + " a=\"v\"/>\n";
    xml += "    <e16>text</e16>\n    <e17>text</e17>\n  </database>\n"
           "  <cache c=\"1\" d=\"ppppppp2\"/>\n</config>\n";
    return xml;
}

static std::string make_config_attrs_839() {
    std::string xml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?><config v=\"1\">"
        "<database k=\"v\">";
    for (int i = 0; i < 28; i++)
        xml += "<l" + std::to_string(i) + " a=\"1\" b=\"2\"/>";
    xml += "</database><cache c=\"w\" d=\"w";
    xml.append(237, 'p');   /* value padding to the issue's 839 bytes */
    xml += "\"/></config>";
    return xml;
}

static void count_elems_attrs(LeptrisElement e, size_t* elems,
                              size_t* attrs) {
    (*elems)++;
    *attrs += leptris_element_attribute_count(e);
    for (LeptrisElement c = leptris_element_first_child_any(e); c;
         c = leptris_element_next_sibling_any(c))
        count_elems_attrs(c, elems, attrs);
}

/* Assert one shape: it parses, the span is under the macOS cliff, the
 * parse stayed inside it, and the span is at most `ceiling` bytes (the
 * measured reservation plus headroom — the half that fails if a
 * reservation is widened back). */
static void expect_pooled_span(const char* xml, size_t len, int recover,
                               size_t ceiling, size_t want_elems,
                               size_t want_attrs) {
    SCOPED_TRACE(std::string("len=") + std::to_string(len) +
                 (recover ? " recover" : " strict"));
    LeptrisDocument d = recover
        ? leptris_parse_string_flags(xml, len, LEPTRIS_PARSE_RECOVER, NULL)
        : leptris_parse_string(xml, len, NULL);
    ASSERT_NE(d, nullptr);
    const size_t cap = leptris_dp_last_arena_cap();
    ASSERT_GT(cap, 0u) << "the arena hook did not record (LEPTRIS_DEBUG_PARSE)";
    EXPECT_LT(cap, DP_MACOS_ALLOCATOR_CLIFF)
        << "a " << len << "-byte document reserved " << cap << " bytes";
    EXPECT_LE(cap, ceiling) << "the pooled reservation widened";
    EXPECT_EQ(leptris_dp_last_arena_spilled(), 0)
        << "the " << cap << "-byte span was exhausted mid-parse";
    LeptrisElement r = leptris_document_root(d);
    ASSERT_NE(r, nullptr);
    size_t elems = 0, attrs = 0;
    count_elems_attrs(r, &elems, &attrs);
    EXPECT_EQ(elems, want_elems);
    EXPECT_EQ(attrs, want_attrs);
    leptris_document_free(d);
}

TEST_F(CensusCopyArena, RecoverConfigStaysUnderMacosAllocatorCliff) {
    /* #2473 row 1: RECOVER keeps len/3 + 16 — a bare 3-byte `<a>`
     * fragment is a legal RECOVER document, so len/4 is not a bound
     * there — which put the 281-byte config shape at 35,481 B (8% over
     * the cliff) on the #2472 build. The pooled sub-KB reservation
     * keys on the 3-byte RECOVER unit: 18,277 B measured, 20 KB
     * pinned. */
    ASSERT_EQ(sizeof(kConfigShapeXml) - 1u, 281u);
    expect_pooled_span(kConfigShapeXml, sizeof(kConfigShapeXml) - 1u,
                       1, 20u * 1024u, 10u, 0u);
}

TEST_F(CensusCopyArena, AttrBearingConfigsStayUnderMacosAllocatorCliff) {
    /* #2473 rows 2-3: the independent per-kind maxima reserved for
     * 123 elements AND 123 attributes in a 429-byte document (21/20
     * real), and for 225 of each in 839 bytes (31/60 real). */
    const std::string a429 = make_config_attrs_429();
    ASSERT_EQ(a429.size(), 429u);           /* 39,447 B -> 20,841 B */
    expect_pooled_span(a429.data(), a429.size(), 0, 24u * 1024u, 21u, 20u);

    const std::string a839 = make_config_attrs_839();
    ASSERT_EQ(a839.size(), 839u);           /* 65,782 B -> 31,754 B */
    expect_pooled_span(a839.data(), a839.size(), 0, 31u * 1024u + 900u,
                       31u, 60u);
}

/* The pooled reservation replaces five independent per-kind maxima with
 * one content budget, so every sub-KB shape that sits AT a density
 * bound must still carve inside its span. `leptris_dp_last_arena_spilled`
 * is the falsifiable half: a pool that is too tight shows up as a span
 * the parse outgrew. */
static void expect_dense_tiny_no_spill(const std::string& xml,
                                       const char* label) {
    SCOPED_TRACE(std::string(label) + " len=" + std::to_string(xml.size()));
    ASSERT_LT(xml.size(), 1024u);
    LeptrisDocument d = leptris_parse_string(xml.data(), xml.size(), NULL);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_dp_last_arena_spilled(), 0)
        << "the " << leptris_dp_last_arena_cap()
        << "-byte span was exhausted mid-parse (" << label << ")";
    char* out = leptris_document_serialize(d, NULL);
    ASSERT_NE(out, nullptr);
    EXPECT_EQ(std::string(out), xml) << label;
    leptris_free_string(out);
    leptris_document_free(d);
}

TEST_F(CensusCopyArena, TextDenseTinyDocStaysOffTheGrowthChain) {
    /* #2473 lever: `<a/>t` is the 5-byte text-node density floor (a
     * text run needs a markup terminator), so 1,007 bytes hold 200 text
     * nodes — the shape the est_elems x 64 node_overhead used to
     * cover. 32-slot refill pages keep every node inside the pool. */
    std::string xml = "<r>";
    for (int i = 0; i < 200; i++) xml += "<a/>t";
    xml += "</r>";
    ASSERT_EQ(xml.size(), 1007u);
    expect_dense_tiny_no_spill(xml, "200 text nodes");
}

TEST_F(CensusCopyArena, CpiAndAttrTextDenseTinyDocsStayOffTheGrowthChain) {
    /* PI nodes: `<?a?>` is the 5-byte cpi density floor. */
    {
        std::string xml = "<r>";
        for (int i = 0; i < 200; i++) xml += "<?a?>";
        xml += "</r>";
        expect_dense_tiny_no_spill(xml, "200 PI nodes");
    }
    /* The pool's own density anchor: `<b a=""/>t` spends its bytes on
     * an element AND an attribute AND a raw-attr entry AND an ns cache
     * AND a text node at once — the densest legal sub-KB unit (192 B
     * per 10 input bytes). */
    {
        std::string xml = "<r>";
        for (int i = 0; i < 90; i++) xml += "<b a=\"\"/>t";
        xml += "</r>";
        expect_dense_tiny_no_spill(xml, "90 attr+text units");
    }
    /* One attribute on the root: the first ns-cache and raw-attr chunk
     * used to be 4,096 + 3,072 B — 7 KB of chunks for one attribute. */
    expect_dense_tiny_no_spill(std::string("<r a=\"1\"/>"), "single attribute");
    /* Namespace activity: every element carries a prefix and an xmlns
     * declaration (ns cache + raw entry + a namespace struct each). */
    {
        std::string xml = "<r>";
        for (int i = 0; i < 41; i++) xml += "<a xmlns:n=\"u\" n:b=\"c\"/>";
        xml += "</r>";
        ASSERT_LT(xml.size(), 1024u);
        expect_dense_tiny_no_spill(xml, "41 xmlns elements");
    }
}

TEST(CopyCensusCrKernel, MatchesScalarAcrossOffsetsAndClasses) {

    /* #2352 phase 2: verify leptris_copy_census_cr agrees with its scalar
     * oracle across every byte lane (0..96) for CR, LF, tab, '&', and
     * high-bit bytes. */
    const unsigned char probes[] = {'\r', '\n', '\t', '&', 0x80, 0xFF, 'a'};
    for (size_t len : {0u, 1u, 15u, 16u, 31u, 32u, 33u, 63u, 64u, 97u}) {
        for (unsigned char ch : probes) {
            for (size_t pos = 0; pos < (len ? len : 1u); pos += (len > 35 ? 7 : 1)) {
                std::string src(len, 'x');
                if (len) src[pos] = (char)ch;
                std::vector<char> dst_d(len + 1, '\0'), dst_s(len + 1, '\0');
                int dh = -1, da = -1, dw = -1, dc = -1;
                int sh = -1, sa = -1, sw = -1, sc = -1;
                leptris_copy_census_cr(dst_d.data(), src.data(), len,
                                       &dh, &da, &dw, &dc);
                leptris_copy_census_cr_scalar(dst_s.data(), src.data(), len,
                                              &sh, &sa, &sw, &sc);
                ASSERT_EQ(std::string(dst_d.data(), len), src);
                ASSERT_EQ(std::string(dst_d.data(), len),
                          std::string(dst_s.data(), len));
                ASSERT_EQ(dh, sh) << "len=" << len << " ch=" << (int)ch << " pos=" << pos;
                ASSERT_EQ(da, sa) << "len=" << len << " ch=" << (int)ch << " pos=" << pos;
                ASSERT_EQ(dw, sw) << "len=" << len << " ch=" << (int)ch << " pos=" << pos;
                ASSERT_EQ(dc, sc) << "len=" << len << " ch=" << (int)ch << " pos=" << pos;
            }
        }
    }
}

/* #2567: the bounded-census ceiling rose from 1 MB to 8 MB so
 * multi-MB text-heavy documents skip the standalone count3_high
 * pre-scan (text-heavy-2MB spent 73% of its parse CPU in it). The
 * lane is observable through the arena span it reserves: the bounded
 * lane sizes from len-derived bounds (est_elems = len/4+8 capped at
 * 256K), while the exact-count lane sized the 2 MB text-only document
 * at ~3.2 MB. Pin both the lane and the parsed result. */
TEST_F(CensusCopyArena, MultiMbTextHeavyRidesBoundedLane) {
    std::string xml = "<r>";
    const std::string unit = "lorem_ipsum_dolor_sit_amet_ ";
    while (xml.size() < (2u << 20) - 64) xml += unit;
    xml += "</r>";
    ASSERT_GT(xml.size(), 1024u * 1024u);
    ASSERT_LT(xml.size(), 8u * 1024u * 1024u);
    const std::string body = xml.substr(3, xml.size() - 3 - 4);

    LeptrisStatus st = (LeptrisStatus)0;
    LeptrisDocument d = leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(st, LEPTRIS_OK);
    /* bounded lane: len-derived element bound (~9.4 MB elem block plus
     * text_room/pos/slack) — the exact-count lane caps here at ~3.2 MB */
    EXPECT_GT(leptris_dp_last_arena_cap(), 4u * xml.size())
        << "2 MB text-heavy doc did not ride the bounded-census lane";
    EXPECT_EQ(leptris_dp_last_arena_spilled(), 0);

    LeptrisElement r = leptris_document_root(d);
    ASSERT_NE(r, nullptr);
    EXPECT_STREQ(leptris_element_name(r), "r");
    LeptrisNodeRef t = leptris_node_first_child((LeptrisNodeRef)r);
    ASSERT_NE(t, nullptr);
    ASSERT_EQ(leptris_node_get_type(t), LEPTRIS_NODE_TYPE_TEXT);
    EXPECT_EQ(leptris_node_next_sibling(t), nullptr);
    const char* content = leptris_text_node_get_content(t);
    ASSERT_NE(content, nullptr);
    EXPECT_EQ(std::string(content), body);

    char* out = leptris_document_serialize(d, NULL);
    ASSERT_NE(out, nullptr);
    EXPECT_EQ(std::string(out), xml);
    leptris_free_string(out);
    leptris_document_free(d);
}

/* #2567: an element-dense multi-MB document (2 MB, ~299k elements —
 * past the 256K element sizing cap) still parses every element through
 * the bounded lane's overflow chain, with the sibling/parent edges
 * intact. */
TEST_F(CensusCopyArena, MultiMbDenseDocOverflowsTheElemCapCleanly) {
    std::string xml = "<r>\n";
    size_t count = 0;
    while (xml.size() < (2u << 20) - 32) {
        xml += "  <a/>\n";
        count++;
    }
    xml += "</r>\n";
    ASSERT_GT(xml.size(), 1024u * 1024u);
    ASSERT_GT(count, 256u * 1024u);   /* exceeds DP_CENSUS_COPY_LT_CAP */

    LeptrisDocument d = leptris_parse_string(xml.data(), xml.size(), NULL);
    ASSERT_NE(d, nullptr);
    LeptrisElement r = leptris_document_root(d);
    ASSERT_NE(r, nullptr);
    EXPECT_STREQ(leptris_element_name(r), "r");
    /* child_count is the 16-bit aux slot (wraps past 65,535 children —
     * the pre-existing public contract), so walk the chain instead. */
    size_t n = 0;
    for (LeptrisElement c = leptris_element_first_child_any(r); c;
         c = leptris_element_next_sibling_any(c), n++) {
        ASSERT_STREQ(leptris_element_name(c), "a") << "child " << n;
        ASSERT_EQ(leptris_element_parent(c), r) << "child " << n;
    }
    EXPECT_EQ(n, count);
    leptris_document_free(d);
}
