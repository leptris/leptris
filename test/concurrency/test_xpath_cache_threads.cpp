/* leptris-ruby#757: the XPath AST/bytecode cache is process-global
 * and must be correct under parallel Ruby Ractor workers (metanorma:
 * XSLT transforms and relaton document-order XPath on 3+ threads).
 *
 * Defect 1 — the owner-mode mutex skip. An XSLT transform claimed
 * the cache for its thread (xpath_ast_cache_owner_begin) and every
 * cache get/release inside the transform skipped the mutex. That is
 * only sound while ONE thread runs transforms; parallel workers all
 * ran in owner mode and raced on the 16 slots and the graveyard —
 * the crash surfaced in leptris_xpath_compiled_eval. TSan (the CI
 * tsan lane) reports this race before the fix.
 *
 * Defect 2 — the compiled-eval eviction UAF. compiled_eval_bc_pinned
 * stored its freshly compiled bytecode and THEN re-read the
 * canonical one; when a concurrent insert evicted the (pinned) entry
 * to the graveyard in between, store_bc freed the bytecode,
 * get_bc answered NULL, and the VM ran the freed pointer. The
 * eviction stress below drives 32 distinct expressions through the
 * 16-slot cache from every thread at once (ASAN catches the UAF). */
#include <gtest/gtest.h>
extern "C" {
#include "leptris.h"
}
#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

namespace {

const char* KXSL = "xmlns:xsl='http://www.w3.org/1999/XSL/Transform'";

const char* kDoc =
    "<r><item id='1'>a</item><item id='2'>b</item>"
    "<item id='3'>c</item></r>";

std::string make_sheet() {
    return std::string("<xsl:stylesheet ") + KXSL +
           " version='1.0'><xsl:template match='/'>"
           "<out><xsl:for-each select='//item'><e>"
           "<xsl:value-of select='@id'/>"
           "</e></xsl:for-each></out></xsl:template></xsl:stylesheet>";
}

/* More distinct expressions than the cache has slots (16): every
 * round evicts. The predicates are all true for the three items, so
 * every evaluation must answer exactly three nodes. */
const int kExpressions = 32;

std::string expression(int i) {
    char buf[128];
    std::snprintf(buf, sizeof(buf),
                  "//item[position() <= %d and @id != 'x%d']",
                  (i % 4) + 3, i);
    return buf;
}

}  // namespace

TEST(XPathCacheThreads, XsltTransformsAndCompiledEvalsShareTheCache) {
    const int kThreads = 4;
    std::atomic<int> failures{0};
    std::vector<std::thread> pool;
    for (int t = 0; t < kThreads; t++) {
        pool.emplace_back([t, &failures] {
            const bool transform_lane = (t % 2 == 0);
            LeptrisXslt x = nullptr;
            if (transform_lane) {
                std::string sheet = make_sheet();
                x = leptris_xslt_parse(sheet.c_str(), sheet.size());
                if (!x) { failures++; return; }
            }
            std::vector<LeptrisXPathCompiled> exprs;
            for (int i = 0; i < kExpressions; i++) {
                std::string e = expression(t * kExpressions + i);
                LeptrisXPathCompiled c = leptris_xpath_compile(e.c_str());
                if (!c) { failures++; break; }
                exprs.push_back(c);
            }
            for (int iter = 0; iter < 150 && failures == 0; iter++) {
                LeptrisDocument d =
                    leptris_parse_string(kDoc, std::strlen(kDoc), nullptr);
                if (!d) { failures++; break; }
                if (transform_lane) {
                    char* out = leptris_xslt_apply_string(x, d);
                    if (!out || std::strstr(out, "<e>3</e>") == nullptr)
                        failures++;
                    leptris_free_string(out);
                }
                if (!exprs.empty()) {
                    LeptrisXPathCompiled c = exprs[iter % exprs.size()];
                    LeptrisXPathResult r =
                        leptris_xpath_compiled_eval(c, d, nullptr);
                    if (!r) failures++;
                    else if (leptris_xpath_result_count(r) != 3u) failures++;
                    leptris_xpath_result_free(r);
                }
                leptris_document_free(d);
            }
            for (LeptrisXPathCompiled c : exprs)
                leptris_xpath_compiled_free(c);
            if (x) leptris_xslt_free(x);
            /* The per-thread XPath free lists and the synthetic-node
             * park ring have no portable TLS destructor: a worker
             * releases them before exiting (the README threading
             * contract; test_concurrency.cpp does the same). */
            leptris_thread_cleanup();
        });
    }
    for (std::thread& th : pool) th.join();
    EXPECT_EQ(failures.load(), 0);
    leptris_explicit_cleanup();
}

/* Defect 2 in isolation: no transform lane, every thread evaluates
 * the SAME 32 expressions through its own handles, so the slot for
 * any expression is evicted and re-inserted underneath the others'
 * compile windows. Every evaluation must still answer three nodes. */
TEST(XPathCacheThreads, CompiledEvalsSurviveConcurrentEvictions) {
    const int kThreads = 4;
    std::atomic<int> failures{0};
    std::vector<std::thread> pool;
    for (int t = 0; t < kThreads; t++) {
        pool.emplace_back([&failures] {
            std::vector<LeptrisXPathCompiled> exprs;
            for (int i = 0; i < kExpressions; i++) {
                std::string e = expression(i);
                LeptrisXPathCompiled c = leptris_xpath_compile(e.c_str());
                if (!c) { failures++; break; }
                exprs.push_back(c);
            }
            for (int iter = 0; iter < 400 && failures == 0; iter++) {
                LeptrisDocument d =
                    leptris_parse_string(kDoc, std::strlen(kDoc), nullptr);
                if (!d) { failures++; break; }
                LeptrisXPathCompiled c = exprs[iter % exprs.size()];
                LeptrisXPathResult r = leptris_xpath_compiled_eval(c, d, nullptr);
                if (!r) failures++;
                else if (leptris_xpath_result_count(r) != 3u) failures++;
                leptris_xpath_result_free(r);
                leptris_document_free(d);
            }
            for (LeptrisXPathCompiled c : exprs)
                leptris_xpath_compiled_free(c);
            leptris_thread_cleanup();   /* per-thread XPath caches */
        });
    }
    for (std::thread& th : pool) th.join();
    EXPECT_EQ(failures.load(), 0);
    leptris_explicit_cleanup();
}
