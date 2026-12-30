/* test/parser/test_noblanks_mixed_content.cpp — leptris#2511/#2591.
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
 * still drops both runs.
 *
 * #2591: areBlanks also returns 0 (not ignorable) when the space state
 * is preserve — xml:space="preserve" on an element and its descendants
 * keeps every blank run, while xml:space="default" restores the
 * element-content heuristic. Both parse lanes (classic and the
 * interleaved record scan) implement the same state stack. */

#include <gtest/gtest.h>

#include "leptris.h"

#include <cstdlib>
#include <cstring>
#include <string>

namespace {

/* #2591: lane toggle (the interleaved lane is forced on with the
 * 1-byte minimum, same mechanism as test_interleaved.cpp). Windows
 * has no setenv; _putenv_s(k, "") leaves an empty value the lane
 * gates treat as unset. */
#ifdef _WIN32
extern "C" void leptris_dp_env_cache_reset(void);
static void set_env(const char* k, const char* v) {
    _putenv_s(k, v);
    leptris_dp_env_cache_reset();
}
static void unset_env(const char* k) {
    _putenv_s(k, "");
    leptris_dp_env_cache_reset();
}
#else
extern "C" void leptris_dp_env_cache_reset(void);
static void set_env(const char* k, const char* v) {
    setenv(k, v, 1);
    leptris_dp_env_cache_reset();
}
static void unset_env(const char* k) {
    unsetenv(k);
    leptris_dp_env_cache_reset();
}
#endif

LeptrisDocument parse_noblanks(const char* xml) {
    return leptris_parse_string_flags(xml, std::strlen(xml),
                                      LEPTRIS_PARSE_DROP_WS_TEXT, nullptr);
}

/* Parse with the interleaved lane forced on (il) or the classic lane
 * (default); the environment is restored before returning. */
LeptrisDocument parse_noblanks_lane(const char* xml, bool il) {
    if (il) {
        set_env("LEPTRIS_INTERLEAVED", "1");
        set_env("LEPTRIS_IL_MIN", "1");
    } else {
        unset_env("LEPTRIS_INTERLEAVED");
        unset_env("LEPTRIS_IL_MIN");
    }
    LeptrisDocument doc = parse_noblanks(xml);
    unset_env("LEPTRIS_INTERLEAVED");
    unset_env("LEPTRIS_IL_MIN");
    return doc;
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

std::string root_children_lane(const char* xml, bool il) {
    LeptrisDocument doc = parse_noblanks_lane(xml, il);
    if (!doc) return "(null)";
    std::string out = children_of(leptris_document_root(doc));
    leptris_document_free(doc);
    return out;
}

LeptrisNodeRef nth_child(LeptrisElement parent, int idx) {
    LeptrisNodeRef n = leptris_node_first_child(
        leptris_element_as_node(parent));
    while (n && idx-- > 0) n = leptris_node_next_sibling(n);
    return n;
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

/* ---- #2591: xml:space="preserve" / "default" (areBlanks parity) ---- */

/* The issue repro: libxml2 keeps the blank runs around <b> under
 * xml:space="preserve" (libxml2 2.13.9 / Nokogiri noblanks). */
TEST(ParseNoblanks, PreserveKeepsBlankRuns) {
    for (int lane = 0; lane < 2; lane++) {
        SCOPED_TRACE(lane ? "interleaved" : "classic");
        EXPECT_EQ(root_children_lane(
                      "<a xml:space=\"preserve\">\n  <b>x</b>\n</a>",
                      lane != 0),
                  "T\"\n  \" <b> T\"\n\"");
    }
}

/* Preserve is inherited by descendants (libxml2 spacePush copies a
 * non-mixed parent state); a whitespace-only element under preserve
 * keeps its blanks too. */
TEST(ParseNoblanks, PreserveInheritedByDescendants) {
    const char* xml =
        "<a xml:space=\"preserve\">\n"
        " <b>\n"
        "  <c>x</c>\n"
        " </b>\n"
        "</a>";
    for (int lane = 0; lane < 2; lane++) {
        SCOPED_TRACE(lane ? "interleaved" : "classic");
        LeptrisDocument doc = parse_noblanks_lane(xml, lane != 0);
        ASSERT_NE(doc, nullptr);
        LeptrisElement a = leptris_document_root(doc);
        ASSERT_NE(a, nullptr);
        EXPECT_EQ(children_of(a), "T\"\n \" <b> T\"\n\"");
        LeptrisNodeRef b = nth_child(a, 1);
        ASSERT_NE(b, nullptr);
        ASSERT_EQ(leptris_node_get_type(b), LEPTRIS_NODE_TYPE_ELEMENT);
        EXPECT_EQ(children_of((LeptrisElement)b),
                  "T\"\n  \" <c> T\"\n \"");
        leptris_document_free(doc);
    }
    for (int lane = 0; lane < 2; lane++) {
        SCOPED_TRACE(lane ? "interleaved" : "classic");
        EXPECT_EQ(root_children_lane(
                      "<a xml:space=\"preserve\">  </a>", lane != 0),
                  "T\"  \"");
    }
}

/* The issue's nested-override example: xml:space="default" on <b>
 * restores the element-content heuristic for <b>'s subtree; after
 * </b> the parent's preserve state is restored for later siblings. */
TEST(ParseNoblanks, DefaultOverrideRestoresHeuristic) {
    const char* xml =
        "<a xml:space=\"preserve\">\n"
        " <b xml:space=\"default\">\n"
        "  <c>x</c>\n"
        " </b>\n"
        " <d>x</d>\n"
        "</a>";
    for (int lane = 0; lane < 2; lane++) {
        SCOPED_TRACE(lane ? "interleaved" : "classic");
        LeptrisDocument doc = parse_noblanks_lane(xml, lane != 0);
        ASSERT_NE(doc, nullptr);
        LeptrisElement a = leptris_document_root(doc);
        ASSERT_NE(a, nullptr);
        EXPECT_EQ(children_of(a), "T\"\n \" <b> T\"\n \" <d> T\"\n\"");
        LeptrisNodeRef b = nth_child(a, 1);
        ASSERT_NE(b, nullptr);
        ASSERT_EQ(leptris_node_get_type(b), LEPTRIS_NODE_TYPE_ELEMENT);
        EXPECT_EQ(children_of((LeptrisElement)b), "<c>");
        LeptrisNodeRef c = nth_child((LeptrisElement)b, 0);
        ASSERT_NE(c, nullptr);
        ASSERT_EQ(leptris_node_get_type(c), LEPTRIS_NODE_TYPE_ELEMENT);
        EXPECT_EQ(children_of((LeptrisElement)c), "T\"x\"");
        leptris_document_free(doc);
    }
    for (int lane = 0; lane < 2; lane++) {
        SCOPED_TRACE(lane ? "interleaved" : "classic");
        EXPECT_EQ(root_children_lane(
                      "<a xml:space=\"preserve\"><b xml:space=\"default\">"
                      "\n  <c>x</c>\n</b></a>",
                      lane != 0),
                  "<b>");
    }
}

/* xml:space="default" still keeps a whitespace-only element's own
 * content (areBlanks' children==NULL && "</" rule), and the parent's
 * preserve state resumes after the close. */
TEST(ParseNoblanks, DefaultLeafBlankKept) {
    const char* xml =
        "<a xml:space=\"preserve\"><b xml:space=\"default\">\n</b>\n</a>";
    for (int lane = 0; lane < 2; lane++) {
        SCOPED_TRACE(lane ? "interleaved" : "classic");
        LeptrisDocument doc = parse_noblanks_lane(xml, lane != 0);
        ASSERT_NE(doc, nullptr);
        LeptrisElement a = leptris_document_root(doc);
        ASSERT_NE(a, nullptr);
        EXPECT_EQ(children_of(a), "<b> T\"\n\"");
        LeptrisNodeRef b = nth_child(a, 0);
        ASSERT_NE(b, nullptr);
        ASSERT_EQ(leptris_node_get_type(b), LEPTRIS_NODE_TYPE_ELEMENT);
        EXPECT_EQ(children_of((LeptrisElement)b), "T\"\n\"");
        leptris_document_free(doc);
    }
}

/* In the explicit xml:space="default" state character data does NOT
 * flip the state to mixed (libxml2 space 0 vs -1): a trailing blank
 * run after an element is kept only when a text node is the element's
 * first child (areBlanks' children[0] text rule). */
TEST(ParseNoblanks, DefaultHeuristicFirstChildText) {
    for (int lane = 0; lane < 2; lane++) {
        SCOPED_TRACE(lane ? "interleaved" : "classic");
        EXPECT_EQ(root_children_lane(
                      "<a xml:space=\"default\">t<c/>\n</a>", lane != 0),
                  "T\"t\" <c> T\"\n\"");
        EXPECT_EQ(root_children_lane(
                      "<a xml:space=\"default\"><b/>t<c/>\n</a>",
                      lane != 0),
                  "<b> T\"t\" <c>");
    }
}

/* Invalid xml:space values are ignored (libxml2 warns and leaves the
 * inherited state untouched): the value must match exactly. */
TEST(ParseNoblanks, InvalidXmlSpaceValueIgnored) {
    for (int lane = 0; lane < 2; lane++) {
        SCOPED_TRACE(lane ? "interleaved" : "classic");
        EXPECT_EQ(root_children_lane(
                      "<a xml:space=\"bogus\">\n <b/>\n</a>", lane != 0),
                  "<b>");
        EXPECT_EQ(root_children_lane(
                      "<a xml:space=\"preserve \">\n <b>x</b>\n</a>",
                      lane != 0),
                  "<b>");
    }
}

/* Attribute-value normalization expands character references before
 * the value is compared: xml:space="pre&#115;erve" is preserve. */
TEST(ParseNoblanks, PreserveValueWithCharacterReference) {
    for (int lane = 0; lane < 2; lane++) {
        SCOPED_TRACE(lane ? "interleaved" : "classic");
        EXPECT_EQ(root_children_lane(
                      "<a xml:space=\"pre&#115;erve\">\n <b>x</b>\n</a>",
                      lane != 0),
                  "T\"\n \" <b> T\"\n\"");
    }
}

/* A preserve child keeps its blanks while its element-only parent
 * still drops the indentation around it; RECOVER takes the same
 * classic-lane path. */
TEST(ParseNoblanks, PreserveChildKeepsBlanksWhileParentDrops) {
    const char* xml =
        "<r>\n<a xml:space=\"preserve\">t\n<b/>\n</a>\n</r>";
    for (int lane = 0; lane < 2; lane++) {
        SCOPED_TRACE(lane ? "interleaved" : "classic");
        LeptrisDocument doc = parse_noblanks_lane(xml, lane != 0);
        ASSERT_NE(doc, nullptr);
        LeptrisElement r = leptris_document_root(doc);
        ASSERT_NE(r, nullptr);
        EXPECT_EQ(children_of(r), "<a>");
        LeptrisNodeRef a = nth_child(r, 0);
        ASSERT_NE(a, nullptr);
        ASSERT_EQ(leptris_node_get_type(a), LEPTRIS_NODE_TYPE_ELEMENT);
        EXPECT_EQ(children_of((LeptrisElement)a), "T\"t\n\" <b> T\"\n\"");
        leptris_document_free(doc);
    }
    LeptrisDocument doc = leptris_parse_string_flags(
        xml, std::strlen(xml),
        (LeptrisParseFlags)(LEPTRIS_PARSE_DROP_WS_TEXT |
                            LEPTRIS_PARSE_RECOVER),
        nullptr);
    ASSERT_NE(doc, nullptr);
    LeptrisElement r = leptris_document_root(doc);
    ASSERT_NE(r, nullptr);
    LeptrisNodeRef a = nth_child(r, 0);
    ASSERT_NE(a, nullptr);
    ASSERT_EQ(leptris_node_get_type(a), LEPTRIS_NODE_TYPE_ELEMENT);
    EXPECT_EQ(children_of((LeptrisElement)a), "T\"t\n\" <b> T\"\n\"");
    leptris_document_free(doc);
}
