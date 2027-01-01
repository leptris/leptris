// test_page_loop_spill — leptris#2384 regression: the page loop's
// tree-edge stores must be doc-aware compact offsets.
//
// The 1.2 MB fixture (lutaml/ea spec data, BSD-2-Clause, Ribose) parses
// with the arena estimated to the byte (4433792 of 4433798 bytes used):
// the page loop bails to the classic path on the first short allocation,
// classic's pool allocations land in an arena-extension block far from
// the arena (>2 GB on macOS arm64), and the resumed page loop used to
// raw-cast the heap-to-arena delta — a truncated int32 decoding to a wild
// sibling pointer; serializing the root then crashed in
// serialize_element_compact (SIGSEGV/SIGBUS, #2384).

#include <gtest/gtest.h>

extern "C" {
#include "leptris.h"
}

#include <cstdio>
#include <cstring>
#include <string>

namespace {

std::string read_fixture(const char* name) {
    std::string path =
        std::string(LEPTRIS_FIXTURES_DIR) + "/page_loop_spill/" + name;
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return std::string();
    std::string data;
    char buf[8192];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0)
        data.append(buf, n);
    std::fclose(f);
    return data;
}

TEST(PageLoopSpill, TightArenaTreeSerializes) {
    std::string xml = read_fixture("document_templates.xml");
    ASSERT_FALSE(xml.empty());
    ASSERT_GT(xml.size(), 1000000u);

    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr) << "status " << (int)st;
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);

    size_t children = 0;
    for (LeptrisElement c = leptris_element_first_child_any(root); c;
         c = leptris_element_next_sibling_any(c)) {
        children++;
        (void)leptris_element_name(c);
    }
    EXPECT_GT(children, 0u);

    char* out = leptris_element_serialize(root, nullptr);
    ASSERT_NE(out, nullptr);
    EXPECT_GT(std::strlen(out), 1000000u);
    EXPECT_EQ(out[0], '<');
    leptris_free_string(out);
    leptris_document_free(doc);
}

// #2740 follow-up: a sub-KB document whose classic-lane pool pages
// spill into the arena grow chain (macOS zones place the 64 KB grow
// chunk >2 GB from the primary arena). The resumed page loop inherited
// those pool cursors and raw-cast their deltas (dp_pl_edge), so the
// second attribute-bearing child's edges decoded to wild pointers
// (libxslt bug-183 SIGBUS via current()/@k). The loop must detect the
// spill and stay on the classic lane's general encoder.
TEST(PageLoopSpill, TinyDocGrowChainCursorsFallBack) {
    const std::string xml =
        "<?xml version=\"1.0\"?>\n"
        "<root><val k=\"one\">hello</val>"
        "<val k=\"two\">2</val></root>\n";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr) << "status " << (int)st;
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    int vals = 0;
    for (LeptrisElement c = leptris_element_first_child_any(root); c;
         c = leptris_element_next_sibling_any(c)) {
        if (strcmp(leptris_element_name(c), "val") != 0) continue;
        vals++;
        EXPECT_NE(leptris_element_attribute(c, "k"), nullptr);
        EXPECT_NE(leptris_element_text(c), nullptr);
    }
    EXPECT_EQ(vals, 2);
    char* out = leptris_element_serialize(root, nullptr);
    ASSERT_NE(out, nullptr);
    EXPECT_NE(std::strstr(out, "<val k=\"one\">hello</val>"), nullptr);
    EXPECT_NE(std::strstr(out, "<val k=\"two\">2</val>"), nullptr);
    leptris_free_string(out);
    leptris_document_free(doc);
}

}  // namespace
