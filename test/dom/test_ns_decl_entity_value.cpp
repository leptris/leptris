/* test/dom/test_ns_decl_entity_value.cpp — leptris#2510.
 *
 * The DOM namespace-declaration face returned the raw source value
 * for xmlns/xmlns:* attributes (`foo&#38;bar`), while regular
 * attribute values decode character references (XML 1.0 §3.3.3
 * applies to every attribute value, and XML Namespaces 1.0 §2.2 makes
 * a namespace declaration an attribute) and the SAX face already
 * delivers the normalized URI. The parser only expanded entity-bearing
 * declaration values when a DTD was parsed (bug-140), so a no-DTD
 * `xmlns="foo&#38;bar"` surfaced the literal `&#38;`. */

#include <gtest/gtest.h>

#include "leptris.h"

#include <cstring>
#include <string>
#include <vector>

namespace {

LeptrisDocument parse(const char* xml) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    EXPECT_EQ(st, LEPTRIS_OK);
    return doc;
}

LeptrisElement first_element_child(LeptrisElement parent) {
    return (LeptrisElement)leptris_node_first_child(
        leptris_element_as_node(parent));
}

/* The snapshot row's href -- the backing store of the bindings'
 * namespace_definitions[*].href. */
std::string snapshot_href(LeptrisElement elem, size_t want_index) {
    size_t need_rows = 0, need_blob = 0;
    if (leptris_element_namespace_declarations_snapshot(
            elem, nullptr, 0, &need_rows, nullptr, 0, &need_blob) != 0)
        return "(sizing failed)";
    std::vector<leptris_ns_decl_row> rows(need_rows);
    std::vector<char> blob(need_blob);
    if (leptris_element_namespace_declarations_snapshot(
            elem, rows.data(), need_rows, nullptr, blob.data(),
            need_blob, nullptr) != 0)
        return "(sync failed)";
    if (want_index >= need_rows) return "(missing row)";
    return std::string(blob.data() + rows[want_index].href_off,
                       rows[want_index].href_len);
}

} // namespace

/* The issue's exact repro. */
TEST(NsDeclEntity, DefaultHrefDecodesCharRef) {
    LeptrisDocument doc = parse(
        "<doc><e xmlns=\"foo&#38;bar\" a=\"x&#38;y\"/></doc>");
    ASSERT_NE(doc, nullptr);
    LeptrisElement e = first_element_child(leptris_document_root(doc));
    ASSERT_NE(e, nullptr);
    ASSERT_EQ(leptris_element_namespace_count(e), 1u);
    EXPECT_STREQ(leptris_element_namespace_decl_uri(e, 0), "foo&bar");
    EXPECT_EQ(leptris_element_namespace_decl_prefix(e, 0), nullptr);
    /* the regular attribute value is decoded (regression guard) */
    EXPECT_STREQ(leptris_element_attribute(e, "a"), "x&y");
    leptris_document_free(doc);
}

/* Prefixed declaration + mixed named/character references. */
TEST(NsDeclEntity, PrefixedHrefDecodesReferences) {
    LeptrisDocument doc = parse(
        "<doc><e xmlns:p=\"urn:a&#38;b&amp;c\"/></doc>");
    ASSERT_NE(doc, nullptr);
    LeptrisElement e = first_element_child(leptris_document_root(doc));
    ASSERT_NE(e, nullptr);
    ASSERT_EQ(leptris_element_namespace_count(e), 1u);
    EXPECT_STREQ(leptris_element_namespace_decl_prefix(e, 0), "p");
    EXPECT_STREQ(leptris_element_namespace_decl_uri(e, 0),
                 "urn:a&b&c");
    leptris_document_free(doc);
}

/* The element's own resolved namespace carries the decoded URI. */
TEST(NsDeclEntity, ElementNamespaceUriDecoded) {
    LeptrisDocument doc = parse("<doc><e xmlns=\"foo&#38;bar\"/></doc>");
    ASSERT_NE(doc, nullptr);
    LeptrisElement e = first_element_child(leptris_document_root(doc));
    ASSERT_NE(e, nullptr);
    LeptrisNamespace ns = leptris_element_namespace(e);
    ASSERT_NE(ns, nullptr);
    EXPECT_STREQ(leptris_namespace_uri(ns), "foo&bar");
    EXPECT_STREQ(leptris_element_namespace_for_prefix(e, nullptr),
                 "foo&bar");
    leptris_document_free(doc);
}

/* The bulk snapshot (the namespace_definitions rows) serves the same
 * decoded href. */
TEST(NsDeclEntity, SnapshotHrefDecoded) {
    LeptrisDocument doc = parse(
        "<doc><e xmlns=\"foo&#38;bar\"><f xmlns:p=\"urn:p&#38;q\"/>"
        "</e></doc>");
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    EXPECT_EQ(snapshot_href(root, 0), "foo&bar");
    EXPECT_EQ(snapshot_href(root, 1), "urn:p&q");
    leptris_document_free(doc);
}

/* DTD-declared entity in a namespace URI (bug-140, libxslt suite)
 * keeps expanding through the DTD path. */
TEST(NsDeclEntity, DtdEntityInHrefStillExpands) {
    LeptrisDocument doc = parse(
        "<!DOCTYPE e [<!ENTITY ns \"urn:x\">]>"
        "<e xmlns=\"&ns;\"/>");
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    ASSERT_EQ(leptris_element_namespace_count(root), 1u);
    EXPECT_STREQ(leptris_element_namespace_decl_uri(root, 0), "urn:x");
    leptris_document_free(doc);
}

/* XML 1.0 §3.3.3: literal whitespace in an attribute value (a
 * namespace declaration included) normalizes to a single space;
 * character references to whitespace do not. */
TEST(NsDeclEntity, LiteralWhitespaceNormalized) {
    LeptrisDocument doc = parse(
        "<doc><e xmlns=\"urn:a\tb\" x=\"urn:a&#9;b\"/></doc>");
    ASSERT_NE(doc, nullptr);
    LeptrisElement e = first_element_child(leptris_document_root(doc));
    ASSERT_NE(e, nullptr);
    ASSERT_EQ(leptris_element_namespace_count(e), 1u);
    EXPECT_STREQ(leptris_element_namespace_decl_uri(e, 0), "urn:a b");
    EXPECT_STREQ(leptris_element_attribute(e, "x"), "urn:a\tb");
    leptris_document_free(doc);
}
