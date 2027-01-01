/* Streaming XSLT 3.0 slice S6 (#2684): bounded-memory residency spec.
 *
 * Generates a large XML source file (~32 MiB, streamed to disk in
 * chunks so the test itself stays lean), transforms it with
 * leptris_xslt_apply_stream_file() under a streamable stylesheet that
 * counts records in a streaming accumulator and writes a tiny summary,
 * and asserts that the peak-RSS delta measured with
 * getrusage(RUSAGE_SELF).ru_maxrss stays well under 16 MiB — a small
 * fraction of the input.
 *
 * A second spec compares against the one-shot DOM path on the same
 * file: leptris_parse_file + leptris_xslt_apply_string materializes
 * the whole tree (and the tree-path accumulator fold), so its peak
 * RSS delta exceeds the input size. Both specs skip on builds where
 * RSS bounds are not meaningful (Debug / ASAN / TSAN / Windows). */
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

/* 32 MiB source: big enough that a DOM-sized allocation regime is
 * unmistakable, small enough that the streamed pass completes in well
 * under a second in Release. The record payload keeps the event count
 * moderate (~130k records). */
const unsigned long long kInputTargetBytes = 32ull * 1024ull * 1024ull;
const unsigned long long kStreamPeakRssBound = 16ull * 1024ull * 1024ull;

struct Sink {
    std::string out;
};

size_t sink_write(void* ud, const char* data, size_t len) {
    Sink* s = (Sink*)ud;
    s->out.append(data, len);
    return len;
}

const char* kSheet =
    "<xsl:stylesheet "
    "xmlns:xsl='http://www.w3.org/1999/XSL/Transform' version='3.0'>"
    "<xsl:output omit-xml-declaration='yes'/>"
    "<xsl:mode streamable='yes' use-accumulators='stats'/>"
    "<xsl:accumulator name='stats' initial-value='0'>"
    "<xsl:accumulator-rule match='record' select='$value + 1'/>"
    "</xsl:accumulator>"
    "<xsl:template match='/'>"
    "<summary>"
    "<b><xsl:value-of select=\"accumulator-before('stats')\"/></b>"
    "<xsl:apply-templates select='records/record'/>"
    "<n><xsl:value-of select=\"accumulator-after('stats')\"/></n>"
    "</summary>"
    "</xsl:template>"
    "<xsl:template match='record'/>"
    "</xsl:stylesheet>";

/* DOM comparison sheet: the same summary/count result computed by the
 * tree path over a fully materialised DOM (count(/records/record)).
 * The tree-path accumulator fold is intentionally not used here — the
 * comparison isolates the DOM-residency cost of the one-shot path. */
const char* kDomSheet =
    "<xsl:stylesheet "
    "xmlns:xsl='http://www.w3.org/1999/XSL/Transform' version='3.0'>"
    "<xsl:output omit-xml-declaration='yes'/>"
    "<xsl:template match='/'>"
    "<summary><b>0</b><n>"
    "<xsl:value-of select='count(/records/record)'/>"
    "</n></summary>"
    "</xsl:template>"
    "</xsl:stylesheet>";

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

struct GeneratedInput {
    std::string path;
    size_t records;
    unsigned long long bytes;
};

long current_pid() {
#ifdef _WIN32
    return (long)_getpid();
#else
    return (long)getpid();
#endif
}

/* Write a <records> document of at least kInputTargetBytes to disk in
 * ~1 MiB chunks. Returns the record count and the exact file size. */
GeneratedInput generate_input(const char* tag) {
    GeneratedInput g;
    g.records = 0;
    g.bytes = 0;
    char path[160];
    snprintf(path, sizeof(path), "leptris_stream_mem_%s_%ld.xml", tag,
             current_pid());
    g.path = path;
    FILE* f = fopen(path, "wb");
    if (!f) return g;
    const char* head = "<records>\n";
    fwrite(head, 1, strlen(head), f);
    unsigned long long written = strlen(head);
    std::string buf;
    buf.reserve(1024 * 1024 + 512);
    std::string pad(160, 'x');
    char rec[512];
    while (written < kInputTargetBytes) {
        g.records++;
        int n = snprintf(rec, sizeof(rec),
                         "<record id=\"%zu\"><name>Record %zu</name>"
                         "<value>%zu</value><pad>%s</pad></record>\n",
                         g.records, g.records, g.records * 7,
                         pad.c_str());
        if (n <= 0 || (size_t)n >= sizeof(rec)) break;
        buf.append(rec, (size_t)n);
        written += (unsigned long long)n;
        if (buf.size() >= 1024 * 1024) {
            fwrite(buf.data(), 1, buf.size(), f);
            buf.clear();
        }
    }
    if (!buf.empty()) fwrite(buf.data(), 1, buf.size(), f);
    const char* tail = "</records>\n";
    fwrite(tail, 1, strlen(tail), f);
    written += strlen(tail);
    fclose(f);
    g.bytes = written;
    return g;
}

std::string expected_summary(size_t records) {
    char buf[128];
    snprintf(buf, sizeof(buf), "<summary><b>0</b><n>%zu</n></summary>",
             records);
    return std::string(buf);
}

}  // namespace

TEST(XsltStreamMemory, BoundedPeakRssOverLargeStreamFile) {
    std::string why;
    if (!memory_bounds_supported(&why)) {
        GTEST_SKIP() << why;
    }
    GeneratedInput in = generate_input("stream");
    ASSERT_FALSE(in.path.empty());
    ASSERT_GE(in.bytes, kInputTargetBytes);

    LeptrisXslt x = leptris_xslt_parse(kSheet, strlen(kSheet));
    ASSERT_NE(x, nullptr) << leptris_last_error();

    /* Warm up the library (compile caches, parser scratch, allocator
     * arenas) on a tiny source so the measured baseline reflects the
     * steady state, not one-time initialisation. */
    {
        const char* tiny = "<records><record id='1'/><record id='2'/></records>";
        Sink s;
        LeptrisXsltOutputStream os;
        os.write = sink_write;
        os.user_data = &s;
        char err[256] = "";
        ASSERT_EQ(leptris_xslt_apply_stream(x, tiny, strlen(tiny), &os,
                                            nullptr, err, sizeof(err)),
                  LEPTRIS_OK)
            << err;
        ASSERT_EQ(s.out, expected_summary(2));
    }

    unsigned long long base = peak_rss_bytes();

    Sink sink;
    LeptrisXsltOutputStream os;
    os.write = sink_write;
    os.user_data = &sink;
    LeptrisXsltStreamOptions opts;
    memset(&opts, 0, sizeof(opts));
    opts.struct_size = sizeof(opts);
    opts.output_chunk = 4096;
    char err[512] = "";
    LeptrisStatus st = leptris_xslt_apply_stream_file(x, in.path.c_str(),
                                                      &os, &opts, err,
                                                      sizeof(err));
    unsigned long long peak = peak_rss_bytes();
    unsigned long long delta = peak > base ? peak - base : 0;

    printf("LEPT30MEM stream input_bytes=%llu records=%zu "
           "peak_rss_before=%llu peak_rss_after=%llu delta_bytes=%llu\n",
           in.bytes, in.records, base, peak, delta);

    std::remove(in.path.c_str());
    leptris_xslt_free(x);

    ASSERT_EQ(st, LEPTRIS_OK) << err;
    EXPECT_EQ(sink.out, expected_summary(in.records));
    /* Bounded residency: the streamed walker keeps only O(depth +
     * accumulator state + output chunk + per-record capture) live. */
    EXPECT_LT(delta, kStreamPeakRssBound)
        << "stream peak RSS grew by " << delta << " bytes for a "
        << in.bytes << "-byte input";
    EXPECT_LT(delta, in.bytes / 2)
        << "stream peak RSS delta " << delta << " should be a small "
        << "fraction of the " << in.bytes << "-byte input";
}

TEST(XsltStreamMemory, OneShotDomPathResidencyExceedsStreaming) {
    std::string why;
    if (!memory_bounds_supported(&why)) {
        GTEST_SKIP() << why;
    }
    GeneratedInput in = generate_input("dom");
    ASSERT_FALSE(in.path.empty());
    ASSERT_GE(in.bytes, kInputTargetBytes);

    LeptrisXslt x = leptris_xslt_parse(kDomSheet, strlen(kDomSheet));
    ASSERT_NE(x, nullptr) << leptris_last_error();

    /* Warm-up on a tiny document through the DOM path. */
    {
        const char* tiny = "<records><record id='1'/></records>";
        LeptrisDocument d = leptris_parse_string(tiny, strlen(tiny), NULL);
        ASSERT_NE(d, nullptr);
        char* out = leptris_xslt_apply_string(x, d);
        ASSERT_NE(out, nullptr) << leptris_last_error();
        EXPECT_EQ(std::string(out), expected_summary(1));
        leptris_free_string(out);
        leptris_document_free(d);
    }

    unsigned long long base = peak_rss_bytes();

    LeptrisStatus pst = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_file(in.path.c_str(), &pst);
    ASSERT_NE(doc, nullptr) << "parse_file failed";
    char* out = leptris_xslt_apply_string(x, doc);
    std::string apply_err;
    if (!out)
        apply_err = leptris_last_error() ? leptris_last_error() : "";
    unsigned long long peak = peak_rss_bytes();
    unsigned long long delta = peak > base ? peak - base : 0;

    printf("LEPT30MEM dom input_bytes=%llu records=%zu peak_rss_before=%llu "
           "peak_rss_after=%llu delta_bytes=%llu\n",
           in.bytes, in.records, base, peak, delta);

    std::remove(in.path.c_str());
    leptris_document_free(doc);
    leptris_xslt_free(x);

    ASSERT_NE(out, nullptr) << apply_err;
    EXPECT_EQ(std::string(out), expected_summary(in.records));
    leptris_free_string(out);
    /* The DOM path materialises the full tree plus the tree-folded
     * accumulator state: its peak delta is larger than the input
     * itself, demonstrating the streaming advantage. */
    EXPECT_GT(delta, in.bytes)
        << "DOM peak RSS delta " << delta
        << " expected to exceed the input size " << in.bytes;
}
