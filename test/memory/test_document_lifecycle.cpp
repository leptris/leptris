// test/memory/test_document_lifecycle.cpp — the leptris-ruby#778
// batch-drop residency gate.
//
// A host that releases documents in BATCHES — every Ruby GC cycle, any
// pooled worker — used to creep RSS monotonically even though every
// allocation was freed. The mechanism: each parse owns one arena span
// (~100x its input size), the recycle tiers park at most a handful of
// small spans per thread, and everything beyond that went back to libc.
// Libc does not reuse or release freed 48KB+ spans promptly, so a batch
// drop left a fraction of a span per document resident forever:
//
//   darwin/arm64, 1.2 KB document (167 KB span), 200 documents/round:
//     standalone C loop, pre-fix: 1.2 MB -> 16.5 MB after 6 rounds,
//         38.9 MB after 20 (1000-document rounds: 110 MB) — with the
//         engine's LIVE allocations (public allocator hooks) back at 0
//         after every single round: nothing was leaked, it was resident.
//     plain-malloc control (same shape, no leptris): 1.1 MB -> 157 MB
//         with 1.2 MB in use — the residency is the allocator's.
//     mmap/munmap control (same shape): flat at 1.3 MB.
//     post-fix: flat at 1.7 MB (spans that cannot be parked munmap).
//   in this suite (see the bound comment below for the readings).
//
// The gate: parse a batch, release the whole batch, repeat, and bound
// RSS growth for the whole run. The eager shape (parse + free per
// document, the explicit-#free lane) is pinned too — it was always
// flat and must stay that way.

#include <gtest/gtest.h>

#include <cstring>
#include <string>
#include <vector>

#include <leptris.h>

// House sanitizer detect (test_arena.cpp pattern): ASan's allocator
// retains every freed chunk in quarantine, and TSan commits shadow
// pages for every page the process touches, so an RSS bound says
// nothing under either.
#if defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define LIFECYCLE_TESTS_SANITIZED 1
#endif
#elif defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define LIFECYCLE_TESTS_SANITIZED 1
#endif

#if defined(__APPLE__)
#include <mach/mach.h>
#elif defined(__linux__)
#include <cstdio>
#endif

namespace {

// Current resident set in bytes; -1 when the platform has no reader
// (the gate GTEST_SKIPs there — both platforms this gate exists for,
// Linux glibc and macOS, are covered).
long rss_bytes() {
#if defined(__APPLE__)
    mach_task_basic_info_data_t info;
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO,
                  reinterpret_cast<task_info_t>(&info),
                  &count) != KERN_SUCCESS)
        return -1;
    return static_cast<long>(info.resident_size);
#elif defined(__linux__)
    FILE* f = fopen("/proc/self/statm", "r");
    if (!f) return -1;
    long total = 0, resident = 0;
    if (fscanf(f, "%ld %ld", &total, &resident) != 2) resident = -1;
    fclose(f);
    return resident * 4096;
#else
    return -1;
#endif
}

// The issue's shape: ~1.2 KB of markup, 100 elements — a 167 KB span.
std::string make_doc() {
    std::string doc = "<root>";
    for (int i = 0; i < 50; i++) doc += "<p>hello <b>world</b></p>";
    doc += "</root>";
    return doc;
}

const int kBatch = 200;
#ifdef LIFECYCLE_TESTS_SANITIZED
const int kRounds = 3;
const int kEagerIters = 200;
#else
const int kRounds = 12;
const int kEagerIters = 20000;
#endif

// Measured in-suite on darwin/arm64 (RSS growth over the whole run):
//   batch       pre-fix 6.2-23.8 MB   post-fix 0 KB
//   mixed sizes pre-fix 1.2-3.3 MB    post-fix 32 KB
//   eager       pre-fix 0 KB          post-fix 0 KB  (always flat —
//               the explicit-#free lane the issue compared against)
// The bounds sit well under every pre-fix reading and far above the
// post-fix ones.
const long kRssBound = 2L * 1024L * 1024L;
const long kRssBoundMixed = 1L * 1024L * 1024L;

void parse_batch(const std::string& doc, std::vector<LeptrisDocument>& out) {
    for (int i = 0; i < kBatch; i++) {
        LeptrisStatus st = LEPTRIS_OK;
        out[static_cast<size_t>(i)] =
            leptris_parse_string(doc.data(), doc.size(), &st);
        ASSERT_NE(out[static_cast<size_t>(i)], nullptr)
            << "document " << i << " status " << static_cast<int>(st);
    }
}

void release_batch(std::vector<LeptrisDocument>& docs) {
    for (int i = 0; i < kBatch; i++) leptris_document_free(docs[static_cast<size_t>(i)]);
}

// The bound itself. House sanitizer handling (test_plan_leak.cpp
// pattern): ASan's allocator retains every freed chunk in quarantine
// and TSan's shadow pages stay resident, so an RSS reading says nothing
// under either — the loops above still run as memory-error exercises,
// the bound is proven on the normal build (Linux CI's LSan re-proves
// the release side).
void expect_bounded_rss(const char* what, long base, long bound) {
#ifdef LIFECYCLE_TESTS_SANITIZED
    (void)what;
    (void)base;
    (void)bound;
    GTEST_SKIP() << "RSS bound skipped under a sanitizer (allocator "
                    "retention / shadow pages dominate; see the file "
                    "comment)";
#else
    const long end = rss_bytes();
    ASSERT_GT(base, 0);
    ASSERT_GT(end, 0);
    EXPECT_LT(end - base, bound)
        << what << ": RSS grew " << ((end - base) / 1024) << "KB "
        << "(bound " << (bound / 1024) << "KB)";
#endif
}

} // namespace

TEST(DocumentLifecycle, BatchDropKeepsRssBounded) {
    if (rss_bytes() < 0) GTEST_SKIP() << "no RSS reader on this platform";
    const std::string doc = make_doc();
    std::vector<LeptrisDocument> docs(static_cast<size_t>(kBatch), nullptr);

    // Warm-up: the recycle tiers fill, the allocator settles.
    for (int i = 0; i < 2; i++) {
        parse_batch(doc, docs);
        release_batch(docs);
    }

    const long base = rss_bytes();
    for (int r = 0; r < kRounds; r++) {
        parse_batch(doc, docs);
        release_batch(docs);
    }
    // Pre-fix: 12.4MB over 12 rounds at this batch size (measured
    // darwin/arm64) — the spans went to libc instead of back to the OS.
    expect_bounded_rss("batch drop", base, kRssBound);
}

TEST(DocumentLifecycle, EagerFreeKeepsRssBounded) {
    if (rss_bytes() < 0) GTEST_SKIP() << "no RSS reader on this platform";
    const std::string doc = make_doc();

    for (int i = 0; i < 100; i++) {
        LeptrisDocument d =
            leptris_parse_string(doc.data(), doc.size(), nullptr);
        ASSERT_NE(d, nullptr);
        leptris_document_free(d);
    }

    const long base = rss_bytes();
    for (int i = 0; i < kEagerIters; i++) {
        LeptrisDocument d =
            leptris_parse_string(doc.data(), doc.size(), nullptr);
        ASSERT_NE(d, nullptr) << "iteration " << i;
        leptris_document_free(d);
    }
    expect_bounded_rss("eager parse/free", base, kRssBound);
}

// The drop face must not depend on the recycled span being reused:
// a batch whose documents all differ in size misses every exact-size
// park, so each span is taken direct and munmapped on release.
TEST(DocumentLifecycle, MixedSizeBatchDropKeepsRssBounded) {
    if (rss_bytes() < 0) GTEST_SKIP() << "no RSS reader on this platform";
    std::vector<std::string> shapes;
    for (int s = 0; s < 8; s++) {
        std::string doc = "<root>";
        const int reps = 3 + s * 7;
        for (int i = 0; i < reps; i++) doc += "<p>hello <b>world</b></p>";
        shapes.push_back(doc + "</root>");
    }

    for (int i = 0; i < 2; i++) {
        for (const std::string& doc : shapes) {
            std::vector<LeptrisDocument> docs(25, nullptr);
            for (int j = 0; j < 25; j++)
                docs[static_cast<size_t>(j)] =
                    leptris_parse_string(doc.data(), doc.size(), nullptr);
            for (int j = 0; j < 25; j++)
                leptris_document_free(docs[static_cast<size_t>(j)]);
        }
    }

    const long base = rss_bytes();
    for (int r = 0; r < kRounds; r++) {
        for (const std::string& doc : shapes) {
            std::vector<LeptrisDocument> docs(25, nullptr);
            for (int j = 0; j < 25; j++) {
                LeptrisStatus st = LEPTRIS_OK;
                docs[static_cast<size_t>(j)] =
                    leptris_parse_string(doc.data(), doc.size(), &st);
                ASSERT_NE(docs[static_cast<size_t>(j)], nullptr)
                    << "status " << static_cast<int>(st);
            }
            for (int j = 0; j < 25; j++)
                leptris_document_free(docs[static_cast<size_t>(j)]);
        }
    }
    expect_bounded_rss("mixed-size batch drop", base, kRssBoundMixed);
}
