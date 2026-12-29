// Entity decode: unknown named entities preserved byte-exact in
// lenient mode (libxml2/pugixml semantics). The decode_entity core
// consumed the terminating ';' without emitting it — unknown refs
// came back one character short (&copy 2026). Found via the
// lutaml/moxml#540 investigation (the binding faces route unknown
// entities through this same core).
#include <leptris.h>
#include <leptris/dom/document.h>
#include <gtest/gtest.h>
#include <cstring>

TEST(EntityDecode, UnknownNamedEntityPreservesSemicolon) {
    const char* xml = "<r a=\"&copy; 2026\">x &copy; y</r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc =
        leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    EXPECT_STREQ(leptris_element_attribute(root, "a"), "&copy; 2026");
    LeptrisNodeRef t =
        leptris_node_first_child(leptris_element_as_node(root));
    ASSERT_NE(t, nullptr);
    EXPECT_STREQ(leptris_text_node_get_content(t), "x &copy; y");
    leptris_document_free(doc);
}

TEST(EntityDecode, UnknownEntityMixedWithKnownDecodesBoth) {
    /* &copy; and &nbsp; are HTML-only — in XML they are unknown
     * entities and stay literal (byte-exact, semicolons included);
     * only the five predefined entities decode. */
    const char* xml =
        "<r v=\"&amp; &copy; &nbsp; &lt;\">&amp;&lt;</r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc =
        leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    EXPECT_STREQ(leptris_element_attribute(root, "v"),
                 "& &copy; &nbsp; <");
    EXPECT_STREQ(
        leptris_text_node_get_content(
            leptris_node_first_child(leptris_element_as_node(root))),
        "&<");

    /* The bulk pairs export serves the decoded values column too —
     * the binding's listing faces route through it (moxml#540). */
    const char* names[4];
    const char* values[4];
    size_t n = leptris_element_attribute_pairs(
        root, names, values, NULL, 4);
    ASSERT_EQ(n, 1u);
    EXPECT_STREQ(values[0], "& &copy; &nbsp; <");
    leptris_document_free(doc);
}

/* #2514: a document with a DOCTYPE routes text, attribute values and
 * namespace URIs through the DTD-aware entity expansion, which left
 * numeric character references byte-exact ("&#38;" literal) — no
 * downstream decoder ever ran. A DTD-less document decoded them. */
TEST(EntityDecode, DtdDocumentDecodesNumericCharRefs) {
    const char* xml =
        "<!DOCTYPE e [ ]>"
        "<e xmlns=\"a&#38;b\" v=\"p&#38;q\">t&#38;u&#x32;</e>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc =
        leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    EXPECT_STREQ(leptris_element_attribute(root, "v"), "p&q");
    EXPECT_STREQ(
        leptris_text_node_get_content(
            leptris_node_first_child(leptris_element_as_node(root))),
        "t&u2");
    EXPECT_STREQ(leptris_element_namespace_decl_uri(root, 0), "a&b");
    EXPECT_STREQ(leptris_element_namespace_for_prefix(root, NULL), "a&b");
    leptris_document_free(doc);
}

TEST(EntityDecode, DtdEntityAndNumericCharRefInOneValue) {
    const char* xml =
        "<!DOCTYPE e [ <!ENTITY ent \"X\"> ]>"
        "<e xmlns=\"urn:a&#38;b\" v=\"a&#38;b&amp;c&ent;d\">"
        "t&#x0d;&#38;u&ent;</e>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc =
        leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    EXPECT_STREQ(leptris_element_attribute(root, "v"), "a&b&cXd");
    EXPECT_STREQ(leptris_element_namespace_decl_uri(root, 0),
                 "urn:a&b");
    EXPECT_STREQ(
        leptris_text_node_get_content(
            leptris_node_first_child(leptris_element_as_node(root))),
        "t\r&uX");
    leptris_document_free(doc);
}
