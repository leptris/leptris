/* test/parser/test_noblanks_mixed_content.cpp — leptris#2511.
 *
 * LEPTRIS_PARSE_DROP_WS_TEXT (ParseOptions.noblanks) dropped every
 * whitespace-only text node, including those in MIXED content. The
 * libxml2 XML_PARSE_NOBLANKS policy (Nokogiri noblanks) classifies a
 * blank run against its parent element: an element-only model drops
 * blank runs, but once the element carries character data the blanks
 * are content and survive (libxml2 areBlanks: the parser's per-element
 * `space` state turns to -2 on the first emitted character data; an
 * empty element whose content is only blanks and closes immediately
 * also keeps them).
 *
 * The issue repro: `<r>t\n<b/>\n</r>` with noblanks must keep the
 * trailing "\n" (r is mixed content); `<r>\n<a/>\n</r>` (element-only)
 * still drops both runs. */

#include <gtest/gtest.h>

#include "leptris.h"

#include <cstring>
#include <string>

namespace {

LeptrisDocument parse_noblanks(const char* xml) {
    return leptris_parse_string_flags(xml, std::strlen(xml),
                                      LEPTRIS_PARSE_DROP_WS_TEXT, nullptr);
}

/* "<tag>" for elements, T"content" for text nodes, joined by spaces. */
std::string children_of(LeptrisElement parent) {
    std::string out;
    for (LeptrisNodeRef n = leptris_node_first_child(
             leptris_element_as_node(parent));
         n; n = leptris_node_next_sibling(n)) {
        if (!out.empty()) out += " ";
        if (leptris_node_get_type(n) == LEPTRIS_NODE_TYPE_TEXT) {
            out += "T\"";
            out += leptris_text_node_get_content(n);
            out += "\"";
        } else if (leptris_node_get_type(n) ==
                   LEPTRIS_NODE_TYPE_ELEMENT) {
            out += "<";
            out += leptris_element_name((LeptrisElement)n);
            out += ">";
        } else {
            out += "?";
        }
    }
    return out;
}

std::string root_children(const char* xml) {
    LeptrisDocument doc = parse_noblanks(xml);
    if (!doc) return "(null)";
    std::string out = children_of(leptris_document_root(doc));
    leptris_document_free(doc);
    return out;
}

} // namespace

/* The issue's exact repro. */
TEST(ParseNoblanks, MixedContentKeepsTrailingBlank) {
    EXPECT_EQ(root_children("<r>t\n<b/>\n</r>"),
              "T\"t\n\" <b> T\"\n\"");
}

/* Element-only content is unchanged: both indentation runs drop. */
TEST(ParseNoblanks, ElementOnlyContentStillDropsBlanks) {
    EXPECT_EQ(root_children("<r>\n<a/>\n</r>"), "<a>");
    EXPECT_EQ(root_children("<r>\n  <a/>\n  <b/>\n</r>"), "<a> <b>");
}

/* Mixed content where the non-blank text precedes a later element:
 * the blank after the element is content too (the parent has seen
 * character data). */
TEST(ParseNoblanks, MixedContentKeepsBlankAfterLaterElement) {
    EXPECT_EQ(root_children("<r><b/>t<c/>\n</r>"), "<b> T\"t\" <c> T\"\n\"");
}

/* The mixed rule is per element: a mixed child keeps its blanks
 * while its element-only parent still drops the indentation around
 * it. */
TEST(ParseNoblanks, MixedChildKeepsBlanksWhileParentDrops) {
    EXPECT_EQ(root_children("<r>\n<a>t\n<b/>\n</a>\n</r>"),
              "<a>");
    LeptrisDocument doc = parse_noblanks("<r>\n<a>t\n<b/>\n</a>\n</r>");
    ASSERT_NE(doc, nullptr);
    LeptrisElement r = leptris_document_root(doc);
    LeptrisElement a = (LeptrisElement)leptris_node_first_child(
        leptris_element_as_node(r));
    ASSERT_NE(a, nullptr);
    EXPECT_EQ(children_of(a), "T\"t\n\" <b> T\"\n\"");
    leptris_document_free(doc);
}

/* A whitespace-only element's content is kept (libxml2 areBlanks: no
 * children yet and the markup is the closing tag). */
TEST(ParseNoblanks, BlankOnlyElementKeepsContent) {
    EXPECT_EQ(root_children("<r>  </r>"), "T\"  \"");
}

/* Boundary whitespace of non-blank text stays data (the #677 rule
 * folded into the same classifier). */
TEST(ParseNoblanks, NonBlankBoundariesStayData) {
    EXPECT_EQ(root_children("<p> leading</p>"), "T\" leading\"");
    EXPECT_EQ(root_children("<r><a/>text  <b/>  </r>"),
              "<a> T\"text  \" <b> T\"  \"");
}
