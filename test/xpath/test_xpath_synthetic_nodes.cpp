/* test/xpath/test_xpath_synthetic_nodes.cpp — the XPath SYNTHETIC
 * node kinds (attribute / namespace / text) through the public API.
 *
 * #2279: the node tag became a BYTE at offset 0 (real nodes carry a
 * uint8 type; the synthetic structs carry a uint8 tag). Two readers
 * still loaded the first WORD — the classification macro and
 * node_as_attribute() — and read the synthetic structs' malloc
 * PADDING as part of the tag: zero on a fresh macOS page, garbage on
 * CI Linux/Windows and under malloc scribbling. The symptom was an
 * XSD 1.1 assertion row (ibmData test15: `@a/substring-after(., 'val')`
 * lost the attribute's string value) and `name(//child/@id/..)`.
 *
 * The specs below churn the heap first so the padding behind a fresh
 * synthetic node is not a zero page on any platform, then exercise
 * every public per-node read on each synthetic kind. */

#include <gtest/gtest.h>

#include "leptris.h"

#include <cstdlib>
#include <cstring>

namespace {

/* Dirty the allocator: allocate and free a few differently sized
 * blocks filled with a non-zero pattern, so the next small
 * allocation is likely to land on bytes that are not zero. */
void churn_heap() {
    for (int i = 0; i < 64; i++) {
        size_t n = 24 + (size_t)(i % 5) * 8;
        void* p = std::malloc(n);
        if (!p) return;
        std::memset(p, 0xA5, n);
        std::free(p);
    }
}

LeptrisDocument parse(const char* xml, LeptrisStatus* st) {
    return leptris_parse_string(xml, std::strlen(xml), st);
}

std::string eval_string(LeptrisDocument doc, const char* expr) {
    LeptrisXPathResult r = leptris_xpath_eval(doc, nullptr, expr);
    if (!r) return "(null)";
    char* s = leptris_xpath_result_string(r);
    std::string out = s ? s : "";
    leptris_free_string(s);
    leptris_xpath_result_free(r);
    return out;
}

constexpr const char* kXml =
    "<root xmlns:p='urn:p' id='v7'>"
    "<child p:k='pv' plain='val9'>text</child>"
    "</root>";

/* `.` on an ATTRIBUTE node is the attribute's value — the context-item
 * string conversion must classify the synthetic node by its tag. */
TEST(XPathSyntheticNodes, DotOnAttributeCarriesStringValue) {
    churn_heap();
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = parse(kXml, &st);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_string(doc, "//child/@plain/substring-after(., 'val')"),
              "9");
    EXPECT_EQ(eval_string(doc, "//child/@plain"), "val9");
    EXPECT_EQ(eval_string(doc, "number(//child/@plain/substring-after(., 'val'))"),
              "9");
    leptris_document_free(doc);
}

/* Attribute, namespace and synthetic-text nodes through the per-node
 * public reads: kind, name, value, and the parent step back to the
 * owning element. */
TEST(XPathSyntheticNodes, PerNodeReadsOnEverySyntheticKind) {
    churn_heap();
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = parse(kXml, &st);
    ASSERT_NE(doc, nullptr);

    struct Case {
        const char* expr;
        LeptrisXPathNodeKind kind;
        const char* name;
        const char* value;
    };
    const Case cases[] = {
        {"//child/@plain", LEPTRIS_XPATH_NODE_ATTRIBUTE, "plain", "val9"},
        {"//child/@p:k", LEPTRIS_XPATH_NODE_ATTRIBUTE, "p:k", "pv"},
        {"//child/namespace::p", LEPTRIS_XPATH_NODE_OTHER, "p", "urn:p"},
        {"//child/text()", LEPTRIS_XPATH_NODE_TEXT, nullptr, "text"},
    };
    for (const Case& c : cases) {
        LeptrisXPathResult r = leptris_xpath_eval(doc, nullptr, c.expr);
        ASSERT_NE(r, nullptr) << c.expr;
        ASSERT_EQ(leptris_xpath_result_count(r), 1u) << c.expr;
        EXPECT_EQ(leptris_xpath_result_node_kind(r, 0), c.kind) << c.expr;
        const char* n = leptris_xpath_result_node_name(r, 0);
        if (c.name) {
            ASSERT_NE(n, nullptr) << c.expr;
            EXPECT_STREQ(n, c.name) << c.expr;
        }
        const char* v = leptris_xpath_result_node_value(r, 0);
        ASSERT_NE(v, nullptr) << c.expr;
        EXPECT_STREQ(v, c.value) << c.expr;
        leptris_xpath_result_free(r);
    }

    /* The parent of every synthetic kind is the owning element. */
    EXPECT_EQ(eval_string(doc, "name(//child/@plain/..)"), "child");
    /* XPath 1.0 §5.4: the element is the parent of each of its
     * namespace nodes — elements never share namespace nodes, so
     * `..` from `//child/namespace::p` is `child` (the element whose
     * namespace axis it came from), not the ancestor that declared p
     * (#2499). */
    EXPECT_EQ(eval_string(doc, "name(//child/namespace::p/..)"), "child");
    EXPECT_EQ(eval_string(doc, "count(//child/@p:k/..)"), "1");

    leptris_document_free(doc);
}

/* The function library's no-argument forms read the CONTEXT node —
 * when the context is a synthetic attribute these classify by tag. */
TEST(XPathSyntheticNodes, ContextFormsOnAttributeNode) {
    churn_heap();
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = parse(kXml, &st);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_string(doc, "//child/@plain/local-name()"), "plain");
    EXPECT_EQ(eval_string(doc, "//child/@plain/name()"), "plain");
    EXPECT_EQ(eval_string(doc, "//child/@plain/string()"), "val9");
    EXPECT_EQ(eval_string(doc, "//child/@plain/string-length()"), "4");
    EXPECT_EQ(eval_string(doc, "//child/@p:k/local-name()"), "k");
    EXPECT_EQ(eval_string(doc, "//child/@p:k/namespace-uri()"), "urn:p");
    leptris_document_free(doc);
}

/* leptris_xpath_result_node_owner: the owner element of a synthetic
 * attribute/namespace node, for consumers that must resolve a
 * prefix against the owner's in-scope declarations (moxml#679: a
 * result-set attribute answers its namespace through the owner). */
TEST(XPathSyntheticNodes, ResultNodeOwnerAnswersOwnerElement) {
    churn_heap();
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = parse(kXml, &st);
    ASSERT_NE(doc, nullptr);

    /* The element from //child — the expected owner of its attrs. */
    LeptrisXPathResult er = leptris_xpath_eval(doc, nullptr, "//child");
    ASSERT_NE(er, nullptr);
    ASSERT_EQ(leptris_xpath_result_count(er), 1u);
    LeptrisElement child = leptris_xpath_result_get(er, 0);
    ASSERT_NE(child, nullptr);

    LeptrisXPathResult r = leptris_xpath_eval(doc, nullptr, "//child/@p:k");
    ASSERT_NE(r, nullptr);
    ASSERT_EQ(leptris_xpath_result_count(r), 1u);
    EXPECT_EQ(leptris_xpath_result_node_owner(r, 0), child);
    leptris_xpath_result_free(r);

    /* Exact moxml#679 expression (relative from root, wildcard @*). */
    LeptrisElement doc_root = leptris_document_root(doc);
    LeptrisXPathResult mr = leptris_xpath_eval(
        doc, doc_root, "*[local-name()='child']/@*[local-name()='k']");
    ASSERT_NE(mr, nullptr);
    ASSERT_EQ(leptris_xpath_result_count(mr), 1u);
    EXPECT_STREQ(leptris_xpath_result_node_name(mr, 0), "p:k");
    EXPECT_EQ(leptris_xpath_result_node_owner(mr, 0), child);
    leptris_xpath_result_free(mr);

    /* Namespace nodes: XPath 1.0 §5.4 — the owner is the element
     * whose namespace axis the node came from (//child), not the
     * ancestor that declared p (#2499). */
    LeptrisXPathResult nr = leptris_xpath_eval(doc, nullptr, "//child/namespace::p");
    ASSERT_NE(nr, nullptr);
    ASSERT_EQ(leptris_xpath_result_count(nr), 1u);
    LeptrisXPathResult rr = leptris_xpath_eval(doc, nullptr, "//root");
    ASSERT_NE(rr, nullptr);
    ASSERT_EQ(leptris_xpath_result_count(rr), 1u);
    LeptrisElement root = leptris_xpath_result_get(rr, 0);
    ASSERT_NE(root, child);
    EXPECT_EQ(leptris_xpath_result_node_owner(nr, 0), child);
    leptris_xpath_result_free(nr);
    leptris_xpath_result_free(rr);

    /* Element and text entries carry no owner face. */
    LeptrisXPathResult tr = leptris_xpath_eval(doc, nullptr, "//child/text()");
    ASSERT_NE(tr, nullptr);
    ASSERT_EQ(leptris_xpath_result_count(tr), 1u);
    EXPECT_EQ(leptris_xpath_result_node_owner(tr, 0), nullptr);
    leptris_xpath_result_free(tr);
    EXPECT_EQ(leptris_xpath_result_node_owner(er, 0), nullptr);
    leptris_xpath_result_free(er);

    /* Out-of-range and non-nodeset results answer NULL, like the
     * other per-node reads. */
    LeptrisXPathResult a = leptris_xpath_eval(doc, nullptr, "//child/@plain");
    ASSERT_NE(a, nullptr);
    EXPECT_EQ(leptris_xpath_result_node_owner(a, 99), nullptr);
    leptris_xpath_result_free(a);
    LeptrisXPathResult s = leptris_xpath_eval(doc, nullptr, "count(//child)");
    ASSERT_NE(s, nullptr);
    EXPECT_EQ(leptris_xpath_result_node_owner(s, 0), nullptr);
    leptris_xpath_result_free(s);

    leptris_document_free(doc);
}

/* XPath 1.0 node identity: a node-set is a set, and a namespace node
 * belongs to the element whose axis it came from — the union of two
 * axis evaluations yields the node once. The W3C Exc-C14N suite's
 * `count(parent::node()/namespace::* | self::node())` idiom relies on
 * it (#2499). */
TEST(XPathSyntheticNodes, SyntheticNodeUnionIdentity) {
    churn_heap();
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = parse(kXml, &st);
    ASSERT_NE(doc, nullptr);
    /* child's in-scope namespaces: p (inherited from root) + xml. */
    EXPECT_EQ(eval_string(doc, "count(//child/namespace::*)"), "2");
    EXPECT_EQ(eval_string(doc,
                         "count(//child/namespace::p | //child/namespace::p)"),
              "1");
    EXPECT_EQ(eval_string(doc,
                         "count(//child/namespace::* | //child/namespace::*)"),
              "2");
    /* An attribute node is the same node across two evaluations. */
    EXPECT_EQ(eval_string(doc, "count(//child/@p:k | //child/@p:k)"), "1");
    leptris_document_free(doc);
}

} // namespace
