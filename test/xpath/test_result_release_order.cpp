/* test/xpath/test_result_release_order.cpp — a result released after
 * its document (leptris-ruby#702).
 *
 * Every GC'd binding frees documents first and releases results from
 * finalizers afterwards; at Ruby's process exit that is the whole
 * object graph in one sweep. A nodeset records ownership per KIND, so
 * releasing it read the type byte of every member to find the owned
 * ones — document nodes included. With the document gone that is a
 * heap-use-after-free read, and when the freed memory happens to read
 * as an owned kind the release disposes a document node and later
 * frees pointers read from dead storage.
 *
 * A result handed to a caller now lists the synthetic nodes it owns
 * explicitly whenever it also carries document nodes, and its release
 * reads no member at all. Results made only of synthetic nodes keep
 * the kind flags: they never read a document node either way. */

#include <gtest/gtest.h>

#include "leptris.h"
#include "leptris/xquery/xquery.h"

#include <cstring>

extern "C" {
/* 1 while the result's nodeset still releases through the per-kind
 * ownership flags, 0 once the owned nodes are listed explicitly. */
int leptris_xpath_result_kind_ownership_for_tests(LeptrisXPathResult result);
/* Exported for the bindings; not in a public header. */
LeptrisXPathNodeKind leptris_xpath_result_node_kind(LeptrisXPathResult result,
                                                    size_t index);
}

namespace {

LeptrisDocument parse(const char* xml) {
    return leptris_parse_string(xml, std::strlen(xml), nullptr);
}

/* Index of the first member of a kind, or -1. Call while the
 * document is alive: the kind read touches the member. */
long first_of_kind(LeptrisXPathResult r, LeptrisXPathNodeKind kind) {
    size_t n = leptris_xpath_result_count(r);
    for (size_t i = 0; i < n; i++) {
        if ((int)leptris_xpath_result_node_kind(r, i) == (int)kind)
            return (long)i;
    }
    return -1;
}

constexpr const char* kXml = "<r><a id='x'/><b/></r>";
constexpr const char* kMixed = "(//a|//b)|//@id";

}  // namespace

TEST(ResultReleaseOrder, MixedResultListsItsOwnedNodesWhenHandedOut) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    LeptrisXPathResult r = leptris_xpath_eval(doc, nullptr, kMixed);
    ASSERT_NE(r, nullptr);
    ASSERT_EQ((int)leptris_xpath_result_type(r), (int)LEPTRIS_XPATH_NODESET);
    EXPECT_EQ(leptris_xpath_result_count(r), 3u);
    long attr = first_of_kind(r, LEPTRIS_XPATH_NODE_ATTRIBUTE);
    ASSERT_GE(attr, 0);
    EXPECT_STREQ(leptris_xpath_result_node_value(r, (size_t)attr), "x");
    EXPECT_EQ(leptris_xpath_result_kind_ownership_for_tests(r), 0);
    leptris_xpath_result_free(r);
    leptris_document_free(doc);
}

TEST(ResultReleaseOrder, MixedResultReleasedAfterItsDocument) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    LeptrisXPathResult r = leptris_xpath_eval(doc, nullptr, kMixed);
    ASSERT_NE(r, nullptr);
    long attr = first_of_kind(r, LEPTRIS_XPATH_NODE_ATTRIBUTE);
    ASSERT_GE(attr, 0);
    leptris_document_free(doc);
    /* The owned attribute node belongs to the result: its value is
     * still the result's to answer. */
    EXPECT_STREQ(leptris_xpath_result_node_value(r, (size_t)attr), "x");
    leptris_xpath_result_free(r);
}

TEST(ResultReleaseOrder, NamespaceResultReleasedAfterItsDocument) {
    LeptrisDocument doc = parse("<r xmlns:p='urn:p'><p:a/></r>");
    ASSERT_NE(doc, nullptr);
    LeptrisXPathResult r =
        leptris_xpath_eval(doc, nullptr, "//p:a|//p:a/namespace::*");
    ASSERT_NE(r, nullptr);
    ASSERT_EQ((int)leptris_xpath_result_type(r), (int)LEPTRIS_XPATH_NODESET);
    EXPECT_EQ(leptris_xpath_result_kind_ownership_for_tests(r), 0);
    leptris_document_free(doc);
    leptris_xpath_result_free(r);
}

TEST(ResultReleaseOrder, PredicateStrippingTheOwnedMembersReadsNothingAtRelease) {
    /* The in-place predicate filter keeps the kind flag while dropping
     * every attribute member: the result still carries document nodes
     * and owns nothing. Its release must not go looking. */
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    LeptrisXPathResult r = leptris_xpath_eval(
        doc, nullptr, "(//a|//b|//@id)[not(starts-with(name(), 'id'))]");
    ASSERT_NE(r, nullptr);
    ASSERT_EQ((int)leptris_xpath_result_type(r), (int)LEPTRIS_XPATH_NODESET);
    EXPECT_EQ(leptris_xpath_result_count(r), 2u);
    EXPECT_EQ(leptris_xpath_result_kind_ownership_for_tests(r), 0);
    leptris_document_free(doc);
    leptris_xpath_result_free(r);
}

TEST(ResultReleaseOrder, SyntheticOnlyResultOutlivesItsDocument) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    LeptrisXPathResult r = leptris_xpath_eval(doc, nullptr, "//@id");
    ASSERT_NE(r, nullptr);
    ASSERT_EQ(leptris_xpath_result_count(r), 1u);
    leptris_document_free(doc);
    EXPECT_STREQ(leptris_xpath_result_node_name(r, 0), "id");
    EXPECT_STREQ(leptris_xpath_result_node_value(r, 0), "x");
    leptris_xpath_result_free(r);
}

TEST(ResultReleaseOrder, CompiledMixedResultReleasedAfterItsDocument) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    LeptrisXPathCompiled c = leptris_xpath_compile(kMixed);
    ASSERT_NE(c, nullptr);
    LeptrisXPathResult r = leptris_xpath_compiled_eval(c, doc, nullptr);
    leptris_xpath_compiled_free(c);
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(leptris_xpath_result_kind_ownership_for_tests(r), 0);
    leptris_document_free(doc);
    leptris_xpath_result_free(r);
}

TEST(ResultReleaseOrder, XQuerySequenceReleasedAfterItsDocument) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    const char* query = "(//a, //b, //a/@id)";
    LeptrisXQuery q = leptris_xquery_parse(query, std::strlen(query));
    ASSERT_NE(q, nullptr);
    LeptrisXPathResult r = leptris_xquery_eval(q, doc, nullptr);
    leptris_xquery_free(q);
    ASSERT_NE(r, nullptr);
    ASSERT_EQ((int)leptris_xpath_result_type(r), (int)LEPTRIS_XPATH_NODESET);
    EXPECT_EQ(leptris_xpath_result_kind_ownership_for_tests(r), 0);
    leptris_document_free(doc);
    leptris_xpath_result_free(r);
}

/* The batch-context lane merges each context's result into one set.
 * Its merged result is handed out like any other, so it must not
 * depend on reading the per-context results' members after they were
 * released — and its attribute rows must still answer. */
TEST(ResultReleaseOrder, BatchEvalNodesetMergesOwnedAttributes) {
    LeptrisDocument doc = parse("<r><a id='one'/><a id='two'/></r>");
    ASSERT_NE(doc, nullptr);
    LeptrisElement a0 = (LeptrisElement)leptris_node_first_child(
        leptris_element_as_node(leptris_document_root(doc)));
    ASSERT_NE(a0, nullptr);
    LeptrisElement a1 = (LeptrisElement)leptris_node_next_sibling(
        leptris_element_as_node(a0));
    ASSERT_NE(a1, nullptr);
    LeptrisElement contexts[2] = { a0, a1 };
    LeptrisXPathCompiled c = leptris_xpath_compile(".|@id");
    ASSERT_NE(c, nullptr);
    LeptrisXPathResult r =
        leptris_xpath_compiled_eval_nodeset(doc, contexts, 2, c);
    leptris_xpath_compiled_free(c);
    ASSERT_NE(r, nullptr);
    ASSERT_GE(leptris_xpath_result_count(r), 2u);
    /* Both attribute rows are in the merged set; find them by kind. */
    int attr_rows = 0, values_ok = 0;
    size_t n = leptris_xpath_result_count(r);
    for (size_t i = 0; i < n; i++) {
        if ((int)leptris_xpath_result_node_kind(r, i) !=
            (int)LEPTRIS_XPATH_NODE_ATTRIBUTE)
            continue;
        attr_rows++;
        const char* v = leptris_xpath_result_node_value(r, i);
        if (v) values_ok++;
    }
    EXPECT_EQ(attr_rows, 2);
    EXPECT_EQ(values_ok, 2);
    leptris_document_free(doc);
    leptris_xpath_result_free(r);
}
