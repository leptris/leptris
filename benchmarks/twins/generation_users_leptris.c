/* generation_users_leptris.c — the leptris lane of serialbench's
 * `generation` op on the canonical users fixture (leptris#2279), paired
 * same-process with the pugixml lane in generation_users_pugixml.cpp
 * (which owns main()).
 *
 * Op definition — serialbench-c src/bench.c, run_format(), the
 * g_cur_op = "generation" BENCH over fixtures/medium.xml (3 warm-up +
 * 3 timed iterations on the referee; this twin takes min-of-N over 3
 * interleaved rounds instead — the referee's 3 iterations cannot resolve
 * a 1.9x gap on a shared runner):
 *
 *     LeptrisStatus st = LEPTRIS_OK;
 *     LeptrisDocument d = leptris_parse_string(data, len, &st);
 *     if (st == LEPTRIS_OK) {
 *         char *out = leptris_document_serialize(d, NULL);
 *         if (out) leptris_free_string(out);
 *     }
 *     leptris_document_free(d);
 *
 * leptris_document_serialize(d, NULL) is the compact default: no
 * re-indent (indent == 0), the declaration echoed, every whitespace
 * text node kept — the output is the input byte for byte
 * (gu_leptris_check, --check).
 *
 * Referee build (serialbench-c .github/workflows/benchmark.yml): the
 * engine is a STATIC libleptris.a built with LEPTRIS_ENABLE_LTO=OFF,
 * linked into a plain -O3 -DNDEBUG harness. generation_users.sh builds
 * the twin the same way — an LTO library measures a different engine
 * than the one the scoreboard prices.
 *
 * Build (from the repo root; see generation_users.sh):
 *   cc  -std=c11 -O3 -DNDEBUG -I src/include -c generation_users_leptris.c
 *   c++ -std=c++17 -O3 -DNDEBUG -I src/include -I benchmarks/common \
 *       gu_leptris.o generation_users_pugixml.cpp <libleptris.a> \
 *       <pugixml.o> <libutf8proc> -liconv */

#include "../common/bench_time.h"
#include <leptris.h>
#include "generation_users_fixture.h"

/* One iteration of a phase. `held` is the document parsed outside the
 * timer for SER (NULL for the phases that parse inside). Returns the
 * serialized length so a check can assert the op did real work. */
static size_t gu_leptris_once(const char* data, size_t len, int phase,
                              LeptrisDocument held) {
    size_t out_len = 0;
    if (phase == GU_PHASE_FREE) {
        leptris_document_free(held);
        return 0;
    }
    if (phase == GU_PHASE_SER) {
        char* out = leptris_document_serialize(held, NULL);
        if (out) {
            out_len = strlen(out);
            leptris_free_string(out);
        }
        return out_len;
    }
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument d = leptris_parse_string(data, len, &st);
    if (st == LEPTRIS_OK && phase == GU_PHASE_GEN) {
        char* out = leptris_document_serialize(d, NULL);
        if (out) {
            out_len = strlen(out);
            leptris_free_string(out);
        }
    }
    leptris_document_free(d);
    return out_len;
}

double gu_leptris_min(const char* data, size_t len, int phase, int iters) {
    double best = 1e18;
    LeptrisDocument held = NULL;
    if (phase == GU_PHASE_SER) {
        LeptrisStatus st = LEPTRIS_OK;
        held = leptris_parse_string(data, len, &st);
        if (!held) return -1.0;
    }
    for (int i = 0; i < iters + 1; i++) {   /* iteration 0 warms */
        LeptrisDocument d = held;
        if (phase == GU_PHASE_FREE) {
            LeptrisStatus st = LEPTRIS_OK;
            d = leptris_parse_string(data, len, &st);
            if (!d) return -1.0;
        }
        double t0 = bench_wall_us();
        gu_leptris_once(data, len, phase, d);
        double dt = bench_wall_us() - t0;
        if (i > 0 && dt < best) best = dt;
    }
    return best;
}

/* --check: one GEN iteration with the output captured. Returns 0 and
 * copies the serialization into `out` (NUL-terminated); nonzero on any
 * failure. The caller compares the bytes against the fixture. */
int gu_leptris_check(const char* data, size_t len, char* out, size_t cap,
                     size_t* out_len, long* element_count) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument d = leptris_parse_string(data, len, &st);
    if (!d || st != LEPTRIS_OK) return -1;
    *element_count = -1;
    LeptrisXPathResult r = leptris_xpath_eval(d, NULL, "//*");
    if (r) {
        *element_count = (long)leptris_xpath_result_count(r);
        leptris_xpath_result_free(r);
    }
    char* s = leptris_document_serialize(d, NULL);
    int rc = 0;
    if (!s) {
        rc = -2;
    } else {
        size_t n = strlen(s);
        *out_len = n;
        if (n + 1 > cap) rc = -3;
        else memcpy(out, s, n + 1);
        leptris_free_string(s);
    }
    leptris_document_free(d);
    return rc;
}
