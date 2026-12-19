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

}  // namespace
