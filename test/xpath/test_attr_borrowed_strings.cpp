/* test/xpath/test_attr_borrowed_strings.cpp — synthetic attribute
 * nodes borrow their name/value from the parsed document (#2486).
 *
 * The attribute axis used to copy name + value onto the heap for every
 * synthetic LeptrisAttributeNode. The source views are already
 * NUL-terminated and document-lifetime, so the axis now borrows them
 * (borrow_flags on the node); entity-bearing values still decode into
 * an owned copy. Two invariants keep this safe through the public API:
 *
 *   1. A published result must own its strings: the result may be
 *      released (or read) after the document is gone, so
 *      xpath_result_publish materializes copies at the boundary.
 *   2. A published value is a stable copy: later document mutation
 *      does not change it (a live borrow would — inline values live
 *      inside the attribute struct itself).
 */

#include <gtest/gtest.h>

#include "leptris.h"

#include <cstring>
#include <string>

namespace {

constexpr const char* kXml =
    "<root><item id='b1' k='v1'/><item id='b2' k='v2'/></root>";

LeptrisDocument parse_doc() {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(kXml, std::strlen(kXml), &st);
    EXPECT_EQ(st, LEPTRIS_OK);
    return doc;
}

/* Published attribute results stay readable after their document is
 * freed (the publish materializes owned copies for borrowed strings).
 * Under ASAN a missing materialization reads freed document bytes. */
TEST(XPathAttrBorrowedStrings, PublishedResultSurvivesDocumentFree) {
    LeptrisDocument doc = parse_doc();
    ASSERT_NE(doc, nullptr);

    /* Pure-synthetic nodeset (attributes only). */
    LeptrisXPathResult attrs =
        leptris_xpath_eval(doc, nullptr, "//item/@id");
    ASSERT_NE(attrs, nullptr);
    ASSERT_EQ(leptris_xpath_result_count(attrs), 2u);

    /* Mixed nodeset (elements + attributes): the owned-members list
     * path of xpath_result_publish. Record the attribute member
     * indices while the document is alive (element members must not
     * be dereferenced after the free — the ruby#702 release order). */
    LeptrisXPathResult mixed =
        leptris_xpath_eval(doc, nullptr, "//item | //item/@k");
    ASSERT_NE(mixed, nullptr);
    ASSERT_EQ(leptris_xpath_result_count(mixed), 4u);
    size_t attr_idx[4];
    size_t n_attr = 0;
    for (size_t i = 0; i < leptris_xpath_result_count(mixed); i++) {
        if (leptris_xpath_result_node_kind(mixed, i) ==
                LEPTRIS_XPATH_NODE_ATTRIBUTE &&
            n_attr < 4)
            attr_idx[n_attr++] = i;
    }
    ASSERT_EQ(n_attr, 2u);

    leptris_document_free(doc);

    EXPECT_STREQ(leptris_xpath_result_node_name(attrs, 0), "id");
    EXPECT_STREQ(leptris_xpath_result_node_value(attrs, 0), "b1");
    EXPECT_STREQ(leptris_xpath_result_node_value(attrs, 1), "b2");

    for (size_t k = 0; k < n_attr; k++) {
        EXPECT_STREQ(leptris_xpath_result_node_name(mixed, attr_idx[k]),
                     "k");
        const char* v =
            leptris_xpath_result_node_value(mixed, attr_idx[k]);
        ASSERT_NE(v, nullptr);
        EXPECT_TRUE(std::strcmp(v, "v1") == 0 ||
                    std::strcmp(v, "v2") == 0);
    }

    leptris_xpath_result_free(attrs);
    leptris_xpath_result_free(mixed);
}

/* A published attribute value is an owned copy: mutating the source
 * attribute afterwards (inline-value storage lives inside the attr
 * struct) must not change the result. */
TEST(XPathAttrBorrowedStrings, PublishedValueIsStableCopy) {
    LeptrisDocument doc = parse_doc();
    ASSERT_NE(doc, nullptr);

    LeptrisXPathResult r =
        leptris_xpath_eval(doc, nullptr, "//item[1]/@id");
    ASSERT_NE(r, nullptr);
    ASSERT_EQ(leptris_xpath_result_count(r), 1u);
    EXPECT_STREQ(leptris_xpath_result_node_value(r, 0), "b1");

    LeptrisXPathResult ir = leptris_xpath_eval(doc, nullptr, "//item[1]");
    ASSERT_NE(ir, nullptr);
    ASSERT_EQ(leptris_xpath_result_count(ir), 1u);
    LeptrisElement item = leptris_xpath_result_get(ir, 0);
    ASSERT_NE(item, nullptr);
    ASSERT_EQ(leptris_element_set_attribute(item, "id", "zz9"),
              LEPTRIS_OK);

    /* The result keeps the value captured at publish; the document
     * reflects the mutation. */
    EXPECT_STREQ(leptris_xpath_result_node_value(r, 0), "b1");
    const char* now = leptris_element_attribute(item, "id");
    ASSERT_NE(now, nullptr);
    EXPECT_STREQ(now, "zz9");

    leptris_xpath_result_free(ir);
    leptris_xpath_result_free(r);
    leptris_document_free(doc);
}

/* Entity-bearing attributes decode into an owned copy — the value the
 * axis returns is the decoded string, never the raw entity text, and
 * it survives the document free. */
TEST(XPathAttrBorrowedStrings, EntityBearingValueDecodesAndSurvives) {
    constexpr const char* xml = "<r><i v='a&#49;b'/></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    LeptrisXPathResult r = leptris_xpath_eval(doc, nullptr, "//i/@v");
    ASSERT_NE(r, nullptr);
    ASSERT_EQ(leptris_xpath_result_count(r), 1u);
    EXPECT_STREQ(leptris_xpath_result_node_value(r, 0), "a1b");

    leptris_document_free(doc);
    EXPECT_STREQ(leptris_xpath_result_node_value(r, 0), "a1b");
    leptris_xpath_result_free(r);
}

/* XPath 1.0 number() of an attribute still reads the decoded value. */
TEST(XPathAttrBorrowedStrings, NumberOfEntityAttribute) {
    constexpr const char* xml = "<r><i p='&#49;00'/></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    LeptrisXPathResult r =
        leptris_xpath_eval(doc, nullptr, "number(//i/@p)");
    ASSERT_NE(r, nullptr);
    char* s = leptris_xpath_result_string(r);
    ASSERT_NE(s, nullptr);
    EXPECT_STREQ(s, "100");
    leptris_free_string(s);
    leptris_xpath_result_free(r);
    leptris_document_free(doc);
}

}  // namespace
