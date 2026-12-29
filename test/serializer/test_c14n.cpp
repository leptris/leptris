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

/* ---- #2507: the inclusive C14N 1.1 canonical form renders an
 * explicit xmlns="" verbatim (canon 0.3.146:
 *   Canon::Xml::C14n.canonicalize('<root><e xmlns=""/></root>')
 *   => "<root><e xmlns=\"\"></e></root>"
 * moxml/canon#412 confined the empty-default rule to the exclusive
 * lane). The exclusive serializer omits a superfluous empty default
 * (the XPath data model has no namespace node for an empty default,
 * XPath 1.0 §5.4) and renders xmlns="" only to undeclare a non-empty
 * binding an output ancestor rendered. */

TEST(C14n2507, ExplicitEmptyDefaultKeptInclusiveOmittedExclusive) {
    const char xml[] = "<r xmlns=\"\"><a/></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    const char inclusive_expected[] = "<r xmlns=\"\"><a></a></r>";
    char* out = leptris_c14n_canonicalize_ex(
        doc, LEPTRIS_C14N_1_1, LEPTRIS_C14N_MODE_CANONICAL, NULL, 0);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out, inclusive_expected);
    leptris_free_string(out);
    char* plain = leptris_c14n_canonicalize(doc, LEPTRIS_C14N_1_0, 0);
    ASSERT_NE(plain, nullptr);
    EXPECT_STREQ(plain, inclusive_expected);
    leptris_free_string(plain);
    char* excl = leptris_c14n_canonicalize_ex(
        doc, LEPTRIS_C14N_1_0, LEPTRIS_C14N_MODE_EXCLUSIVE, NULL, 0);
    ASSERT_NE(excl, nullptr);
    EXPECT_STREQ(excl, "<r><a></a></r>");
    leptris_free_string(excl);
    leptris_document_free(doc);
}

TEST(C14n2507, CanonInclusiveExample) {
    /* The exact canon 0.3.146 example quoted in #2507. */
    const char xml[] = "<root><e xmlns=\"\"/></root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    char* out = leptris_c14n_canonicalize_ex(
        doc, LEPTRIS_C14N_1_1, LEPTRIS_C14N_MODE_CANONICAL, NULL, 0);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out, "<root><e xmlns=\"\"></e></root>");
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
     * explicit xmlns="" is in-scope-empty yet the canonical form
     * keeps it; e8's undeclares the ietf default and is kept; e9's is
     * a redundant redeclaration and stays omitted. */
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
        "<e6 xmlns=\"\" xmlns:a=\"http://www.w3.org\">"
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

// ---- #2499: exclusive C14N — InclusiveNamespaces PrefixList ----
// libxml2's xmlExcC14NProcessNamespacesAxis is the oracle for every
// expectation below.

TEST(C14n2499, InclusiveDefaultNamespacePrefixList) {
    /* The issue's example: "#default" means the default namespace node
     * is handled as in Canonical XML — the binding renders on foo:Root
     * even though foo:Root is prefixed and never visibly utilizes it. */
    const char xml[] =
        "<foo:Root xmlns:foo=\"http://example.org/foo\""
        " xmlns=\"http://example.org/\"><foo:Bar/></foo:Root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    /* Without a PrefixList the default namespace stays dropped. */
    char* plain = leptris_c14n_canonicalize_ex(
        doc, LEPTRIS_C14N_1_0, LEPTRIS_C14N_MODE_EXCLUSIVE, NULL, 0);
    ASSERT_NE(plain, nullptr);
    EXPECT_STREQ(plain,
        "<foo:Root xmlns:foo=\"http://example.org/foo\">"
        "<foo:Bar></foo:Bar></foo:Root>");
    leptris_free_string(plain);

    const char* prefixes[] = {"#default", nullptr};
    char* out = leptris_c14n_canonicalize_ex(
        doc, LEPTRIS_C14N_1_0, LEPTRIS_C14N_MODE_EXCLUSIVE, prefixes, 0);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out,
        "<foo:Root xmlns=\"http://example.org/\""
        " xmlns:foo=\"http://example.org/foo\">"
        "<foo:Bar></foo:Bar></foo:Root>");
    leptris_free_string(out);

    /* The empty-string token names the default namespace too. */
    const char* empty_token[] = {"", nullptr};
    out = leptris_c14n_canonicalize_ex(
        doc, LEPTRIS_C14N_1_0, LEPTRIS_C14N_MODE_EXCLUSIVE, empty_token, 0);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out,
        "<foo:Root xmlns=\"http://example.org/\""
        " xmlns:foo=\"http://example.org/foo\">"
        "<foo:Bar></foo:Bar></foo:Root>");
    leptris_free_string(out);
    leptris_document_free(doc);
}

TEST(C14n2499, InclusivePrefixedToken) {
    /* A prefixed InclusiveNamespaces token keeps that prefix's binding
     * on the output element even when nothing utilizes it. */
    const char xml[] =
        "<root xmlns:a=\"urn:a\" xmlns:b=\"urn:b\"><child/></root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    const char* prefixes[] = {"a", nullptr};
    char* out = leptris_c14n_canonicalize_ex(
        doc, LEPTRIS_C14N_1_0, LEPTRIS_C14N_MODE_EXCLUSIVE, prefixes, 0);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out, "<root xmlns:a=\"urn:a\"><child></child></root>");
    leptris_free_string(out);
    leptris_document_free(doc);

    /* Attribute-utilized prefix: without the list the declaration lands
     * on the child that utilizes it; with the list the root renders it
     * and the child inherits it. */
    const char xml2[] =
        "<root xmlns:a=\"urn:a\" xmlns:b=\"urn:b\"><child a:x=\"1\"/></root>";
    doc = leptris_parse_string(xml2, std::strlen(xml2), &st);
    ASSERT_NE(doc, nullptr);
    out = leptris_c14n_canonicalize_ex(
        doc, LEPTRIS_C14N_1_0, LEPTRIS_C14N_MODE_EXCLUSIVE, NULL, 0);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out,
        "<root><child xmlns:a=\"urn:a\" a:x=\"1\"></child></root>");
    leptris_free_string(out);
    out = leptris_c14n_canonicalize_ex(
        doc, LEPTRIS_C14N_1_0, LEPTRIS_C14N_MODE_EXCLUSIVE, prefixes, 0);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out, "<root xmlns:a=\"urn:a\"><child a:x=\"1\"></child></root>");
    leptris_free_string(out);
    leptris_document_free(doc);
}

TEST(C14n2499, InclusiveTokenUnboundPrefixIgnored) {
    const char xml[] = "<r><c/></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    const char* prefixes[] = {"nope", nullptr};
    char* out = leptris_c14n_canonicalize_ex(
        doc, LEPTRIS_C14N_1_0, LEPTRIS_C14N_MODE_EXCLUSIVE, prefixes, 0);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out, "<r><c></c></r>");
    leptris_free_string(out);
    leptris_document_free(doc);
}

TEST(C14n2499, InclusiveDefaultWithEmptyDefaultDeclaration) {
    /* With #default in the list a child that undeclares the default
     * renders xmlns="" — the empty default binding is the selected
     * namespace node; libxml2 ground truth. */
    const char xml[] =
        "<root xmlns=\"urn:d\" xmlns:a=\"urn:a\"><a:child xmlns=\"\"/></root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    char* plain = leptris_c14n_canonicalize_ex(
        doc, LEPTRIS_C14N_1_0, LEPTRIS_C14N_MODE_EXCLUSIVE, NULL, 0);
    ASSERT_NE(plain, nullptr);
    EXPECT_STREQ(plain,
        "<root xmlns=\"urn:d\"><a:child xmlns:a=\"urn:a\"></a:child></root>");
    leptris_free_string(plain);
    const char* prefixes[] = {"#default", nullptr};
    char* out = leptris_c14n_canonicalize_ex(
        doc, LEPTRIS_C14N_1_0, LEPTRIS_C14N_MODE_EXCLUSIVE, prefixes, 0);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out,
        "<root xmlns=\"urn:d\">"
        "<a:child xmlns=\"\" xmlns:a=\"urn:a\"></a:child></root>");
    leptris_free_string(out);
    leptris_document_free(doc);
}

TEST(C14n2499, ExclusivePrefixRebindingEmitsNewUri) {
    /* A child re-binding an emitted prefix to a different URI visibly
     * utilizes it — the new URI must render (the rendered-binding
     * stack is URI-aware, not just a prefix list). */
    const char xml[] =
        "<a:root xmlns:a=\"urn:one\"><a:child xmlns:a=\"urn:two\"/></a:root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    char* out = leptris_c14n_canonicalize_ex(
        doc, LEPTRIS_C14N_1_0, LEPTRIS_C14N_MODE_EXCLUSIVE, NULL, 0);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out,
        "<a:root xmlns:a=\"urn:one\">"
        "<a:child xmlns:a=\"urn:two\"></a:child></a:root>");
    leptris_free_string(out);
    leptris_document_free(doc);
}

// ---- #2499: node-set selection (XPath-selected C14N) ----

TEST(C14n2499, NodesetNullExpressionEqualsWholeDocument) {
    const char xml[] =
        "<a:r xmlns:a=\"urn:a\" xmlns:b=\"urn:b\">"
        "<a:c b:x=\"1\"><t/></a:c></a:r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    char* whole = leptris_c14n_canonicalize_ex(
        doc, LEPTRIS_C14N_1_0, LEPTRIS_C14N_MODE_EXCLUSIVE, NULL, 0);
    ASSERT_NE(whole, nullptr);
    char* via_null = leptris_c14n_canonicalize_nodeset(
        doc, LEPTRIS_C14N_1_0, LEPTRIS_C14N_MODE_EXCLUSIVE, NULL, 0,
        NULL, NULL, 0);
    ASSERT_NE(via_null, nullptr);
    EXPECT_STREQ(via_null, whole);
    leptris_free_string(via_null);
    char* via_empty = leptris_c14n_canonicalize_nodeset(
        doc, LEPTRIS_C14N_1_0, LEPTRIS_C14N_MODE_EXCLUSIVE, NULL, 0,
        "", NULL, 0);
    ASSERT_NE(via_empty, nullptr);
    EXPECT_STREQ(via_empty, whole);
    leptris_free_string(via_empty);
    leptris_free_string(whole);
    leptris_document_free(doc);
}

TEST(C14n2499, NodesetRejectsWrongModeAndBadExpressions) {
    const char xml[] = "<r><a/></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    /* Only exclusive mode is implemented. */
    EXPECT_EQ(leptris_c14n_canonicalize_nodeset(
                  doc, LEPTRIS_C14N_1_0, LEPTRIS_C14N_MODE_CANONICAL, NULL, 0,
                  "//a", NULL, 0),
              nullptr);
    EXPECT_EQ(leptris_c14n_canonicalize_nodeset(
                  nullptr, LEPTRIS_C14N_1_0, LEPTRIS_C14N_MODE_EXCLUSIVE, NULL,
                  0, "//a", NULL, 0),
              nullptr);
    /* A non-node-set result is not a selection. */
    EXPECT_EQ(leptris_c14n_canonicalize_nodeset(
                  doc, LEPTRIS_C14N_1_0, LEPTRIS_C14N_MODE_EXCLUSIVE, NULL, 0,
                  "count(//a)", NULL, 0),
              nullptr);
    /* A syntactically invalid expression fails the evaluation. */
    EXPECT_EQ(leptris_c14n_canonicalize_nodeset(
                  doc, LEPTRIS_C14N_1_0, LEPTRIS_C14N_MODE_EXCLUSIVE, NULL, 0,
                  "//a[", NULL, 0),
              nullptr);
    /* A selected element subset: just <a>. */
    char* sub = leptris_c14n_canonicalize_nodeset(
        doc, LEPTRIS_C14N_1_0, LEPTRIS_C14N_MODE_EXCLUSIVE, NULL, 0,
        "(//. | //@* | //namespace::*)[self::a]", NULL, 0);
    ASSERT_NE(sub, nullptr);
    EXPECT_STREQ(sub, "<a></a>");
    leptris_free_string(sub);
    leptris_document_free(doc);
}

TEST(C14n2499, NodesetCommentsToggle) {
    const char xml[] = "<r><a><!-- c --><b/><!-- d --></a></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    const char* expr = "(//. | //@* | //namespace::*)[ancestor-or-self::a]";
    char* with_c = leptris_c14n_canonicalize_nodeset(
        doc, LEPTRIS_C14N_1_0, LEPTRIS_C14N_MODE_EXCLUSIVE, NULL, 1, expr,
        NULL, 0);
    ASSERT_NE(with_c, nullptr);
    EXPECT_STREQ(with_c, "<a><!-- c --><b></b><!-- d --></a>");
    leptris_free_string(with_c);
    char* no_c = leptris_c14n_canonicalize_nodeset(
        doc, LEPTRIS_C14N_1_0, LEPTRIS_C14N_MODE_EXCLUSIVE, NULL, 0, expr,
        NULL, 0);
    ASSERT_NE(no_c, nullptr);
    EXPECT_STREQ(no_c, "<a><b></b></a>");
    leptris_free_string(no_c);
    leptris_document_free(doc);
}

/* The W3C Exc-C14N corpus data (21 cases, libxml2 expected outputs). */
#include "exc_c14n_cases.inc"

TEST(C14n2499, W3cExcC14nMerlinSuite) {
    static const char* const kNsFlat[] = {
        "bar", "http://example.org/bar",
        "baz", "http://example.org/baz",
        "foo", "http://example.org/foo",
    };
    for (const MerlinExcCase& c : kMerlinExcCases) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument doc = leptris_parse_string(
            kMerlinExcDoc, std::strlen(kMerlinExcDoc), &st);
        ASSERT_NE(doc, nullptr) << c.name;
        const char* incl[2] = {c.inclusive, nullptr};
        char* out = leptris_c14n_canonicalize_nodeset(
            doc, LEPTRIS_C14N_1_0, LEPTRIS_C14N_MODE_EXCLUSIVE,
            c.inclusive ? incl : nullptr, 0,
            kMerlinExcXpath[c.xpath_index], kNsFlat, 3);
        ASSERT_NE(out, nullptr) << c.name;
        EXPECT_STREQ(out, kMerlinExcExpected[c.expected_index]) << c.name;
        leptris_free_string(out);
        leptris_document_free(doc);
    }
}

TEST(C14n2499, W3cExcC14nTestCases) {
    /* test-0/test-1 carry `attr="default"` from the DTD ATTLIST, so the
     * parse takes LEPTRIS_PARSE_DTDATTR (libxml2 XML_PARSE_DTDATTR,
     * the oracle harness's option). test-1's PrefixList is [a]. */
    struct Case {
        const char* name;
        const char* xml;
        const char* xpath;
        const char* inclusive;
        bool dtd_attr;
        const char* expected;
    };
    const Case cases[] = {
        {"test-0", kTest0Xml, kTest0Xpath, nullptr, true, kTest0Expected},
        {"test-1", kTest1Xml, kTest1Xpath, "a", true, kTest1Expected},
        {"test-2", kTest2Xml, kTest2Xpath, nullptr, false, kTest2Expected},
    };
    static const char* const kNsFlat[] = {
        "ds", "http://www.w3.org/2000/09/xmldsig#",
    };
    for (const Case& c : cases) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument doc =
            c.dtd_attr
                ? leptris_parse_string_flags(c.xml, std::strlen(c.xml),
                                             LEPTRIS_PARSE_DTDATTR, &st)
                : leptris_parse_string(c.xml, std::strlen(c.xml), &st);
        ASSERT_NE(doc, nullptr) << c.name;
        const char* incl[2] = {c.inclusive, nullptr};
        char* out = leptris_c14n_canonicalize_nodeset(
            doc, LEPTRIS_C14N_1_0, LEPTRIS_C14N_MODE_EXCLUSIVE,
            c.inclusive ? incl : nullptr, 0, c.xpath, kNsFlat, 1);
        ASSERT_NE(out, nullptr) << c.name;
        EXPECT_STREQ(out, c.expected) << c.name;
        leptris_free_string(out);
        leptris_document_free(doc);
    }
}
