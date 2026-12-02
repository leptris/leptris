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
    size_t memory_peak_kb;
    int applicable;
};

struct Library {
    std::string name;
    std::string version;
    std::vector<BenchResult> results;
    void add(const BenchResult& r) { results.push_back(r); }
};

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

    // Warm-up
    fn();

    std::vector<double> times;
    times.reserve(iterations);
    BenchCpuSplit cpu_before, cpu_after;
    bench_cpu_split_us(&cpu_before);
    size_t rss_before = bench_current_rss_kb();

    for (int i = 0; i < iterations; i++) {
        double t0 = bench_now_us();
        fn();
        times.push_back(bench_now_us() - t0);
    }

    bench_cpu_split_us(&cpu_after);
    size_t rss_after = bench_current_rss_kb();

    std::sort(times.begin(), times.end());
    r.latency_us_min = times.front();
    r.latency_us_median = times[times.size() / 2];
    r.cpu_user_ms = (cpu_after.user_us - cpu_before.user_us) / 1000.0;
    r.cpu_sys_ms = (cpu_after.sys_us - cpu_before.sys_us) / 1000.0;
    r.memory_peak_kb = rss_after > rss_before ? rss_after - rss_before : 0;
    r.throughput_mbs = (size_bytes > 0 && r.latency_us_min > 0.001)
        ? size_bytes / r.latency_us_min / 1000.0
        : 0.0;
    return r;
}

#endif /* LEPTRIS_BENCH_MATRIX_ROWS_H */
