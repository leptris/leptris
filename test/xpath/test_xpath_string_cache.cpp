// test/xpath/test_xpath_string_cache.cpp — #2476: the string-API XPath
// eval path must not thrash a fixed-size expression cache.
//
// Before the fix the process AST/bytecode cache had 16 open-addressed
// slots: a working set with more than 16 distinct expressions evicted
// every other entry on insert, so every eval missed, re-parsed and
// re-compiled (~9x per-eval cliff). These specs drive the STRING API
// through a >16-expression working set and assert the cache keeps the
// entries resident, carrying their compiled bytecode; they also cover
// LRU eviction with a pinned borrower (the graveyard path) and the
// namespace string entry point.

#include <gtest/gtest.h>
extern "C" {
#include "leptris.h"
#include "xpath_internal.h"
}
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

const char* kDoc =
    "<root><item id='0'>a</item><item id='1'>b</item>"
    "<item id='2'>c</item><item id='3'>d</item></root>";

std::string Expr(const char* tag, int i) {
    char buf[128];
    std::snprintf(buf, sizeof buf, "count(//item[@id='%s%d'])", tag, i);
    return buf;
}

/* Compiled bytecode must ride the cache entry after the first string
 * eval; returns 1 when the expression is a cache hit. */
int CacheHitWithBytecode(const std::string& expr, int* has_bc) {
    XPathCacheEntry ce;
    int hit = xpath_ast_cache_get(expr.c_str(), expr.size(), &ce);
    *has_bc = (hit && ce.bc != nullptr) ? 1 : 0;
    if (hit) xpath_ast_cache_release(ce.ast);
    return hit;
}

}  // namespace

TEST(XPathStringCache, FortyDistinctExpressionsStayResident) {
    LeptrisDocument doc = leptris_parse_string(kDoc, strlen(kDoc), nullptr);
    ASSERT_NE(doc, nullptr);

    const int kN = 40;  // 2.5x the pre-fix 16-slot table
    std::vector<std::string> exprs;
    for (int i = 0; i < kN; i++) exprs.push_back(Expr("resident-", i));

    for (const std::string& e : exprs) {
        LeptrisXPathResult r = leptris_xpath_eval(doc, nullptr, e.c_str());
        ASSERT_NE(r, nullptr) << e;
        EXPECT_DOUBLE_EQ(leptris_xpath_result_number(r), 0.0);
        leptris_xpath_result_free(r);
    }

    for (const std::string& e : exprs) {
        int has_bc = 0;
        ASSERT_EQ(1, CacheHitWithBytecode(e, &has_bc)) << e;
        EXPECT_EQ(1, has_bc) << "bytecode must be carried on the entry";
    }

    /* The second pass through the string API reuses the cached
     * bytecode and still answers correctly. */
    for (const std::string& e : exprs) {
        LeptrisXPathResult r = leptris_xpath_eval(doc, nullptr, e.c_str());
        ASSERT_NE(r, nullptr) << e;
        EXPECT_DOUBLE_EQ(leptris_xpath_result_number(r), 0.0);
        leptris_xpath_result_free(r);
    }

    leptris_document_free(doc);
}

TEST(XPathStringCache, EvictionKeepsServingAndPinsSurvive) {
    LeptrisDocument doc = leptris_parse_string(kDoc, strlen(kDoc), nullptr);
    ASSERT_NE(doc, nullptr);

    const std::string pinned = Expr("pinned-", 0);
    LeptrisXPathResult r = leptris_xpath_eval(doc, nullptr, pinned.c_str());
    ASSERT_NE(r, nullptr);
    leptris_xpath_result_free(r);

    /* Borrow a pin, then overflow the LRU cap with distinct
     * expressions. The pinned entry is the oldest and gets evicted to
     * the graveyard — it must stay alive until this release. */
    XPathCacheEntry pin;
    ASSERT_EQ(1, xpath_ast_cache_get(pinned.c_str(), pinned.size(), &pin));
    ASSERT_NE(pin.ast, nullptr);

    const int kChurn = 1100;  // > XPATH_AST_CACHE_MAX_ENTRIES (1024)
    for (int i = 0; i < kChurn; i++) {
        std::string e = Expr("churn-", i);
        LeptrisXPathResult rr = leptris_xpath_eval(doc, nullptr, e.c_str());
        ASSERT_NE(rr, nullptr) << e;
        EXPECT_DOUBLE_EQ(leptris_xpath_result_number(rr), 0.0);
        leptris_xpath_result_free(rr);
    }

    int has_bc = 0;
    EXPECT_EQ(0, CacheHitWithBytecode(pinned, &has_bc))
        << "the oldest entry is the LRU eviction victim";
    xpath_ast_cache_release(pin.ast);  /* frees the graveyard entry */

    /* The newest working set stays live, with its bytecode. */
    std::string recent = Expr("churn-", kChurn - 1);
    ASSERT_EQ(1, CacheHitWithBytecode(recent, &has_bc));
    EXPECT_EQ(1, has_bc);

    /* An evicted expression still evaluates correctly on re-entry. */
    r = leptris_xpath_eval(doc, nullptr, pinned.c_str());
    ASSERT_NE(r, nullptr);
    EXPECT_DOUBLE_EQ(leptris_xpath_result_number(r), 0.0);
    leptris_xpath_result_free(r);

    leptris_document_free(doc);
}

TEST(XPathStringCache, NsStringEvalUsesTheSameCache) {
    const char* xml =
        "<r xmlns:p='urn:test'><p:i id='0'>a</p:i>"
        "<p:i id='1'>b</p:i><p:i id='2'>c</p:i></r>";
    LeptrisDocument doc = leptris_parse_string(xml, strlen(xml), nullptr);
    ASSERT_NE(doc, nullptr);
    const char* flat[] = {"p", "urn:test"};
    LeptrisXPathNsSet ns = leptris_xpath_ns_set_new_from_pairs(flat, 1);
    ASSERT_NE(ns, nullptr);

    const int kN = 24;  // > the old 16 slots
    std::vector<std::string> exprs;
    for (int i = 0; i < kN; i++) {
        char buf[128];
        std::snprintf(buf, sizeof buf, "count(//p:i[@id='ns-%d'])", i);
        exprs.push_back(buf);
    }
    for (const std::string& e : exprs) {
        LeptrisXPathResult r = leptris_xpath_eval_ns(doc, nullptr,
                                                     e.c_str(), ns);
        ASSERT_NE(r, nullptr) << e;
        EXPECT_DOUBLE_EQ(leptris_xpath_result_number(r), 0.0);
        leptris_xpath_result_free(r);
    }
    for (const std::string& e : exprs) {
        int has_bc = 0;
        ASSERT_EQ(1, CacheHitWithBytecode(e, &has_bc)) << e;
        EXPECT_EQ(1, has_bc);
    }

    /* Namespace-aware evaluation still resolves prefixed tests. */
    LeptrisXPathResult r = leptris_xpath_eval_ns(
        doc, nullptr, "count(//p:i[@id='1'])", ns);
    ASSERT_NE(r, nullptr);
    EXPECT_DOUBLE_EQ(leptris_xpath_result_number(r), 1.0);
    leptris_xpath_result_free(r);

    leptris_xpath_ns_set_free(ns);
    leptris_document_free(doc);
}
