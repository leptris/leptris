/* test/xpath/test_nodeset_document_order.cpp — leptris#2512.
 *
 * A predicate location path (`//a[@c="k"]` and its relative / variable
 * siblings) answered its matches OUT OF DOCUMENT ORDER when an earlier
 * same-name element failed the predicate. The fused single-predicate
 * opcodes serve the answer from the element index's attr-value bucket
 * (document order) but fall back to a descendant walk on small
 * documents (index not yet built); the fallback's filter removed
 * non-matching nodes by swapping the LAST node into the hole, so every
 * removal scrambled the survivors.
 *
 * XPath 1.0 location paths return node-sets in document order. These
 * specs pin the order for the fallback shapes (and across the index
 * build threshold: LEPTRIS_ELEMENT_INDEX_MIN_QUERIES = 8). */

#include <gtest/gtest.h>

#include "leptris.h"

#include <cstring>
#include <string>

namespace {

LeptrisDocument parse(const char* xml) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    EXPECT_EQ(st, LEPTRIS_OK);
    return doc;
}

std::string order_of(LeptrisXPathResult r) {
    if (!r) return "(null)";
    std::string out;
    size_t n = leptris_xpath_result_count(r);
    for (size_t i = 0; i < n; i++) {
        LeptrisElement e = leptris_xpath_result_get(r, i);
        const char* v = e ? leptris_element_attribute(e, "i") : NULL;
        if (!out.empty()) out += ",";
        out += v ? v : "?";
    }
    leptris_xpath_result_free(r);
    return out;
}

std::string eval_order(LeptrisDocument doc, LeptrisElement ctx,
                       const char* expr) {
    return order_of(leptris_xpath_eval(doc, ctx, expr));
}

const char* kRepro =
    "<r><a i=\"0\"/><a c=\"k\" i=\"1\"/><a c=\"k\" i=\"2\"/></r>";

} // namespace

/* The issue's exact repro: the first <a> fails the predicate and the
 * two matches must still answer in document order. */
TEST(XPathDocumentOrder, AttrEqPredicateSkipsEarlierSameName) {
    LeptrisDocument doc = parse(kRepro);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_order(doc, nullptr, "//a[@c=\"k\"]"), "1,2");
    leptris_document_free(doc);
}

/* Interleaved non-matches across the whole walk: every removal used
 * to shuffle a later match forward. */
TEST(XPathDocumentOrder, InterleavedMatchesStayOrdered) {
    LeptrisDocument doc = parse(
        "<r><a i=\"0\"/><a c=\"k\" i=\"1\"/><a i=\"2\"/>"
        "<a c=\"k\" i=\"3\"/><a i=\"4\"/><a c=\"k\" i=\"5\"/></r>");
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_order(doc, nullptr, "//a[@c=\"k\"]"), "1,3,5");
    EXPECT_EQ(eval_order(doc, nullptr, "//a[@c]"), "1,3,5");
    leptris_document_free(doc);
}

/* Relative descendant axis with the same fused predicate (the
 * XPATH_BC_AXIS_DESCENDANT_NAME_ATTREQ fallback). */
TEST(XPathDocumentOrder, RelativeDescendantPredicateOrder) {
    LeptrisDocument doc = parse(kRepro);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    EXPECT_EQ(eval_order(doc, root, "descendant::a[@c=\"k\"]"), "1,2");
    EXPECT_EQ(eval_order(doc, root, "descendant::a[@c]"), "1,2");
    leptris_document_free(doc);
}

/* Variable-valued attribute predicate (the ATTREQ_VAR fallback). */
TEST(XPathDocumentOrder, AttrEqVarPredicateOrder) {
    LeptrisDocument doc = parse(kRepro);
    ASSERT_NE(doc, nullptr);
    LeptrisXPathVariableSet vars = leptris_xpath_variable_set_new();
    ASSERT_NE(vars, nullptr);
    ASSERT_EQ(leptris_xpath_variable_set_string(vars, "v", "k"),
              LEPTRIS_OK);
    EXPECT_EQ(order_of(leptris_xpath_eval_with_vars(
                  doc, "//a[@c=$v]", vars)),
              "1,2");
    leptris_xpath_variable_set_free(vars);
    leptris_document_free(doc);
}

/* Serving from the element index (built after 8 axis queries) must
 * agree with the pre-index fallback: document order both sides of
 * the threshold. */
TEST(XPathDocumentOrder, OrderStableAcrossIndexBuild) {
    LeptrisDocument doc = parse(kRepro);
    ASSERT_NE(doc, nullptr);
    for (int q = 0; q < 12; q++) {
        SCOPED_TRACE(q);
        EXPECT_EQ(eval_order(doc, nullptr, "//a[@c=\"k\"]"), "1,2");
    }
    leptris_document_free(doc);
}
