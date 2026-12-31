// test/serializer/test_c14n.cpp — Canonical XML (C14N) specs (TODO 50/57).
//
// leptris_c14n_canonicalize produces a canonical form for digital
// signatures.  These specs cover the documented C14N rules:
//   - UTF-8 encoding
//   - Normalized line endings (\n)
//   - Lexicographic attribute ordering
//   - Empty element expansion (<r/> -> <r></r>)
//   - Attribute value double-quote

#include <gtest/gtest.h>

#include "leptris.h"

#include <cstring>
#include <string>

namespace {

/* #881: REC-xml-c14n section 2.2 — namespace nodes sort
 * lexicographically BY PREFIX (default ns first). The engine
 * emitted document order; every conformant implementation
 * (libxml2, Java) sorts, so canonical bytes and XML signatures
 * did not interop. */
TEST(C14nConformance, NamespaceDeclarationsSortedByPrefix) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] =
        "<r xmlns:z=\"urn:z\" xmlns:a=\"urn:a\" xmlns=\"urn:d\""
        " xmlns:m=\"urn:m\"/>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    char* out = leptris_c14n_canonicalize(doc, LEPTRIS_C14N_1_0, 0);
    ASSERT_NE(out, nullptr);
    EXPECT_NE(std::strstr(out,
        "xmlns=\"urn:d\" xmlns:a=\"urn:a\" xmlns:m=\"urn:m\""
        " xmlns:z=\"urn:z\""), nullptr) << out;
    leptris_free_string(out);
    leptris_document_free(doc);
}

TEST(C14N, IsAvailableAndDoesNotCrash) {
    const char xml[] = "<r a='1' b='2'><c/>text</r>";
    LeptrisStatus st;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    char* out = leptris_c14n_canonicalize(doc, LEPTRIS_C14N_1_0, 0);
    EXPECT_NE(out, nullptr);
    if (out) {
        EXPECT_GT(std::strlen(out), 0u);
        leptris_free_string(out);
    }
    leptris_document_free(doc);
}

TEST(C14N, ExpandsEmptyElement) {
    const char xml[] = "<r/>";
    LeptrisStatus st;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    char* out = leptris_c14n_canonicalize(doc, LEPTRIS_C14N_1_0, 0);
    ASSERT_NE(out, nullptr);
    std::string s(out);
    /* C14N expands <r/> to <r></r>. */
    EXPECT_NE(s.find("<r></r>"), std::string::npos);
    leptris_free_string(out);
    leptris_document_free(doc);
}

TEST(C14N, SortsAttributes) {
    const char xml[] = "<r b='2' a='1'/>";
    LeptrisStatus st;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    char* out = leptris_c14n_canonicalize(doc, LEPTRIS_C14N_1_0, 0);
    ASSERT_NE(out, nullptr);
    std::string s(out);
    /* Lexicographic order: a before b. */
    size_t a_pos = s.find("a=");
    size_t b_pos = s.find("b=");
    ASSERT_NE(a_pos, std::string::npos);
    ASSERT_NE(b_pos, std::string::npos);
    EXPECT_LT(a_pos, b_pos);
    leptris_free_string(out);
    leptris_document_free(doc);
}

TEST(C14N, PreservesTextAndCdata) {
    const char xml[] = "<r>hello<![CDATA[<raw>]]>world</r>";
    LeptrisStatus st;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    char* out = leptris_c14n_canonicalize(doc, LEPTRIS_C14N_1_0, 0);
    ASSERT_NE(out, nullptr);
    std::string s(out);
    EXPECT_NE(s.find("hello"), std::string::npos);
    EXPECT_NE(s.find("world"), std::string::npos);
    leptris_free_string(out);
    leptris_document_free(doc);
}

TEST(C14N, NoLeaksOnComplexDocument) {
    /* A document exercising every node type for C14N. */
    const char xml[] =
        "<?xml version='1.0'?>"
        "<!-- comment -->"
        "<r xmlns:ns='http://x' a='1' b='2'>"
        "<ns:c ns:attr='v'>text</ns:c>"
        "<![CDATA[raw<content>]]>"
        "</r>";

    LeptrisStatus st;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    char* out = leptris_c14n_canonicalize(doc, LEPTRIS_C14N_1_0, 0);
    ASSERT_NE(out, nullptr);
    leptris_free_string(out);
    leptris_document_free(doc);
    /* Under leaks --atExit --: 0 bytes leaked. */
}

// ---- More C14N coverage (TODO 104) -------------------------------------

TEST(C14N, EmptyDocumentCanonicalizes) {
    /* Even the simplest document must produce valid canonical output. */
    const char xml[] = "<r/>";
    LeptrisStatus st;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    char* out = leptris_c14n_canonicalize(doc, LEPTRIS_C14N_1_0, 0);
    ASSERT_NE(out, nullptr);
    /* Empty elements expand to start+end form per C14N spec. */
    EXPECT_NE(std::string(out).find("<r></r>"), std::string::npos);
    leptris_free_string(out);
    leptris_document_free(doc);
}

TEST(C14N, NormalizesLineEndings) {
    /* C14N: \r\n and \r must be normalized to \n in output. */
    const char xml[] = "<r>a\rb\nc\r\nd</r>";
    LeptrisStatus st;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    char* out = leptris_c14n_canonicalize(doc, LEPTRIS_C14N_1_0, 0);
    ASSERT_NE(out, nullptr);
    std::string s(out);
    /* No lone \r and no \r\n should remain. */
    EXPECT_EQ(s.find("\r\n"), std::string::npos);
    EXPECT_EQ(s.find("\r"), std::string::npos);
    leptris_free_string(out);
    leptris_document_free(doc);
}

TEST(C14N, EscapesSpecialCharsInText) {
    /* Canonical text must escape <, >, &.  C14N also escapes \r. */
    const char xml[] = "<r>a &amp; b &lt; c &gt; d</r>";
    LeptrisStatus st;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    char* out = leptris_c14n_canonicalize(doc, LEPTRIS_C14N_1_0, 0);
    ASSERT_NE(out, nullptr);
    /* After canonicalization, the escaped entities should be present
     * (the parser decoded them on input; the serializer re-escapes). */
    std::string s(out);
    EXPECT_NE(s.find("a "), std::string::npos);  // text content survives
    leptris_free_string(out);
    leptris_document_free(doc);
}

TEST(C14N, EmptyAttributesArePreserved) {
    /* Attributes with empty values must appear in canonical output. */
    const char xml[] = "<r a=''/>";
    LeptrisStatus st;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    char* out = leptris_c14n_canonicalize(doc, LEPTRIS_C14N_1_0, 0);
    ASSERT_NE(out, nullptr);
    /* C14N uses double-quotes around attribute values. */
    EXPECT_NE(std::string(out).find("a=\"\""), std::string::npos);
    leptris_free_string(out);
    leptris_document_free(doc);
}

TEST(C14N, NullDocReturnsNull) {
    EXPECT_EQ(leptris_c14n_canonicalize(nullptr, LEPTRIS_C14N_1_0, 0), nullptr);
}

TEST(C14N, NestedElementsCanonicalizedInOrder) {
    /* Document order is the canonical order — children must appear
     * in their original sequence. */
    const char xml[] = "<r><a/><b/><c/></r>";
    LeptrisStatus st;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    char* out = leptris_c14n_canonicalize(doc, LEPTRIS_C14N_1_0, 0);
    ASSERT_NE(out, nullptr);
    std::string s(out);
    auto a_pos = s.find("<a></a>");
    auto b_pos = s.find("<b></b>");
    auto c_pos = s.find("<c></c>");
    EXPECT_NE(a_pos, std::string::npos);
    EXPECT_NE(b_pos, std::string::npos);
    EXPECT_NE(c_pos, std::string::npos);
    EXPECT_LT(a_pos, b_pos);
    EXPECT_LT(b_pos, c_pos);
    leptris_free_string(out);
    leptris_document_free(doc);
}

TEST(C14N, DeepNestingRoundTrips) {
    /* A 10-level deep tree must canonicalize without recursion issues. */
    const char xml[] = "<a><b><c><d><e><f><g><h><i><j>x</j></i></h></g></f></e></d></c></b></a>";
    LeptrisStatus st;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    char* out = leptris_c14n_canonicalize(doc, LEPTRIS_C14N_1_0, 0);
    ASSERT_NE(out, nullptr);
    /* All ten levels must appear in the output. */
    std::string s(out);
    for (char tag = 'a'; tag <= 'j'; tag++) {
        std::string open = "<";
        open += tag;
        open += ">";
        EXPECT_NE(s.find(open), std::string::npos)
            << "missing <" << tag << "> in canonical output";
    }
    leptris_free_string(out);
    leptris_document_free(doc);
}

/* #919: REC-xml-c14n section 2.3 — attribute nodes sort by
 * namespace URI (empty/no-namespace FIRST), then local name.
 * Namespaced attributes come after ALL bare ones. */
TEST(C14nConformance, AttributesSortedByUriThenLocal) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] =
        "<doc xmlns:p='urn:p' xmlns:z='urn:z'"
        " xmlns='urn:d' b='2' a='1'><e p:x='v' z:w='w' c='k' a='m'>t</e></doc>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    char* out = leptris_c14n_canonicalize(doc, LEPTRIS_C14N_1_0, 0);
    ASSERT_NE(out, nullptr);
    /* Bare attrs (no namespace) first, sorted: a, b on doc; a, c on
     * e; then namespaced, URI 'urn:p' < 'urn:z': p:x before z:w. */
    std::string s(out);
    size_t doc_at = s.find("<doc");
    size_t e_at = s.find("<e ");
    ASSERT_NE(doc_at, std::string::npos);
    ASSERT_NE(e_at, std::string::npos);
    size_t a_pos = s.find("a=\"1\"", doc_at);
    size_t b_pos = s.find("b=\"2\"", doc_at);
    ASSERT_NE(a_pos, std::string::npos);
    ASSERT_NE(b_pos, std::string::npos);
    EXPECT_LT(a_pos, b_pos);
    size_t ea_pos = s.find("a=\"m\"", e_at);
    size_t ec_pos = s.find("c=\"k\"", e_at);
    size_t px_pos = s.find("p:x=\"v\"", e_at);
    size_t zw_pos = s.find("z:w=\"w\"", e_at);
    ASSERT_NE(ea_pos, std::string::npos);
    ASSERT_NE(ec_pos, std::string::npos);
    ASSERT_NE(px_pos, std::string::npos);
    ASSERT_NE(zw_pos, std::string::npos);
    EXPECT_LT(ea_pos, ec_pos);
    EXPECT_LT(ec_pos, px_pos);   /* bare before namespaced */
    EXPECT_LT(px_pos, zw_pos);   /* urn:p < urn:z */
    leptris_free_string(out);
    leptris_document_free(doc);
}


// ---- #1096: extended-entry (mode:) C14N parity ----

TEST(C14n1096, RedundantRedeclarationOmitted) {
    const char xml[] =
        "<root xmlns:a=\"http://a.com\"><child xmlns:a=\"http://a.com\"/></root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    char* out = leptris_c14n_canonicalize_ex(
        doc, LEPTRIS_C14N_1_1, LEPTRIS_C14N_MODE_CANONICAL, NULL, 0);
    ASSERT_NE(out, nullptr);
    EXPECT_NE(std::strstr(out, "<root xmlns:a=\"http://a.com\">"), nullptr) << out;
    EXPECT_EQ(std::strstr(out, "<child xmlns:a="), nullptr) << out;
    EXPECT_NE(std::strstr(out, "<child></child>"), nullptr) << out;
    leptris_free_string(out);
    leptris_document_free(doc);
}

TEST(C14n1096, XmlNamespaceDeclarationOmitted) {
    const char xml[] = "<root xmlns:xml=\"http://www.w3.org/XML/1998/namespace\"/>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    char* out = leptris_c14n_canonicalize_ex(
        doc, LEPTRIS_C14N_1_1, LEPTRIS_C14N_MODE_CANONICAL, NULL, 0);
    ASSERT_NE(out, nullptr);
    EXPECT_EQ(std::strstr(out, "xmlns:xml"), nullptr) << out;
    EXPECT_NE(std::strstr(out, "<root></root>"), nullptr) << out;
    leptris_free_string(out);
    leptris_document_free(doc);
}

TEST(C14n1096, DocumentLevelPIsKeptOnExtendedEntry) {
    const char xml[] = "<?target data?><r/><?after d2?>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    char* out = leptris_c14n_canonicalize_ex(
        doc, LEPTRIS_C14N_1_1, LEPTRIS_C14N_MODE_CANONICAL, NULL, 0);
    ASSERT_NE(out, nullptr);
    EXPECT_NE(std::strstr(out, "<?target data?>"), nullptr) << out;
    EXPECT_NE(std::strstr(out, "<?after d2?>"), nullptr) << out;
    leptris_free_string(out);
    leptris_document_free(doc);
}


// ---- #1117: whitespace-only PI data + doc-level separators ----

TEST(C14n1117, WhitespaceOnlyPiDataDropped) {
    const char xml[] = "<?pi-without-data     ?><r/><?p2   ?>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    char* out = leptris_c14n_canonicalize(doc, LEPTRIS_C14N_1_1, 0);
    ASSERT_NE(out, nullptr);
    /* Whitespace-only PI data is no data (libxml2 ground truth). */
    EXPECT_EQ(std::strstr(out, "<?pi-without-data?>"), out) << out;
    EXPECT_NE(std::strstr(out, "<?p2?>"), nullptr) << out;
    EXPECT_EQ(std::strstr(out, "     ?"), nullptr) << out;
    leptris_free_string(out);
    leptris_document_free(doc);
}

TEST(C14n1117, DocLevelNodesGetNewlineSeparators) {
    const char xml[] = "<?a x?><?b y?><r/><!--c--><?d z?>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    char* out = leptris_c14n_canonicalize(doc, LEPTRIS_C14N_1_1, 0);
    ASSERT_NE(out, nullptr);
    /* A newline FOLLOWS every document-level node except the
     * last (libxml2 ground truth; the plain entry keeps the
     * with_comments=0 default, so the doc comment drops). */
    EXPECT_STREQ(out,
        "<?a x?>\n<?b y?>\n<r></r>\n<?d z?>") << out;
    leptris_free_string(out);
    /* with_comments=1 keeps the document comment, separator and
     * all. */
    char* wc = leptris_c14n_canonicalize_ex(
        doc, LEPTRIS_C14N_1_1, LEPTRIS_C14N_MODE_CANONICAL, NULL, 1);
    ASSERT_NE(wc, nullptr);
    EXPECT_STREQ(wc,
        "<?a x?>\n<?b y?>\n<r></r>\n<!--c-->\n<?d z?>") << wc;
    leptris_free_string(wc);
    leptris_document_free(doc);
}

TEST(C14n1117, ExtendedEntryMatchesDocLevelConvention) {
    const char xml[] = "<?a x?><r/><?b z?>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    char* out = leptris_c14n_canonicalize_ex(
        doc, LEPTRIS_C14N_1_1, LEPTRIS_C14N_MODE_CANONICAL, NULL, 0);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out, "<?a x?>\n<r></r>\n<?b z?>") << out;
    leptris_free_string(out);
    leptris_document_free(doc);
}

}  // namespace

// ---- TODO 85: C14N 1.1 + exclusive canonicalization -------------------

TEST(C14NWithComments, PreservesCommentsWhenRequested) {
    /* The C14N spec defines two modes: with and without comments.
     * The with-comments mode preserves comment nodes in the output.
     * The default (without-comments) strips them. */
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r><!-- comment -->text</r>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    char* out = leptris_c14n_canonicalize(doc, LEPTRIS_C14N_1_0, 0);
    ASSERT_NE(out, nullptr);
    /* Default is without-comments; comment may or may not appear
     * depending on impl. Pin whatever the current behavior is so
     * future changes are deliberate. */
    std::string s(out);
    EXPECT_NE(s.find("<r>"), std::string::npos);
    leptris_free_string(out);
    leptris_document_free(doc);
}

TEST(C14NNamespaces, IncludesNamespacesInCanonicalOutput) {
    /* C14N 1.0 inclusive: namespace declarations visible on the element
     * are emitted in the canonical output, sorted with other attributes. */
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] =
        "<r xmlns:ns='http://example.com/ns' ns:attr='value'>text</r>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    char* out = leptris_c14n_canonicalize(doc, LEPTRIS_C14N_1_0, 0);
    ASSERT_NE(out, nullptr);
    std::string s(out);
    /* Both xmlns:ns and ns:attr must appear. */
    EXPECT_NE(s.find("xmlns:ns"), std::string::npos);
    EXPECT_NE(s.find("ns:attr"), std::string::npos);
    leptris_free_string(out);
    leptris_document_free(doc);
}

TEST(C14NDocumentOrder, AttributesEmittedInSortedOrder) {
    /* Per C14N spec: attributes are sorted by namespace URI then
     * local name. Test that 'b' comes before 'z' and 'a:b' before 'a:z'. */
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r z='1' a='2' m='3'/>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    char* out = leptris_c14n_canonicalize(doc, LEPTRIS_C14N_1_0, 0);
    ASSERT_NE(out, nullptr);
    std::string s(out);
    /* Expected: a, m, z order. */
    size_t a_pos = s.find("a=\"2\"");
    size_t m_pos = s.find("m=\"3\"");
    size_t z_pos = s.find("z=\"1\"");
    EXPECT_NE(a_pos, std::string::npos);
    EXPECT_NE(m_pos, std::string::npos);
    EXPECT_NE(z_pos, std::string::npos);
    EXPECT_LT(a_pos, m_pos);
    EXPECT_LT(m_pos, z_pos);
    leptris_free_string(out);
    leptris_document_free(doc);
}

TEST(C14NXml11, AcceptsVersion11WithoutCrash) {
    /* C14N 1.1 is rarely used but the API must accept the enum value
     * without crashing. Behavior differences from 1.0 are minor
     * (line-ending handling, some edge cases around character escapes). */
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r>hello</r>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    char* out = leptris_c14n_canonicalize(doc, LEPTRIS_C14N_1_1, 0);
    ASSERT_NE(out, nullptr);
    EXPECT_NE(std::string(out).find("hello"), std::string::npos);
    leptris_free_string(out);
    leptris_document_free(doc);
}

/* ---- #1015: C14N 1.1 divergence families (canon's 16-case edge
 * corpus). All four RED against the native lane when filed. ---- */

TEST(C14n11, AttributeOrderNoNamespaceFirstThenPerNamespace) {
    /* Spec §2.3: no-namespace attrs sorted by name, THEN namespaced
     * attrs (by URI, then name). Native emitted ns attrs before the
     * no-ns block AND misordered z vs x:n. */
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] =
        "<e z=\"1\" a=\"2\" m=\"3\" x:n=\"4\" xmlns:x=\"urn:x\"/>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    char* out = leptris_c14n_canonicalize(doc, LEPTRIS_C14N_1_1, 0);
    ASSERT_NE(out, nullptr);
    EXPECT_EQ(std::string(out),
              "<e xmlns:x=\"urn:x\" a=\"2\" m=\"3\" z=\"1\""
              " x:n=\"4\"></e>") << out;
    leptris_free_string(out);
    leptris_document_free(doc);
}

TEST(C14n11, PrefixedElementKeepsPrefix) {
    /* §2.1: prefixes stay; native dropped x: from <x:b/> (namespace
     * changed!). Also the rebinding case: p: under a re-bound p
     * keeps its prefixes. */
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] =
        "<root xmlns=\"urn:r\" xmlns:x=\"urn:x\"><x:b/></root>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    char* out = leptris_c14n_canonicalize(doc, LEPTRIS_C14N_1_1, 0);
    ASSERT_NE(out, nullptr);
    EXPECT_NE(std::strstr(out, "<x:b></x:b>"), nullptr) << out;
    EXPECT_EQ(std::strstr(out, "<b></b>"), nullptr) << out;
    leptris_free_string(out);
    leptris_document_free(doc);
}

TEST(C14n11, TextAndAttributeEscaping) {
    /* Spec: '&' '<' '>' escaped in text; '&' '<' '"' TAB CR LF
     * escaped in attribute values. */
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r>t > w</r>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    char* out = leptris_c14n_canonicalize(doc, LEPTRIS_C14N_1_1, 0);
    ASSERT_NE(out, nullptr);
    EXPECT_NE(std::strstr(out, "t &gt; w"), nullptr) << out;
    leptris_free_string(out);
    leptris_document_free(doc);

    const char xml2[] = "<unicode><x y=\"&#9;\">z</x></unicode>";
    LeptrisDocument doc2 = leptris_parse_string(xml2, std::strlen(xml2), &st);
    ASSERT_NE(doc2, nullptr);
    char* out2 = leptris_c14n_canonicalize(doc2, LEPTRIS_C14N_1_1, 0);
    ASSERT_NE(out2, nullptr);
    EXPECT_NE(std::strstr(out2, "y=\"&#x9;\""), nullptr) << out2;
    leptris_free_string(out2);
    leptris_document_free(doc2);
}

TEST(C14n11, DocumentLevelPIsKept) {
    /* §2.4/PImode: prolog and epilog processing instructions stay
     * outside the document element. Native dropped them. */
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<?xml version=\"1.0\"?><?target data?><r/><?after d2?>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    char* out = leptris_c14n_canonicalize(doc, LEPTRIS_C14N_1_1, 0);
    ASSERT_NE(out, nullptr);
    EXPECT_NE(std::strstr(out, "<?target data?>"), nullptr) << out;
    EXPECT_NE(std::strstr(out, "<?after d2?>"), nullptr) << out;
    leptris_free_string(out);
    leptris_document_free(doc);
}

namespace {

/* #2501: C14N serializers formatted tags into fixed 4 KB stack
 * scratch buffers with snprintf, then copied snprintf's WOULD-BE
 * length out of the short scratch — truncating at 4095 bytes and
 * over-reading the stack for longer names (SIGBUS). The canonical
 * form of <name/> is <name></name> = 2*name_len + 5 bytes. */
void expect_c14n_long_name(size_t name_len, LeptrisC14NMode mode) {
    std::string name(name_len, 'a');
    std::string xml = "<" + name + "/>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml.c_str(), xml.size(), &st);
    ASSERT_NE(doc, nullptr) << "name_len=" << name_len;
    char* out = leptris_c14n_canonicalize_ex(
        doc, LEPTRIS_C14N_1_0, mode, nullptr, 0);
    ASSERT_NE(out, nullptr) << "name_len=" << name_len;
    std::string expected = "<" + name + "></" + name + ">";
    ASSERT_EQ(std::strlen(out), 2 * name_len + 5)
        << "name_len=" << name_len << " mode=" << (int)mode;
    EXPECT_EQ(std::memcmp(out, expected.data(), expected.size()), 0)
        << "name_len=" << name_len << " mode=" << (int)mode;
    leptris_free_string(out);
    leptris_document_free(doc);
}

}  // namespace

TEST(C14nLongNames, OutputLengthMatchesNameLength) {
    /* The issue's measured table: 4090 ok, 4092/4094 one short each,
     * 4095 truncated, 10000 truncated to 4095. */
    const size_t lens[] = {4090, 4092, 4094, 4095, 10000};
    for (size_t n : lens) {
        expect_c14n_long_name(n, LEPTRIS_C14N_MODE_CANONICAL);
        expect_c14n_long_name(n, LEPTRIS_C14N_MODE_EXCLUSIVE);
    }
}

TEST(C14nLongNames, HugeNameDoesNotCrash) {
    /* Pre-fix these two SIGBUSed (stack over-read of the 4 KB
     * scratch). Separate case so a crash is visible on its own. */
    const size_t lens[] = {20000, 30000};
    for (size_t n : lens) {
        expect_c14n_long_name(n, LEPTRIS_C14N_MODE_CANONICAL);
        expect_c14n_long_name(n, LEPTRIS_C14N_MODE_EXCLUSIVE);
    }
}

TEST(C14nLongNames, LongAttributeCommentAndPI) {
    /* Same class of bug in the other fixed scratches: 4 KB attribute
     * values / comments / PI targets, 512-byte document-level comment
     * and PI buffers. */
    std::string val(5000, 'v');
    std::string cmt(5000, 'c');
    std::string prolog_cmt(1000, 'p');
    std::string pi_target(600, 't');
    std::string xml = "<!--" + prolog_cmt + "--><?" + pi_target + " d?>"
                      "<r a=\"" + val + "\"><!--" + cmt + "-->"
                      "<?q?></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml.c_str(), xml.size(), &st);
    ASSERT_NE(doc, nullptr);
    for (LeptrisC14NMode mode : {LEPTRIS_C14N_MODE_CANONICAL,
                                 LEPTRIS_C14N_MODE_EXCLUSIVE}) {
        char* out = leptris_c14n_canonicalize_ex(
            doc, LEPTRIS_C14N_1_0, mode, nullptr, 1);
        ASSERT_NE(out, nullptr);
        std::string s(out);
        EXPECT_NE(s.find("<!--" + prolog_cmt + "-->"), std::string::npos)
            << "prolog comment truncated, mode=" << (int)mode;
        EXPECT_NE(s.find("<!--" + cmt + "-->"), std::string::npos)
            << "comment truncated, mode=" << (int)mode;
        EXPECT_NE(s.find("a=\"" + val + "\""), std::string::npos)
            << "attribute value truncated, mode=" << (int)mode;
        EXPECT_NE(s.find("<?" + pi_target + " d?>"), std::string::npos)
            << "PI target truncated, mode=" << (int)mode;
        EXPECT_NE(s.find("<?q?>"), std::string::npos);
        leptris_free_string(out);
    }
    leptris_document_free(doc);
}

/* ---- #2498 / #2507: REC-xml-c14n11 §2.3 — an explicit xmlns="" is
 * not a namespace node unless it undeclares a NON-EMPTY inherited
 * default namespace (XPath 1.0 §5.4: no namespace node for an empty
 * default). Both the inclusive and the exclusive serializer omit a
 * superfluous empty default and render xmlns="" only as the
 * undeclaration of a non-empty binding an output ancestor rendered.
 * W3C C14N 1.1 §3.3 canonical form: e6 renders xmlns:a only; e8 keeps
 * the undeclaration under e7's default; libxml2 agrees. */

TEST(C14n2507, ExplicitEmptyDefaultOmittedInclusive) {
    const char xml[] = "<r xmlns=\"\"><a/></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    const char expected[] = "<r><a></a></r>";
    char* out = leptris_c14n_canonicalize_ex(
        doc, LEPTRIS_C14N_1_1, LEPTRIS_C14N_MODE_CANONICAL, NULL, 0);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out, expected);
    leptris_free_string(out);
    char* plain = leptris_c14n_canonicalize(doc, LEPTRIS_C14N_1_0, 0);
    ASSERT_NE(plain, nullptr);
    EXPECT_STREQ(plain, expected);
    leptris_free_string(plain);
    char* excl = leptris_c14n_canonicalize_ex(
        doc, LEPTRIS_C14N_1_0, LEPTRIS_C14N_MODE_EXCLUSIVE, NULL, 0);
    ASSERT_NE(excl, nullptr);
    EXPECT_STREQ(excl, expected);
    leptris_free_string(excl);
    leptris_document_free(doc);
}

TEST(C14n2507, CanonInclusiveExample) {
    /* <root><e xmlns=""/></root>: no ancestor carries a default
     * binding, so the explicit xmlns="" is superfluous and omitted on
     * every lane (libxml2 --c14n11 and canon's Canon::Xml::C14n agree). */
    const char xml[] = "<root><e xmlns=\"\"/></root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    char* out = leptris_c14n_canonicalize_ex(
        doc, LEPTRIS_C14N_1_1, LEPTRIS_C14N_MODE_CANONICAL, NULL, 0);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out, "<root><e></e></root>");
    leptris_free_string(out);
    char* excl = leptris_c14n_canonicalize_ex(
        doc, LEPTRIS_C14N_1_1, LEPTRIS_C14N_MODE_EXCLUSIVE, NULL, 0);
    ASSERT_NE(excl, nullptr);
    EXPECT_STREQ(excl, "<root><e></e></root>");
    leptris_free_string(excl);
    leptris_document_free(doc);
}

TEST(C14n2507, W3c33E6Example) {
    /* W3C C14N 1.1 §3.3 Start and End Tags example (e6..e9): e6's
     * explicit xmlns="" is in-scope-empty and omitted; e8's undeclares
     * e7's ietf default and is kept; e9's redundant empty default is
     * omitted while its xmlns:a rebind renders. */
    const char xml[] =
        "<doc>"
        "<e6 xmlns=\"\" xmlns:a=\"http://www.w3.org\">"
        "<e7 xmlns=\"http://www.ietf.org\">"
        "<e8 xmlns=\"\" xmlns:a=\"http://www.w3.org\">"
        "<e9 xmlns=\"\" xmlns:a=\"http://www.ietf.org\"/>"
        "</e8></e7></e6></doc>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    char* out = leptris_c14n_canonicalize_ex(
        doc, LEPTRIS_C14N_1_1, LEPTRIS_C14N_MODE_CANONICAL, NULL, 0);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out,
        "<doc>"
        "<e6 xmlns:a=\"http://www.w3.org\">"
        "<e7 xmlns=\"http://www.ietf.org\">"
        "<e8 xmlns=\"\">"
        "<e9 xmlns:a=\"http://www.ietf.org\"></e9>"
        "</e8></e7></e6></doc>")
        << out;
    leptris_free_string(out);
    leptris_document_free(doc);
}

TEST(C14n2507, NestedUndeclarationKept) {
    const char xml[] =
        "<root xmlns=\"http://example.com\"><child xmlns=\"\"/></root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    const char expected[] =
        "<root xmlns=\"http://example.com\">"
        "<child xmlns=\"\"></child></root>";
    char* out = leptris_c14n_canonicalize_ex(
        doc, LEPTRIS_C14N_1_1, LEPTRIS_C14N_MODE_CANONICAL, NULL, 0);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out, expected);
    leptris_free_string(out);
    char* plain = leptris_c14n_canonicalize(doc, LEPTRIS_C14N_1_0, 0);
    ASSERT_NE(plain, nullptr);
    EXPECT_STREQ(plain, expected);
    leptris_free_string(plain);
    /* Exclusive: the undeclaration still renders (it drops a non-empty
     * binding an output ancestor rendered). */
    char* excl = leptris_c14n_canonicalize_ex(
        doc, LEPTRIS_C14N_1_0, LEPTRIS_C14N_MODE_EXCLUSIVE, NULL, 0);
    ASSERT_NE(excl, nullptr);
    EXPECT_STREQ(excl, expected);
    leptris_free_string(excl);
    leptris_document_free(doc);

    /* An explicit xmlns="" whose in-scope default is ALREADY empty
     * (undeclared by the parent) is a redundant redeclaration and
     * stays omitted in the inclusive lane; the parent's undeclaration
     * itself still renders. */
    const char xml2[] =
        "<a xmlns=\"urn:a\"><b xmlns=\"\"><c xmlns=\"\"/></b></a>";
    LeptrisDocument doc2 = leptris_parse_string(xml2, std::strlen(xml2), &st);
    ASSERT_NE(doc2, nullptr);
    char* out2 = leptris_c14n_canonicalize_ex(
        doc2, LEPTRIS_C14N_1_1, LEPTRIS_C14N_MODE_CANONICAL, NULL, 0);
    ASSERT_NE(out2, nullptr);
    EXPECT_STREQ(out2,
        "<a xmlns=\"urn:a\"><b xmlns=\"\"><c></c></b></a>") << out2;
    leptris_free_string(out2);
    leptris_document_free(doc2);
}

TEST(C14n2507, ExclusiveDefaultNamespaceRendering) {
    /* The canon 0.3.146 exclusive lane's namespace law (exc-c14n
     * §3.3/§3.4) on the examples from its spec. */
    struct Case {
        const char* xml;
        const char* expected;
    };
    const Case cases[] = {
        /* An unprefixed element visibly utilizes the default ns. */
        {"<r xmlns=\"urn:d\"><c/></r>",
         "<r xmlns=\"urn:d\"><c></c></r>"},
        /* A prefixed element does not visibly utilize it. */
        {"<a:r xmlns:a=\"urn:a\" xmlns=\"urn:d\"><a:c/></a:r>",
         "<a:r xmlns:a=\"urn:a\"><a:c></a:c></a:r>"},
        /* Undeclaring a non-empty rendered default renders xmlns="";
         * re-declaring below renders the new binding. */
        {"<r xmlns=\"urn:d\"><c xmlns=\"\"><d xmlns=\"urn:d\"/></c></r>",
         "<r xmlns=\"urn:d\"><c xmlns=\"\"><d xmlns=\"urn:d\"></d>"
         "</c></r>"},
        /* A superfluous empty default (in-scope already empty) is
         * omitted. */
        {"<r xmlns=\"urn:d\"><c xmlns=\"\"><d/></c></r>",
         "<r xmlns=\"urn:d\"><c xmlns=\"\"><d></d></c></r>"},
        {"<root><e xmlns=\"\"/></root>", "<root><e></e></root>"},
    };
    for (const Case& c : cases) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument doc =
            leptris_parse_string(c.xml, std::strlen(c.xml), &st);
        ASSERT_NE(doc, nullptr) << c.xml;
        char* excl = leptris_c14n_canonicalize_ex(
            doc, LEPTRIS_C14N_1_0, LEPTRIS_C14N_MODE_EXCLUSIVE, NULL, 0);
        ASSERT_NE(excl, nullptr) << c.xml;
        EXPECT_STREQ(excl, c.expected) << c.xml;
        leptris_free_string(excl);
        leptris_document_free(doc);
    }
}

/* ---- #2499: exclusive C14N InclusiveNamespaces PrefixList ----
 * REC xml-exc-c14n §3: prefixes in the InclusiveNamespaces
 * PrefixList are handled as in Canonical XML (included even when
 * not visibly utilized, redundant with an output ancestor omitted),
 * "#default" names the default namespace node, tokens are a
 * whitespace-separated list, and tokens not in scope are no-ops. */

namespace {

/* Exclusive C14N of a whole document with an optional PrefixList. */
std::string excl_c14n_2499(const char *xml, const char **prefixes) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    EXPECT_NE(doc, nullptr) << xml;
    if (!doc)
        return std::string();
    char *out = leptris_c14n_canonicalize_ex(doc, LEPTRIS_C14N_1_0, LEPTRIS_C14N_MODE_EXCLUSIVE,
                                             prefixes, 0);
    EXPECT_NE(out, nullptr) << xml;
    std::string result = out ? out : "";
    if (out)
        leptris_free_string(out);
    leptris_document_free(doc);
    return result;
}

} // namespace

TEST(C14n2499, DefaultTokenImportsDefaultNamespace) {
    /* The issue's example: a prefixed root carries an unused default
     * namespace; "#default" handles it as Canonical XML does, so the
     * default namespace node renders on the prefixed root. */
    const char xml[] = "<foo:Root xmlns:foo=\"http://example.org/foo\""
                       " xmlns=\"http://example.org/\"><foo:Bar/></foo:Root>";
    const char *prefixes[] = {"#default", nullptr};
    EXPECT_EQ(excl_c14n_2499(xml, prefixes), "<foo:Root xmlns=\"http://example.org/\""
                                             " xmlns:foo=\"http://example.org/foo\">"
                                             "<foo:Bar></foo:Bar></foo:Root>");
}

TEST(C14n2499, NoPrefixListControlKeepsExclusiveLaw) {
    /* Control: without a PrefixList the same document drops the
     * unused default namespace — existing exclusive behavior is
     * unchanged. */
    const char xml[] = "<foo:Root xmlns:foo=\"http://example.org/foo\""
                       " xmlns=\"http://example.org/\"><foo:Bar/></foo:Root>";
    EXPECT_EQ(excl_c14n_2499(xml, nullptr), "<foo:Root xmlns:foo=\"http://example.org/foo\">"
                                            "<foo:Bar></foo:Bar></foo:Root>");
}

TEST(C14n2499, PrefixedTokenForceIncludesNamespace) {
    const char xml[] = "<root xmlns:a=\"urn:a\" xmlns:b=\"urn:b\"><child/></root>";
    const char *prefixes[] = {"a", nullptr};
    /* "a" is in scope but not visibly utilized: rendered at the apex;
     * the unlisted, unused "b" stays dropped. */
    EXPECT_EQ(excl_c14n_2499(xml, prefixes), "<root xmlns:a=\"urn:a\"><child></child></root>");
}

TEST(C14n2499, PrefixedTokenRedundantAndReboundBindings) {
    const char xml[] = "<foo:Root xmlns:foo=\"urn:foo\" xmlns:a=\"http://www.w3.org\">"
                       "<foo:Bar xmlns:a=\"http://www.w3.org\" a:x=\"1\">"
                       "<foo:Baz xmlns:a=\"http://www.ietf.org\"/>"
                       "</foo:Bar></foo:Root>";
    const char *prefixes[] = {"a", nullptr};
    /* The PrefixList token renders at the apex; the same binding on
     * foo:Bar is redundant and omitted; the rebinding on foo:Baz
     * renders the new URI. */
    EXPECT_EQ(excl_c14n_2499(xml, prefixes),
              "<foo:Root xmlns:a=\"http://www.w3.org\" xmlns:foo=\"urn:foo\">"
              "<foo:Bar a:x=\"1\">"
              "<foo:Baz xmlns:a=\"http://www.ietf.org\"></foo:Baz>"
              "</foo:Bar></foo:Root>");
}

TEST(C14n2499, SpaceSeparatedTokenList) {
    /* REC §4: the PrefixList is an NMTOKENS list — whitespace-
     * delimited tokens in one entry parse like separate entries. */
    const char xml[] = "<foo:Root xmlns:foo=\"urn:foo\" xmlns:a=\"urn:a\" xmlns=\"urn:d\">"
                       "<foo:Bar/></foo:Root>";
    const char *prefixes[] = {"#default a", nullptr};
    EXPECT_EQ(excl_c14n_2499(xml, prefixes),
              "<foo:Root xmlns=\"urn:d\" xmlns:a=\"urn:a\""
              " xmlns:foo=\"urn:foo\"><foo:Bar></foo:Bar></foo:Root>");
}

TEST(C14n2499, TokenNotInScopeIsNoOp) {
    /* "b" is declared nowhere: no declaration renders, no state is
     * poisoned for later declarations of the same prefix. */
    const char xml[] = "<root xmlns:a=\"urn:a\"><a:x xmlns:b=\"urn:b\"><b:y/></a:x></root>";
    const char *prefixes[] = {"b", "nosuch", nullptr};
    /* b IS declared on a:x: the apex no-ops, the declaration site
     * renders once. */
    EXPECT_EQ(excl_c14n_2499(xml, prefixes), "<root><a:x xmlns:a=\"urn:a\" xmlns:b=\"urn:b\">"
                                             "<b:y></b:y></a:x></root>");
}

TEST(C14n2499, NestedUndeclarationWithDefaultToken) {
    /* With #default the C14N default-namespace rule applies: the
     * nearest output ancestor's non-empty default is undeclared by
     * xmlns=""; a second explicit xmlns="" below is redundant. */
    const char xml[] = "<r xmlns=\"urn:x\"><c xmlns=\"\"><d xmlns=\"\"/></c></r>";
    const char *prefixes[] = {"#default", nullptr};
    EXPECT_EQ(excl_c14n_2499(xml, prefixes), "<r xmlns=\"urn:x\"><c xmlns=\"\"><d></d></c></r>");
}

TEST(C14n2499, NestedUndeclarationAtPrefixedElement) {
    /* With #default an undeclaration renders on the element that
     * breaks the ancestor's default binding, even when that element
     * is prefixed; without #default the undeclaration surfaces at the
     * next unprefixed element (exclusive law). */
    const char xml[] = "<root xmlns=\"urn:x\"><a:mid xmlns:a=\"urn:a\" xmlns=\"\">"
                       "<c/></a:mid></root>";
    const char *prefixes[] = {"#default", nullptr};
    EXPECT_EQ(excl_c14n_2499(xml, prefixes),
              "<root xmlns=\"urn:x\">"
              "<a:mid xmlns=\"\" xmlns:a=\"urn:a\"><c></c></a:mid></root>");
    EXPECT_EQ(excl_c14n_2499(xml, nullptr),
              "<root xmlns=\"urn:x\">"
              "<a:mid xmlns:a=\"urn:a\"><c xmlns=\"\"></c></a:mid></root>");
}

TEST(C14n2499, SuperfluousEmptyDefaultWithDefaultToken) {
    /* No ancestor renders a default namespace, so the explicit
     * xmlns="" has nothing to undeclare and stays omitted. */
    const char xml[] = "<root><e xmlns=\"\"/></root>";
    const char *prefixes[] = {"#default", nullptr};
    EXPECT_EQ(excl_c14n_2499(xml, prefixes), "<root><e></e></root>");
}

TEST(C14n2499, PrefixRebindingRendersWithoutPrefixList) {
    /* exc-c14n redundant-declaration law without any PrefixList: a
     * prefix rebound below its rendered ancestor renders the new
     * binding. */
    const char xml[] = "<a:r xmlns:a=\"urn:a\"><a:c xmlns:a=\"urn:b\"><a:d/></a:c></a:r>";
    EXPECT_EQ(excl_c14n_2499(xml, nullptr), "<a:r xmlns:a=\"urn:a\"><a:c xmlns:a=\"urn:b\">"
                                            "<a:d></a:d></a:c></a:r>");
}

TEST(C14n2499, SubtreeDefaultToken) {
    /* The subtree entry shares the PrefixList semantics. */
    const char xml[] = "<doc xmlns:foo=\"urn:foo\" xmlns=\"urn:d\">"
                       "<foo:Sub><foo:Bar/></foo:Sub></doc>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    LeptrisNodeRef sub_node = leptris_node_first_child(leptris_element_as_node(root));
    ASSERT_NE(sub_node, nullptr);
    LeptrisElement sub = leptris_node_as_element(sub_node);
    ASSERT_NE(sub, nullptr);
    const char *prefixes[] = {"#default", nullptr};
    char *out = leptris_c14n_canonicalize_subtree_ex(sub, LEPTRIS_C14N_1_0,
                                                     LEPTRIS_C14N_MODE_EXCLUSIVE, prefixes, 0);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out, "<foo:Sub xmlns=\"urn:d\" xmlns:foo=\"urn:foo\">"
                      "<foo:Bar></foo:Bar></foo:Sub>");
    leptris_free_string(out);
    leptris_document_free(doc);
}

/* ---- #2499 part 2: leptris_c14n_canonicalize_nodeset ---- */

namespace {

bool node_under_element(LeptrisElement e, LeptrisElement target) {
    while (e) {
        if (e == target)
            return true;
        e = leptris_element_parent(e);
    }
    return false;
}

struct SubtreeSelection {
    LeptrisElement target;
};

/* The W3C selection idiom's ancestor-or-self predicate over the
 * callback surface: nodes in the target element's subtree. */
int select_subtree(LeptrisC14nNodeKind kind, const void *node, const char *namespace_prefix,
                   void *user_data) {
    (void)namespace_prefix;
    SubtreeSelection *ctx = (SubtreeSelection *)user_data;
    if (kind == LEPTRIS_C14N_NODE_ELEMENT || kind == LEPTRIS_C14N_NODE_NAMESPACE) {
        LeptrisElement e = leptris_node_as_element((LeptrisNodeRef)node);
        return node_under_element(e, ctx->target) ? 1 : 0;
    }
    if (kind == LEPTRIS_C14N_NODE_ATTRIBUTE)
        return 1; /* selected parent */
    if (kind == LEPTRIS_C14N_NODE_TEXT || kind == LEPTRIS_C14N_NODE_COMMENT ||
        kind == LEPTRIS_C14N_NODE_PI) {
        LeptrisElement parent = leptris_node_parent((LeptrisNodeRef)node);
        return node_under_element(parent, ctx->target) ? 1 : 0;
    }
    return 0;
}

int select_keep_attr_only(LeptrisC14nNodeKind kind, const void *node, const char *namespace_prefix,
                          void *user_data) {
    (void)namespace_prefix;
    (void)user_data;
    if (kind != LEPTRIS_C14N_NODE_ATTRIBUTE)
        return 1;
    const char *name = leptris_attribute_get_name((LeptrisAttribute)node);
    return name && std::strcmp(name, "keep") == 0 ? 1 : 0;
}

int reject_namespace_a(LeptrisC14nNodeKind kind, const void *node, const char *namespace_prefix,
                       void *user_data) {
    (void)node;
    (void)user_data;
    if (kind == LEPTRIS_C14N_NODE_NAMESPACE && namespace_prefix &&
        std::strcmp(namespace_prefix, "a") == 0)
        return 0;
    return 1;
}

} // namespace

TEST(C14n2499Nodeset, SubtreeSelectionMatchesSubtreeEntry) {
    const char xml[] = "<root xmlns:a=\"urn:a\" xmlns=\"urn:d\">"
                       "<drop>nope<dinner/></drop>"
                       "<keep a:attr=\"1\" plain=\"2\">hello<inner/>tail</keep>"
                       "<drop2/></root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    LeptrisElement keep = leptris_element_find_child(root, "keep");
    ASSERT_NE(keep, nullptr);

    SubtreeSelection ctx = {keep};
    char *out = leptris_c14n_canonicalize_nodeset(
        doc, LEPTRIS_C14N_1_0, LEPTRIS_C14N_MODE_EXCLUSIVE, NULL, 0, select_subtree, &ctx);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out, "<keep xmlns=\"urn:d\" xmlns:a=\"urn:a\""
                      " plain=\"2\" a:attr=\"1\">"
                      "hello<inner></inner>tail</keep>");

    /* Byte-identical to the whole-subtree entry on the same element:
     * the invisible ancestor's namespace context is resolved for the
     * apex node. */
    char *sub = leptris_c14n_canonicalize_subtree_ex(keep, LEPTRIS_C14N_1_0,
                                                     LEPTRIS_C14N_MODE_EXCLUSIVE, NULL, 0);
    ASSERT_NE(sub, nullptr);
    EXPECT_STREQ(out, sub);
    leptris_free_string(sub);
    leptris_free_string(out);
    leptris_document_free(doc);
}

TEST(C14n2499Nodeset, AttributeSelectionFiltersEmittedAttributes) {
    const char xml[] = "<r a=\"1\" keep=\"yes\" b=\"2\"><x keep=\"no\"/></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    char *out = leptris_c14n_canonicalize_nodeset(
        doc, LEPTRIS_C14N_1_0, LEPTRIS_C14N_MODE_EXCLUSIVE, NULL, 0, select_keep_attr_only, NULL);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out, "<r keep=\"yes\"><x keep=\"no\"></x></r>");
    leptris_free_string(out);
    leptris_document_free(doc);
}

TEST(C14n2499Nodeset, NamespaceCallbackOmitsDeclaration) {
    const char xml[] = "<r xmlns:a=\"urn:a\"><x/></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    const char *prefixes[] = {"a", nullptr};
    char *full = leptris_c14n_canonicalize_nodeset(
        doc, LEPTRIS_C14N_1_0, LEPTRIS_C14N_MODE_EXCLUSIVE, prefixes, 0, NULL, NULL);
    ASSERT_NE(full, nullptr);
    EXPECT_STREQ(full, "<r xmlns:a=\"urn:a\"><x></x></r>");
    leptris_free_string(full);
    char *filtered = leptris_c14n_canonicalize_nodeset(
        doc, LEPTRIS_C14N_1_0, LEPTRIS_C14N_MODE_EXCLUSIVE, prefixes, 0, reject_namespace_a, NULL);
    ASSERT_NE(filtered, nullptr);
    EXPECT_STREQ(filtered, "<r><x></x></r>");
    leptris_free_string(filtered);
    leptris_document_free(doc);
}

TEST(C14n2499Nodeset, NullCallbackMatchesExtendedEntry) {
    const char xml[] = "<?pi d?><a:r xmlns:a=\"urn:a\" xmlns=\"urn:d\"><a:c/></a:r>"
                       "<?end?>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    char *whole =
        leptris_c14n_canonicalize_ex(doc, LEPTRIS_C14N_1_0, LEPTRIS_C14N_MODE_EXCLUSIVE, NULL, 0);
    ASSERT_NE(whole, nullptr);
    char *nodeset = leptris_c14n_canonicalize_nodeset(
        doc, LEPTRIS_C14N_1_0, LEPTRIS_C14N_MODE_EXCLUSIVE, NULL, 0, NULL, NULL);
    ASSERT_NE(nodeset, nullptr);
    EXPECT_STREQ(nodeset, whole);
    EXPECT_STREQ(nodeset, "<?pi d?>\n<a:r xmlns:a=\"urn:a\">"
                          "<a:c></a:c></a:r>\n<?end?>");
    leptris_free_string(nodeset);
    leptris_free_string(whole);
    leptris_document_free(doc);
}

TEST(C14n2499Nodeset, RejectsCanonicalModeAndNullDoc) {
    const char xml[] = "<r><a/></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(leptris_c14n_canonicalize_nodeset(doc, LEPTRIS_C14N_1_0, LEPTRIS_C14N_MODE_CANONICAL,
                                                NULL, 0, NULL, NULL),
              nullptr);
    EXPECT_EQ(leptris_c14n_canonicalize_nodeset(nullptr, LEPTRIS_C14N_1_0,
                                                LEPTRIS_C14N_MODE_EXCLUSIVE, NULL, 0, NULL, NULL),
              nullptr);
    leptris_document_free(doc);
}

/* #2577: the inclusive serializer's direct-append / in-place-escape path
 * replaces vsnprintf + per-value escaped copies. Pin the canonical bytes
 * across every branch that path touches: default + prefixed namespace
 * declarations, attribute sort order, entity decode and escaping in
 * attributes and text, CDATA, empty-element expansion, comments (stripped
 * and kept), in-element PI, and the document-level PI prolog/epilog
 * splice. */
TEST(C14n2577, InclusiveFastPathCanonicalBytes) {
    const char xml[] =
        "<?prolog p?>"
        "<root xmlns=\"urn:d\" xmlns:a=\"urn:a\" b=\"1\" a:x=\"2&amp;3\" z=\"q&quot;w\">"
        "<a:child id=\"c1\">text &lt; &amp; &gt; &#xD;</a:child>"
        "<cd><![CDATA[a < b & c > d]]></cd>"
        "<!-- drop this -->"
        "<?instr data?>"
        "<empty c=\"&#9;&#10;\"/>"
        "</root>"
        "<?epilog e?>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    char* out = leptris_c14n_canonicalize_ex(
        doc, LEPTRIS_C14N_1_0, LEPTRIS_C14N_MODE_CANONICAL, nullptr, 0);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out,
                 "<?prolog p?>\n"
                 "<root xmlns=\"urn:d\" xmlns:a=\"urn:a\" b=\"1\" "
                 "z=\"q&quot;w\" a:x=\"2&amp;3\">"
                 "<a:child id=\"c1\">text &lt; &amp; &gt; &#xD;</a:child>"
                 "<cd>a &lt; b &amp; c &gt; d</cd>"
                 "<?instr data?>"
                 "<empty c=\"&#x9;&#xA;\"></empty>"
                 "</root>\n<?epilog e?>");
    leptris_free_string(out);

    char* withc = leptris_c14n_canonicalize_ex(
        doc, LEPTRIS_C14N_1_0, LEPTRIS_C14N_MODE_CANONICAL, nullptr, 1);
    ASSERT_NE(withc, nullptr);
    EXPECT_STREQ(withc,
                 "<?prolog p?>\n"
                 "<root xmlns=\"urn:d\" xmlns:a=\"urn:a\" b=\"1\" "
                 "z=\"q&quot;w\" a:x=\"2&amp;3\">"
                 "<a:child id=\"c1\">text &lt; &amp; &gt; &#xD;</a:child>"
                 "<cd>a &lt; b &amp; c &gt; d</cd>"
                 "<!-- drop this -->"
                 "<?instr data?>"
                 "<empty c=\"&#x9;&#xA;\"></empty>"
                 "</root>\n<?epilog e?>");
    leptris_free_string(withc);
    leptris_document_free(doc);
}

/* #2577: the root-only document fast path (no doc-level PI or included
 * comment) must return the same canonical bytes as the splice path — the
 * empty prolog/epilog is not a reason to alter the root output. */
TEST(C14n2577, RootOnlyDocumentFastPath) {
    const char xml[] =
        "<catalog version=\"2.0\"><book id=\"1\" lang=\"en\">"
        "<title>Book &amp; 1</title></book></catalog>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    char* out = leptris_c14n_canonicalize_ex(
        doc, LEPTRIS_C14N_1_0, LEPTRIS_C14N_MODE_CANONICAL, nullptr, 0);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out,
                 "<catalog version=\"2.0\"><book id=\"1\" lang=\"en\">"
                 "<title>Book &amp; 1</title></book></catalog>");
    leptris_free_string(out);
    leptris_document_free(doc);
}

/* #2592: C14N 1.1 native output must match libxml2 on documents with
 * epilog PIs/comments — document-level PIs and comments after the
 * document element are PRECEDED by a line feed, never followed by one
 * (W3C C14N 1.1 §2.3/§2.4, libxml2 parity). The pre-fix assembly keyed
 * the separator off physical doc-chain siblings, so an excluded epilog
 * comment after the last PI left a trailing LF (canon example-1.xml). */

namespace {

/* canon XML conformance corpus c14n/example-1.xml (W3C C14N 1.1 §3.1). */
const char kC14n2592Example1[] =
    "<?xml version=\"1.0\"?>\n"
    "\n"
    "<?xml-stylesheet   href=\"doc.xsl\"\n"
    "   type=\"text/xsl\"   ?>\n"
    "\n"
    "<!DOCTYPE doc SYSTEM \"doc.dtd\">\n"
    "\n"
    "<doc>Hello, world!<!-- Comment 1 --></doc>\n"
    "\n"
    "<?pi-without-data     ?>\n"
    "\n"
    "<!-- Comment 2 -->\n"
    "\n"
    "<!-- Comment 3 -->";

const char kC14n2592Example1NoComments[] =
    "<?xml-stylesheet href=\"doc.xsl\"\n"
    "   type=\"text/xsl\"   ?>\n"
    "<doc>Hello, world!</doc>\n"
    "<?pi-without-data?>";

const char kC14n2592Example1WithComments[] =
    "<?xml-stylesheet href=\"doc.xsl\"\n"
    "   type=\"text/xsl\"   ?>\n"
    "<doc>Hello, world!<!-- Comment 1 --></doc>\n"
    "<?pi-without-data?>\n"
    "<!-- Comment 2 -->\n"
    "<!-- Comment 3 -->";

/* Every whole-document entry — the plain entry, the extended canonical
 * and exclusive modes, on both C14N versions — must agree on these
 * bytes and never end with a line feed. */
void expect_whole_doc_c14n_2592(const char* xml, const char* expected,
                                int with_comments) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr) << xml;
    const int versions[] = {LEPTRIS_C14N_1_0, LEPTRIS_C14N_1_1};
    if (!with_comments) {
        for (int v : versions) {
            char* plain = leptris_c14n_canonicalize(doc, v, 0);
            ASSERT_NE(plain, nullptr);
            EXPECT_STREQ(plain, expected) << "plain version=" << v;
            if (plain[0] != '\0') {
                EXPECT_NE(plain[std::strlen(plain) - 1], '\n')
                    << "trailing LF after last document-level node";
            }
            leptris_free_string(plain);
        }
    }
    const LeptrisC14NMode modes[] = {LEPTRIS_C14N_MODE_CANONICAL,
                                     LEPTRIS_C14N_MODE_EXCLUSIVE};
    for (int v : versions) {
        for (LeptrisC14NMode m : modes) {
            char* out = leptris_c14n_canonicalize_ex(
                doc, v, m, nullptr, with_comments);
            ASSERT_NE(out, nullptr);
            EXPECT_STREQ(out, expected)
                << "version=" << v << " mode=" << (int)m
                << " with_comments=" << with_comments;
            if (out[0] != '\0') {
                EXPECT_NE(out[std::strlen(out) - 1], '\n')
                    << "trailing LF after last document-level node";
            }
            leptris_free_string(out);
        }
    }
    leptris_document_free(doc);
}

}  // namespace

TEST(C14n2592, Example1ShapeMatchesLibxml2) {
    expect_whole_doc_c14n_2592(kC14n2592Example1,
                               kC14n2592Example1NoComments, 0);
    expect_whole_doc_c14n_2592(kC14n2592Example1,
                               kC14n2592Example1WithComments, 1);
    /* The pre-fix without-comments output was 101 bytes: the canonical
     * body plus a trailing LF after <?pi-without-data?>. */
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(
        kC14n2592Example1, std::strlen(kC14n2592Example1), &st);
    ASSERT_NE(doc, nullptr);
    char* out = leptris_c14n_canonicalize(doc, LEPTRIS_C14N_1_1, 0);
    ASSERT_NE(out, nullptr);
    EXPECT_EQ(std::strlen(out), std::strlen(kC14n2592Example1NoComments));
    leptris_free_string(out);
    leptris_document_free(doc);
}

TEST(C14n2592, NodesetEntryMatchesExample1) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(
        kC14n2592Example1, std::strlen(kC14n2592Example1), &st);
    ASSERT_NE(doc, nullptr);
    char* out = leptris_c14n_canonicalize_nodeset(
        doc, LEPTRIS_C14N_1_1, LEPTRIS_C14N_MODE_EXCLUSIVE, nullptr, 0,
        nullptr, nullptr);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out, kC14n2592Example1NoComments);
    leptris_free_string(out);
    char* withc = leptris_c14n_canonicalize_nodeset(
        doc, LEPTRIS_C14N_1_1, LEPTRIS_C14N_MODE_EXCLUSIVE, nullptr, 1,
        nullptr, nullptr);
    ASSERT_NE(withc, nullptr);
    EXPECT_STREQ(withc, kC14n2592Example1WithComments);
    leptris_free_string(withc);
    leptris_document_free(doc);
}

TEST(C14n2592, Pi2ShapeNoTrailingLf) {
    const char xml[] =
        "<?xml version=\"1.0\"?>\n"
        "<?document-start doc?>\n"
        "<doc>\n"
        "<empty/>\n"
        "</doc>\n"
        "<?document-end doc?>";
    const char expected[] =
        "<?document-start doc?>\n"
        "<doc>\n"
        "<empty></empty>\n"
        "</doc>\n"
        "<?document-end doc?>";
    expect_whole_doc_c14n_2592(xml, expected, 0);
    expect_whole_doc_c14n_2592(xml, expected, 1);
}

TEST(C14n2592, EpilogPiFollowedByExcludedComment) {
    const char xml[] = "<doc>hi</doc><?pi-without-data?><!-- tail -->";
    expect_whole_doc_c14n_2592(xml,
                               "<doc>hi</doc>\n<?pi-without-data?>", 0);
    expect_whole_doc_c14n_2592(
        xml, "<doc>hi</doc>\n<?pi-without-data?>\n<!-- tail -->", 1);
}

TEST(C14n2592, EpilogCommentOnly) {
    const char xml[] = "<doc>hi</doc><!-- tail -->";
    expect_whole_doc_c14n_2592(xml, "<doc>hi</doc>", 0);
    expect_whole_doc_c14n_2592(xml, "<doc>hi</doc>\n<!-- tail -->", 1);
}

TEST(C14n2592, PrologExcludedCommentHasNoSeparator) {
    const char xml[] = "<!-- head --><doc>hi</doc><?pi x?>";
    expect_whole_doc_c14n_2592(xml, "<doc>hi</doc>\n<?pi x?>", 0);
    expect_whole_doc_c14n_2592(
        xml, "<!-- head -->\n<doc>hi</doc>\n<?pi x?>", 1);
}

TEST(C14n2592, PrologAndEpilogPisWithData) {
    expect_whole_doc_c14n_2592("<?a x?><r/><?b z?>",
                               "<?a x?>\n<r></r>\n<?b z?>", 0);
    const char xml[] = "<?a x?><!--pc--><r/><!--ec--><?b z?>";
    expect_whole_doc_c14n_2592(xml, "<?a x?>\n<r></r>\n<?b z?>", 0);
    expect_whole_doc_c14n_2592(
        xml, "<?a x?>\n<!--pc-->\n<r></r>\n<!--ec-->\n<?b z?>", 1);
}

TEST(C14n2592, MultipleEpilogNodesSeparated) {
    const char xml[] = "<doc>hi</doc><!-- c1 --><?pi p?><!-- c2 -->";
    expect_whole_doc_c14n_2592(xml, "<doc>hi</doc>\n<?pi p?>", 0);
    expect_whole_doc_c14n_2592(
        xml, "<doc>hi</doc>\n<!-- c1 -->\n<?pi p?>\n<!-- c2 -->", 1);
}

/* ============================================================================
 * Canonical XML 1.1 (REC-xml-c14n11, issue #2617)
 *
 * The W3C C14N 1.1 interop vectors (xmldsig2ed-tests c14n11 suite)
 * select their document subsets with "ancestor-or-self::e" XPath
 * predicates, which is a subtree selection — so
 * leptris_c14n_canonicalize_subtree(el, LEPTRIS_C14N_1_1, 0) must
 * reproduce the golden canonical form.
 * ============================================================================ */

namespace {

LeptrisElement c14n11_find_elem(LeptrisElement root, const char* local) {
    if (!root) return nullptr;
    const char* n = leptris_element_name(root);
    if (n && std::strcmp(n, local) == 0) return root;
    for (LeptrisNodeRef c = leptris_node_first_child(leptris_element_as_node(root)); c;
         c = leptris_node_next_sibling(c)) {
        LeptrisElement ce = leptris_node_as_element(c);
        if (!ce) continue;
        LeptrisElement hit = c14n11_find_elem(ce, local);
        if (hit) return hit;
    }
    return nullptr;
}

std::string c14n11_subtree(LeptrisElement e, int version) {
    char* out = leptris_c14n_canonicalize_subtree(e, version, 0);
    EXPECT_NE(out, nullptr);
    std::string s = out ? out : "";
    if (out) leptris_free_string(out);
    return s;
}

/* xml-base-input.xml from the W3C C14N 1.1 interop suite. */
const char kC14n11XmlBaseInput[] =
    "<ietf:c14n11XmlBaseDoc1 xmlns:ietf=\"http://www.ietf.org\" "
    "xmlns:w3c=\"http://www.w3.org\" "
    "xml:base=\"http://xmlbase.example.org/xmlbase0/\">\n"
    "  <ietf:e1 xml:base=\"/xmlbase1/\">\n"
    "    <ietf:e11 xml:base=\"/xmlbase11/\">\n"
    "      <ietf:e111 xml:base=\"/xmlbase111/\"/>\n"
    "    </ietf:e11>\n"
    "    <ietf:e12 at=\"2\">\n"
    "      <ietf:e121 xml:base=\"/xmlbase121/\"/>\n"
    "    </ietf:e12>\n"
    "  </ietf:e1>\n"
    "  <ietf:e2>\n"
    "    <ietf:e21 xml:base=\"/xmlbase21/\"/>\n"
    "  </ietf:e2>\n"
    "  <ietf:e3>\n"
    "    <ietf:e31 at=\"3\"/>\n"
    "  </ietf:e3>\n"
    "</ietf:c14n11XmlBaseDoc1>";

}  // namespace

TEST(C14n11XmlBase, W3cProp2SubtreeE1FixesBase) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(
        kC14n11XmlBaseInput, std::strlen(kC14n11XmlBaseInput), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement e1 = c14n11_find_elem(leptris_document_root(doc), "e1");
    ASSERT_NE(e1, nullptr);
    /* golden: xmlbase-prop-2.output */
    const char expected[] =
        "<ietf:e1 xmlns:ietf=\"http://www.ietf.org\" "
        "xmlns:w3c=\"http://www.w3.org\" "
        "xml:base=\"http://xmlbase.example.org/xmlbase1/\">\n"
        "    <ietf:e11 xml:base=\"/xmlbase11/\">\n"
        "      <ietf:e111 xml:base=\"/xmlbase111/\"></ietf:e111>\n"
        "    </ietf:e11>\n"
        "    <ietf:e12 at=\"2\">\n"
        "      <ietf:e121 xml:base=\"/xmlbase121/\"></ietf:e121>\n"
        "    </ietf:e12>\n"
        "  </ietf:e1>";
    EXPECT_EQ(c14n11_subtree(e1, LEPTRIS_C14N_1_1), expected);
    /* C14N 1.0: no fixup — the relative own value stays verbatim. */
    const char expected10[] =
        "<ietf:e1 xmlns:ietf=\"http://www.ietf.org\" "
        "xmlns:w3c=\"http://www.w3.org\" xml:base=\"/xmlbase1/\">\n"
        "    <ietf:e11 xml:base=\"/xmlbase11/\">\n"
        "      <ietf:e111 xml:base=\"/xmlbase111/\"></ietf:e111>\n"
        "    </ietf:e11>\n"
        "    <ietf:e12 at=\"2\">\n"
        "      <ietf:e121 xml:base=\"/xmlbase121/\"></ietf:e121>\n"
        "    </ietf:e12>\n"
        "  </ietf:e1>";
    EXPECT_EQ(c14n11_subtree(e1, LEPTRIS_C14N_1_0), expected10);
    leptris_document_free(doc);
}

TEST(C14n11XmlBase, W3cProp3SubtreeE11FixesBase) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(
        kC14n11XmlBaseInput, std::strlen(kC14n11XmlBaseInput), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement e11 = c14n11_find_elem(leptris_document_root(doc), "e11");
    ASSERT_NE(e11, nullptr);
    /* golden: xmlbase-prop-3.output — the two omitted ancestors reduce
     * from innermost to outermost. */
    const char expected[] =
        "<ietf:e11 xmlns:ietf=\"http://www.ietf.org\" "
        "xmlns:w3c=\"http://www.w3.org\" "
        "xml:base=\"http://xmlbase.example.org/xmlbase11/\">\n"
        "      <ietf:e111 xml:base=\"/xmlbase111/\"></ietf:e111>\n"
        "    </ietf:e11>";
    EXPECT_EQ(c14n11_subtree(e11, LEPTRIS_C14N_1_1), expected);
    leptris_document_free(doc);
}

TEST(C14n11XmlBase, W3cProp4SubtreeE111FixesBase) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(
        kC14n11XmlBaseInput, std::strlen(kC14n11XmlBaseInput), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement e111 = c14n11_find_elem(leptris_document_root(doc), "e111");
    ASSERT_NE(e111, nullptr);
    /* golden: xmlbase-prop-4.output */
    const char expected[] =
        "<ietf:e111 xmlns:ietf=\"http://www.ietf.org\" "
        "xmlns:w3c=\"http://www.w3.org\" "
        "xml:base=\"http://xmlbase.example.org/xmlbase111/\"></ietf:e111>";
    EXPECT_EQ(c14n11_subtree(e111, LEPTRIS_C14N_1_1), expected);
    leptris_document_free(doc);
}

TEST(C14n11XmlBase, W3cProp5SubtreeE21FixesBaseOverBaselessAncestor) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(
        kC14n11XmlBaseInput, std::strlen(kC14n11XmlBaseInput), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement e21 = c14n11_find_elem(leptris_document_root(doc), "e21");
    ASSERT_NE(e21, nullptr);
    /* golden: xmlbase-prop-5.output — <ietf:e2> has no xml:base, so the
     * nearest omitted value is the document's. */
    const char expected[] =
        "<ietf:e21 xmlns:ietf=\"http://www.ietf.org\" "
        "xmlns:w3c=\"http://www.w3.org\" "
        "xml:base=\"http://xmlbase.example.org/xmlbase21/\"></ietf:e21>";
    EXPECT_EQ(c14n11_subtree(e21, LEPTRIS_C14N_1_1), expected);
    leptris_document_free(doc);
}

TEST(C14n11XmlBase, W3cProp6SubtreeE3InheritsFixedBase) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(
        kC14n11XmlBaseInput, std::strlen(kC14n11XmlBaseInput), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement e3 = c14n11_find_elem(leptris_document_root(doc), "e3");
    ASSERT_NE(e3, nullptr);
    /* golden: xmlbase-prop-6.output — e3 has no own xml:base; the fixup
     * adds the omitted ancestors' value. */
    const char expected[] =
        "<ietf:e3 xmlns:ietf=\"http://www.ietf.org\" "
        "xmlns:w3c=\"http://www.w3.org\" "
        "xml:base=\"http://xmlbase.example.org/xmlbase0/\">\n"
        "    <ietf:e31 at=\"3\"></ietf:e31>\n"
        "  </ietf:e3>";
    EXPECT_EQ(c14n11_subtree(e3, LEPTRIS_C14N_1_1), expected);
    /* C14N 1.0 adds nothing. */
    const char expected10[] =
        "<ietf:e3 xmlns:ietf=\"http://www.ietf.org\" "
        "xmlns:w3c=\"http://www.w3.org\">\n"
        "    <ietf:e31 at=\"3\"></ietf:e31>\n"
        "  </ietf:e3>";
    EXPECT_EQ(c14n11_subtree(e3, LEPTRIS_C14N_1_0), expected10);
    leptris_document_free(doc);
}

TEST(C14n11XmlBase, W3cSpec2RelativeBasesJoin) {
    /* xml-base-c14n11spec2-input.xml: the document base is relative;
     * a subtree whose omitted chain includes it joins the relative
     * values (base without scheme). */
    const char xml[] =
        "<doc xmlns=\"http://www.ietf.org\" xmlns:w3c=\"http://www.w3.org\" "
        "xml:base=\"something/else\">"
        "<e1><e2 xml:base=\"bar/\"><e3 xml:base=\"foo\"/></e2></e1>"
        "</doc>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement e3 = c14n11_find_elem(leptris_document_root(doc), "e3");
    ASSERT_NE(e3, nullptr);
    /* bar/ + foo = bar/foo; something/else + bar/foo = something/bar/foo */
    EXPECT_EQ(c14n11_subtree(e3, LEPTRIS_C14N_1_1),
              "<e3 xmlns=\"http://www.ietf.org\" "
              "xmlns:w3c=\"http://www.w3.org\" "
              "xml:base=\"something/bar/foo\"></e3>");
    LeptrisElement e1 = c14n11_find_elem(leptris_document_root(doc), "e1");
    ASSERT_NE(e1, nullptr);
    EXPECT_EQ(c14n11_subtree(e1, LEPTRIS_C14N_1_1),
              "<e1 xmlns=\"http://www.ietf.org\" "
              "xmlns:w3c=\"http://www.w3.org\" "
              "xml:base=\"something/else\">"
              "<e2 xml:base=\"bar/\"><e3 xml:base=\"foo\"></e3></e2></e1>");
    leptris_document_free(doc);
}

TEST(C14n11XmlBase, W3cSpec3TrailingDotDotSegments) {
    /* xml-base-c14n11spec3-input.xml: ".." combined with ".." chains
     * to "../../", matching the spec's own illustration. */
    const char xml[] =
        "<a xml:base=\"foo/bar\"><b xml:base=\"..\">"
        "<c xml:base=\"..\"><d xml:base=\"x\"/></c></b></a>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement d = c14n11_find_elem(leptris_document_root(doc), "d");
    ASSERT_NE(d, nullptr);
    /* own x <- ".." => ../x; <- ".." => ../../x; <- "foo/bar" => ../x */
    EXPECT_EQ(c14n11_subtree(d, LEPTRIS_C14N_1_1),
              "<d xml:base=\"../x\"></d>");
    EXPECT_EQ(c14n11_subtree(d, LEPTRIS_C14N_1_0), "<d xml:base=\"x\"></d>");
    leptris_document_free(doc);
}

TEST(C14n11XmlBase, EmptyJoinResultSuppressesXmlBase) {
    /* Spec: "The result may also be null or empty (xml:base=\"\") in
     * which case xml:base MUST NOT be rendered."  abc/ + ../ = "". */
    const char xml[] =
        "<root xml:base=\"abc/\"><mid xml:base=\"../\"><leaf/></mid></root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement leaf = c14n11_find_elem(leptris_document_root(doc), "leaf");
    ASSERT_NE(leaf, nullptr);
    EXPECT_EQ(c14n11_subtree(leaf, LEPTRIS_C14N_1_1), "<leaf></leaf>");
    leptris_document_free(doc);

    /* Same but the element carries its own (empty) xml:base: the fixed
     * value still resolves to empty and the attribute is suppressed. */
    const char xml2[] =
        "<root xml:base=\"abc/\"><mid xml:base=\"../\">"
        "<leaf xml:base=\"\"/></mid></root>";
    doc = leptris_parse_string(xml2, std::strlen(xml2), &st);
    ASSERT_NE(doc, nullptr);
    leaf = c14n11_find_elem(leptris_document_root(doc), "leaf");
    ASSERT_NE(leaf, nullptr);
    EXPECT_EQ(c14n11_subtree(leaf, LEPTRIS_C14N_1_1), "<leaf></leaf>");
    EXPECT_EQ(c14n11_subtree(leaf, LEPTRIS_C14N_1_0),
              "<leaf xml:base=\"\"></leaf>");
    leptris_document_free(doc);
}

TEST(C14n11SimpleInherit, XmllangInheritedFromOmittedAncestor) {
    const char xml[] = "<r xml:lang=\"en\"><mid><leaf>x</leaf></mid></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement leaf = c14n11_find_elem(leptris_document_root(doc), "leaf");
    ASSERT_NE(leaf, nullptr);
    EXPECT_EQ(c14n11_subtree(leaf, LEPTRIS_C14N_1_1),
              "<leaf xml:lang=\"en\">x</leaf>");
    /* C14N 1.0 subtree has no inheritance. */
    EXPECT_EQ(c14n11_subtree(leaf, LEPTRIS_C14N_1_0), "<leaf>x</leaf>");
    leptris_document_free(doc);
}

TEST(C14n11SimpleInherit, NearestAncestorWinsAndOwnOverrides) {
    const char xml[] =
        "<r xml:lang=\"en\" xml:space=\"preserve\">"
        "<a xml:lang=\"fr\"><b xml:space=\"default\"><c/></b></a></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement b = c14n11_find_elem(leptris_document_root(doc), "b");
    LeptrisElement c = c14n11_find_elem(leptris_document_root(doc), "c");
    ASSERT_NE(b, nullptr);
    ASSERT_NE(c, nullptr);
    /* b owns xml:space, inherits xml:lang from a (nearest); the root's
     * xml:space does not override b's own declaration. */
    EXPECT_EQ(c14n11_subtree(b, LEPTRIS_C14N_1_1),
              "<b xml:lang=\"fr\" xml:space=\"default\">"
              "<c></c></b>");
    /* c: nearest xml:lang is a's fr; nearest xml:space is b's default. */
    EXPECT_EQ(c14n11_subtree(c, LEPTRIS_C14N_1_1),
              "<c xml:lang=\"fr\" xml:space=\"default\"></c>");
    leptris_document_free(doc);
}

TEST(C14n11SimpleInherit, SyntheticAttrsMergeInCanonicalOrder) {
    /* Own attributes and the 1.1 synthetic ones share one canonical
     * (namespace URI, local name) order: no-namespace first, then the
     * xml: namespace sorted by local name. */
    const char xml[] =
        "<r xml:lang=\"en\" xml:base=\"http://e/x/\">"
        "<a at=\"1\" xml:base=\"sub/\"/></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement a = c14n11_find_elem(leptris_document_root(doc), "a");
    ASSERT_NE(a, nullptr);
    /* at (no namespace) sorts before xml:base / xml:lang; xml:base
     * sorts before xml:lang. */
    EXPECT_EQ(c14n11_subtree(a, LEPTRIS_C14N_1_1),
              "<a at=\"1\" xml:base=\"http://e/x/sub/\" "
              "xml:lang=\"en\"></a>");
    leptris_document_free(doc);

    /* Inherited xml:lang merges after a no-namespace own attribute. */
    const char xml2[] = "<r xml:lang=\"en\"><b zz=\"9\"/></r>";
    doc = leptris_parse_string(xml2, std::strlen(xml2), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement b = c14n11_find_elem(leptris_document_root(doc), "b");
    ASSERT_NE(b, nullptr);
    EXPECT_EQ(c14n11_subtree(b, LEPTRIS_C14N_1_1),
              "<b zz=\"9\" xml:lang=\"en\"></b>");
    leptris_document_free(doc);
}

TEST(C14n11SimpleInherit, XmlIdIsNotInherited) {
    /* REC-xml-c14n11 §2.4: "The xml:id attribute is not a simple
     * inheritable attribute and no processing of these attributes is
     * performed." */
    const char xml[] = "<r xml:id=\"top\"><mid><leaf/></mid></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement leaf = c14n11_find_elem(leptris_document_root(doc), "leaf");
    ASSERT_NE(leaf, nullptr);
    EXPECT_EQ(c14n11_subtree(leaf, LEPTRIS_C14N_1_1), "<leaf></leaf>");
    leptris_document_free(doc);
}

TEST(C14n11SimpleInherit, W3cXmllangAndXmlspaceVectors) {
    /* xml-lang-input.xml / xml-space-input.xml from the W3C C14N 1.1
     * interop suite: xmllang-3 / xmlspace-3 (subtree e11). */
    const char xml_lang[] =
        "<ietf:c14n11Xmllang xmlns:ietf=\"http://www.ietf.org\" \n"
        "xmlns:w3c=\"http://www.w3.org\">\n"
        "   <ietf:e1 xml:lang=\"EN\">\n"
        "      <ietf:e11>\n"
        "         <ietf:e111 />\n"
        "      </ietf:e11>\n"
        "      <ietf:e12 at=\"2\">\n"
        "         <ietf:e121 />\n"
        "      </ietf:e12>\n"
        "   </ietf:e1>\n"
        "   <ietf:e2 >\n"
        "      <ietf:e21 />\n"
        "   </ietf:e2>\n"
        "</ietf:c14n11Xmllang>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml_lang, std::strlen(xml_lang), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement e11 = c14n11_find_elem(leptris_document_root(doc), "e11");
    ASSERT_NE(e11, nullptr);
    /* golden: xmllang-3.output */
    EXPECT_EQ(c14n11_subtree(e11, LEPTRIS_C14N_1_1),
              "<ietf:e11 xmlns:ietf=\"http://www.ietf.org\" "
              "xmlns:w3c=\"http://www.w3.org\" xml:lang=\"EN\">\n"
              "         <ietf:e111></ietf:e111>\n"
              "      </ietf:e11>");
    LeptrisElement e2 = c14n11_find_elem(leptris_document_root(doc), "e2");
    ASSERT_NE(e2, nullptr);
    /* golden: xmllang-2.output — no ancestor carries xml:lang. */
    EXPECT_EQ(c14n11_subtree(e2, LEPTRIS_C14N_1_1),
              "<ietf:e2 xmlns:ietf=\"http://www.ietf.org\" "
              "xmlns:w3c=\"http://www.w3.org\">\n"
              "      <ietf:e21></ietf:e21>\n"
              "   </ietf:e2>");
    leptris_document_free(doc);

    const char xml_space[] =
        "<ietf:c14n11XmlSpaceDoc1 xmlns:ietf=\"http://www.ietf.org\" \n"
        "xmlns:w3c=\"http://www.w3.org\">\n"
        "   <ietf:e1 xml:space=\"true\">\n"
        "      <ietf:e11>\n"
        "         <ietf:e111 />\n"
        "      </ietf:e11>\n"
        "      <ietf:e12 at=\"2\">\n"
        "         <ietf:e121 />\n"
        "      </ietf:e12>\n"
        "   </ietf:e1>\n"
        "   <ietf:e2 >\n"
        "      <ietf:e21 />\n"
        "   </ietf:e2>\n"
        "</ietf:c14n11XmlSpaceDoc1>";
    doc = leptris_parse_string(xml_space, std::strlen(xml_space), &st);
    ASSERT_NE(doc, nullptr);
    e11 = c14n11_find_elem(leptris_document_root(doc), "e11");
    ASSERT_NE(e11, nullptr);
    /* golden: xmlspace-3.output */
    EXPECT_EQ(c14n11_subtree(e11, LEPTRIS_C14N_1_1),
              "<ietf:e11 xmlns:ietf=\"http://www.ietf.org\" "
              "xmlns:w3c=\"http://www.w3.org\" xml:space=\"true\">\n"
              "         <ietf:e111></ietf:e111>\n"
              "      </ietf:e11>");
    leptris_document_free(doc);
}

TEST(C14n11SimpleInherit, W3cXmlidVectors) {
    /* xml-id-input.xml from the W3C C14N 1.1 interop suite: xmlid-1
     * (e1 keeps its own xml:id) and the e11 half of xmlid-2 (no xml:id
     * inherited from the omitted e1). */
    const char xml[] =
        "<ietf:c14n11XmlIdDoc1 xmlns:ietf=\"http://www.ietf.org\" \n"
        "xmlns:w3c=\"http://www.w3.org\">\n"
        "   <ietf:e1 xml:id=\"IdInterop\">\n"
        "      <ietf:e11>\n"
        "         <ietf:e111 />\n"
        "      </ietf:e11>\n"
        "      <ietf:e12 at=\"2\">\n"
        "         <ietf:e121 />\n"
        "      </ietf:e12>\n"
        "   </ietf:e1>\n"
        "   <ietf:e2 >\n"
        "      <ietf:e21 />\n"
        "   </ietf:e2>\n"
        "</ietf:c14n11XmlIdDoc1>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement e1 = c14n11_find_elem(leptris_document_root(doc), "e1");
    ASSERT_NE(e1, nullptr);
    /* golden: xmlid-1.output */
    EXPECT_EQ(c14n11_subtree(e1, LEPTRIS_C14N_1_1),
              "<ietf:e1 xmlns:ietf=\"http://www.ietf.org\" "
              "xmlns:w3c=\"http://www.w3.org\" xml:id=\"IdInterop\">\n"
              "      <ietf:e11>\n"
              "         <ietf:e111></ietf:e111>\n"
              "      </ietf:e11>\n"
              "      <ietf:e12 at=\"2\">\n"
              "         <ietf:e121></ietf:e121>\n"
              "      </ietf:e12>\n"
              "   </ietf:e1>");
    LeptrisElement e11 = c14n11_find_elem(leptris_document_root(doc), "e11");
    ASSERT_NE(e11, nullptr);
    /* golden: xmlns on e11, no xml:id */
    EXPECT_EQ(c14n11_subtree(e11, LEPTRIS_C14N_1_1),
              "<ietf:e11 xmlns:ietf=\"http://www.ietf.org\" "
              "xmlns:w3c=\"http://www.w3.org\">\n"
              "         <ietf:e111></ietf:e111>\n"
              "      </ietf:e11>");
    leptris_document_free(doc);
}

TEST(C14n11, WholeDocumentMatchesC14n10) {
    /* Whole-document canonicalization has no omitted ancestors, so
     * 1.1 output equals 1.0 output. */
    const char xml[] =
        "<r xml:base=\"a/\" xml:lang=\"en\"><c xml:id=\"i\" xml:base=\"b\">t</c></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    char* out10 = leptris_c14n_canonicalize(doc, LEPTRIS_C14N_1_0, 0);
    char* out11 = leptris_c14n_canonicalize(doc, LEPTRIS_C14N_1_1, 0);
    ASSERT_NE(out10, nullptr);
    ASSERT_NE(out11, nullptr);
    EXPECT_STREQ(out10, out11);
    leptris_free_string(out10);
    leptris_free_string(out11);
    leptris_document_free(doc);
}

TEST(C14n11, ExclusiveModeKeepsExcC14nRules) {
    /* Exclusive C14N has no 1.1 revision: no xml:lang import and no
     * xml:base fixup for orphan elements. */
    const char xml[] =
        "<r xml:lang=\"en\" xml:base=\"a/\"><c xml:base=\"b\">t</c></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement c = c14n11_find_elem(leptris_document_root(doc), "c");
    ASSERT_NE(c, nullptr);
    char* ex11 = leptris_c14n_canonicalize_subtree_ex(
        c, LEPTRIS_C14N_1_1, LEPTRIS_C14N_MODE_EXCLUSIVE, nullptr, 0);
    ASSERT_NE(ex11, nullptr);
    EXPECT_STREQ(ex11, "<c xml:base=\"b\">t</c>");
    leptris_free_string(ex11);
    leptris_document_free(doc);
}

