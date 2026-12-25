// test/parser/test_recover_amp.cpp — #2428 recover-mode entity
// reference semantics: libxml2 XML_PARSE_RECOVER drops a malformed
// entity reference in text (a bare '&', an unterminated or unknown
// '&name', a broken '&#...') instead of keeping it literal.

#include <gtest/gtest.h>

#include "leptris.h"
#include <leptris/error.h>

#include <cstring>
#include <string>
#include <vector>

namespace {

std::string recover_text(const char* xml) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string_flags(
        xml, std::strlen(xml), LEPTRIS_PARSE_RECOVER, &st);
    if (!doc) return "<null-doc>";
    LeptrisElement root = leptris_document_root(doc);
    const char* text = root ? leptris_element_text(root) : nullptr;
    std::string out = text ? text : "<null-text>";
    leptris_document_free(doc);
    return out;
}

struct RecoverDiag {
    LeptrisDiagKind kind;
    std::string message;
};

std::vector<RecoverDiag> recover_diags(const char* xml) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string_flags(
        xml, std::strlen(xml), LEPTRIS_PARSE_RECOVER, &st);
    std::vector<RecoverDiag> out;
    if (!doc) return out;
    size_t n = leptris_document_parse_diag_count(doc);
    for (size_t i = 0; i < n; i++) {
        LeptrisDiagKind kind = LEPTRIS_DIAG_INVALID;
        char buf[256] = {0};
        if (leptris_document_parse_diag(doc, i, &kind, buf, sizeof buf)) {
            RecoverDiag d;
            d.kind = kind;
            d.message = buf;
            out.push_back(d);
        }
    }
    leptris_document_free(doc);
    return out;
}

}  // namespace

TEST(ParseRecover, LoneAmpersandInTextDroppedLikeLibxml2) {
    // libxml2 --recover: <r>a & b</r> -> <r>a  b</r>.
    EXPECT_EQ(recover_text("<r>a & b</r>"), "a  b");
    // The metanorma latexmath passthrough shape: both spaces stay.
    EXPECT_EQ(recover_text("<r>\\sin x & \\cos x</r>"),
              "\\sin x  \\cos x");
    EXPECT_EQ(recover_text("<r>a & b& c</r>"), "a  b c");
    EXPECT_EQ(recover_text("<r>a && b</r>"), "a  b");
    EXPECT_EQ(recover_text("<r>a &; b</r>"), "a ; b");
}

TEST(ParseRecover, MalformedReferencesDroppedLikeLibxml2) {
    // All expectations are libxml2 --recover outputs.
    EXPECT_EQ(recover_text("<r>a &foo b</r>"), "a  b");
    EXPECT_EQ(recover_text("<r>a &foo; b</r>"), "a  b");
    EXPECT_EQ(recover_text("<r>a &amp b</r>"), "a  b");
    EXPECT_EQ(recover_text("<r>a &ampx; b</r>"), "a  b");
    EXPECT_EQ(recover_text("<r>a &lt b</r>"), "a  b");
    EXPECT_EQ(recover_text("<r>a &#; b</r>"), "a  b");
    EXPECT_EQ(recover_text("<r>a &#xZZ; b</r>"), "a ZZ; b");
    EXPECT_EQ(recover_text("<r>a &#65 b</r>"), "a  b");
    EXPECT_EQ(recover_text("<r>a &#65x b</r>"), "a x b");
}

TEST(ParseRecover, WellFormedReferencesStillDecode) {
    EXPECT_EQ(recover_text("<r>a &amp; b</r>"), "a & b");
    EXPECT_EQ(recover_text("<r>a &lt; b</r>"), "a < b");
    EXPECT_EQ(recover_text("<r>a &#65; b</r>"), "a A b");
    EXPECT_EQ(recover_text("<r>a &#x41; b</r>"), "a A b");
}

/* #759 (leptris-ruby#759): the recover-lane drop of a malformed entity
 * reference records libxml2's FATAL diagnostic — the drop is parity,
 * the silence was not. Messages are libxml2 2.13's. */
TEST(ParseRecover, MalformedReferencesRecordLibxml2Diagnostics) {
    auto one = [](const char* xml) {
        std::vector<RecoverDiag> d = recover_diags(xml);
        EXPECT_EQ(d.size(), 1u) << xml;
        if (!d.empty())
            EXPECT_EQ(d[0].kind, LEPTRIS_DIAG_MALFORMED_ENTITY_REF)
                << xml;
        return d.empty() ? std::string() : d[0].message;
    };
    EXPECT_EQ(one("<r>a & b</r>"), "xmlParseEntityRef: no name");
    EXPECT_EQ(one("<r>a &; b</r>"), "xmlParseEntityRef: no name");
    EXPECT_EQ(one("<r>a &foo b</r>"), "EntityRef: expecting ';'");
    EXPECT_EQ(one("<r>a &foo; b</r>"), "Entity 'foo' not defined");
    EXPECT_EQ(one("<r>a &#; b</r>"),
              "xmlParseCharRef: invalid xmlChar value 0");
    EXPECT_EQ(one("<r>a &#x; b</r>"),
              "xmlParseCharRef: invalid xmlChar value 0");
    EXPECT_EQ(one("<r>a &#xZZ; b</r>"), "CharRef: invalid hexadecimal value");
    EXPECT_EQ(one("<r>a &#65x b</r>"), "CharRef: invalid decimal value");
    EXPECT_EQ(one("<r>a &#0; b</r>"),
              "xmlParseCharRef: invalid xmlChar value 0");
    EXPECT_EQ(one("<r>a &#x110000; b</r>"),
              "xmlParseCharRef: character reference out of bounds");
    // One record per dropped reference.
    std::vector<RecoverDiag> two = recover_diags("<r>a && b</r>");
    ASSERT_EQ(two.size(), 2u);
    EXPECT_EQ(two[0].message, "xmlParseEntityRef: no name");
    EXPECT_EQ(two[1].message, "xmlParseEntityRef: no name");
    // Clean text and well-formed references record nothing.
    EXPECT_TRUE(recover_diags("<r>a &amp; b &#65; c</r>").empty());
}

TEST(ParseRecover, OutOfBoundsCharRefBecomesReplacementChar) {
    // libxml2 recovers an out-of-bounds character reference with
    // U+FFFD (EF BF BD).
    EXPECT_EQ(recover_text("<r>a &#x110000; b</r>"), "a \xEF\xBF\xBD b");
}

TEST(ParseStrict, RejectsMalformedEntityReferenceInText) {
    // libxml2 strict: "xmlParseEntityRef: no name" / "EntityRef:
    // expecting ';'" — and character-reference errors.
    const char* bad[] = {
        "<r>a & b</r>",
        "<r>a &foo b</r>",
        "<r>a &amp b</r>",
        "<r>a &# b</r>",
        "<r>a &#xZZ; b</r>",
        "<r>a &; b</r>",
    };
    for (const char* xml : bad) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument doc = leptris_parse_string(
            xml, std::strlen(xml), &st);
        EXPECT_EQ(doc, nullptr) << xml;
        EXPECT_EQ(st, LEPTRIS_ERROR_PARSE) << xml;
    }
}

TEST(ParseStrict, AcceptsWellFormedAndUnknownReferences) {
    // Unknown but syntactically well-formed references stay literal
    // (leptris's documented lenient decode — PreservesEntitiesAsIs).
    const char* ok[] = {"<r>a &amp; b</r>", "<r>a &#65; b</r>",
                        "<r>a &foo; b</r>"};
    for (const char* xml : ok) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument doc = leptris_parse_string(
            xml, std::strlen(xml), &st);
        ASSERT_NE(doc, nullptr) << xml;
        leptris_document_free(doc);
    }
}

// #2428 parity wave: a '<' that opens no markup is DROPPED from the
// recover-mode text run — libxml2 2.13 XML_PARSE_RECOVER
// ("StartTag: invalid element name"): `a < b` -> `a  b`, as ONE
// text node. The #1748 fold used to keep the byte literal.
TEST(ParseRecover, UnescapedLtDroppedLikeLibxml2) {
    EXPECT_EQ(recover_text("<r>text < b</r>"), "text  b");
    EXPECT_EQ(recover_text("<r>a <</r>"), "a ");
    EXPECT_EQ(recover_text("<r>a < b < c</r>"), "a  b  c");
    // The §2.11 CR collapse rides the same copy.
    EXPECT_EQ(recover_text("<r>line1\r\nx < y\r\nline3</r>"),
              "line1\nx  y\nline3");
}

TEST(ParseRecover, UnescapedLtDropKeepsTheEntityRefsLaneClean) {
    // KEEP_ENTITY_REFS splits the run at every reference; the
    // planted drop byte must never leak into a zero-copy segment.
    const char xml[] = "<r>a &amp; b < c</r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string_flags(
        xml, std::strlen(xml),
        (LeptrisParseFlags)(LEPTRIS_PARSE_RECOVER |
                            LEPTRIS_PARSE_KEEP_ENTITY_REFS), &st);
    ASSERT_NE(doc, nullptr) << "status " << (int)st;
    char* out = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out, "<r>a &amp; b  c</r>");
    leptris_free_string(out);
    leptris_document_free(doc);
}
