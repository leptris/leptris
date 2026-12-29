// Entity decode: unknown named entities preserved byte-exact in
// lenient mode (libxml2/pugixml semantics). The decode_entity core
// consumed the terminating ';' without emitting it — unknown refs
// came back one character short (&copy 2026). Found via the
// lutaml/moxml#540 investigation (the binding faces route unknown
// entities through this same core).
#include <leptris.h>
#include <leptris/dom/document.h>
#include <leptris/error.h>
#include <gtest/gtest.h>
#include <cstring>
#include <string>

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

/* ---- #2544: internal entity replacement text is parsed as content ----
 * XML 1.0 §4.4.2: when a parsed entity is referenced in content its
 * replacement text is processed as part of the document, so markup in
 * the replacement text produces elements (libxml2 XML_PARSE_NOENT).
 * The same divergence showed in strict mode, recover mode, XPath and
 * C14N. */

namespace {

std::string dtd_entity_xpath_string(LeptrisDocument doc, const char* expr) {
    LeptrisXPathResult r = leptris_xpath_eval(doc, nullptr, expr);
    if (!r) return "<null-result>";
    char* s = leptris_xpath_result_string(r);
    std::string out = s ? s : "<null-string>";
    if (s) leptris_free_string(s);
    leptris_xpath_result_free(r);
    return out;
}

double dtd_entity_xpath_number(LeptrisDocument doc, const char* expr) {
    LeptrisXPathResult r = leptris_xpath_eval(doc, nullptr, expr);
    if (!r) return -1.0;
    double v = leptris_xpath_result_number(r);
    leptris_xpath_result_free(r);
    return v;
}

std::string dtd_entity_c14n(LeptrisDocument doc) {
    char* out = leptris_c14n_canonicalize(doc, LEPTRIS_C14N_1_0, 0);
    if (!out) return "<null-c14n>";
    std::string s(out);
    leptris_free_string(out);
    return s;
}

std::string dtd_entity_serialize(LeptrisDocument doc) {
    char* out = leptris_document_serialize(doc, nullptr);
    if (!out) return "<null-serialize>";
    std::string s(out);
    leptris_free_string(out);
    /* The serialized document carries the DOCTYPE prolog; tests
     * compare the root-element-onward tail. The subset close runs
     * straight into the root element's '<'. */
    size_t p = s.find("]><");
    if (p != std::string::npos) s = s.substr(p + 2);
    return s;
}

}  // namespace

TEST(DtdEntityMarkup, ReproExpandsToElementsStrict) {
    const char* xml =
        "<!DOCTYPE r [<!ENTITY e '<a id=\"1\"><b>x</b></a>'>]>"
        "<r>&e;</r>";
    LeptrisStatus st = LEPTRIS_ERROR_PARSE;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr) << leptris_last_error();
    EXPECT_EQ(st, LEPTRIS_OK);
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    EXPECT_STREQ(leptris_element_name(root), "r");
    LeptrisNodeRef c = leptris_node_first_child(leptris_element_as_node(root));
    ASSERT_NE(c, nullptr);
    ASSERT_EQ(leptris_node_get_type(c), LEPTRIS_NODE_TYPE_ELEMENT);
    LeptrisElement a = (LeptrisElement)c;
    EXPECT_STREQ(leptris_element_name(a), "a");
    EXPECT_STREQ(leptris_element_attribute(a, "id"), "1");
    LeptrisNodeRef bn = leptris_node_first_child(leptris_element_as_node(a));
    ASSERT_NE(bn, nullptr);
    ASSERT_EQ(leptris_node_get_type(bn), LEPTRIS_NODE_TYPE_ELEMENT);
    LeptrisElement b = (LeptrisElement)bn;
    EXPECT_STREQ(leptris_element_name(b), "b");
    EXPECT_STREQ(leptris_element_text(b), "x");
    EXPECT_EQ(dtd_entity_xpath_number(doc, "count(//*)"), 3.0);
    EXPECT_EQ(dtd_entity_xpath_string(doc, "string(/r)"), "x");
    EXPECT_EQ(dtd_entity_c14n(doc),
              "<r><a id=\"1\"><b>x</b></a></r>");
    EXPECT_EQ(dtd_entity_serialize(doc),
              "<r><a id=\"1\"><b>x</b></a></r>");
    leptris_document_free(doc);
}

TEST(DtdEntityMarkup, ReproExpandsToElementsRecover) {
    const char* xml =
        "<!DOCTYPE r [<!ENTITY e '<a id=\"1\"><b>x</b></a>'>]>"
        "<r>&e;</r>";
    LeptrisStatus st = LEPTRIS_ERROR_PARSE;
    LeptrisDocument doc = leptris_parse_string_flags(
        xml, std::strlen(xml), LEPTRIS_PARSE_RECOVER, &st);
    ASSERT_NE(doc, nullptr) << leptris_last_error();
    EXPECT_EQ(dtd_entity_xpath_number(doc, "count(//*)"), 3.0);
    EXPECT_EQ(dtd_entity_xpath_string(doc, "string(/r)"), "x");
    EXPECT_EQ(dtd_entity_c14n(doc),
              "<r><a id=\"1\"><b>x</b></a></r>");
    leptris_document_free(doc);
}

TEST(DtdEntityMarkup, NestedEntityAndAdjacentTextMerge) {
    /* e = "pre&i;post", i = "<b>x</b>": the nested markup reference is
     * expanded as content, and libxml2 merges the adjacent character
     * data across the entity boundaries ("apre" / "postb"). */
    const char* xml =
        "<!DOCTYPE r [<!ENTITY i '<b>x</b>'>"
        "<!ENTITY e 'pre&i;post'>]>"
        "<r>a&e;b</r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr) << leptris_last_error();
    EXPECT_EQ(dtd_entity_xpath_number(doc, "count(//*)"), 2.0);
    EXPECT_EQ(dtd_entity_xpath_number(doc, "count(//text())"), 3.0);
    EXPECT_EQ(dtd_entity_xpath_string(doc, "string(/r)"), "aprexpostb");
    EXPECT_EQ(dtd_entity_c14n(doc), "<r>apre<b>x</b>postb</r>");
    EXPECT_EQ(dtd_entity_serialize(doc), "<r>apre<b>x</b>postb</r>");
    leptris_document_free(doc);
}

TEST(DtdEntityMarkup, CharRefInEntityValueBecomesMarkup) {
    /* §4.5: an entity's replacement text includes expanded character
     * references, so `&#60;b&#62;` yields the literal markup `<b>`
     * when the entity is referenced in content. */
    const char* xml =
        "<!DOCTYPE r [<!ENTITY e '&#60;b&#62;x&#60;/b&#62;'>]>"
        "<r>&e;</r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr) << leptris_last_error();
    EXPECT_EQ(dtd_entity_xpath_number(doc, "count(//*)"), 2.0);
    EXPECT_EQ(dtd_entity_xpath_string(doc, "string(/r/b)"), "x");
    EXPECT_EQ(dtd_entity_c14n(doc), "<r><b>x</b></r>");
    leptris_document_free(doc);

    /* A predefined-entity reference in the replacement text is
     * character data, not markup: `&lt;b/&gt;` stays text. */
    const char* xml2 =
        "<!DOCTYPE r [<!ENTITY e '&lt;b/&gt;'>]><r>&e;</r>";
    st = LEPTRIS_OK;
    doc = leptris_parse_string(xml2, std::strlen(xml2), &st);
    ASSERT_NE(doc, nullptr) << leptris_last_error();
    EXPECT_EQ(dtd_entity_xpath_number(doc, "count(//*)"), 1.0);
    EXPECT_EQ(dtd_entity_xpath_string(doc, "string(/r)"), "<b/>");
    EXPECT_EQ(dtd_entity_c14n(doc), "<r>&lt;b/&gt;</r>");
    leptris_document_free(doc);

    /* Double-escaped `&#38;#60;`: declaration expansion leaves the
     * character reference `&#60;`, which is character data at use. */
    const char* xml3 =
        "<!DOCTYPE r [<!ENTITY e '&#38;#60;'>]><r>&e;</r>";
    st = LEPTRIS_OK;
    doc = leptris_parse_string(xml3, std::strlen(xml3), &st);
    ASSERT_NE(doc, nullptr) << leptris_last_error();
    EXPECT_EQ(dtd_entity_xpath_number(doc, "count(//*)"), 1.0);
    EXPECT_EQ(dtd_entity_xpath_string(doc, "string(/r)"), "<");
    leptris_document_free(doc);
}

TEST(DtdEntityMarkup, MarkupEntityCarriesCommentsPiAndCdata) {
    const char* xml =
        "<!DOCTYPE r [<!ENTITY e '<!-- c --><?pi d?>"
        "<![CDATA[<raw>]]>t'>]><r>&e;</r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr) << leptris_last_error();
    EXPECT_EQ(dtd_entity_xpath_number(doc, "count(//comment())"), 1.0);
    EXPECT_EQ(dtd_entity_xpath_number(doc, "count(//processing-instruction())"),
              1.0);
    EXPECT_EQ(dtd_entity_xpath_string(doc, "string(//comment())"), " c ");
    EXPECT_EQ(dtd_entity_xpath_string(doc, "string(/r)"), "<raw>t");
    EXPECT_EQ(dtd_entity_serialize(doc),
              "<r><!-- c --><?pi d?><![CDATA[<raw>]]>t</r>");
    leptris_document_free(doc);
}

TEST(DtdEntityMarkup, RecursiveEntityFailsStrict) {
    const char* cases[] = {
        "<!DOCTYPE r [<!ENTITY a 'x&a;y'>]><r>&a;</r>",
        "<!DOCTYPE r [<!ENTITY a '&b;'><!ENTITY b '&a;'>]><r>&a;</r>",
        "<!DOCTYPE r [<!ENTITY a '<x>&a;</x>'>]><r>&a;</r>",
    };
    for (const char* xml : cases) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument doc =
            leptris_parse_string(xml, std::strlen(xml), &st);
        EXPECT_EQ(doc, nullptr) << xml;
        EXPECT_EQ(st, LEPTRIS_ERROR_PARSE) << xml;
        const char* err = leptris_last_error();
        ASSERT_NE(err, nullptr) << xml;
        EXPECT_NE(std::strstr(err, "entity reference loop"), nullptr)
            << xml << ": " << err;
        if (doc) leptris_document_free(doc);
    }
}

TEST(DtdEntityMarkup, RecursiveEntityRecoverTerminates) {
    /* The recursive reference is dropped; the surrounding replacement
     * text survives and the parse terminates. */
    const char* xml = "<!DOCTYPE r [<!ENTITY a 'x&a;y'>]><r>&a;</r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string_flags(
        xml, std::strlen(xml), LEPTRIS_PARSE_RECOVER, &st);
    ASSERT_NE(doc, nullptr) << leptris_last_error();
    EXPECT_EQ(dtd_entity_xpath_string(doc, "string(/r)"), "xy");
    EXPECT_EQ(dtd_entity_xpath_number(doc, "count(//*)"), 1.0);
    leptris_document_free(doc);
}

TEST(DtdEntityMarkup, UnbalancedEntityContentFailsStrict) {
    const char* cases[] = {
        "<!DOCTYPE r [<!ENTITY e '<b>text'>]><r>&e;</r>",
        "<!DOCTYPE r [<!ENTITY e '</r>'>]><r>&e;</r>",
        "<!DOCTYPE r [<!ENTITY e '<a>'>]><r>&e;</a></r>",
    };
    for (const char* xml : cases) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument doc =
            leptris_parse_string(xml, std::strlen(xml), &st);
        EXPECT_EQ(doc, nullptr) << xml;
        EXPECT_EQ(st, LEPTRIS_ERROR_PARSE) << xml;
        if (doc) leptris_document_free(doc);
    }
}

TEST(DtdEntityMarkup, UnbalancedEntityContentRecoverDropsExpansion) {
    const char* xml = "<!DOCTYPE r [<!ENTITY e '<b>text'>]><r>pre&e;post</r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string_flags(
        xml, std::strlen(xml), LEPTRIS_PARSE_RECOVER, &st);
    ASSERT_NE(doc, nullptr) << leptris_last_error();
    /* libxml2 recover discards the unparsable entity chunk; the
     * referring text on both sides stays. */
    EXPECT_EQ(dtd_entity_xpath_string(doc, "string(/r)"), "prepost");
    EXPECT_EQ(dtd_entity_xpath_number(doc, "count(//*)"), 1.0);
    leptris_document_free(doc);
}

TEST(DtdEntityMarkup, EntityInAttributeStaysText) {
    const char* xml =
        "<!DOCTYPE r [<!ENTITY e 'a &amp; b'>]><r k=\"&e;\"/>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr) << leptris_last_error();
    LeptrisElement root = leptris_document_root(doc);
    EXPECT_STREQ(leptris_element_attribute(root, "k"), "a & b");
    leptris_document_free(doc);
}

TEST(DtdEntityMarkup, EntityContainingLtInAttributeIsWfcViolation) {
    /* WFC: No < in Attribute Values — the replacement text of an
     * entity referenced in an attribute value must not contain a
     * literal '<'. */
    const char* cases[] = {
        "<!DOCTYPE r [<!ENTITY e '<a/>'>]><r k=\"&e;\"/>",
        "<!DOCTYPE r [<!ENTITY e '&#60;'>]><r k=\"&e;\"/>",
        "<!DOCTYPE r [<!ENTITY i '<'><!ENTITY e '&i;'>]><r k=\"&e;\"/>",
    };
    for (const char* xml : cases) {
        LeptrisStatus cst = LEPTRIS_OK;
        LeptrisDocument cdoc =
            leptris_parse_string(xml, std::strlen(xml), &cst);
        EXPECT_EQ(cdoc, nullptr) << xml;
        EXPECT_EQ(cst, LEPTRIS_ERROR_PARSE) << xml;
        const char* err = leptris_last_error();
        ASSERT_NE(err, nullptr) << xml;
        EXPECT_NE(std::strstr(err, "not allowed in attributes values"),
                  nullptr)
            << xml << ": " << err;
        if (cdoc) leptris_document_free(cdoc);
    }

    /* Recover mode keeps the text expansion (libxml2 --recover). */
    const char* rec = "<!DOCTYPE r [<!ENTITY e '<a/>'>]><r k=\"x&e;y\"/>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string_flags(
        rec, std::strlen(rec), LEPTRIS_PARSE_RECOVER, &st);
    ASSERT_NE(doc, nullptr) << leptris_last_error();
    EXPECT_STREQ(leptris_element_attribute(leptris_document_root(doc), "k"),
                 "x<a/>y");
    leptris_document_free(doc);

    /* Double-escaped `&#38;#60;` gives replacement text `&#60;`
     * (no literal '<'): allowed, decoded to '<'. */
    const char* ok =
        "<!DOCTYPE r [<!ENTITY e '&#38;#60;'>]><r k=\"&e;\"/>";
    st = LEPTRIS_OK;
    doc = leptris_parse_string(ok, std::strlen(ok), &st);
    ASSERT_NE(doc, nullptr) << leptris_last_error();
    EXPECT_STREQ(leptris_element_attribute(leptris_document_root(doc), "k"),
                 "<");
    leptris_document_free(doc);
}

TEST(DtdEntityMarkup, TextOnlyEntityFastPathUnchanged) {
    const char* xml =
        "<!DOCTYPE r [<!ENTITY e 'hello'>]><r>a &e; b</r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr) << leptris_last_error();
    EXPECT_EQ(dtd_entity_xpath_number(doc, "count(//*)"), 1.0);
    EXPECT_EQ(dtd_entity_xpath_number(doc, "count(//text())"), 1.0);
    EXPECT_EQ(dtd_entity_xpath_string(doc, "string(/r)"), "a hello b");
    leptris_document_free(doc);
}
