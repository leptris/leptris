/* Scoped RTF ownership memory regression: a template whose local
 * xsl:variable has a content-value (an RTF fragment document) is
 * invoked once per source item. Each fragment document must be freed
 * when its frame pops, not accumulated on the exec's RTF chain until
 * the transform ends. 12k invocations previously retained ~470 MiB
 * of fragment pools; scoped release keeps the peak-RSS delta small.
 *
 * The bound uses getrusage(RUSAGE_SELF) and skips on builds where
 * peak-RSS bounds are not meaningful (Debug / ASAN / TSAN / Windows),
 * matching test_xslt_streaming_memory.cpp. */
#include <gtest/gtest.h>
#include <cstdio>
#include <cstring>
#include <string>

extern "C" {
#include "leptris.h"
#include "leptris/error.h"
}

#if defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define LEPT_MEM_SANITIZED 1
#endif
#endif
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#ifndef LEPT_MEM_SANITIZED
#define LEPT_MEM_SANITIZED 1
#endif
#endif

#ifdef _WIN32
#include <process.h>
#else
#include <sys/resource.h>
#include <unistd.h>
#endif

namespace {

const int kItems = 12000;
const unsigned long long kRtfPeakRssBound = 64ull * 1024ull * 1024ull;

bool memory_bounds_supported(std::string* why) {
#ifdef _WIN32
    *why = "getrusage peak RSS is not available on Windows";
    return false;
#else
#ifdef LEPT_MEM_SANITIZED
    *why = "peak RSS bounds are unreliable under ASAN/TSAN";
    return false;
#endif
#ifndef NDEBUG
    *why = "peak RSS bounds require an optimized (NDEBUG) build";
    return false;
#endif
    return true;
#endif
}

#ifndef _WIN32
unsigned long long peak_rss_bytes() {
    struct rusage ru;
    if (getrusage(RUSAGE_SELF, &ru) != 0) return 0;
#if defined(__APPLE__)
    return (unsigned long long)ru.ru_maxrss;           /* bytes */
#else
    return (unsigned long long)ru.ru_maxrss * 1024ull; /* KiB -> bytes */
#endif
}
#else
unsigned long long peak_rss_bytes() { return 0; }
#endif

const char* kSheet =
    "<xsl:stylesheet "
    "xmlns:xsl='http://www.w3.org/1999/XSL/Transform' version='1.0'>"
    "<xsl:output method='xml'/>"
    "<xsl:template match='/'>"
    "<o><xsl:value-of select='count(root/item)'/></o>"
    "<xsl:for-each select='root/item'>"
    "<xsl:variable name='v'>"
    "<a id='{position()}'><b><xsl:value-of select='.'/></b></a>"
    "</xsl:variable>"
    "</xsl:for-each>"
    "</xsl:template>"
    "</xsl:stylesheet>";

std::string make_source() {
    std::string xml;
    xml.reserve((size_t)kItems * 28 + 32);
    xml += "<root>";
    for (int i = 0; i < kItems; i++) {
        xml += "<item>payload-value</item>";
    }
    xml += "</root>";
    return xml;
}

}  // namespace

TEST(XsltRtfMemory, LocalContentVariableFragmentsReleasedPerInvocation) {
    std::string why;
    if (!memory_bounds_supported(&why)) {
        GTEST_SKIP() << why;
    }
    std::string xml = make_source();
    LeptrisXslt x = leptris_xslt_parse(kSheet, strlen(kSheet));
    ASSERT_NE(x, nullptr) << leptris_last_error();

    /* Warm up parse/compile caches on a tiny document. */
    {
        const char* tiny = "<root><item>p</item></root>";
        LeptrisDocument d = leptris_parse_string(tiny, strlen(tiny), NULL);
        ASSERT_NE(d, nullptr);
        char* out = leptris_xslt_apply_string(x, d);
        ASSERT_NE(out, nullptr) << leptris_last_error();
        EXPECT_NE(std::string(out).find("<o>1</o>"), std::string::npos);
        leptris_free_string(out);
        leptris_document_free(d);
    }

    unsigned long long base = peak_rss_bytes();

    LeptrisDocument doc = leptris_parse_string(xml.c_str(), xml.size(), NULL);
    ASSERT_NE(doc, nullptr);
    char* out = leptris_xslt_apply_string(x, doc);
    unsigned long long peak = peak_rss_bytes();
    unsigned long long delta = peak > base ? peak - base : 0;

    printf("LEPTRTFMEM items=%d input_bytes=%zu peak_rss_before=%llu "
           "peak_rss_after=%llu delta_bytes=%llu\n",
           kItems, xml.size(), base, peak, delta);

    ASSERT_NE(out, nullptr) << leptris_last_error();
    EXPECT_NE(std::string(out).find("<o>12000</o>"), std::string::npos);
    leptris_free_string(out);
    leptris_document_free(doc);
    leptris_xslt_free(x);

    /* Scoped release: each iteration frees its fragment document, so
     * the peak stays far below the accumulated fragment pools. */
    EXPECT_LT(delta, kRtfPeakRssBound)
        << "local RTF variable peak RSS grew by " << delta
        << " bytes over " << kItems << " invocations";
}
