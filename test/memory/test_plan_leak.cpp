// test/memory/test_plan_leak.cpp — the #2246 leak-regression gate.
//
// The descriptor plan walk mints its whole result tree from a
// chunked bump arena (16KB chunks) and leptris_plan_result_free
// must release EVERY chunk the walk minted (the #1670 wholesale
// release). #2246: chunks prepended through any arena head other
// than the walk window's dp_cur_arena forked the chunk chain and
// became unreachable from the root's wholesale release — about one
// result tree leaked PER CALL:
//
//   - C loop (parse + walk + result_free per cycle), ~1MB doc:
//     6.86 MB/cycle RSS growth; leaks(1): 4766 leaked allocations,
//     100MB over 40 cycles.
//   - ruby binding Descriptor#plan_walk, same doc: 2.44 MB/cycle.
//   - python binding Plan#materialize (the fused path), smaller
//     plan: 0.62 MB/cycle.
//
// A leak this small per call is invisible in short tests but fatal
// to long-running consumers: the serialbench ruby xml legs OOM-killed
// 7-16GB Linux runners (glibc retains freed pages; macOS returns
// them — same growth, different visibility) from 2026-11-26.
//
// The gate: loop N walks / fused materializes / packed builds over
// a document whose result exceeds one arena chunk, with an explicit
// free per cycle, and bound the process's RSS growth per op.
//
//   pre-fix baseline: ~0.6-2 MB/op (scales with result size)
//   bound:            160 KB/op  (32MB total over 200 ops)
//   post-fix measured: flat after a few warm-up ops (allocator
//   pages are reused across cycles; leaks(1) reports 0 bytes).
//
// A per-cycle result sanity assert keeps the gate honest — it must
// not pass because the walk degenerated into binding nothing.

#include <gtest/gtest.h>

#include <cstring>
#include <string>
#include <vector>

#include <leptris.h>
#include <leptris/descriptor.h>

// House ASAN detect (test_arena.cpp pattern): under ASAN the RSS
// bound is meaningless — ASan's allocator retains every freed chunk
// in quarantine (measured ~300-550KB/op growth post-fix, pure
// allocator retention, zero ASan errors). The gate SKIPS the bound
// there and keeps the loops as memory-error exercises; the leak
// bound is proven on the normal build (where Linux CI's LSan also
// re-proves it — macOS ASan cannot run LSan).
#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#define PLAN_LEAK_TESTS_ASAN 1
#endif
#elif defined(__SANITIZE_ADDRESS__)
#define PLAN_LEAK_TESTS_ASAN 1
#endif

#if defined(__APPLE__)
#include <mach/mach.h>
#elif defined(__linux__)
#include <cstdio>
#endif

namespace {

// Current resident set in bytes; -1 when the platform has no
// reader (the gates GTEST_SKIP there — the OOM platforms this
// gate exists for, Linux glibc and macOS, are both covered).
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

// A document whose walk result comfortably exceeds one 16KB arena
// chunk (~1600 children -> ~0.5MB of result tree per walk).
std::string make_doc() {
    const std::string child = "<child id=\"a\">body text here</child>";
    std::string doc = "<root>";
    for (int i = 0; i < 1600; i++) doc += child;
    doc += "</root>";
    return doc;
}

// The plan both loops walk against: root ELEMENT, one COLLECTION
// child row binding every <child>.
LeptrisPlan build_plan(LeptrisStatus* st) {
    leptris_child_plan child_row;
    std::memset(&child_row, 0, sizeof(child_row));
    child_row.wire_name = "child";
    child_row.kind = LEPTRIS_PLAN_KIND_COLLECTION;
    child_row.type_tag = 7;
    child_row.child_plan_index = -1;

    leptris_element_plan plan;
    std::memset(&plan, 0, sizeof(plan));
    plan.element_name = "root";
    plan.child_count = 1;
    plan.child_plans = &child_row;

    leptris_plan_spec spec;
    std::memset(&spec, 0, sizeof(spec));
    spec.abi_version = leptris_plan_abi_version();
    spec.plan_count = 1;
    spec.plans = &plan;
    return leptris_plan_build(&spec, st);
}

// #2246 bound: growth per walk/materialize/build op must stay under
// 160KB (see the file comment for the measured baselines). Skipped
// under ASan (see the ASan note above) — the loops still run there
// as memory-error exercises.
const long kRssBoundPerOp = 160L * 1024L;
#ifdef PLAN_LEAK_TESTS_ASAN
const int kOps = 25;
#else
const int kOps = 200;
#endif
const int kWarmupOps = 5;

void expect_flat_rss(const char* what, long base, int ops) {
#ifdef PLAN_LEAK_TESTS_ASAN
    (void)what;
    (void)base;
    (void)ops;
    GTEST_SKIP() << "RSS bound skipped under ASan (allocator "
                    "retention dominates; see file comment)";
#else
    long end = rss_bytes();
    ASSERT_GT(base, 0);
    ASSERT_GT(end, 0);
    long growth = end - base;
    // Per-op bound with the total scaled by the actual op count.
    long bound = kRssBoundPerOp * static_cast<long>(ops);
    EXPECT_LT(growth, bound)
        << what << ": RSS grew " << (growth / 1024) << "KB over "
        << ops << " ops (" << (growth / ops / 1024)
        << "KB/op) — the pre-fix #2246 leak was ~0.6-2MB/op; the "
        << "bound is " << (kRssBoundPerOp / 1024) << "KB/op";
#endif
}

TEST(PlanWalkLeak, WholesaleArenaReleaseUnderRssBound) {
    if (rss_bytes() < 0) GTEST_SKIP() << "no RSS reader on this platform";
    LeptrisStatus st;
    LeptrisPlan plan = build_plan(&st);
    ASSERT_NE(plan, nullptr) << "status " << static_cast<int>(st);

    std::string doc = make_doc();
    LeptrisDocument d =
        leptris_parse_string(doc.data(), doc.size(), &st);
    ASSERT_NE(d, nullptr) << "status " << static_cast<int>(st);
    LeptrisElement root = leptris_document_root(d);
    ASSERT_NE(root, nullptr);

    // Warm-up: allocator page reuse settles after a few cycles.
    for (int i = 0; i < kWarmupOps; i++) {
        LeptrisPlanResult r =
            leptris_plan_walk(d, root, plan, &st);
        ASSERT_NE(r, nullptr) << "status " << static_cast<int>(st);
        // Sanity: the walk must keep binding (the COLLECTION row
        // emits exactly one collection value under the root).
        ASSERT_EQ(leptris_plan_value_count(r), 1u);
        LeptrisPlanResult coll = leptris_plan_value_at(r, 0);
        ASSERT_NE(coll, nullptr);
        ASSERT_GT(leptris_plan_value_count(coll), 1000u)
            << "walk stopped binding children";
        leptris_plan_result_free(r);
    }

    long base = rss_bytes();
    for (int i = 0; i < kOps; i++) {
        LeptrisPlanResult r =
            leptris_plan_walk(d, root, plan, &st);
        ASSERT_NE(r, nullptr) << "cycle " << i << " status "
                              << static_cast<int>(st);
        ASSERT_GT(leptris_plan_value_count(r), 0u);
        leptris_plan_result_free(r);
    }
    expect_flat_rss("plan_walk", base, kOps);

    leptris_plan_free(plan);
    leptris_document_free(d);
}

TEST(PlanMaterializeLeak, FusedPathWholesaleReleaseUnderRssBound) {
    if (rss_bytes() < 0) GTEST_SKIP() << "no RSS reader on this platform";
    LeptrisStatus st;
    LeptrisPlan plan = build_plan(&st);
    ASSERT_NE(plan, nullptr) << "status " << static_cast<int>(st);

    std::string doc = make_doc();

    // Warm-up (also proves the fused path frees its internally
    // created document: a leaked doc would show immediately).
    for (int i = 0; i < kWarmupOps; i++) {
        LeptrisPlanResult r = leptris_plan_materialize(
            doc.data(), doc.size(), plan, &st);
        ASSERT_NE(r, nullptr) << "status " << static_cast<int>(st);
        ASSERT_GT(leptris_plan_value_count(r), 0u);
        leptris_plan_result_free(r);
    }

    long base = rss_bytes();
    for (int i = 0; i < kOps; i++) {
        LeptrisPlanResult r = leptris_plan_materialize(
            doc.data(), doc.size(), plan, &st);
        ASSERT_NE(r, nullptr) << "cycle " << i << " status "
                              << static_cast<int>(st);
        ASSERT_GT(leptris_plan_value_count(r), 0u);
        leptris_plan_result_free(r);
    }
    expect_flat_rss("plan_materialize", base, kOps);

    leptris_plan_free(plan);
}

TEST(PlanBuildPackedLeak, OpsLaneWholesaleReleaseUnderRssBound) {
    if (rss_bytes() < 0) GTEST_SKIP() << "no RSS reader on this platform";
    LeptrisStatus st;
    LeptrisPlan plan = build_plan(&st);
    ASSERT_NE(plan, nullptr) << "status " << static_cast<int>(st);

    // One balanced program packed into the #1854 blob: root ELEMENT
    // + N scalars + END. The result rides the same window arena as
    // the walk lane. Layout per op: five native u32 (kind,
    // plan_index, row_index, name_len, value_len), then name bytes
    // + NUL (when named), then value bytes.
    const int kScalars = 2000;
    const std::string value(120, 'x');
    std::vector<uint8_t> blob;
    blob.reserve(static_cast<size_t>(kScalars) * (5 * 4 + value.size()));
    const auto put = [&blob](uint32_t v) {
        const uint8_t* p = reinterpret_cast<const uint8_t*>(&v);
        blob.insert(blob.end(), p, p + 4);
    };
    // root ELEMENT op (row_index = UINT32_MAX)
    put(1u); put(0u); put(UINT32_MAX); put(0u); put(0u);
    for (int i = 0; i < kScalars; i++) {
        put(0u);  // SCALAR
        put(0u);  // plan_index
        put(0u);  // row_index
        put(0u);  // name_len (unnamed)
        put(static_cast<uint32_t>(value.size()));
        blob.insert(blob.end(), value.begin(), value.end());
    }
    put(3u); put(0u); put(0u); put(0u); put(0u);  // END

    // Warm-up.
    for (int i = 0; i < kWarmupOps; i++) {
        LeptrisPlanResult r = leptris_plan_result_build_packed(
            plan, blob.data(), blob.size(), &st);
        ASSERT_NE(r, nullptr) << "status " << static_cast<int>(st);
        ASSERT_EQ(leptris_plan_value_count(r),
                  static_cast<size_t>(kScalars));
        leptris_plan_result_free(r);
    }

    long base = rss_bytes();
    for (int i = 0; i < kOps; i++) {
        LeptrisPlanResult r = leptris_plan_result_build_packed(
            plan, blob.data(), blob.size(), &st);
        ASSERT_NE(r, nullptr) << "cycle " << i << " status "
                              << static_cast<int>(st);
        ASSERT_EQ(leptris_plan_value_count(r),
                  static_cast<size_t>(kScalars));
        leptris_plan_result_free(r);
    }
    expect_flat_rss("plan_result_build_packed", base, kOps);

    leptris_plan_free(plan);
}

}  // namespace
