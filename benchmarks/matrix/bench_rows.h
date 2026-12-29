// benchmarks/matrix/bench_rows.h — the harness core (result record,
// library accumulator, timing loop) shared by the bench_matrix
// translation units.
//
// Extracted from bench_matrix.cpp verbatim so the fused append row
// (bench_matrix_fused.cpp) can live in its own TU: the mutation rows
// are tight ~120 µs loops whose measured time swings double-digit
// percent with the link-layout/codegen dice of the TU they compile
// in — keeping each row family in its own TU keeps a new row's
// codegen from re-rolling the others' dice.
//
// Memory metric (#2536): `memory_peak_kb` is the row's peak resident
// set growth over the pre-row baseline, measured in a dedicated
// isolated child process (bench_matrix spawns one per row). RSS is
// the process high-water mark (ru_maxrss / PeakWorkingSetSize via the
// bench_time.h seam), so it is monotonic and pollution-free only when
// the row owns a fresh process: an in-process sample after other rows
// reports their high-water, which is why the old delta was mostly 0.
// The child takes the baseline right before the row's first call,
// after a tiny pre-warm parse has faulted the library's code pages,
// so the delta is the row's working set (document arena, output
// buffer, result set) rather than binary paging.
#ifndef LEPTRIS_BENCH_MATRIX_ROWS_H
#define LEPTRIS_BENCH_MATRIX_ROWS_H

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "../common/bench_time.h"

struct BenchResult {
    std::string id;
    std::string feature;
    std::string input;
    size_t size_bytes;
    int iterations;
    double latency_us_min;
    double latency_us_median;
    double throughput_mbs;       // 0 if not applicable
    double cpu_user_ms;
    double cpu_sys_ms;
    size_t memory_peak_kb;       // peak RSS growth over the pre-row baseline (KiB)
    size_t memory_rss_peak_kb;   // absolute process peak RSS high-water (KiB)
    size_t memory_baseline_kb;   // process high-water before the row ran (KiB)
    int memory_measured;         // 1 = isolated-process probe filled the fields
    int applicable;
};

struct Library {
    std::string name;
    std::string version;
    std::vector<BenchResult> results;
    void add(const BenchResult& r) { results.push_back(r); }
};

/* Probe-mode state, defined in bench_matrix.cpp.
 *   g_bench_row_filter: when non-NULL, run_bench executes ONLY the row
 *     whose id matches (every other row returns applicable=0). The
 *     isolated memory probe child uses it to run a single row.
 *   g_bench_probe_mode: when non-zero, run_bench records the RSS
 *     baseline before its warm-up call and the high-water after the
 *     iterations into the result's memory fields. */
extern const char* g_bench_row_filter;
extern int g_bench_probe_mode;

static inline double bench_now_us() {
    return bench_wall_us();
}

static inline size_t bench_current_rss_kb() {
    return (size_t)bench_rss_current_kb();
}

template<typename F>
BenchResult run_bench(const char* id, const char* feature, const char* input,
                      size_t size_bytes, int iterations, F&& fn) {
    BenchResult r = {};
    r.id = id;
    r.feature = feature;
    r.input = input;
    r.size_bytes = size_bytes;
    r.iterations = iterations;
    r.applicable = 1;

    if (g_bench_row_filter && strcmp(g_bench_row_filter, id) != 0) {
        r.applicable = 0;
        return r;
    }

    /* Probe mode: baseline BEFORE the warm-up — the warm-up is the
     * row's first real call and reaches the working-set peak. */
    size_t probe_baseline_kb = 0;
    if (g_bench_probe_mode)
        probe_baseline_kb = (size_t)bench_rss_peak_kb();

    // Warm-up
    fn();

    std::vector<double> times;
    times.reserve(iterations);
    BenchCpuSplit cpu_before, cpu_after;
    bench_cpu_split_us(&cpu_before);

    for (int i = 0; i < iterations; i++) {
        double t0 = bench_now_us();
        fn();
        times.push_back(bench_now_us() - t0);
    }

    bench_cpu_split_us(&cpu_after);

    std::sort(times.begin(), times.end());
    r.latency_us_min = times.front();
    r.latency_us_median = times[times.size() / 2];
    r.cpu_user_ms = (cpu_after.user_us - cpu_before.user_us) / 1000.0;
    r.cpu_sys_ms = (cpu_after.sys_us - cpu_before.sys_us) / 1000.0;
    if (g_bench_probe_mode) {
        size_t peak_kb = (size_t)bench_rss_peak_kb();
        r.memory_baseline_kb = probe_baseline_kb;
        r.memory_rss_peak_kb = peak_kb;
        r.memory_peak_kb =
            peak_kb > probe_baseline_kb ? peak_kb - probe_baseline_kb : 0;
        r.memory_measured = 1;
    }
    r.throughput_mbs = (size_bytes > 0 && r.latency_us_min > 0.001)
        ? size_bytes / r.latency_us_min / 1000.0
        : 0.0;
    return r;
}

#endif /* LEPTRIS_BENCH_MATRIX_ROWS_H */
