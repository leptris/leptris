// test/dom/test_text_borrowed.cpp — text node storage invariants.
//
// History: TODO 115 Phase B introduced borrowed (non-owning) text
// content; #1299 documented lane-dependent get_content serve modes.
// #1285 slice 4 COLLAPSED the model: content is ALWAYS NUL-terminated
// (every parse lane terminates the run in the doc-owned buffer before
// carving the node), the pool/borrowed fields are gone (node 64 -> 48
// bytes), and leptris_text_get_content is a plain field read. These
// tests now pin the slice-4 invariants.

#include <gtest/gtest.h>
#include <cstring>
#include <string>
#include <cstdlib>
#include "leptris.h"

extern "C" {
/* Internal headers — required to inspect the borrowed flag / content_len. */
#include "node.h"
#include "text.h"
}

TEST(TextBorrowed, ParsedTextNodeIsTerminatedInPlace) {
    const char xml[] = "<r>hello world</r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);

    LeptrisNodeRef child = leptris_node_first_child(leptris_element_as_node(root));
    ASSERT_NE(child, nullptr);
    ASSERT_EQ(child->type, LEPTRIS_NODE_TYPE_TEXT);

    LeptrisTextNode* text = (LeptrisTextNode*)child;
    EXPECT_EQ(text->content_len, std::strlen("hello world"));
    /* #1285 slice 4: the run is NUL-terminated IN PLACE in the
     * doc-owned input copy — no pool copy, no serve mode. #1285
     * slice 4b: content is an int32 self-relative offset; decode
     * twice — the pointer must be stable across calls. */
    const char* c1 = leptris_textnode_content(text);
    const char* c2 = leptris_textnode_content(text);
    ASSERT_NE(c1, nullptr);
    EXPECT_EQ(c1, c2) << "decode is deterministic";
    EXPECT_EQ(c1[text->content_len], '\0')
        << "run must be terminated at [content_len]";
    EXPECT_EQ(leptris_text_get_content(text), c1);
    EXPECT_STREQ(leptris_text_get_content(text), "hello world");

    leptris_document_free(doc);
}

TEST(TextBorrowed, NodeStructIsBaseAndFiveInt32) {
    /* #1285 slice 4b + #1320: the content pointer became an int32
     * self-relative byte offset, and the detached-owner backref
     * (#1320) joined it as a fifth int32. Width-independent
     * invariant: base + FIVE int32s (content off, uint32 len,
     * int32 next, int32 parent, int32 owner doc), int32-aligned —
     * nothing else. 40 -> 32 on LP64; 32 on ILP32. Encoding:
     * content_off 0 = NULL, LEPTRIS_COMPACT_INT32_EMPTY = static ""
     * (ws-strip sentinel, no overflow-table entry per stripped
     * node), any other value = self-relative offset with the
     * overflow-table fallback (same machinery as the tree edges);
     * owner_doc_off 0 = unstamped (parse-carved nodes attach). The
     * parse-time bulk strides (dp text block, il lane table)
     * hardcode this layout economics — a silent field growth would
     * erode the #1222 parse win. */
    /* C++11: no constexpr lambda — inline the round-ups. */
    constexpr size_t kA = alignof(int32_t);
    constexpr size_t kRaw = sizeof(LeptrisNode) + 5 * sizeof(int32_t);
    constexpr size_t kAligned = (kRaw + kA - 1) / kA * kA;
    static_assert(sizeof(LeptrisTextNode) == kAligned,
                  "LeptrisTextNode must be base + int32 content off + "
                  "uint32 len + int32 next + int32 parent + int32 owner "
                  "(int32-aligned) — no content pointer "
                  "(#1285 slice 4b, #1320)");
    EXPECT_EQ(sizeof(LeptrisTextNode), kAligned);
    /* #2279: base 12 -> 8 took the node to 28 (kAligned tracks it). */
    EXPECT_EQ(sizeof(LeptrisTextNode), (size_t)28);
}

TEST(TextBorrowed, PublicAccessorsReturnCorrectContent) {
    const char xml[] = "<r>hello world</r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);

    EXPECT_STREQ(leptris_element_text(root), "hello world");

    LeptrisNodeRef child = leptris_node_first_child(leptris_element_as_node(root));
    EXPECT_STREQ(leptris_text_node_get_content(child), "hello world");

    leptris_document_free(doc);
}

TEST(TextBorrowed, RoundTripsThroughSerialize) {
    const char xml[] = "<r>hello &amp; world</r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    char* serialized = leptris_document_serialize(doc, NULL);
    ASSERT_NE(serialized, nullptr);
    EXPECT_NE(std::string(serialized).find("hello &amp; world"), std::string::npos);
    leptris_free(serialized);

    leptris_document_free(doc);
}

TEST(TextBorrowed, EntityTextIsExpandedOnAccess) {
    /* Text with entities is stored borrowed on the fast parse path
     * and expanded lazily when leptris_text_get_content reads it.
     * This keeps entity-containing inputs on the zero-copy parse
     * path instead of forcing legacy-parser fallback. */
    const char xml[] = "<r>a&amp;b</r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    LeptrisNodeRef child = leptris_node_first_child(leptris_element_as_node(root));
    ASSERT_NE(child, nullptr);
    ASSERT_EQ(child->type, LEPTRIS_NODE_TYPE_TEXT);

    LeptrisTextNode* text = (LeptrisTextNode*)child;
    const char* content = leptris_text_get_content(text);
    ASSERT_NE(content, nullptr);
    EXPECT_STREQ(content, "a&b");

    leptris_document_free(doc);
}

TEST(TextBorrowed, MaterializationIsStableAcrossCalls) {
    /* After the first leptris_element_text call materializes a
     * NUL-terminated copy, the borrowed flag flips to 0 and subsequent
     * calls return the same pointer (no re-materialization). */
    const char xml[] = "<r>xyz</r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);

    const char* first = leptris_element_text(root);
    ASSERT_STREQ(first, "xyz");

    LeptrisNodeRef child = leptris_node_first_child(leptris_element_as_node(root));
    LeptrisTextNode* text = (LeptrisTextNode*)child;
    EXPECT_EQ(leptris_text_get_content(text),
              leptris_textnode_content(text))
        << "get_content decodes the same offset (#1285 slice 4b)";

    const char* second = leptris_element_text(root);
    EXPECT_EQ(second, first) << "repeated calls return the same pointer";

    leptris_document_free(doc);
}

/* #1299: both serve modes uphold the get_content contract for parsed
 * text. The interleaved lane is exercised with the env gate forced
 * in-process (same toggle discipline as test/parser/test_interleaved.cpp;
 * empty-string values count as off for MSVC). */
#ifdef _WIN32
static void tb_set_env(const char* k, const char* v) { _putenv_s(k, v); }
static void tb_unset_env(const char* k) { _putenv_s(k, ""); }
#else
static void tb_set_env(const char* k, const char* v) { setenv(k, v, 1); }
static void tb_unset_env(const char* k) { unsetenv(k); }
#endif

TEST(TextBorrowed, ServeContractHoldsInBothParseLanes) {
    const char* xml = "<r>hello world</r>";
    for (int lane = 0; lane <= 1; lane++) {
        SCOPED_TRACE(lane ? "interleaved" : "classic");
        if (lane) tb_set_env("LEPTRIS_INTERLEAVED", "1");
        else tb_unset_env("LEPTRIS_INTERLEAVED");
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
        ASSERT_NE(doc, nullptr);
        LeptrisElement root = leptris_document_root(doc);
        ASSERT_NE(root, nullptr);
        LeptrisNodeRef child =
            leptris_node_first_child(leptris_element_as_node(root));
        ASSERT_NE(child, nullptr);
        ASSERT_EQ(child->type, LEPTRIS_NODE_TYPE_TEXT);

        LeptrisTextNode* text = (LeptrisTextNode*)child;
        EXPECT_EQ(text->content_len, std::strlen("hello world"));
        /* terminated in place in BOTH lanes (#1285 slice 4) */
        const char* a = leptris_text_get_content(text);
        ASSERT_NE(a, nullptr);
        EXPECT_EQ(a[text->content_len], '\0');
        EXPECT_STREQ(a, "hello world");
        EXPECT_EQ(a, leptris_textnode_content(text))
            << "get_content returns the in-place view in both lanes";
        EXPECT_STREQ(leptris_element_text(root), "hello world");

        leptris_document_free(doc);
    }
    tb_unset_env("LEPTRIS_INTERLEAVED");
}
