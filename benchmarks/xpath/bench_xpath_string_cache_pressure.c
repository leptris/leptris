/* benchmarks/xpath/bench_xpath_string_cache_pressure.c — string-API
 * XPath eval vs AST-cache pressure canary (#2476).
 *
 * The string API (leptris_xpath_eval, leptris_xpath_eval_ns, ...)
 * hashes its expression, probes the process-wide AST cache, and on a
 * miss parses + compiles it. The cache was a fixed 16-slot
 * open-addressed table: any working set with more than 16 distinct
 * expressions thrashed every slot, so every eval missed, re-parsed
 * and re-compiled — a ~9.4x per-eval cliff vs an 8-expression
 * working set that stays resident.
 *
 * Protocol: per-eval PROCESS CPU time (wall clock is garbage on a
 * loaded runner), best-of-7, cycling a working set of N distinct
 * expressions after one warm-up pass. Both N=8 and N=40 run in this
 * one process back to back, so the RATIO is the signal.
 *
 * Gate: ratio (40 / 8) > 2.0 fails. The pre-fix engine measured
 * ~9.4x here; with the growable LRU cache it measures ~1.0x.
 *
 * usage: bench_xpath_string_cache_pressure
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "leptris.h"
#include "utils.h"
#include "bench_time.h"  /* bench_cpu_us */

#define REPS 7
#define GATE 2.0
#define ITERS 20000
#define SET_SMALL 8
#define SET_LARGE 40

static const char* DOC =
    "<root><item id='0'>a</item><item id='1'>b</item>"
    "<item id='2'>c</item><item id='3'>d</item></root>";

static void make_expr(char* buf, size_t cap, int i) {
    snprintf(buf, cap, "count(//item[@id='%d'])", i);
}

/* Per-eval CPU microseconds over a working set of `n` distinct
 * expressions, best of REPS. One warm-up pass takes every distinct
 * expression through the string API once. */
static double per_eval_us(LeptrisDocument doc, int n) {
    char (*exprs)[64] = (char (*)[64])calloc((size_t)n, sizeof(*exprs));
    if (!exprs) return -1.0;
    for (int i = 0; i < n; i++) make_expr(exprs[i], sizeof exprs[i], i);

    /* Warm-up: first evaluation of each expression parses + compiles. */
    for (int i = 0; i < n; i++) {
        LeptrisXPathResult r = leptris_xpath_eval(doc, NULL, exprs[i]);
        if (!r) { free(exprs); return -1.0; }
        leptris_xpath_result_free(r);
    }

    double best = 1e18;
    for (int rep = 0; rep < REPS; rep++) {
        double t0 = bench_cpu_us();
        for (int it = 0; it < ITERS; it++) {
            LeptrisXPathResult r =
                leptris_xpath_eval(doc, NULL, exprs[it % n]);
            if (!r) { free(exprs); return -1.0; }
            leptris_xpath_result_free(r);
        }
        double per = (bench_cpu_us() - t0) / (double)ITERS;
        if (per < best) best = per;
    }
    free(exprs);
    return best;
}

int main(void) {
    LeptrisDocument doc =
        leptris_parse_string(DOC, strlen(DOC), NULL);
    if (!doc) {
        printf("setup failed\n");
        return 1;
    }

    double small = per_eval_us(doc, SET_SMALL);
    double large = per_eval_us(doc, SET_LARGE);
    if (small <= 0.0 || large <= 0.0) {
        printf("eval failed\n");
        leptris_document_free(doc);
        return 1;
    }
    double ratio = large / small;

    printf("xpath string cache pressure (%d vs %d distinct expressions)\n",
           SET_SMALL, SET_LARGE);
    printf("  %3d-expr working set: %8.3f us/eval (best of %d)\n",
           SET_SMALL, small, REPS);
    printf("  %3d-expr working set: %8.3f us/eval (best of %d)\n",
           SET_LARGE, large, REPS);
    printf("  pressure ratio:       %8.2fx (gate %.1fx)\n", ratio, GATE);

    leptris_document_free(doc);
    if (ratio > GATE) {
        printf("FAIL: per-eval cost grew %.2fx with %d distinct expressions — "
               "the string path is thrashing its AST cache (#2476)\n",
               ratio, SET_LARGE);
        return 1;
    }
    return 0;
}
