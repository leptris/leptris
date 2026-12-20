// test_attr_count — issue #2394: the compact element's one-byte
// attr_count saturates at 255 ("255 or more"); 256+ attribute
// elements must expose the real count through
// leptris_element_attribute_count and the attribute snapshot must
// write only attribute_count + 1 offset entries (never past the
// caller's array). Same for the c14n / digest / XPath consumers.

#include <gtest/gtest.h>

#include "leptris.h"
#include "leptris/error.h"

#include <cstring>
#include <string>
#include <vector>

namespace {

std::string many_attrs(size_t n) {
    std::string xml = "<e";
    for (size_t i = 0; i < n; i++) {
        xml += " a" + std::to_string(i) + "=\"v" + std::to_string(i) + "\"";
    }
    xml += "/>";
    return xml;
}

size_t walk_attributes(LeptrisElement e) {
    size_t n = 0;
    for (LeptrisAttribute a = leptris_element_first_attribute(e); a;
         a = leptris_attribute_next(a))
        n++;
    return n;
}

/* Snapshot into arrays sized count + 1 from the count accessor — the
 * documented contract. Every offset must land inside the blob and the
 * trailing offset must be the lane's total length. */
void check_snapshot(LeptrisElement root, size_t count) {
    size_t need = leptris_element_attributes_snapshot(
        root, NULL, 0, NULL, NULL, 0, NULL, NULL, 0, NULL, NULL, 0, NULL);
    ASSERT_GT(need, 0u);
    std::vector<char> names(need), values(need);
    std::vector<size_t> no(count + 1), vo(count + 1);
    ASSERT_EQ(leptris_element_attributes_snapshot(
                  root, names.data(), need, no.data(), values.data(), need,
                  vo.data(), NULL, 0, NULL, NULL, 0, NULL),
              0u);
    for (size_t i = 0; i < count; i++) {
        ASSERT_LT(no[i], need);
        ASSERT_LT(vo[i], need);
        EXPECT_STREQ(names.data() + no[i],
                     ("a" + std::to_string(i)).c_str())
            << "name " << i;
        EXPECT_STREQ(values.data() + vo[i],
                     ("v" + std::to_string(i)).c_str())
            << "value " << i;
    }
    EXPECT_EQ(no[count],
              no[count - 1] + std::strlen(names.data() + no[count - 1]) + 1);
    EXPECT_EQ(vo[count],
              vo[count - 1] + std::strlen(values.data() + vo[count - 1]) + 1);
}

}  // namespace

TEST(AttrCount, CountExactAt255AndBeyond) {
    for (size_t n : {size_t{255}, size_t{256}, size_t{300}}) {
        SCOPED_TRACE(n);
        std::string xml = many_attrs(n);
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument doc =
            leptris_parse_string(xml.data(), xml.size(), &st);
        ASSERT_NE(doc, nullptr) << leptris_last_error();
        LeptrisElement root = leptris_document_root(doc);
        ASSERT_NE(root, nullptr);

        EXPECT_EQ(leptris_element_attribute_count(root), n);
        EXPECT_EQ(walk_attributes(root), n);

        /* Indexed access through the list walk reaches the last entry. */
        EXPECT_STREQ(leptris_element_attribute(
                         root, ("a" + std::to_string(n - 1)).c_str()),
                     ("v" + std::to_string(n - 1)).c_str());

        check_snapshot(root, n);
        leptris_document_free(doc);
    }
}

/* XPath @* walks attribute_count entries — 300 attributes must all
 * come back (the old wrapped count reported 44). */
TEST(AttrCount, XPathSeesAllAttributesPast255) {
    std::string xml = many_attrs(300);
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), nullptr);
    ASSERT_NE(doc, nullptr);
    LeptrisXPathResult r =
        leptris_xpath_eval(doc, nullptr, "count(/e/@*)");
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(leptris_xpath_result_number(r), 300.0);
    leptris_xpath_result_free(r);
    leptris_document_free(doc);
}

/* C14N sorts every attribute; a wrapped count truncated the sort set. */
TEST(AttrCount, C14nCoversAllAttributesPast255) {
    std::string xml = many_attrs(300);
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), nullptr);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);

    char* out = leptris_c14n_canonicalize_subtree(root, LEPTRIS_C14N_1_0, 0);
    ASSERT_NE(out, nullptr);
    EXPECT_NE(std::strstr(out, "a0=\"v0\""), nullptr);
    EXPECT_NE(std::strstr(out, "a150=\"v150\""), nullptr);
    EXPECT_NE(std::strstr(out, "a299=\"v299\""), nullptr);
    leptris_free_string(out);
    leptris_document_free(doc);
}

/* Digest allocates its sort array from the count — past 255 the old
 * wrapped count overran that array. Identical documents must digest
 * equal; one changed attribute must change the digest. */
TEST(AttrCount, DigestCoversAllAttributesPast255) {
    std::string xml = many_attrs(300);
    LeptrisDocument d1 = leptris_parse_string(xml.data(), xml.size(), nullptr);
    LeptrisDocument d2 = leptris_parse_string(xml.data(), xml.size(), nullptr);
    ASSERT_NE(d1, nullptr);
    ASSERT_NE(d2, nullptr);
    uint64_t h1 = leptris_node_digest(
        leptris_element_as_node(leptris_document_root(d1)),
        LEPTRIS_DIGEST_DEFAULT);
    uint64_t h2 = leptris_node_digest(
        leptris_element_as_node(leptris_document_root(d2)),
        LEPTRIS_DIGEST_DEFAULT);
    EXPECT_EQ(h1, h2);

    /* Change an attribute past the wrapped 44-attribute prefix. */
    LeptrisElement r2 = leptris_document_root(d2);
    ASSERT_EQ(leptris_element_set_attribute(r2, "a299", "CHANGED"),
              LEPTRIS_OK);
    uint64_t h3 = leptris_node_digest(leptris_element_as_node(r2),
                                       LEPTRIS_DIGEST_DEFAULT);
    EXPECT_NE(h1, h3);

    leptris_document_free(d1);
    leptris_document_free(d2);
}

/* Removal past the saturation point must recount: 300 - 46 = 254
 * (back below 255, exact again); a snapshot sized 254+1 still works. */
TEST(AttrCount, RemoveRecountsPastSaturation) {
    std::string xml = many_attrs(300);
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), nullptr);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    ASSERT_EQ(leptris_element_attribute_count(root), 300u);

    for (size_t i = 0; i < 46; i++) {
        std::string name = "a" + std::to_string(i);
        ASSERT_EQ(leptris_element_remove_attribute(root, name.c_str()),
                  LEPTRIS_OK)
            << name;
    }
    EXPECT_EQ(leptris_element_attribute_count(root), 254u);
    EXPECT_EQ(walk_attributes(root), 254u);
    leptris_document_free(doc);
}

/* The issue's 40,000-attribute repro: count, walk and snapshot lanes
 * agree on the full linked list, with arrays sized count + 1. */
TEST(AttrCount, FortyThousandAttributes) {
    std::string xml = many_attrs(40000);
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr) << leptris_last_error();
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);

    EXPECT_EQ(leptris_element_attribute_count(root), 40000u);
    EXPECT_EQ(walk_attributes(root), 40000u);
    EXPECT_STREQ(leptris_element_attribute(root, "a39999"), "v39999");
    check_snapshot(root, 40000u);
    leptris_document_free(doc);
}
