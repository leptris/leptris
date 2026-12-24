// test/abi/test_parse_fragment.cpp — Specs for leptris_parse_fragment
// (TODO 148 Phase 4).
//
// Parses XML fragments (multiple top-level nodes allowed) into a
// synthetic container element.

#include <gtest/gtest.h>
#include "leptris.h"
#include <cstring>
#include <string>

namespace {
LeptrisDocument Parse(const char* xml) {
    LeptrisStatus st = LEPTRIS_OK;
    return leptris_parse_string(xml, std::strlen(xml), &st);
}
}  // namespace

TEST(ParseFragment, NullArgsReturnNull) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument dest = Parse("<r/>");
    EXPECT_EQ(leptris_parse_fragment(nullptr, 4, dest, &st), nullptr);
    EXPECT_EQ(leptris_parse_fragment("<a/>", 4, nullptr, &st), nullptr);
    EXPECT_EQ(leptris_parse_fragment("<a/>", 0, dest, &st), nullptr);
    leptris_document_free(dest);
}

TEST(ParseFragment, SingleElementChild) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument dest = Parse("<root/>");
    LeptrisElement frag = leptris_parse_fragment("<a/>", 4, dest, &st);
    ASSERT_NE(frag, nullptr);
    EXPECT_STREQ(leptris_element_name(frag), "#document-fragment");
    EXPECT_EQ(leptris_element_child_count(frag), 1u);
    LeptrisElement a = leptris_element_first_child(frag, "a");
    EXPECT_NE(a, nullptr);
    leptris_document_free(dest);
}

TEST(ParseFragment, MultipleTopLevelElements) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument dest = Parse("<root/>");
    LeptrisElement frag = leptris_parse_fragment("<a/><b/><c/>", 12, dest, &st);
    ASSERT_NE(frag, nullptr);
    EXPECT_EQ(leptris_element_child_count(frag), 3u);
    leptris_document_free(dest);
}

TEST(ParseFragment, MixedContentPreserved) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument dest = Parse("<root/>");
    const char* src = "text<a/><!--c-->";
    LeptrisElement frag = leptris_parse_fragment(src, std::strlen(src), dest, &st);
    ASSERT_NE(frag, nullptr);
    // Walk via node API to verify order: text, element, comment.
    LeptrisNodeRef n = leptris_node_first_child(leptris_element_as_node(frag));
    ASSERT_NE(n, nullptr);
    EXPECT_EQ(leptris_node_get_type(n), 1 /* TEXT */);
    n = leptris_node_next_sibling(n);
    ASSERT_NE(n, nullptr);
    EXPECT_EQ(leptris_node_get_type(n), 0 /* ELEMENT */);
    n = leptris_node_next_sibling(n);
    ASSERT_NE(n, nullptr);
    EXPECT_EQ(leptris_node_get_type(n), 2 /* COMMENT */);
    leptris_document_free(dest);
}

TEST(ParseFragment, MoveChildrenIntoExistingTree) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument dest = Parse("<root><target/></root>");
    LeptrisElement root = leptris_document_root(dest);
    LeptrisElement target = leptris_element_first_child(root, "target");

    LeptrisElement frag = leptris_parse_fragment("<a/><b/>", 8, dest, &st);
    ASSERT_NE(frag, nullptr);

    // Move all children of frag into target.
    LeptrisNodeRef child = leptris_node_first_child(leptris_element_as_node(frag));
    while (child) {
        LeptrisNodeRef next = leptris_node_next_sibling(child);
        leptris_element_append_child(target, (LeptrisElement)child);
        child = next;
    }
    EXPECT_EQ(leptris_element_child_count(target), 2u);
    EXPECT_EQ(leptris_element_child_count(frag), 0u);

    leptris_document_free(dest);
}

TEST(ParseFragment, NestedSubtreePreserved) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument dest = Parse("<r/>");
    const char* src = "<outer x='1'><inner>text</inner></outer>";
    LeptrisElement frag = leptris_parse_fragment(src, std::strlen(src), dest, &st);
    ASSERT_NE(frag, nullptr);
    LeptrisElement outer = leptris_element_first_child(frag, "outer");
    ASSERT_NE(outer, nullptr);
    EXPECT_EQ(leptris_element_attribute_count(outer), 1u);
    EXPECT_STREQ(leptris_element_attribute(outer, "x"), "1");
    LeptrisElement inner = leptris_element_first_child(outer, "inner");
    ASSERT_NE(inner, nullptr);
    EXPECT_STREQ(leptris_element_text(inner), "text");
    leptris_document_free(dest);
}

// libxml2 xmlParseInNodeContext — the face behind Nokogiri's
// Document#fragment / Node#add_child(String) — ALWAYS recovers: a
// malformed fragment yields a best-effort tree plus errors, never a
// failure. The verdicts below were read off libxml2 2.13.9.
TEST(ParseFragment, UnclosedTagRecoversLikeLibxml2) {
    LeptrisStatus st = LEPTRIS_ERROR_PARSE;
    LeptrisDocument dest = Parse("<r/>");
    LeptrisElement frag = leptris_parse_fragment("<a>", 3, dest, &st);
    ASSERT_NE(frag, nullptr);
    EXPECT_EQ(st, LEPTRIS_OK);
    EXPECT_EQ(leptris_element_child_count(frag), 1u);
    EXPECT_NE(leptris_element_first_child(frag, "a"), nullptr);
    leptris_document_free(dest);
}

TEST(ParseFragment, BareAmpersandDroppedLikeLibxml2) {
    LeptrisStatus st = LEPTRIS_ERROR_PARSE;
    LeptrisDocument dest = Parse("<r/>");
    const char* src = "a & b";
    LeptrisElement frag = leptris_parse_fragment(src, std::strlen(src), dest, &st);
    ASSERT_NE(frag, nullptr);
    ASSERT_EQ(st, LEPTRIS_OK);
    // One TEXT node (leptris_element_child_count counts elements
    // only — size the mixed list with leptris_node_children).
    ASSERT_EQ(leptris_node_children(leptris_element_as_node(frag),
                                    nullptr, 0), 1u);
    LeptrisNodeRef text =
        leptris_node_first_child(leptris_element_as_node(frag));
    ASSERT_NE(text, nullptr);
    EXPECT_STREQ(leptris_text_node_get_content(text), "a  b");

    // The 1.10.11 strict bare-& rejection made this shape fail
    // outright (leptris-ruby adoption_spec: add_child(String)).
    const char* src2 = "<a>text & more</a>";
    LeptrisElement frag2 = leptris_parse_fragment(src2, std::strlen(src2), dest, &st);
    ASSERT_NE(frag2, nullptr);
    ASSERT_EQ(st, LEPTRIS_OK);
    LeptrisElement a = leptris_element_first_child(frag2, "a");
    ASSERT_NE(a, nullptr);
    EXPECT_STREQ(leptris_element_text(a), "text  more");
    leptris_document_free(dest);
}

TEST(ParseFragment, UnescapedLtDroppedLikeLibxml2) {
    LeptrisStatus st = LEPTRIS_ERROR_PARSE;
    LeptrisDocument dest = Parse("<r/>");
    const char* src = "text < b";
    LeptrisElement frag = leptris_parse_fragment(src, std::strlen(src), dest, &st);
    ASSERT_NE(frag, nullptr);
    ASSERT_EQ(st, LEPTRIS_OK);
    LeptrisNodeRef text = leptris_node_first_child(leptris_element_as_node(frag));
    ASSERT_NE(text, nullptr);
    EXPECT_STREQ(leptris_text_node_get_content(text), "text  b");
    leptris_document_free(dest);
}

TEST(ParseFragment, MismatchedCloseClosesInnermostOnly) {
    LeptrisStatus st = LEPTRIS_ERROR_PARSE;
    LeptrisDocument dest = Parse("<r/>");
    // </a> closes <b> and is dropped; EOF closes <a>.
    const char* src = "<a><b></a>";
    LeptrisElement frag = leptris_parse_fragment(src, std::strlen(src), dest, &st);
    ASSERT_NE(frag, nullptr);
    ASSERT_EQ(st, LEPTRIS_OK);
    ASSERT_EQ(leptris_element_child_count(frag), 1u);
    LeptrisElement a = leptris_element_first_child(frag, "a");
    ASSERT_NE(a, nullptr);
    EXPECT_EQ(leptris_element_child_count(a), 1u);
    EXPECT_NE(leptris_element_first_child(a, "b"), nullptr);
    leptris_document_free(dest);
}

TEST(ParseFragment, StrayCloseEndsTheFragmentLikeLibxml2) {
    LeptrisStatus st = LEPTRIS_ERROR_PARSE;
    LeptrisDocument dest = Parse("<r/>");
    // "chunk is not well balanced": everything after the stray close
    // is dropped.
    const char* src = "<a/></x><b/>";
    LeptrisElement frag = leptris_parse_fragment(src, std::strlen(src), dest, &st);
    ASSERT_NE(frag, nullptr);
    ASSERT_EQ(st, LEPTRIS_OK);
    ASSERT_EQ(leptris_element_child_count(frag), 1u);
    EXPECT_NE(leptris_element_first_child(frag, "a"), nullptr);

    LeptrisElement empty = leptris_parse_fragment("</x>", 4, dest, &st);
    ASSERT_NE(empty, nullptr);
    EXPECT_EQ(st, LEPTRIS_OK);
    EXPECT_EQ(leptris_element_child_count(empty), 0u);
    leptris_document_free(dest);
}
