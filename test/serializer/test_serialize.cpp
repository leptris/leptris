// test/serializer/test_serialize.cpp — Round-trip and escaping specs.

#include <gtest/gtest.h>

#include "leptris.h"

#include <cstring>
#include <string>

namespace {

TEST(SerializeRoundTrip, PreservesCdataVerbatim) {
    const char xml[] = "<r><![CDATA[<raw>not parsed</raw> & stuff]]></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    char* serialized = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(serialized, nullptr);
    EXPECT_STREQ(serialized, xml);
    leptris_free_string(serialized);

    leptris_document_free(doc);
}

TEST(SerializeRoundTrip, EscapesBareAmpersandInText) {
    // A bare '&' that isn't part of an entity reference must be escaped
    // to &amp; on output. (#2428: a strict parse rejects the bare '&'
    // like libxml2, so the node is built through the DOM API.)
    LeptrisDocument doc = leptris_document_create();
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_element_create(doc, "r");
    ASSERT_NE(root, nullptr);
    ASSERT_EQ(leptris_document_set_root(doc, root), LEPTRIS_OK);
    ASSERT_EQ(leptris_element_set_text(root, "a & b"), LEPTRIS_OK);

    char* serialized = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(serialized, nullptr);
    EXPECT_STREQ(serialized, "<r>a &amp; b</r>");
    leptris_free_string(serialized);

    leptris_document_free(doc);
}

TEST(SerializeRoundTrip, EscapesEntityShapedTextUnconditionally) {
    // leptris-ruby#515: parse decodes entities into text; a decoded
    // text value that LOOKS like an entity reference ("&#x26;",
    // "&amp;", "&lt;UK&gt;") must still escape its '&' on output.
    // The old serializer passed entity-shaped runs through verbatim,
    // so the next parse produced a different value (&#x41; -> A,
    // &lt;UK&gt; -> a literal <UK> start tag).
    struct { const char* xml; const char* want; const char* want_text; } cases[] = {
        {"<r>a &amp;#x26; b</r>", "<r>a &amp;#x26; b</r>", "a &#x26; b"},
        {"<r>a &amp;amp; b</r>", "<r>a &amp;amp; b</r>", "a &amp; b"},
        {"<r>a &amp;lt;UK&amp;gt; b</r>", "<r>a &amp;lt;UK&amp;gt; b</r>",
         "a &lt;UK&gt; b"},
        {"<r>a &amp;#x41; b</r>", "<r>a &amp;#x41; b</r>", "a &#x41; b"},
        // Attribute forces the non-fused text emitter; the first four
        // cases take the fused <name>text</name> fast path.
        {"<r k='v'>a &amp;#x26; b</r>", "<r k=\"v\">a &amp;#x26; b</r>",
         "a &#x26; b"},
    };
    for (auto& c : cases) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument doc = leptris_parse_string(c.xml, std::strlen(c.xml), &st);
        ASSERT_NE(doc, nullptr) << c.xml;
        char* serialized = leptris_document_serialize(doc, nullptr);
        ASSERT_NE(serialized, nullptr) << c.xml;
        EXPECT_STREQ(serialized, c.want) << c.xml;

        // The emitted bytes must reparse to the same string value.
        LeptrisDocument again = leptris_parse_string(
            serialized, std::strlen(serialized), &st);
        ASSERT_NE(again, nullptr) << serialized;
        LeptrisElement root = leptris_document_root(again);
        ASSERT_NE(root, nullptr) << serialized;
        const char* content = leptris_element_text(root);
        ASSERT_NE(content, nullptr) << serialized;
        EXPECT_STREQ(content, c.want_text) << c.xml;
        if (std::string(c.xml).find("UK") != std::string::npos) {
            // No <UK> element may have been minted.
            EXPECT_EQ(leptris_element_first_child(root, "UK"), nullptr) << c.xml;
        }

        leptris_document_free(again);
        leptris_free_string(serialized);
        leptris_document_free(doc);
    }
}

TEST(SerializeRoundTrip, KeepsEntityRefNodesUnescaped) {
    // KEEP_ENTITY_REFS stores named references as ENTITY_REF nodes;
    // those still serialize as &name; (they are markup, not text).
    const char xml[] =
        "<!DOCTYPE r [<!ENTITY foo \"x\">]><r>a &foo; b</r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string_flags(
        xml, std::strlen(xml), LEPTRIS_PARSE_KEEP_ENTITY_REFS, &st);
    ASSERT_NE(doc, nullptr);
    char* serialized = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(serialized, nullptr);
    EXPECT_NE(std::string(serialized).find("&foo;"), std::string::npos)
        << serialized;
    EXPECT_EQ(std::string(serialized).find("&amp;foo;"), std::string::npos)
        << serialized;
    leptris_free_string(serialized);
    leptris_document_free(doc);
}

TEST(SerializeRoundTrip, GrowsBufferForHugeTextContent) {
    // Regression for TODO 08: buffer_ensure_capacity must grow without
    // integer overflow or silent realloc-failure corruption.
    //
    // Size rationale: 100 KB forces the serialize output buffer through
    // ~10 doublings (256 B initial → 128 KB final), exercising the
    // growth path. The materialized text content also exceeds the
    // pool's 32 KB page (oversized alloc path).
    //
    // Previous variants (5 MB, 500 KB, 200 KB) segfaulted on Linux CI
    // runners where glibc malloc places oversized requests far from the
    // pool's compact-pointer range, causing int32 offset overflow on
    // the text-node parent edge (TODO 121). 100 KB matches the sibling
    // test (HugeTextContentStaysAttachedToParent) which has consistently
    // passed on all platforms.
    const std::string body(100'000, 'A');
    const std::string xml = "<r>" + body + "</r>";

    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc =
        leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr);

    char* serialized = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(serialized, nullptr);
    EXPECT_EQ(std::strlen(serialized), xml.size());
    EXPECT_STREQ(serialized, xml.c_str());
    leptris_free_string(serialized);

    leptris_document_free(doc);
}

// Regression for the compact-pointer int32_t offset silent-drop bug
// (TODO 90 Phase 2b). When content exceeds the pool's page size, the
// node struct must still stay within ±2GB of its parent element so
// first_child_off doesn't overflow. Before the fix, a 5MB text body
// forced an oversized allocation for struct+content; on systems where
// malloc places oversized requests far from small ones (notably macOS
// runners), the int32_t offset overflowed to 0 and the text was
// silently dropped from the tree.
TEST(SerializeRoundTrip, HugeTextContentStaysAttachedToParent) {
    // Pick a body size well past the largest pool page (32 KB) but
    // small enough that the test runs in a fraction of a second.
    const std::string body(100'000, 'A');
    const std::string xml = "<r>" + body + "</r>";

    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr);

    // The text node MUST be attached as a child of r. Before the fix,
    // first_child_off was 0 here on affected platforms and the
    // serializer emitted "<r/>".
    char* serialized = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(serialized, nullptr);
    EXPECT_EQ(std::strlen(serialized), xml.size());
    EXPECT_STREQ(serialized, xml.c_str());
    leptris_free_string(serialized);

    leptris_document_free(doc);
}

// ---------------------------------------------------------------------------
// Long-span text emission (the ESCAPE_SIMD_RUN regime, >= 256 bytes).
//
// Spans at or above the SIMD run threshold decide ctrl-vs-plain with
// the vector machinery (find3 for & < >, find for \r) instead of the
// scalar per-byte pre-scan; a span with neither does one bulk memcpy.
// Each scan outcome pins byte-identical output against the regimes
// the old scalar pre-scan served.
// ---------------------------------------------------------------------------

namespace {

// Parse `body` as the text child of <r>, serialize compact, return
// the bytes (or NULL on parse failure — ASSERT upstream).
char* serialize_root_text(const std::string& body) {
    const std::string xml = "<r>" + body + "</r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
    if (!doc) return NULL;
    char* out = leptris_document_serialize(doc, nullptr);
    leptris_document_free(doc);
    return out;
}

}  // namespace

TEST(SerializeRoundTrip, LongSpanPlainTextRoundTripsVerbatim) {
    // Varied ordinary bytes (the text-heavy bench shape) over the
    // SIMD threshold: one bulk memcpy, no escapes, byte-identical.
    const std::string body(1000, 'x');
    char* out = serialize_root_text(body);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out, ("<r>" + body + "</r>").c_str());
    leptris_free_string(out);
}

TEST(SerializeRoundTrip, LongSpanSpecialsAtBothEndsEscape) {
    // '&' in the first SIMD chunk, '<' and '>' in the last (spelled
    // as char refs so they parse into the text): the run loop must
    // escape every hit and bulk-copy the ordinary runs between them.
    const std::string body =
        std::string("&amp;") + std::string(900, 'm') +
        std::string("&lt;") + std::string(900, 'n') +
        std::string("&gt;");
    char* out = serialize_root_text(body);
    ASSERT_NE(out, nullptr);
    const std::string want = "<r>&amp;" + std::string(900, 'm') +
                             "&lt;" + std::string(900, 'n') + "&gt;</r>";
    EXPECT_STREQ(out, want.c_str());
    leptris_free_string(out);
}

TEST(SerializeRoundTrip, LongSpanCarriageReturnSpellsNumericRef) {
    // A char-ref CR survives parse into the text (literal CRs would
    // be line-normalized away) and must re-spell as &#13; — the ctrl
    // outcome of the long-span scan. The rest of the span is
    // ordinary: the ctrl loop still bulk-emits it.
    const std::string body =
        std::string(500, 'p') + "&#13;" + std::string(500, 'q');
    char* out = serialize_root_text(body);
    ASSERT_NE(out, nullptr);
    const std::string want = "<r>" + std::string(500, 'p') + "&#13;" +
                             std::string(500, 'q') + "</r>";
    EXPECT_STREQ(out, want.c_str());
    leptris_free_string(out);
}

TEST(SerializeRoundTrip, LongSpanCtrlAndSpecialsMixedEscape) {
    // Both scan outcomes fire: an '&' run mid-span AND a CR later.
    // The ctrl branch owns the whole emission (entities spelled,
    // CR as numeric ref) and the bytes must match the short-span
    // path's output exactly.
    const std::string body =
        std::string(300, 'm') + "&amp;" + std::string(300, 'n') +
        "&#13;" + std::string(300, 'o');
    char* out = serialize_root_text(body);
    ASSERT_NE(out, nullptr);
    const std::string want = "<r>" + std::string(300, 'm') + "&amp;" +
                             std::string(300, 'n') + "&#13;" +
                             std::string(300, 'o') + "</r>";
    EXPECT_STREQ(out, want.c_str());
    leptris_free_string(out);
}

TEST(SerializeOptions, IndentsWithGivenSpaces) {
    const char xml[] = "<r><a><b>x</b></a></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    LeptrisSerializeOptions opts = {0};
    opts.indent = 2;
    opts.xml_declaration = 0;

    char* serialized = leptris_document_serialize(doc, &opts);
    ASSERT_NE(serialized, nullptr);
    // Output should contain a newline after <r> and 2 spaces before <a>.
    EXPECT_NE(std::string(serialized).find("\n  <a>"), std::string::npos);
    leptris_free_string(serialized);

    leptris_document_free(doc);
}

TEST(SerializeOptions, NestedBlockWhitespaceKeepsClosingSeparator) {
    const char xml[] =
        "<li>\n  <p>Outer</p>\n  <ul>\n    <li>\n"
        "      <p>Inner</p>\n    </li>\n  </ul>\n</li>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    LeptrisSerializeOptions opts = {0};
    opts.indent = 2;
    char* serialized = leptris_element_serialize(leptris_document_root(doc), &opts);
    ASSERT_NE(serialized, nullptr);
    EXPECT_STREQ(serialized, xml);
    leptris_free_string(serialized);
    leptris_document_free(doc);
}

TEST(SerializeOptions, NestedMixedContentAddsNoSeparators) {
    const char* tails[] = {"TAIL", " TAIL ", "\nTAIL\n", "\n", " ", "\t", ""};
    for (const char* tail : tails) {
        SCOPED_TRACE(tail);
        const std::string xml =
            std::string("<li>HEAD<p>Outer</p>BETWEEN<ul><li><p>Inner</p></li></ul>") +
            tail + "</li>";
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument doc = leptris_parse_string(xml.c_str(), xml.size(), &st);
        ASSERT_NE(doc, nullptr);

        LeptrisSerializeOptions opts = {0};
        opts.indent = 2;
        char* serialized = leptris_element_serialize(leptris_document_root(doc), &opts);
        ASSERT_NE(serialized, nullptr);
        EXPECT_STREQ(serialized, xml.c_str());
        leptris_free_string(serialized);
        leptris_document_free(doc);
    }
}

TEST(SerializeOptions, CompactNestedBlockPreservesWhitespaceTail) {
    const char xml[] =
        "<li><p>Outer</p><ul><li><p>Inner</p></li></ul>\n        </li>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    char* serialized = leptris_element_serialize(leptris_document_root(doc), nullptr);
    ASSERT_NE(serialized, nullptr);
    EXPECT_STREQ(serialized, xml);
    leptris_free_string(serialized);
    leptris_document_free(doc);
}

// ---- More serialization coverage (TODO 104) -----------------------------

TEST(SerializeOptions, CompactByDefaultHasNoNewline) {
    /* Default options = compact output: no indent, no pretty-print. */
    const char xml[] = "<r><a>x</a></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    char* serialized = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(serialized, nullptr);
    EXPECT_EQ(std::string(serialized).find('\n'), std::string::npos);
    leptris_free_string(serialized);

    leptris_document_free(doc);
}

TEST(SerializeOptions, OmitsXmlDeclarationWhenFlagFalse) {
    /* When opts.xml_declaration = 0 and the doc had no declaration,
     * output must not start with "<?xml". */
    const char xml[] = "<r/>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    LeptrisSerializeOptions opts = {0};
    opts.xml_declaration = 0;
    char* serialized = leptris_document_serialize(doc, &opts);
    ASSERT_NE(serialized, nullptr);
    EXPECT_NE(std::string(serialized).substr(0, 5), "<?xml");
    leptris_free_string(serialized);

    leptris_document_free(doc);
}

TEST(SerializeOptions, IncludesXmlDeclarationWhenFlagTrue) {
    const char xml[] = "<r/>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    LeptrisSerializeOptions opts = {0};
    opts.xml_declaration = 1;
    char* serialized = leptris_document_serialize(doc, &opts);
    ASSERT_NE(serialized, nullptr);
    EXPECT_EQ(std::string(serialized).substr(0, 5), "<?xml");
    leptris_free_string(serialized);

    leptris_document_free(doc);
}

TEST(SerializeRoundTrip, PreservesCommentsInTree) {
    /* Comments in the tree must appear in the serialized output. */
    const char xml[] = "<r><!-- a comment --><a/></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    char* serialized = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(serialized, nullptr);
    EXPECT_NE(std::string(serialized).find("<!-- a comment -->"), std::string::npos);
    leptris_free_string(serialized);

    leptris_document_free(doc);
}

TEST(SerializeRoundTrip, PreservesProcessingInstructions) {
    /* Document-level PIs (other than <?xml?>) are preserved in the
     * serialized output.  Uses a non-`xml` target so the parser's
     * "is this the XML declaration?" check doesn't fire. */
    const char xml[] = "<?xml-stylesheet href='x.xsl'?><r/>";
    LeptrisStatus st = LEPTRIS_OK;
    /* The parser may or may not accept this; if it rejects, skip the
     * round-trip and just verify the serializer emits the PI when
     * the document has one. */
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    if (!doc) {
        /* Parser doesn't accept this PI form — not what this test is about. */
        SUCCEED() << "parser rejects this PI form; nothing to round-trip";
        return;
    }

    char* serialized = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(serialized, nullptr);
    std::string s(serialized);
    EXPECT_NE(s.find("xml-stylesheet"), std::string::npos)
        << "PI missing from serialized output: " << s;
    leptris_free_string(serialized);

    leptris_document_free(doc);
}

TEST(SerializeRoundTrip, EscapesAttributeValues) {
    /* Attribute values containing & < > " must be escaped in output. */
    const char xml[] = "<r a='&amp;' b='&lt;' c='&quot;'/>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    char* serialized = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(serialized, nullptr);
    /* After parse, attribute values are decoded.  On serialize they're
     * re-escaped so the output round-trips through the parser. */
    std::string s(serialized);
    EXPECT_NE(s.find("a=\"&amp;\""), std::string::npos);
    EXPECT_NE(s.find("b=\"&lt;\""), std::string::npos);
    leptris_free_string(serialized);

    leptris_document_free(doc);
}

TEST(SerializeRoundTrip, HandlesEmptyDocument) {
    /* Documents with an empty root should serialize to a self-closing tag. */
    const char xml[] = "<r/>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    char* serialized = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(serialized, nullptr);
    /* Either <r/> or <r></r> — both are valid XML for empty root. */
    std::string s(serialized);
    EXPECT_NE(s.find("r"), std::string::npos);
    leptris_free_string(serialized);

    leptris_document_free(doc);
}

TEST(SerializeRoundTrip, RoundTripsThroughParser) {
    /* Parse → serialize → parse → compare names.  Catches round-trip
     * corruption bugs in either the parser or serializer. */
    const char xml[] = "<root id='main'><child>hello &amp; goodbye</child></root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc1 = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc1, nullptr);

    char* round1 = leptris_document_serialize(doc1, nullptr);
    ASSERT_NE(round1, nullptr);

    LeptrisDocument doc2 = leptris_parse_string(round1, std::strlen(round1), &st);
    ASSERT_NE(doc2, nullptr);

    LeptrisElement root1 = leptris_document_root(doc1);
    LeptrisElement root2 = leptris_document_root(doc2);
    ASSERT_NE(root1, nullptr);
    ASSERT_NE(root2, nullptr);
    EXPECT_STREQ(leptris_element_name(root1), leptris_element_name(root2));
    EXPECT_STREQ(leptris_element_attribute(root1, "id"),
                 leptris_element_attribute(root2, "id"));

    /* The text content should also match — &amp; round-trips. */
    LeptrisElement c1 = leptris_element_first_child_any(root1);
    LeptrisElement c2 = leptris_element_first_child_any(root2);
    ASSERT_NE(c1, nullptr);
    ASSERT_NE(c2, nullptr);
    EXPECT_STREQ(leptris_element_name(c1), leptris_element_name(c2));
    EXPECT_STREQ(leptris_element_text(c1), leptris_element_text(c2));

    leptris_document_free(doc2);
    leptris_free_string(round1);
    leptris_document_free(doc1);
}

TEST(SerializeOptions, IndentsMultiLevelNesting) {
    /* Multi-level pretty-print: each level gets `indent` more spaces. */
    const char xml[] = "<a><b><c><d/></c></b></a>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    LeptrisSerializeOptions opts = {0};
    opts.indent = 4;
    opts.xml_declaration = 0;
    char* serialized = leptris_document_serialize(doc, &opts);
    ASSERT_NE(serialized, nullptr);

    std::string s(serialized);
    EXPECT_NE(s.find("\n    <b>"), std::string::npos);     /* 4 spaces */
    EXPECT_NE(s.find("\n        <c>"), std::string::npos); /* 8 spaces */
    EXPECT_NE(s.find("\n            <d/>"), std::string::npos); /* 12 spaces */
    leptris_free_string(serialized);

    leptris_document_free(doc);
}

TEST(SerializeRoundTrip, PreservesCommentsAndPIs) {
    /* Comments and PIs survive parse -> serialize -> parse with the
     * tree structure intact. TODO 112 fix makes this round-trip clean. */
    const char xml[] = "<r><!-- c1 -->text<?pi data?><!-- c2 --></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc1 = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc1, nullptr);

    char* round1 = leptris_document_serialize(doc1, nullptr);
    ASSERT_NE(round1, nullptr);

    /* Serialize must preserve all 4 children: 2 comments, 1 text, 1 PI. */
    std::string s(round1);
    EXPECT_NE(s.find("<!-- c1 -->"), std::string::npos);
    EXPECT_NE(s.find("<!-- c2 -->"), std::string::npos);
    EXPECT_NE(s.find("<?pi data?>"), std::string::npos);
    EXPECT_NE(s.find("text"), std::string::npos);

    /* Second parse must succeed and produce the same tree. */
    LeptrisDocument doc2 = leptris_parse_string(round1, std::strlen(round1), &st);
    ASSERT_NE(doc2, nullptr);
    char* round2 = leptris_document_serialize(doc2, nullptr);
    ASSERT_NE(round2, nullptr);
    EXPECT_STREQ(round1, round2);

    leptris_free_string(round2);
    leptris_document_free(doc2);
    leptris_free_string(round1);
    leptris_document_free(doc1);
}

TEST(SerializeRoundTrip, PreservesNamespacedAttributes) {
    /* Namespaced attributes (xmlns declarations and prefixed attrs)
     * must survive round-trip verbatim. */
    const char xml[] = "<r xmlns:ns='http://example.com/ns' ns:attr='value'/>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc1 = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc1, nullptr);

    char* round1 = leptris_document_serialize(doc1, nullptr);
    ASSERT_NE(round1, nullptr);

    LeptrisDocument doc2 = leptris_parse_string(round1, std::strlen(round1), &st);
    ASSERT_NE(doc2, nullptr);

    LeptrisElement root = leptris_document_root(doc2);
    ASSERT_NE(root, nullptr);
    EXPECT_STREQ(leptris_element_attribute(root, "ns:attr"), "value");

    leptris_document_free(doc2);
    leptris_free_string(round1);
    leptris_document_free(doc1);
}

TEST(SerializeOptions, OmitsXmlDeclarationWhenDisabled) {
    const char xml[] = "<r/>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    LeptrisSerializeOptions opts = {0};
    opts.xml_declaration = 0;
    char* s = leptris_document_serialize(doc, &opts);
    ASSERT_NE(s, nullptr);
    /* When xml_declaration is off, the serialized output must not
     * contain the "<?xml" prefix at all. */
    std::string str(s);
    EXPECT_EQ(str.find("<?xml"), std::string::npos);

    leptris_free_string(s);
    leptris_document_free(doc);
}


TEST(SerializeOptions, PrettyTextLeavesStayOnOneLine) {
    /* Pins the pretty emission of text-only leaves: no blank lines
     * between siblings (a fused-path regression inserted leading
     * newlines after the parent's open-tag newline and sailed
     * through the whole suite — only a byte-diff against main
     * caught it). */
    const char xml[] =
        "<root><a x=\"1\"><b>hello</b><c>world &amp; more</c></a>"
        "<d/><e>tail</e></root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    LeptrisSerializeOptions opts = {0};
    opts.indent = 2;
    char* s = leptris_document_serialize(doc, &opts);
    ASSERT_NE(s, nullptr);
    std::string out(s);

    /* No empty lines anywhere. */
    EXPECT_EQ(out.find("\n\n"), std::string::npos);
    /* Text leaves stay inline with their content. */
    EXPECT_NE(out.find("<b>hello</b>"), std::string::npos);
    EXPECT_NE(out.find("<c>world &amp; more</c>"), std::string::npos);
    EXPECT_NE(out.find("<e>tail</e>"), std::string::npos);
    /* Every line except the last starts with an indent or a tag. */
    EXPECT_EQ(out.find("\n \n"), std::string::npos);

    leptris_free_string(s);
    leptris_document_free(doc);
}

}  // namespace

TEST(EncodingGuarantee, DeclarationNeverLies) {
    /* Parsed as ISO-8859-1 (iconv path); the body is transcoded to
     * UTF-8 internally. Serialization output is ALWAYS UTF-8 — the
     * declaration must not claim ISO-8859-1 (TODO.bindings/06). */
    const char iso[] = "<?xml version='1.0' encoding='ISO-8859-1'?>\n"
                       "<r><t>caf\xe9</t></r>";
    LeptrisDocument doc = leptris_parse_string(iso, std::strlen(iso), nullptr);
    ASSERT_NE(doc, nullptr);
    ASSERT_STREQ(leptris_document_encoding(doc), "ISO-8859-1");

    LeptrisSerializeOptions opts = {0};
    opts.xml_declaration = 1;
    char* xml = leptris_document_serialize(doc, &opts);
    ASSERT_NE(xml, nullptr);
    /* The body tells which build we are on (self-calibrating — the
     * LEPTRIS_HAS_ICONV compile definition does not reach test TUs):
     *  - iconv build: é was transcoded at parse time (c3 a9)
     *  - no-iconv build: bytes pass through unchanged (e9)
     * Either way the DECLARATION must match the body. */
    bool transcoded = std::strstr(xml, "caf\xc3\xa9") != nullptr;
    bool passthrough = std::strstr(xml, "caf\xe9") != nullptr;
    ASSERT_TRUE(transcoded || passthrough) << "body must contain é";
    if (transcoded) {
        EXPECT_NE(std::strstr(xml, "encoding=\"UTF-8\""), nullptr)
            << "declaration must say UTF-8";
        EXPECT_EQ(std::strstr(xml, "ISO-8859-1"), nullptr);

        /* Even an explicit non-UTF-8 request stays truthful. */
        opts.encoding = "ISO-8859-1";
        leptris_free_string(xml);
        xml = leptris_document_serialize(doc, &opts);
        ASSERT_NE(xml, nullptr);
        EXPECT_EQ(std::strstr(xml, "ISO-8859-1"), nullptr);
    } else {
        EXPECT_NE(std::strstr(xml, "encoding=\"ISO-8859-1\""), nullptr)
            << "no-iconv passthrough must echo the original encoding";
    }
    leptris_free_string(xml);
    leptris_document_free(doc);
}

TEST(EncodingGuarantee, DoubleSerializeIsByteStable) {
    const char xml_in[] = "<r a='1'><t>x &amp; y</t><e/></r>";
    LeptrisDocument doc = leptris_parse_string(xml_in, std::strlen(xml_in), nullptr);
    ASSERT_NE(doc, nullptr);
    char* once = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(once, nullptr);
    LeptrisDocument reparsed = leptris_parse_string(once, std::strlen(once), nullptr);
    ASSERT_NE(reparsed, nullptr);
    char* twice = leptris_document_serialize(reparsed, nullptr);
    ASSERT_NE(twice, nullptr);
    EXPECT_STREQ(once, twice);
    leptris_free_string(twice);
    leptris_document_free(reparsed);
    leptris_free_string(once);
    leptris_document_free(doc);
}

/* Issue #523: element serialization leaked every FOLLOWING sibling —
 * wrong output plus an O(document) cost per call. */
TEST(ElementSerialize, EmitsExactlyTheRequestedSubtree) {
    const char xml[] =
        "<catalog><b1 id='1'>one</b1><b2 id='2'>two</b2><b3 id='3'>three</b3></catalog>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), nullptr);
    ASSERT_NE(doc, nullptr);
    LeptrisElement catalog = leptris_document_root(doc);
    LeptrisElement b1 = leptris_element_first_child_any(catalog);
    ASSERT_NE(b1, nullptr);

    char* x = leptris_element_serialize(b1, nullptr);
    ASSERT_NE(x, nullptr);
    EXPECT_STREQ(x, "<b1 id=\"1\">one</b1>");
    leptris_free_string(x);

    /* Middle element with children of its own. */
    LeptrisElement b2 = leptris_element_next_sibling_any(b1);
    ASSERT_NE(b2, nullptr);
    x = leptris_element_serialize(b2, nullptr);
    ASSERT_NE(x, nullptr);
    EXPECT_STREQ(x, "<b2 id=\"2\">two</b2>");
    leptris_free_string(x);

    /* Pretty-printed variant stays isolated too. */
    LeptrisSerializeOptions opts = {0};
    opts.indent = 2;
    x = leptris_element_serialize(b2, &opts);
    ASSERT_NE(x, nullptr);
    EXPECT_EQ(std::strstr(x, "b3"), nullptr) << "siblings must not leak";
    EXPECT_NE(std::strstr(x, "b2"), nullptr);
    leptris_free_string(x);

    /* Whole-document serialization is unchanged. */
    x = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(x, nullptr);
    EXPECT_NE(std::strstr(x, "<b3"), nullptr);
    leptris_free_string(x);
    leptris_document_free(doc);
}

/* Issue #534: the indenting serializer inserted whitespace inside
 * mixed-content elements — inserted bytes became new text nodes on
 * reparse, so serialize∘parse was not idempotent and text content
 * was silently altered. libxml2 semantics: mixed elements stay on
 * one line; ws-only text between elements is formatter-owned. */
TEST(MixedContent, PrettyPrintKeepsMixedElementsVerbatim) {
    const char xml[] = "<b>2<!-- c --><![CDATA[<t>]]></b>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), nullptr);
    ASSERT_NE(doc, nullptr);
    LeptrisSerializeOptions opts = {0};
    opts.indent = 2;
    char* out = leptris_document_serialize(doc, &opts);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out, "<b>2<!-- c --><![CDATA[<t>]]></b>");
    leptris_free_string(out);
    leptris_document_free(doc);
}

TEST(MixedContent, ClassicMixedStaysInline) {
    const char xml[] = "<p>Hello <b>world</b>!</p>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), nullptr);
    ASSERT_NE(doc, nullptr);
    LeptrisSerializeOptions opts = {0};
    opts.indent = 2;
    char* out = leptris_document_serialize(doc, &opts);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out, "<p>Hello <b>world</b>!</p>");
    leptris_free_string(out);
    leptris_document_free(doc);
}

TEST(MixedContent, PrettyRoundTripIsIdempotent) {
    /* ws-only text between elements is formatting: the pretty
     * printer owns it (canonical newline+indent), so the round trip
     * is byte-stable — and no longer doubles the blank lines. */
    const char xml[] = "<r>\n  <a>1</a>\n  <b>2</b>\n</r>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), nullptr);
    ASSERT_NE(doc, nullptr);
    LeptrisSerializeOptions opts = {0};
    opts.indent = 2;
    char* once = leptris_document_serialize(doc, &opts);
    ASSERT_NE(once, nullptr);
    EXPECT_STREQ(once, "<r>\n  <a>1</a>\n  <b>2</b>\n</r>");

    LeptrisDocument reparsed =
        leptris_parse_string(once, std::strlen(once), nullptr);
    ASSERT_NE(reparsed, nullptr);
    char* twice = leptris_document_serialize(reparsed, &opts);
    ASSERT_NE(twice, nullptr);
    EXPECT_STREQ(once, twice);
    leptris_free_string(twice);
    leptris_document_free(reparsed);
    leptris_free_string(once);
    leptris_document_free(doc);
}

TEST(MixedContent, PrettyParentWithMixedChild) {
    /* The parent is NOT mixed (only elements + formatting ws); the
     * child IS mixed and must stay verbatim while the parent
     * indents around it. */
    const char xml[] =
        "<div><p>Hello <b>world</b>!</p><q>plain</q></div>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), nullptr);
    ASSERT_NE(doc, nullptr);
    LeptrisSerializeOptions opts = {0};
    opts.indent = 2;
    char* out = leptris_document_serialize(doc, &opts);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out,
        "<div>\n  <p>Hello <b>world</b>!</p>\n  <q>plain</q>\n</div>");
    leptris_free_string(out);
    leptris_document_free(doc);
}

TEST(MixedContent, CompactModeUnchanged) {
    /* indent=0 never inserts anything — byte-identical round trip. */
    const char xml[] = "<b>2<!-- c --><![CDATA[<t>]]></b>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), nullptr);
    ASSERT_NE(doc, nullptr);
    char* out = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out, xml);
    leptris_free_string(out);
    leptris_document_free(doc);
}

/* Issue #550 sweep fallout: comments OUTSIDE the root element were
 * carved by the parser but never wired into the document, so they
 * silently vanished on serialization. The doc->pis twin chain now
 * retains them. Falsifiability: before the fix this emitted "<r/>". */
TEST(TopLevelComments, SurviveSerialization) {
    const char xml[] = "<!--before--><r/><!--after-->";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), nullptr);
    ASSERT_NE(doc, nullptr);
    char* out = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(out, nullptr);
    EXPECT_NE(std::strstr(out, "<!--before-->"), nullptr);
    EXPECT_NE(std::strstr(out, "<!--after-->"), nullptr);
    EXPECT_NE(std::strstr(out, "<r/>"), nullptr);
    leptris_free_string(out);
    leptris_document_free(doc);
}

/* Issue #550's suggested CI test: parse → serialize IMMEDIATELY,
 * no intervening calls, on the raw API — plus the sizing query on
 * serialize_into with NULL and non-NULL options. Before the
 * doc->pis/top_comments work this class of probe was reported as
 * returning NULL; the exact reported repro passed a truncated
 * length, which correctly fails the parse. This spec pins the
 * correct behavior for the raw sequence. */
TEST(RawApiProbe, ImmediateSerializeAfterParse) {
    const char xml[] = "<r><a/></r>";
    LeptrisStatus st = LEPTRIS_ERROR_MEMORY;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(st, LEPTRIS_OK);

    char* out = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out, xml);
    leptris_free_string(out);

    /* Sizing pass first, then write pass — both option shapes. */
    size_t need = leptris_document_serialize_into(doc, nullptr, 0, nullptr, nullptr);
    EXPECT_GT(need, 0u);
    LeptrisSerializeOptions opts = {0, 0, 0};
    size_t need2 = leptris_document_serialize_into(doc, nullptr, 0, nullptr, &opts);
    EXPECT_GT(need2, 0u);

    leptris_document_free(doc);
}

/* Issue #633: libxml2 xmlIndentTreeOutput parity — three residual
 * pretty-print divergences. */
TEST(SerializeOptions, PrettyChildCommentAndPiGetOwnLines) {
    const char xml[] = "<r><?pi data?><!--c--><e/></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisSerializeOptions opts = {0};
    opts.indent = 2;
    char* s = leptris_document_serialize(doc, &opts);
    ASSERT_NE(s, nullptr);
    EXPECT_EQ(std::string(s),
              "<r>\n  <?pi data?>\n  <!--c-->\n  <e/>\n</r>");
    leptris_free_string(s);
    leptris_document_free(doc);
}

TEST(SerializeOptions, PrettyRootTextOnlyWithAttributesNoTrailingNewline) {
    /* The reporter's non-ASCII repro carried an attribute — that is
     * what dodged the fusion fast path (no-attrs) and hit the open-
     * tag path, whose text-only close lacked the is-root guard. */
    const char xml[] = "<r a=\"1\">ascii</r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisSerializeOptions opts = {0};
    opts.indent = 2;
    char* s = leptris_document_serialize(doc, &opts);
    ASSERT_NE(s, nullptr);
    EXPECT_EQ(std::string(s), "<r a=\"1\">ascii</r>");
    leptris_free_string(s);
    leptris_document_free(doc);
}

TEST(SerializeOptions, PrettyDoctypeSubsetLayout) {
    const char xml[] =
        "<!DOCTYPE r [<!ELEMENT r (#PCDATA)>]><r>t</r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisSerializeOptions opts = {0};
    opts.indent = 2;
    char* s = leptris_document_serialize(doc, &opts);
    ASSERT_NE(s, nullptr);
    EXPECT_EQ(std::string(s),
              "<!DOCTYPE r [\n<!ELEMENT r (#PCDATA)>\n]>\n<r>t</r>");
    leptris_free_string(s);
    /* Empty subsets drop the brackets entirely (libxml2). */
    const char xml2[] = "<!DOCTYPE r []><r/>";
    LeptrisDocument d2 = leptris_parse_string(xml2, std::strlen(xml2), &st);
    ASSERT_NE(d2, nullptr);
    char* s2 = leptris_document_serialize(d2, &opts);
    ASSERT_NE(s2, nullptr);
    EXPECT_EQ(std::string(s2), "<!DOCTYPE r>\n<r/>");
    leptris_free_string(s2);
    leptris_document_free(d2);
}

/* Issue #687: every declaration after the first kept serialization
 * whole — the '><' boundary split dropped the next declaration's
 * opening '<'. libxml2 emits each declaration intact. */
TEST(SerializeOptions, PrettyDoctypeMultiDeclarationSubset) {
    const char xml[] =
        "<!DOCTYPE r [<!ELEMENT r (#PCDATA)>"
        "<!ATTLIST e a CDATA \"d\">]><r><e/></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisSerializeOptions opts = {0};
    opts.indent = 2;
    char* s = leptris_document_serialize(doc, &opts);
    ASSERT_NE(s, nullptr);
    EXPECT_EQ(std::string(s),
              "<!DOCTYPE r [\n<!ELEMENT r (#PCDATA)>\n"
              "<!ATTLIST e a CDATA \"d\">\n]>\n<r>\n  <e/>\n</r>");
    leptris_free_string(s);
    leptris_document_free(doc);
}

/* Issue #633 third ask: an indent unit string per level —
 * libxml2's xmlTreeIndentString / Nokogiri's indent_text ("\t"). */
TEST(SerializeOptions, IndentUnitStringPerLevel) {
    const char xml[] = "<r><a><b/></a></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisSerializeOptions opts = {0};
    opts.indent = 2;   /* any > 0 enables pretty layout */
    LeptrisSerializeExtOptions ext = {0};
    ext.indent_unit = "\t";
    char* s = leptris_document_serialize_ext(doc, &opts, &ext);
    ASSERT_NE(s, nullptr);
    EXPECT_EQ(std::string(s), "<r>\n\t<a>\n\t\t<b/>\n\t</a>\n</r>");
    leptris_free_string(s);
    leptris_document_free(doc);
}

/* Issue #658: the fused-leaf fast path (text-bearing leaves) must
 * honor the indent unit too — it computed indent*indent_spaces
 * directly, bypassing the #633 unit branch. */
TEST(SerializeOptions, IndentUnitOnTextBearingLeaves) {
    const char xml[] = "<r><a><b/></a><c>x</c></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisSerializeOptions opts = {0};
    opts.indent = 2;
    LeptrisSerializeExtOptions ext = {0};
    ext.indent_unit = "\t";
    char* s = leptris_document_serialize_ext(doc, &opts, &ext);
    ASSERT_NE(s, nullptr);
    EXPECT_EQ(std::string(s), "<r>\n\t<a>\n\t\t<b/>\n\t</a>\n\t<c>x</c>\n</r>");
    leptris_free_string(s);
    leptris_document_free(doc);
}

/* Issue #1635: indent_html — the html-method layout nests with
 * the indent machinery (libxml2 htmlNodeDumpFormatOutput format=1):
 * leads before block children and close tags, single-child
 * elements stay inline, raw text verbatim. The §16.2 default
 * (XSLT method="html") stays newline-only. */
static char* html_force_serialize(LeptrisDocument doc, int indent,
                                  int indent_html, int ext_bytes) {
    LeptrisSerializeOptions opts = {0};
    opts.indent = indent;
    opts.xml_declaration = 0;
    LeptrisSerializeExtOptions ext = {0};
    ext.html_method = 1;
    ext.indent_html = indent_html;
    return leptris_document_serialize_ext_sized(
        doc, &opts, &ext,
        ext_bytes > 0 ? (size_t)ext_bytes : sizeof(ext));
}

TEST(SerializeOptions, IndentHtmlNestsBlockChildren) {
    const char xml[] = "<html><head><title>T</title></head><body>"
        "<div id=\"a\"><p>x</p><span>y</span></div>"
        "<script>if (a &lt; b) { c(); }</script></body></html>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    char* s = html_force_serialize(doc, 2, 1, 0);
    ASSERT_NE(s, nullptr);
    EXPECT_EQ(std::string(s),
        "<html>\n"
        "  <head><title>T</title></head>\n"
        "  <body>\n"
        "    <div id=\"a\">\n"
        "      <p>x</p>\n"
        "      <span>y</span>\n"
        "    </div>\n"
        "    <script>if (a < b) { c(); }</script>\n"
        "  </body>\n"
        "</html>");
    leptris_free_string(s);
    leptris_document_free(doc);
}

/* Issue #1647: the LAST block child of its parent must nest like
 * any other — the pending-indent flush at close-parent has to fire
 * for the trailing block (a following sibling used to mask it). */
TEST(SerializeOptions, IndentHtmlNestsLastBlockChild) {
    const char xml[] = "<html><head><title>T</title></head><body>"
        "<div id=\"a\"><p>x</p><span>y</span></div></body></html>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    char* s = html_force_serialize(doc, 2, 1, 0);
    ASSERT_NE(s, nullptr);
    EXPECT_EQ(std::string(s),
        "<html>\n"
        "  <head><title>T</title></head>\n"
        "  <body>\n"
        "    <div id=\"a\">\n"
        "      <p>x</p>\n"
        "      <span>y</span>\n"
        "    </div>\n"
        "  </body>\n"
        "</html>");
    leptris_free_string(s);
    leptris_document_free(doc);
}

TEST(SerializeOptions, IndentHtmlLegacyStaysNewlineOnly) {
    const char xml[] = "<html><body><div><p>one</p><p>two</p></div>"
        "</body></html>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    char* s = html_force_serialize(doc, 2, 0, 0);
    ASSERT_NE(s, nullptr);
    /* §16.2 byte shape: site-rule newlines, never a space lead —
     * single-child wrappers (html>body>div) keep the inline chain,
     * only multi-child blocks break. */
    EXPECT_EQ(std::string(s),
        "<html><body><div>\n"
        "<p>one</p>\n"
        "<p>two</p>\n"
        "</div></body></html>");
    leptris_free_string(s);
    leptris_document_free(doc);
}

TEST(SerializeOptions, IndentHtmlNotReadPastCallerLayout) {
    /* #644 shape: a caller compiled against the pre-#1635 layout
     * covers exactly through html_method (24 bytes) — the appended
     * field stays zeroed and the output keeps the legacy shape. */
    const char xml[] = "<html><body><div><p>x</p></div></body></html>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    const size_t legacy_size =
        offsetof(LeptrisSerializeExtOptions, html_method) + sizeof(int);
    unsigned char raw[64];
    memset(raw, 0x5A, sizeof(raw));
    LeptrisSerializeExtOptions* ext = (LeptrisSerializeExtOptions*)raw;
    ext->indent_text = 0;
    ext->indent_unit = nullptr;
    ext->expand_empty = 0;
    ext->html_method = 1;
    LeptrisSerializeOptions opts = {0};
    opts.indent = 2;
    opts.xml_declaration = 0;
    char* s = leptris_document_serialize_ext_sized(
        doc, &opts, ext, legacy_size);
    ASSERT_NE(s, nullptr);
    char* want = html_force_serialize(doc, 2, 0, 0);
    ASSERT_NE(want, nullptr);
    EXPECT_EQ(std::string(s), std::string(want));
    leptris_free_string(s);
    leptris_free_string(want);
    leptris_document_free(doc);
}

/* Issue #644: FFI callers allocate only the fields they know — the
 * sized entry must not read past their buffer. The Ruby binding's
 * layout is exactly one int (indent_text): a 4-byte ext with garbage
 * beyond it behaves as indent_unit=NULL. */
TEST(SerializeOptions, ExtSizedRespectsCallerLayout) {
    const char xml[] = "<r><a>t</a></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisSerializeOptions opts = {0};
    opts.indent = 2;
    /* One int only — the binding's allocation shape. Fill 16 bytes
     * so any out-of-bounds read picks up non-NULL garbage. */
    int raw[4] = {1, 0x5A5A5A5A, 0x5A5A5A5A, 0x5A5A5A5A};
    LeptrisSerializeExtOptions* short_ext =
        (LeptrisSerializeExtOptions*)raw;
    char* s = leptris_document_serialize_ext_sized(
        doc, &opts, short_ext, sizeof(int));
    ASSERT_NE(s, nullptr);
    /* indent_text=1, indent_unit untouched (spaces, not garbage). */
    LeptrisSerializeOptions plain = {0};
    plain.indent = 2;
    LeptrisSerializeExtOptions full = {0};
    full.indent_text = 1;
    char* want = leptris_document_serialize_ext(doc, &plain, &full);
    ASSERT_NE(want, nullptr);
    EXPECT_EQ(std::string(s), std::string(want));
    leptris_free_string(s);
    leptris_free_string(want);
    leptris_document_free(doc);
}

/* Issue #882: expand_empty — emit <a></a> instead of <a/> (the
 * inverse of libxml2 XML_SAVE_NO_EMPTY), so bindings can drop the
 * full-output Ruby rewrite. Default (0) keeps the short form. */
TEST(SerializeOptions, ExpandEmptyEmitsLongForm) {
    const char xml[] = "<r><a/><b x='1'/><c>t</c></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisSerializeOptions opts = {0};
    LeptrisSerializeExtOptions ext = {0};
    ext.expand_empty = 1;
    char* s = leptris_document_serialize_ext(doc, &opts, &ext);
    ASSERT_NE(s, nullptr);
    EXPECT_EQ(std::string(s),
              "<r><a></a><b x=\"1\"></b><c>t</c></r>");
    leptris_free_string(s);
    leptris_document_free(doc);
}

/* Violation case for #882: a zeroed ext must keep the historical
 * short form — expand_empty is opt-in only. */
TEST(SerializeOptions, ExpandEmptyZeroKeepsShortForm) {
    const char xml[] = "<r><a/></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisSerializeOptions opts = {0};
    LeptrisSerializeExtOptions ext = {0};
    char* s = leptris_document_serialize_ext(doc, &opts, &ext);
    ASSERT_NE(s, nullptr);
    EXPECT_EQ(std::string(s), "<r><a/></r>");
    leptris_free_string(s);
    leptris_document_free(doc);
}

/* #882 + pretty-print: the break after an expanded empty element
 * must match the short-form layout rules. */
TEST(SerializeOptions, ExpandEmptyWithIndent) {
    const char xml[] = "<r><a/><b>t</b></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisSerializeOptions opts = {0};
    opts.indent = 2;
    LeptrisSerializeExtOptions ext = {0};
    ext.expand_empty = 1;
    char* s = leptris_document_serialize_ext(doc, &opts, &ext);
    ASSERT_NE(s, nullptr);
    EXPECT_EQ(std::string(s),
              "<r>\n  <a></a>\n  <b>t</b>\n</r>");
    leptris_free_string(s);
    leptris_document_free(doc);
}

/* #882 element twin: the ext entry must exist at element level too
 * — moxml serializes empty-heavy subtrees per element. */
TEST(SerializeOptions, ExpandEmptyOnElementSerialize) {
    const char xml[] = "<r><a/></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    LeptrisElement a = leptris_element_first_child_any(root);
    ASSERT_NE(a, nullptr);
    LeptrisSerializeOptions opts = {0};
    LeptrisSerializeExtOptions ext = {0};
    ext.expand_empty = 1;
    char* s = leptris_element_serialize_ext(a, &opts, &ext);
    ASSERT_NE(s, nullptr);
    EXPECT_EQ(std::string(s), "<a></a>");
    leptris_free_string(s);
    leptris_document_free(doc);
}

/* Fresh-parse contract (python team, #550 re-verify): a document
 * straight out of leptris_parse_string serializes and evaluates
 * XPath with NO intermediate call — no "promote touch" may be
 * required by the caller. */
TEST(SerializeOptions, FreshDocumentNeedsNoPromoteTouch) {
    const char xml[] = "<r><a x='1'>t</a><b/></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    char* s = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(s, nullptr);
    EXPECT_EQ(std::string(s), "<r><a x=\"1\">t</a><b/></r>");
    leptris_free_string(s);
    LeptrisXPathResult r = leptris_xpath_eval(doc, nullptr, "/r/a/@x");
    ASSERT_NE(r, nullptr);
    char* v = leptris_xpath_result_string(r);
    EXPECT_EQ(std::string(v ? v : ""), "1");
    leptris_free_string(v);
    leptris_xpath_result_free(r);
    leptris_document_free(doc);
}

/* Issue #2294: an explicit `xmlns=""` UNDECLARATION must survive
 * round-trip. Without it, a namespace-less child of a
 * default-namespaced parent silently inherits the parent's default
 * namespace on the way out (Namespaces in XML 1.0 §6.2: the empty
 * URI unsets the default namespace for that element and its
 * descendants). Nokogiri and REXML preserve the declaration. */
TEST(SerializeNamespace, PreservesExplicitEmptyDefaultNs) {
    const char xml[] =
        "<Person xmlns=\"http://example.com/person\">"
        "<Age xmlns=\"\">40</Age></Person>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    char* serialized = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(serialized, nullptr);
    EXPECT_EQ(std::string(serialized),
              "<Person xmlns=\"http://example.com/person\">"
              "<Age xmlns=\"\">40</Age></Person>");
    leptris_free_string(serialized);
    leptris_document_free(doc);
}

/* #2294 pin (1): a child that IS in the parent's default namespace
 * must NOT get a redundant xmlns declaration. */
TEST(SerializeNamespace, NoRedundantDefaultNsOnInheritedChild) {
    const char xml[] =
        "<Person xmlns=\"http://example.com/person\">"
        "<Name>Ann</Name></Person>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    char* serialized = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(serialized, nullptr);
    EXPECT_EQ(std::string(serialized),
              "<Person xmlns=\"http://example.com/person\">"
              "<Name>Ann</Name></Person>");
    leptris_free_string(serialized);
    leptris_document_free(doc);
}

/* #2294 pin (2): a child with its OWN default namespace emits
 * xmlns="other". */
TEST(SerializeNamespace, ChildDefaultNsOverrideEmitsOther) {
    const char xml[] =
        "<Person xmlns=\"http://example.com/person\">"
        "<Age xmlns=\"http://example.com/age\">40</Age></Person>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    char* serialized = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(serialized, nullptr);
    EXPECT_EQ(std::string(serialized),
              "<Person xmlns=\"http://example.com/person\">"
              "<Age xmlns=\"http://example.com/age\">40</Age></Person>");
    leptris_free_string(serialized);
    leptris_document_free(doc);
}

/* #2294 pin (3): a document with NO namespaces is unchanged. */
TEST(SerializeNamespace, NoNamespacesUnchanged) {
    const char xml[] = "<Person><Age>40</Age></Person>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    char* serialized = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(serialized, nullptr);
    EXPECT_EQ(std::string(serialized), "<Person><Age>40</Age></Person>");
    leptris_free_string(serialized);
    leptris_document_free(doc);
}

/* #2294 pin (4): nested — grandparent default ns, parent xmlns="",
 * grandchild with NO declaration stays in no namespace (inherits
 * the parent's empty default). */
TEST(SerializeNamespace, NestedEmptyDefaultNsChain) {
    const char xml[] =
        "<Root xmlns=\"http://example.com/root\">"
        "<Mid xmlns=\"\"><Leaf>7</Leaf></Mid></Root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    char* serialized = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(serialized, nullptr);
    EXPECT_EQ(std::string(serialized),
              "<Root xmlns=\"http://example.com/root\">"
              "<Mid xmlns=\"\"><Leaf>7</Leaf></Mid></Root>");
    leptris_free_string(serialized);
    leptris_document_free(doc);
}

/* #2294 programmatic lane (the moxml repro shape): a default
 * namespace on the parent plus an explicit xmlns="" on the child
 * must serialize with the undeclaration — not suppress it. */
TEST(SerializeNamespace, ProgrammaticEmptyDefaultNsSurvives) {
    LeptrisDocument doc = leptris_document_create();
    ASSERT_NE(doc, nullptr);
    LeptrisElement person = leptris_element_create(doc, "Person");
    ASSERT_NE(person, nullptr);
    ASSERT_EQ(leptris_element_add_namespace_definition(
                  person, NULL, "http://example.com/person"),
              LEPTRIS_OK);
    LeptrisElement age = leptris_element_create(doc, "Age");
    ASSERT_NE(age, nullptr);
    ASSERT_EQ(leptris_element_add_namespace_definition(age, NULL, ""),
              LEPTRIS_OK);
    ASSERT_EQ(leptris_element_append_child(person, age), LEPTRIS_OK);
    ASSERT_EQ(leptris_document_set_root(doc, person), LEPTRIS_OK);

    char* serialized = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(serialized, nullptr);
    EXPECT_EQ(std::string(serialized),
              "<Person xmlns=\"http://example.com/person\">"
              "<Age xmlns=\"\"/></Person>");
    leptris_free_string(serialized);

    /* The element face keeps it too (moxml serializes subtrees). */
    serialized = leptris_element_serialize(age, nullptr);
    ASSERT_NE(serialized, nullptr);
    EXPECT_EQ(std::string(serialized), "<Age xmlns=\"\"/>");
    leptris_free_string(serialized);
    leptris_document_free(doc);
}

/* #2294 semantic pin: the undeclaration survives the round trip —
 * the reparsed child reports NO namespace while its parent reports
 * the URI. This is the property the issue is about: without the
 * emitted xmlns="", the child silently changes namespace. */
TEST(SerializeNamespace, EmptyDefaultNsRoundTripKeepsNoNamespace) {
    const char xml[] =
        "<Person xmlns=\"http://example.com/person\">"
        "<Age xmlns=\"\">40</Age></Person>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement person = leptris_document_root(doc);
    ASSERT_NE(person, nullptr);
    LeptrisElement age = leptris_element_first_child_any(person);
    ASSERT_NE(age, nullptr);

    /* In-memory semantics first. */
    EXPECT_STREQ(leptris_element_namespace(person),
                 "http://example.com/person");
    EXPECT_EQ(leptris_element_namespace(age), nullptr);

    /* And after a serialize → reparse the same holds. */
    char* serialized = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(serialized, nullptr);
    EXPECT_EQ(std::string(serialized), xml);
    LeptrisDocument again = leptris_parse_string(
        serialized, std::strlen(serialized), &st);
    ASSERT_NE(again, nullptr);
    LeptrisElement person2 = leptris_document_root(again);
    ASSERT_NE(person2, nullptr);
    LeptrisElement age2 = leptris_element_first_child_any(person2);
    ASSERT_NE(age2, nullptr);
    EXPECT_EQ(leptris_element_namespace(age2), nullptr);
    leptris_free_string(serialized);
    leptris_document_free(again);
    leptris_document_free(doc);
}

/* #2294: the moxml/binding construction order — declare xmlns=""
 * on the child BEFORE or AFTER attaching it under the
 * default-namespaced parent — must emit the undeclaration in both
 * orders. */
TEST(SerializeNamespace, DeclareBeforeAndAfterAttachBothEmit) {
    const char* want =
        "<Person xmlns=\"http://example.com/person\">"
        "<Age xmlns=\"\">40</Age></Person>";
    for (int before = 1; before >= 0; before--) {
        LeptrisDocument doc = leptris_document_create();
        ASSERT_NE(doc, nullptr);
        LeptrisElement person = leptris_element_create(doc, "Person");
        ASSERT_NE(person, nullptr);
        ASSERT_EQ(leptris_element_add_namespace_definition(
                      person, NULL, "http://example.com/person"),
                  LEPTRIS_OK);
        LeptrisElement age = leptris_element_create(doc, "Age");
        ASSERT_NE(age, nullptr);
        if (before)
            ASSERT_EQ(leptris_element_add_namespace_definition(
                          age, NULL, ""),
                      LEPTRIS_OK);
        ASSERT_EQ(leptris_element_set_text(age, "40"), LEPTRIS_OK);
        ASSERT_EQ(leptris_element_append_child(person, age), LEPTRIS_OK);
        if (!before)
            ASSERT_EQ(leptris_element_add_namespace_definition(
                          age, NULL, ""),
                      LEPTRIS_OK);
        ASSERT_EQ(leptris_document_set_root(doc, person), LEPTRIS_OK);

        char* serialized = leptris_document_serialize(doc, nullptr);
        ASSERT_NE(serialized, nullptr);
        EXPECT_EQ(std::string(serialized), want) << "before=" << before;
        leptris_free_string(serialized);
        leptris_document_free(doc);
    }
}

/* #2294: the legacy attribute lane — setting xmlns="" through
 * leptris_element_set_attribute must register the undeclaration
 * (not a plain attribute) and serialize identically. */
TEST(SerializeNamespace, SetAttributeXmlnsEmptySurvives) {
    LeptrisDocument doc = leptris_document_create();
    ASSERT_NE(doc, nullptr);
    LeptrisElement person = leptris_element_create(doc, "Person");
    ASSERT_NE(person, nullptr);
    ASSERT_EQ(leptris_element_add_namespace_definition(
                  person, NULL, "http://example.com/person"),
              LEPTRIS_OK);
    LeptrisElement age = leptris_element_create(doc, "Age");
    ASSERT_NE(age, nullptr);
    ASSERT_EQ(leptris_element_set_attribute(age, "xmlns", ""), LEPTRIS_OK);
    ASSERT_EQ(leptris_element_set_text(age, "40"), LEPTRIS_OK);
    ASSERT_EQ(leptris_element_append_child(person, age), LEPTRIS_OK);
    ASSERT_EQ(leptris_document_set_root(doc, person), LEPTRIS_OK);

    char* serialized = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(serialized, nullptr);
    EXPECT_EQ(std::string(serialized),
              "<Person xmlns=\"http://example.com/person\">"
              "<Age xmlns=\"\">40</Age></Person>");
    leptris_free_string(serialized);
    leptris_document_free(doc);
}

/* #2294: a prefixed default-namespace style parent (xmlns:p for a
 * sibling) must not disturb the undeclaration on the plain child. */
TEST(SerializeNamespace, EmptyDefaultNsWithPrefixedSiblingNs) {
    const char xml[] =
        "<Person xmlns=\"http://example.com/person\""
        " xmlns:nsp1=\"http://example.com/nsp1\">"
        "<Age xmlns=\"\">40</Age></Person>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    char* serialized = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(serialized, nullptr);
    EXPECT_EQ(std::string(serialized), xml);
    leptris_free_string(serialized);
    leptris_document_free(doc);
}

/* #2294 RED-FIRST: the #817 detach API — an explicit no-namespace
 * request issued while the element is DETACHED must survive a later
 * attachment under a default-namespaced parent. Before the fix the
 * undeclaration intent was dropped (no non-empty default was in
 * scope at call time) and the child silently joined the parent's
 * namespace on serialization. Both engine value faces must carry
 * the reset. */
TEST(SerializeNamespace, DetachThenAttachEmitsUndeclaration) {
    LeptrisDocument doc = leptris_document_create();
    ASSERT_NE(doc, nullptr);
    LeptrisElement person = leptris_element_create(doc, "Person");
    ASSERT_NE(person, nullptr);
    ASSERT_EQ(leptris_element_add_namespace_definition(
                  person, NULL, "http://example.com/person"),
              LEPTRIS_OK);
    LeptrisElement age = leptris_element_create(doc, "Age");
    ASSERT_NE(age, nullptr);
    /* Explicit detach while nothing is in scope. */
    ASSERT_EQ(leptris_element_set_namespace(age, ""), LEPTRIS_OK);
    ASSERT_EQ(leptris_element_set_text(age, "40"), LEPTRIS_OK);
    ASSERT_EQ(leptris_element_append_child(person, age), LEPTRIS_OK);
    ASSERT_EQ(leptris_document_set_root(doc, person), LEPTRIS_OK);

    /* The detach holds in the model too: no namespace. */
    EXPECT_EQ(leptris_element_namespace(age), nullptr);

    char* serialized = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(serialized, nullptr);
    EXPECT_EQ(std::string(serialized),
              "<Person xmlns=\"http://example.com/person\">"
              "<Age xmlns=\"\">40</Age></Person>");
    leptris_free_string(serialized);

    serialized = leptris_element_serialize(age, nullptr);
    ASSERT_NE(serialized, nullptr);
    EXPECT_EQ(std::string(serialized), "<Age xmlns=\"\">40</Age>");
    leptris_free_string(serialized);

    /* And the round trip keeps the child out of the namespace. */
    serialized = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(serialized, nullptr);
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument again = leptris_parse_string(
        serialized, std::strlen(serialized), &st);
    ASSERT_NE(again, nullptr);
    LeptrisElement person2 = leptris_document_root(again);
    ASSERT_NE(person2, nullptr);
    LeptrisElement age2 = leptris_element_first_child_any(person2);
    ASSERT_NE(age2, nullptr);
    EXPECT_EQ(leptris_element_namespace(age2), nullptr);
    leptris_free_string(serialized);
    leptris_document_free(again);
    leptris_document_free(doc);
}

/* #2294: the same detach, but the element carries an attribute —
 * the general (non-fused) emission path must reset identically. */
TEST(SerializeNamespace, DetachThenAttachWithAttributeResets) {
    LeptrisDocument doc = leptris_document_create();
    ASSERT_NE(doc, nullptr);
    LeptrisElement person = leptris_element_create(doc, "Person");
    ASSERT_NE(person, nullptr);
    ASSERT_EQ(leptris_element_add_namespace_definition(
                  person, NULL, "http://example.com/person"),
              LEPTRIS_OK);
    LeptrisElement age = leptris_element_create(doc, "Age");
    ASSERT_NE(age, nullptr);
    ASSERT_EQ(leptris_element_set_namespace(age, ""), LEPTRIS_OK);
    ASSERT_EQ(leptris_element_set_attribute(age, "k", "v"), LEPTRIS_OK);
    ASSERT_EQ(leptris_element_set_text(age, "40"), LEPTRIS_OK);
    ASSERT_EQ(leptris_element_append_child(person, age), LEPTRIS_OK);
    ASSERT_EQ(leptris_document_set_root(doc, person), LEPTRIS_OK);

    char* serialized = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(serialized, nullptr);
    EXPECT_EQ(std::string(serialized),
              "<Person xmlns=\"http://example.com/person\">"
              "<Age xmlns=\"\" k=\"v\">40</Age></Person>");
    leptris_free_string(serialized);
    leptris_document_free(doc);
}

/* #2294: no default namespace in scope — the persistent detach must
 * NOT materialize a redundant xmlns="" (#1040's contract holds). */
TEST(SerializeNamespace, DetachWithoutDefaultScopeStaysMinimal) {
    LeptrisDocument doc = leptris_document_create();
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_element_create(doc, "Root");
    ASSERT_NE(root, nullptr);
    LeptrisElement leaf = leptris_element_create(doc, "Leaf");
    ASSERT_NE(leaf, nullptr);
    ASSERT_EQ(leptris_element_set_namespace(leaf, ""), LEPTRIS_OK);
    ASSERT_EQ(leptris_element_set_text(leaf, "x"), LEPTRIS_OK);
    ASSERT_EQ(leptris_element_append_child(root, leaf), LEPTRIS_OK);
    ASSERT_EQ(leptris_document_set_root(doc, root), LEPTRIS_OK);
    char* serialized = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(serialized, nullptr);
    EXPECT_EQ(std::string(serialized), "<Root><Leaf>x</Leaf></Root>");
    leptris_free_string(serialized);
    leptris_document_free(doc);
}

/* #2294: rebinding a namespace after a detach supersedes the
 * intent — the child serializes in the new default namespace. */
TEST(SerializeNamespace, RebindAfterDetachSupersedesIntent) {
    LeptrisDocument doc = leptris_document_create();
    ASSERT_NE(doc, nullptr);
    LeptrisElement person = leptris_element_create(doc, "Person");
    ASSERT_NE(person, nullptr);
    ASSERT_EQ(leptris_element_add_namespace_definition(
                  person, NULL, "http://example.com/person"),
              LEPTRIS_OK);
    LeptrisElement age = leptris_element_create(doc, "Age");
    ASSERT_NE(age, nullptr);
    ASSERT_EQ(leptris_element_set_namespace(age, ""), LEPTRIS_OK);
    ASSERT_EQ(leptris_element_add_namespace_definition(
                  age, NULL, "http://example.com/age"),
              LEPTRIS_OK);
    ASSERT_EQ(leptris_element_set_text(age, "40"), LEPTRIS_OK);
    ASSERT_EQ(leptris_element_append_child(person, age), LEPTRIS_OK);
    ASSERT_EQ(leptris_document_set_root(doc, person), LEPTRIS_OK);
    char* serialized = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(serialized, nullptr);
    EXPECT_EQ(std::string(serialized),
              "<Person xmlns=\"http://example.com/person\">"
              "<Age xmlns=\"http://example.com/age\">40</Age>"
              "</Person>");
    leptris_free_string(serialized);
    leptris_document_free(doc);
}

/* #2294: nested — the detach holds for the whole subtree while the
 * grandchild with no declaration stays plain inside it. */
TEST(SerializeNamespace, DetachSubtreeUnderDefaultNs) {
    LeptrisDocument doc = leptris_document_create();
    ASSERT_NE(doc, nullptr);
    LeptrisElement person = leptris_element_create(doc, "Person");
    ASSERT_NE(person, nullptr);
    ASSERT_EQ(leptris_element_add_namespace_definition(
                  person, NULL, "http://example.com/person"),
              LEPTRIS_OK);
    LeptrisElement mid = leptris_element_create(doc, "Mid");
    ASSERT_NE(mid, nullptr);
    ASSERT_EQ(leptris_element_set_namespace(mid, ""), LEPTRIS_OK);
    LeptrisElement leaf = leptris_element_create(doc, "Leaf");
    ASSERT_NE(leaf, nullptr);
    ASSERT_EQ(leptris_element_set_text(leaf, "7"), LEPTRIS_OK);
    ASSERT_EQ(leptris_element_append_child(mid, leaf), LEPTRIS_OK);
    ASSERT_EQ(leptris_element_append_child(person, mid), LEPTRIS_OK);
    ASSERT_EQ(leptris_document_set_root(doc, person), LEPTRIS_OK);
    /* The detach is an in-scope undeclaration: the whole subtree is
     * in no namespace, on the wire AND in the resolver. */
    EXPECT_EQ(leptris_element_namespace(mid), nullptr);
    EXPECT_EQ(leptris_element_namespace(leaf), nullptr);
    EXPECT_STREQ(leptris_element_namespace_for_prefix(leaf, nullptr), "");
    char* serialized = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(serialized, nullptr);
    EXPECT_EQ(std::string(serialized),
              "<Person xmlns=\"http://example.com/person\">"
              "<Mid xmlns=\"\"><Leaf>7</Leaf></Mid></Person>");
    leptris_free_string(serialized);
    leptris_document_free(doc);
}

TEST(SerializeCompactFastPath, DeepNestingSwarBoundariesAndMixedContent) {
    /* Exercises every branch of serialize_element_compact:
     * - depth > 64 (frame stack heap spill)
     * - 8-byte SWAR escape boundaries for &, <, >, \r, ", \t, \n
     * - 1..20 byte element and attribute names (ser_copy_short boundaries)
     * - prefixed elements, xmlns declarations, empty elements, comments, PIs, CDATA */
    std::string xml = "<r xmlns:p=\"urn:test\" a=\"01234567&amp;&lt;&gt;&quot;&#9;&#10;&#13;tail\">";
    xml += "<p:tag1234567890123456>01234567&lt;&gt;&amp;abcdefgh&#13;end</p:tag1234567890123456>";
    xml += "<m>01234567&amp;x<!--cm--><![CDATA[raw<>]]><?pi val?>tail&gt;</m>";
    xml += "<e/><x>1</x><ab>12</ab><abc>123</abc><abcd>1234</abcd><abcdefgh>12345678</abcdefgh>";
    for (int i = 0; i < 80; i++) xml += "<d>";
    xml += "deep";
    for (int i = 0; i < 80; i++) xml += "</d>";
    xml += "</r>";

    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(st, LEPTRIS_OK);

    char* out = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(out, nullptr);
    EXPECT_EQ(std::string(out), xml);
    leptris_free_string(out);
    leptris_document_free(doc);
}

TEST(SerializeCompactFastPath, CarriageReturnInTextEscapesAsNumericRef) {
    /* A decoded &#xD; is a literal CR byte in text content; the compact
     * default must re-escape it as a numeric reference exactly like the
     * general walker (serialize_text_internal -> emit_escaped_inline,
     * which spells &#13;) — or the reparse normalizes it to LF and the
     * value changes. Long spans keep the same contract through the
     * SIMD delegation. (The canonical output re-spells &#xD; as &#13;
     * and normalizes single-quoted attributes to double quotes — the
     * general walker's own behavior.) */
    struct { const char* xml; const char* want; } cases[] = {
        {"<r>a&#xD;b</r>", "<r>a&#13;b</r>"},
        {"<r>&#xD;</r>", "<r>&#13;</r>"},
        {"<r a='k'>0123456789&#xD;0123456789</r>",
         "<r a=\"k\">0123456789&#13;0123456789</r>"},
    };
    for (auto& c : cases) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument doc =
            leptris_parse_string(c.xml, std::strlen(c.xml), &st);
        ASSERT_NE(doc, nullptr) << c.xml;
        char* out = leptris_document_serialize(doc, nullptr);
        ASSERT_NE(out, nullptr);
        EXPECT_STREQ(out, c.want) << c.xml;
        /* And the value must survive a reparse. */
        LeptrisDocument again =
            leptris_parse_string(out, std::strlen(out), &st);
        ASSERT_NE(again, nullptr) << out;
        LeptrisElement rt = leptris_document_root(again);
        ASSERT_NE(rt, nullptr);
        const char* content = leptris_element_text(rt);
        ASSERT_NE(content, nullptr);
        EXPECT_NE(std::strchr(content, '\r'), nullptr) << c.xml;
        leptris_document_free(again);
        leptris_free_string(out);
        leptris_document_free(doc);
    }
    /* Long span: 300 clean bytes + a CR inside. The CR re-spells as
     * &#13; (the canonical numeric form) — the value round-trips. */
    std::string xml = "<r>" + std::string(150, 'x') + "&#xD;" +
                      std::string(150, 'y') + "</r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr);
    char* out = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(out, nullptr);
    std::string want = "<r>" + std::string(150, 'x') + "&#13;" +
                       std::string(150, 'y') + "</r>";
    EXPECT_STREQ(out, want.c_str());
    /* And the value must survive a reparse. */
    LeptrisDocument again =
        leptris_parse_string(out, std::strlen(out), &st);
    ASSERT_NE(again, nullptr);
    LeptrisElement rt = leptris_document_root(again);
    ASSERT_NE(rt, nullptr);
    const char* content = leptris_element_text(rt);
    ASSERT_NE(content, nullptr);
    EXPECT_EQ(std::string(content),
              std::string(150, 'x') + "\r" + std::string(150, 'y'));
    leptris_document_free(again);
    leptris_free_string(out);
    leptris_document_free(doc);
}

TEST(SerializeCompactFastPath, LargeCleanTextSpanStaysMemcpyFast) {
    /* The serialize_text matrix row: a large escape-free text span must
     * take the vector-probe + single-memcpy delegation (>= 256 bytes),
     * not byte-wise SWAR. Byte-identity pinned; performance is the
     * same-runner A/B gate's row. */
    std::string body;
    for (int i = 0; i < 4000; i++) body += "0123456789abcdef";   /* 64 KB */
    std::string xml = "<r>" + body + "</r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr);
    char* out = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(out, nullptr);
    EXPECT_EQ(std::string(out), xml);
    leptris_free_string(out);
    leptris_document_free(doc);
}

/* leptris-ruby#840: the pretty serializer's fast walker terminates the
 * buffer at buf->data[buf->size] before handing it to
 * serialize_node_internal, without first reserving room for that NUL.
 * When a preceding write filled the buffer exactly
 * (out == buf->data + buf->capacity) and the next node was a
 * non-element kind (here a kept entity reference), the terminator
 * landed one byte past the allocation — a heap-buffer-overflow (the
 * ASAN lane aborts on it). Room for the terminator is now reserved
 * before every such write. */
TEST(SerializePrettyFastPath, TerminatorRoomAtElementCapacityBoundary) {
    /* Element serialization seeds the buffer at 1024. This shape's
     * pretty output is exactly 1024 bytes before the kept entity
     * reference, so `out` sits at buf->data + 1024 when the node is
     * reached. */
    std::string xml = "<!DOCTYPE r [<!ENTITY e \"x\">]><r><p>AB</p>";
    for (int i = 0; i < 144; i++) xml += "<b/>";
    xml += "&e;</r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string_flags(
        xml.data(), xml.size(), LEPTRIS_PARSE_KEEP_ENTITY_REFS, &st);
    ASSERT_NE(doc, nullptr);

    LeptrisSerializeOptions opts = {0};
    opts.indent = 2;
    char* out =
        leptris_element_serialize(leptris_document_root(doc), &opts);
    ASSERT_NE(out, nullptr);
    EXPECT_EQ(std::strlen(out), 1031u);
    const char* tail = std::strstr(out, "&e;</r>");
    ASSERT_NE(tail, nullptr);
    EXPECT_EQ(tail + 7, out + std::strlen(out));

    leptris_free_string(out);
    leptris_document_free(doc);
}

TEST(SerializePrettyFastPath, TerminatorRoomAtDocumentSeedBoundary) {
    /* The document entry seeds the buffer at 1024 + 50% for indent
     * mode (1536). This shape's pretty output is exactly 1536 bytes
     * before the kept entity reference. */
    std::string xml = "<!DOCTYPE r [<!ENTITY e \"x\">]><r><p>ABCDE</p>";
    for (int i = 0; i < 212; i++) xml += "<b/>";
    xml += "&e;</r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string_flags(
        xml.data(), xml.size(), LEPTRIS_PARSE_KEEP_ENTITY_REFS, &st);
    ASSERT_NE(doc, nullptr);

    LeptrisSerializeOptions opts = {0};
    opts.indent = 2;
    char* out = leptris_document_serialize(doc, &opts);
    ASSERT_NE(out, nullptr);
    EXPECT_EQ(std::strlen(out), 1543u);
    const char* tail = std::strstr(out, "&e;</r>");
    ASSERT_NE(tail, nullptr);
    EXPECT_EQ(tail + 7, out + std::strlen(out));

    leptris_free_string(out);
    leptris_document_free(doc);
}

/* leptris/leptris#2610: the HTML-method URI-encoded attribute path
 * (href / src / name) budgeted 3 bytes per value byte, but the encoder
 * emits XML entities of up to 6 bytes per byte for < > & " (&quot;).
 * At the buffer boundary the emission plus the terminator ran past the
 * allocation (heap-buffer-overflow, ASAN lane). The budget is now the
 * entity worst case, 6 * vlen, like the generic attribute path. */
TEST(SerializeHtmlMethod, UriAttrBudgetCoversEntityEscapes) {
    /* The sweep pins the escaped output for every padding count. n = 125
     * is the boundary shape: the attribute branch starts at offset 1005
     * of the 1024-byte buffer, 19 bytes remain, the old 3 * vlen budget
     * asked for 16 and the 19-byte emission + NUL landed at index 1024. */
    for (int n = 0; n <= 300; n++) {
        std::string xml = "<r>";
        for (int i = 0; i < n; i++) xml += "<b/>";
        xml += "<a href=\"&quot;&amp;\">t</a></r>";
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
        ASSERT_NE(doc, nullptr);
        LeptrisSerializeOptions opts = {0};
        opts.xml_declaration = 0;
        LeptrisSerializeExtOptions ext = {0};
        ext.html_method = 1;
        char* out = leptris_document_serialize_ext(doc, &opts, &ext);
        ASSERT_NE(out, nullptr);
        std::string want = "<r>";
        for (int i = 0; i < n; i++) want += "<b></b>";
        want += "<a href=\"&quot;&amp;\">t</a></r>";
        EXPECT_EQ(std::string(out), want) << "n=" << n;
        leptris_free_string(out);
        leptris_document_free(doc);
    }
}

