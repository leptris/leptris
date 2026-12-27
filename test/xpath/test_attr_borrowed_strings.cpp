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
 *   3. Borrows come only from documents that OUTLIVE the evaluation:
 *      an eval-owned document (ctx->owned_docs — XQuery constructors,
 *      fn:doc) dies at context cleanup, which runs BEFORE XQuery
 *      publishes, so its attributes get owned copies instead.
 */

#include <gtest/gtest.h>

#include "leptris.h"
#include "leptris/xquery/xquery.h"

#include "../leptris/leptris_internal.h"
#include "../leptris/xpath/evaluator.h"
#include "../leptris/xpath/evaluator_internal.h"

#include <cstdlib>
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

/* #2486 (ASAN, XQueryCtors.CtorFollowedByPathStep): an EVAL-OWNED
 * document — an XQuery constructor's document{...} lives in the
 * evaluation context's owned_docs and is freed by
 * xpath_context_cleanup, BEFORE xq_eval_impl publishes the result.
 * Attribute nodes taken from it must carry owned copies: a borrow
 * would be read by xpath_result_publish after the free (heap-use-
 * after-free in leptris_strdup from synth_attr_materialize). Under
 * ASAN this is the falsifiable check; the plain-name and
 * entity-bearing value shapes are both exercised. */
TEST(XPathAttrBorrowedStrings, EvalOwnedDocumentAttributeIsNotBorrowed) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string("<e/>", 4, &st);
    ASSERT_NE(doc, nullptr);
    const char* cases[] = {
        "document{<a x=\"1\"/>}/a/@x",
        "document{<a x=\"&#49;\"/>}/a/@x",
    };
    for (const char* q : cases) {
        LeptrisXQuery xq = leptris_xquery_parse(q, std::strlen(q));
        ASSERT_NE(xq, nullptr) << q;
        LeptrisXPathResult r = leptris_xquery_eval(xq, doc, nullptr);
        ASSERT_NE(r, nullptr) << q;
        ASSERT_EQ(leptris_xpath_result_count(r), 1u) << q;
        EXPECT_STREQ(leptris_xpath_result_node_name(r, 0), "x");
        EXPECT_STREQ(leptris_xpath_result_node_value(r, 0), "1");
        leptris_xpath_result_free(r);
        leptris_xquery_free(xq);
    }
    leptris_document_free(doc);
}

/* The guard itself: a synthetic attribute may borrow only from a
 * document that outlives the evaluation. Documents in the context's
 * owned_docs set (XQuery constructors, fn:doc) are rejected; the
 * context document and the no-owned-docs fast path are allowed. */
TEST(XPathAttrBorrowedStrings, BorrowGuardRejectsEvalOwnedDocuments) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument docA = leptris_parse_string("<a/>", 3, &st);
    LeptrisDocument docB = leptris_parse_string("<b/>", 3, &st);
    ASSERT_NE(docA, nullptr);
    ASSERT_NE(docB, nullptr);
    LeptrisElement rootA = leptris_document_root(docA);
    LeptrisElement rootB = leptris_document_root(docB);
    ASSERT_NE(rootA, nullptr);
    ASSERT_NE(rootB, nullptr);

    XPathContext ctx;
    std::memset(&ctx, 0, sizeof(ctx));
    xpath_context_init(&ctx, docA, rootA);

    /* No owned docs: borrow is allowed (the common path). */
    EXPECT_EQ(xpath_attr_borrow_allowed(&ctx, rootA), 1);
    EXPECT_EQ(xpath_attr_borrow_allowed(nullptr, rootA), 1);

    /* docB joins the eval's owned-doc set: its attributes must NOT
     * borrow (cleanup frees docB before publish); docA still may. */
    ctx.owned_docs = (struct leptris_document**)
        std::malloc(sizeof(*ctx.owned_docs));
    ASSERT_NE(ctx.owned_docs, nullptr);
    ctx.owned_docs[0] = (struct leptris_document*)docB;
    ctx.n_owned_docs = 1;
    EXPECT_EQ(xpath_attr_borrow_allowed(&ctx, rootB), 0);
    EXPECT_EQ(xpath_attr_borrow_allowed(&ctx, rootA), 1);

    /* Detach before cleanup — cleanup frees owned_docs entries; this
     * spec frees docB itself below. */
    ctx.n_owned_docs = 0;
    std::free(ctx.owned_docs);
    ctx.owned_docs = NULL;
    xpath_context_cleanup(&ctx);
    leptris_document_free(docA);
    leptris_document_free(docB);
}

}  // namespace
