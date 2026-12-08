// #2279 wave 7: the amp-free content-run probe reads two 16-byte
// windows (dp_text_probe32) before falling to the dispatched scan.
// These pins hold the window's boundaries and its two refusal
// conditions — a CR anywhere in the 32 bytes, and a run reaching past
// them — to the exact text the general scan produces.
#include <leptris.h>

#include <gtest/gtest.h>
#include <cstring>
#include <string>
#include <vector>

namespace {

std::string first_text(const std::string& xml) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(),
                                               &st);
    if (!doc) return std::string("<parse failed: ") +
                      std::to_string((int)st) + ">";
    LeptrisElement root = leptris_document_root(doc);
    std::string out;
    for (LeptrisNodeRef c = leptris_node_first_child((LeptrisNodeRef)root);
         c; c = leptris_node_next_sibling(c)) {
        if (leptris_node_get_type(c) == LEPTRIS_NODE_TYPE_TEXT)
            out += leptris_text_node_get_content(c);
    }
    leptris_document_free(doc);
    return out;
}

std::string run(size_t n) { return std::string(n, 'x'); }

// Text of the root's FIRST ELEMENT child (the document-level whitespace
// between siblings is a text node of the root itself, not of the element).
std::string first_child_element_text(const std::string& xml) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(),
                                               &st);
    if (!doc) return std::string("<parse failed: ") +
                      std::to_string((int)st) + ">";
    LeptrisElement root = leptris_document_root(doc);
    LeptrisElement elem = leptris_element_first_child_any(root);
    std::string out;
    for (LeptrisNodeRef c = leptris_node_first_child((LeptrisNodeRef)elem);
         c; c = leptris_node_next_sibling(c)) {
        if (leptris_node_get_type(c) == LEPTRIS_NODE_TYPE_TEXT)
            out += leptris_text_node_get_content(c);
    }
    leptris_document_free(doc);
    return out;
}

}  // namespace

TEST(TextRunWindow, RunsOnBothSidesOfEachWindowParseVerbatim) {
    // 15/16 close the first window; 17/18 answer from the second;
    // 31/32 close it; 33/40 reach past it into the dispatched scan.
    for (size_t n : {15u, 16u, 17u, 18u, 31u, 32u, 33u, 40u}) {
    const std::string body = run(n);
        EXPECT_EQ(first_text("<a>" + body + "</a>"), body) << n << " bytes";
    }
}

TEST(TextRunWindow, CrInTheSecondWindowStillCollapses) {
    // CRLF -> LF (§2.11): the run is 23 bytes, so the CR sits in the
    // second window. The conservative guard refuses the probe and the
    // general scan collapses the line end exactly as it would for a
    // short run.
    EXPECT_EQ(first_text("<a>" + run(20) + "\r\n" + run(3) + "</a>"),
              run(20) + "\n" + run(3));
    // A lone CR in the second window.
    EXPECT_EQ(first_text("<a>" + run(24) + "\r" + run(4) + "</a>"),
              run(24) + "\n" + run(4));
}

TEST(TextRunWindow, RunEndsAtTheMarkupByteNotTheWindow) {
    // 17 content bytes, then the close tag: the '<' is found inside the
    // second window and nothing past it joins the run.
    EXPECT_EQ(first_text("<a>abcdefghijklmnopq</a>"), "abcdefghijklmnopq");
    // A CR that belongs to the NEXT sibling (after the close tag) is a
    // text node of the parent, and must not be folded into this run.
    EXPECT_EQ(first_child_element_text("<r><a>abcdefghijklmnopq</a>\r<b/></r>"),
              "abcdefghijklmnopq");
}

TEST(TextRunWindow, AmpInTheSecondWindowTakesTheEntityPath) {
    // '&' disables the amp-free lane for the whole document; the run is
    // still cut at the reference and the entity expands.
    EXPECT_EQ(first_text("<a>" + run(18) + "&amp;" + run(2) + "</a>"),
              run(18) + "&" + run(2));
}
