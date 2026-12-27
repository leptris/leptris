// test/memory/test_synth_graveyard.cpp — the #2265 leak-regression gate.
//
// The XPath synthetic-node dispose parking lot (8a19a0ba, v1.9.428)
// parked every disposed owned attr/ns/text node on a thread-local
// graveyard with NO ceiling, drained only at thread exit. Long-lived
// consumers never drain it, and the TLS root keeps it reachable —
// LSan and leaks(1) both report clean (the same blindness that
// masked #2246 behind darwin's probes).
//
// The serialbench ruby xml leg found the volume: the XSLT 3.0
// xsl:iterate param accumulation rebuilds the carried sequence
// every item, disposing the previous value's synthetic nodes each
// pass — O(n^2) disposals per transform. Measured on the harness's
// own medium fixture (users x1000) with the harness's own
// xslt30 stylesheet, ~190MB of nodes parked PER apply:
//
//   - container driver (ubuntu:24.04, O2, /proc/self/statm):
//     +938MB arena-used per benchmark block of 5 applies;
//     +~960MB per repeated leg; the 10k-record large fixture
//     OOMs a 7GB runner inside one apply.
//   - binding 1.9.385 (pre-428 engine): 46/46 legs green;
//     every engine >= 1.9.428 wave: dead ubuntu-x86/arm + windows.
//
// The fix (#2265) caps the graveyard: the newest SYNTH_PARK_CAP
// disposals stay parked (the alias shield, dispose contract
// unchanged); the entry that falls off the ring pays the pre-428
// real free.
//
// The gate: loop the exact leg face — parse, compile the xslt30
// stylesheet, apply, serialize, free per cycle — over the medium
// fixture and bound the RSS growth per op.
//
//   pre-fix:  ~190 MB/op  (O(n^2) parked synth nodes per apply)
//   bound:    512 KB/op
//   post-fix: flat after warm-up (the ring fills once, then
//             every dispose past the cap recycles the oldest slot;
//             glibc reuses the same pages immediately; macOS settles
//             over the first ~20 ops then holds).
//
// A per-cycle result sanity assert keeps the gate honest — the
// iterate must actually carry every label through xsl:next-iteration
// and complete with on-completion's count.

#include <gtest/gtest.h>

#include <cstring>
#include <string>

#include <leptris.h>

// House ASAN detect (test_plan_leak.cpp pattern): under ASAN the RSS
// bound is meaningless — ASan's allocator retains every freed chunk
// in quarantine. The gate SKIPS the bound there and keeps the loop
// as a memory-error exercise; the leak bound is proven on the normal
// build (Linux CI's LSan re-proves it).
#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#define SYNTH_GRAVEYARD_TESTS_ASAN 1
#endif
#elif defined(__SANITIZE_ADDRESS__)
#define SYNTH_GRAVEYARD_TESTS_ASAN 1
#endif

#if defined(__APPLE__)
#include <mach/mach.h>
#elif defined(__linux__)
#include <cstdio>
#endif

namespace {

// Current resident set in bytes; -1 when the platform has no reader
// (the gates GTEST_SKIP there — the OOM platforms this gate exists
// for, Linux glibc and macOS, are both covered).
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

// The serialbench harness's medium fixture: users x1000, each with
// the id attribute and the profile/preferences subtree.
std::string make_users_medium() {
    std::string doc = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<users>\n";
    char row[512];
    for (int i = 1; i <= 1000; i++) {
        std::snprintf(row, sizeof(row),
                      "  <user id=\"%d\">\n"
                      "    <name>User %d</name>\n"
                      "    <email>user%d@example.com</email>\n"
                      "    <created_at>2023-01-%02dT10:00:00Z</created_at>\n"
                      "    <profile>\n      <age>%d</age>\n"
                      "      <city>City %d</city>\n      <preferences>\n"
                      "        <theme>%s</theme>\n"
                      "        <notifications>%s</notifications>\n"
                      "      </preferences>\n    </profile>\n  </user>\n",
                      i, i, i, (i % 28) + 1, 20 + (i % 50), i % 100,
                      (i % 2 == 0) ? "dark" : "light",
                      (i % 3 == 0) ? "true" : "false");
        doc += row;
    }
    doc += "</users>\n";
    return doc;
}

// The serialbench harness's xslt30 stylesheet, verbatim: the
// xsl:iterate carries $labels through xsl:next-iteration and
// completes with on-completion's string-join + count.
const char* kXslt30Stylesheet =
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
    "<xsl:stylesheet xmlns:xsl=\"http://www.w3.org/1999/XSL/Transform\"\n"
    "                xmlns:xs=\"http://www.w3.org/2001/XMLSchema\"\n"
    "                exclude-result-prefixes=\"xs\"\n"
    "                version=\"3.0\">\n"
    "  <xsl:output method=\"xml\" indent=\"yes\"/>\n"
    "  <xsl:template match=\"/\">\n    <report30>\n"
    "      <xsl:iterate select=\"//user | //record | //database | //cache\">\n"
    "        <xsl:param name=\"labels\" as=\"xs:string*\" select=\"()\"/>\n"
    "        <xsl:on-completion>\n"
    "          <joined><xsl:value-of select=\"string-join($labels, ', ')\"/></joined>\n"
    "          <count><xsl:value-of select=\"count($labels)\"/></count>\n"
    "        </xsl:on-completion>\n"
    "        <xsl:variable name=\"label\" select=\"string((name, data/field1, ttl)[1])\"/>\n"
    "        <xsl:if test=\"$label != ''\">\n"
    "          <row kind=\"{local-name()}\" label=\"{upper-case($label)}\"/>\n"
    "        </xsl:if>\n"
    "        <xsl:next-iteration>\n"
    "          <xsl:with-param name=\"labels\" select=\"if ($label != '') then ($labels, $label) else $labels\"/>\n"
    "        </xsl:next-iteration>\n"
    "      </xsl:iterate>\n    </report30>\n  </xsl:template>\n"
    "</xsl:stylesheet>\n";

// One benchmark cycle: parse, compile the stylesheet (the ruby
// adapter compiles per call), apply, serialize, free everything.
void run_one_cycle(const std::string& xml) {
    LeptrisStatus st;
    LeptrisDocument doc =
        leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr) << "parse failed";
    LeptrisXslt xslt = leptris_xslt_parse(kXslt30Stylesheet,
                                          strlen(kXslt30Stylesheet));
    ASSERT_NE(xslt, nullptr) << "stylesheet compile failed";
    LeptrisDocument result = leptris_xslt_apply(xslt, doc);
    ASSERT_NE(result, nullptr) << "xslt30 apply failed";
    char* out = leptris_document_serialize(result, nullptr);
    ASSERT_NE(out, nullptr) << "serialize failed";
    // Sanity: the iterate carried all 1000 labels through
    // next-iteration and on-completion counted them.
    EXPECT_STRNE(std::strstr(out, "<count>1000</count>"), nullptr)
        << "iterate accumulation lost labels — the gate must not "
           "pass because the transform degenerated";
    EXPECT_STRNE(std::strstr(out, "<row kind=\"user\""), nullptr)
        << "iterate body produced no rows";
    leptris_free_string(out);
    leptris_document_free(result);
    leptris_document_free(doc);
    leptris_xslt_free(xslt);
}

// #2265 bound: growth per xslt30 apply must stay under 512KB. The
// pre-fix accumulation parked ~190MB per apply (fails ~370x over);
// post-fix the ring recycles and the growth is flat after warm-up —
// the measured window sits in the plateau on both glibc (flat
// immediately) and macOS (allocator settles over the first ~20 ops,
// ~110KB/op residual in the measured window).
const long kRssBoundPerOp = 512L * 1024L;
const int kWarmupOps = 8;
const int kMeasuredOps = 20;

}  // namespace

TEST(SynthGraveyard, Xslt30IterateAccumulationUnderRssBound) {
    if (rss_bytes() < 0) GTEST_SKIP() << "no RSS reader on this platform";
    std::string xml = make_users_medium();

    for (int i = 0; i < kWarmupOps; i++) {
        run_one_cycle(xml);
    }
    long base = rss_bytes();
    for (int i = 0; i < kMeasuredOps; i++) {
        run_one_cycle(xml);
    }
    long end = rss_bytes();
    long growth = end - base;
    long bound = kRssBoundPerOp * kMeasuredOps;
#if defined(SYNTH_GRAVEYARD_TESTS_ASAN)
    /* ASan quarantines freed chunks, so the RSS growth over the
     * measured window is allocator residue, not parked nodes — the
     * bound is meaningless here (same posture as
     * PredicateDroppedAttributeNodesAreReleased below; Linux CI's LSan
     * re-proves the leak). The loops above still ran: under ASan this
     * spec stays a memory-error exercise. */
    GTEST_SKIP() << "ASan quarantines freed chunks: the RSS bound is "
                    "meaningless here (loops ran as a memory-error "
                    "exercise)";
#endif
    /* Only an UPPER bound is asserted: the kernel/allocator may
     * legitimately return pages (ASan quarantine release, glibc
     * madvise) — a negative growth is not a failure (same posture as
     * PredicateDroppedAttributeNodesAreReleased below). */
    EXPECT_LT(growth, bound)
        << "RSS grew " << (growth / 1024) << "KB over "
        << kMeasuredOps << " xslt30 applies (" << (growth / 1024 / kMeasuredOps)
        << "KB/op) — the pre-fix #2265 accumulation parked ~190MB/op; "
        << "the bound is " << (kRssBoundPerOp / 1024) << "KB/op";
}

// ---- leptris#2305: nodes a predicate DROPS are released -------------------
// The classic (tree-walking) evaluator marked ownership of an axis
// result's synthetic attribute nodes on the STEP result — after the
// step's predicates had already run on the axis result. The in-place
// filter disposes a dropped node only for a set that owns it, so every
// @*[...] evaluation leaked each filtered-out attribute node (struct,
// name, value and URI copy). Linux CI's LSan found it through two specs
// that use the form. The VM's attribute axis marks its result before
// any predicate and never had the leak.
//
// One element with 50 attributes, 6000 evaluations of a predicate that
// drops every node: the unfixed leak measured 12.4MB over HALF that
// many evaluations (RSS, this machine); post-fix the dropped nodes park
// on the bounded ring (SYNTH_PARK_CAP = 4096, about 1MB) and are
// evicted from it, so growth is flat after warm-up. Only an UPPER bound
// is asserted: RSS may legitimately shrink under memory pressure, and a
// negative growth is not a failure.
TEST(SynthGraveyard, PredicateDroppedAttributeNodesAreReleased) {
    if (rss_bytes() < 0) GTEST_SKIP() << "no RSS reader on this platform";
#if defined(SYNTH_GRAVEYARD_TESTS_ASAN)
    GTEST_SKIP() << "ASan quarantines freed chunks: the RSS bound is "
                    "meaningless here (Linux CI's LSan re-proves the leak)";
#endif
    std::string xml = "<r";
    char attr[64];
    for (int i = 0; i < 50; i++) {
        std::snprintf(attr, sizeof(attr), " a%d=\"v%d\"", i, i);
        xml += attr;
    }
    xml += "/>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr) << "parse failed";

    /* name() over a predicate that drops every attribute: the empty
     * string, and exactly the path that leaked (a function evaluating
     * its argument through the tree-walking evaluator). */
    const char* expr = "name(/*/@*[name()='zzz'])";
    auto eval_once = [&]() -> bool {
        LeptrisXPathResult r = leptris_xpath_eval(doc, nullptr, expr);
        if (!r) return false;
        char* s = leptris_xpath_result_string(r);
        bool empty = (s != nullptr && s[0] == '\0');
        if (s) leptris_free_string(s);
        leptris_xpath_result_free(r);
        return empty;
    };

    const int kWarmup = 20;
    const int kMeasured = 6000;
    for (int i = 0; i < kWarmup; i++) ASSERT_TRUE(eval_once());
    long base = rss_bytes();
    for (int i = 0; i < kMeasured; i++) eval_once();
    long growth = rss_bytes() - base;
    const long kBound = 8L * 1024 * 1024;
    if (growth >= 0) {
        EXPECT_LT(growth, kBound)
            << "RSS grew " << (growth / 1024) << "KB over " << kMeasured
            << " evaluations of a predicate that drops 50 attribute nodes "
               "each — the unfixed leak measured 12.4MB over half that "
               "many; the post-fix steady state is the bounded park ring "
               "(~1MB)";
    }
    leptris_document_free(doc);
}
