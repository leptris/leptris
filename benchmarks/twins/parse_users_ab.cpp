/* parse_users_ab.cpp — the serialbench `users` PARSE op, paired
 * same-process A/B (leptris#2279).
 *
 * The canonical serialbench medium.xml: 1000 users x (3 text children +
 * nested profile (2 text + nested preferences with 2 text)), one id
 * attribute per user, pretty-printed whitespace between every element —
 * 10,001 elements, ~13,000 whitespace-only text nodes, 306,805 bytes.
 * Carried byte-identical (sha256 008777897407f88e...) as
 * benchmarks/fixtures/serialbench_users_medium.xml; the referee's copy
 * lives in the serialbench/fixtures repository. This is the
 * element-heavy + whitespace-node shape, not the attr-heavy one.
 *
 * The same-tree law (benchmarks/README.md): pugixml parses with
 * parse_default | parse_ws_pcdata so both engines build the same DOM.
 *
 * Protocol: min-of-N per round (default 30), leptris and pugixml
 * interleaved L/P so drift hits both sides, R rounds (default 3); the
 * verdict is the ratio on the cross-round minima. Prints the node count
 * each engine built once, so a tree-shape mismatch cannot hide.
 *
 *   bench_parse_users_ab [fixture-path]
 *   LEPTRIS_BENCH_ITERS=30 LEPTRIS_BENCH_ROUNDS=3 bench_parse_users_ab
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>
#include <vector>
#include "../common/bench_time.h"
#include "leptris.h"
#include "leptris/xpath/xpath.h"
#ifdef HAVE_PUGIXML
#include "pugixml.hpp"
using namespace pugi;
#endif

#ifndef LEPTRIS_USERS_FIXTURE
#define LEPTRIS_USERS_FIXTURE "fixtures/serialbench_users_medium.xml"
#endif

static char* slurp(const char* path, size_t* len) {
    FILE* f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "cannot open %s\n", path);
        return NULL;
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* b = (char*)malloc((size_t)n + 1);
    if (!b || fread(b, 1, (size_t)n, f) != (size_t)n) {
        fprintf(stderr, "cannot read %s\n", path);
        fclose(f);
        free(b);
        return NULL;
    }
    b[n] = 0;
    fclose(f);
    *len = (size_t)n;
    return b;
}

static void run_leptris(const char* data, size_t len) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument d = leptris_parse_string(data, len, &st);
    if (!d) { fprintf(stderr, "leptris: PARSE FAILED\n"); exit(2); }
    leptris_document_free(d);
}

#ifdef HAVE_PUGIXML
static void run_pugixml(const char* data, size_t len) {
    xml_document doc;
    xml_parse_result r = doc.load_buffer(data, len,
                                         parse_default | parse_ws_pcdata);
    if (!r) { fprintf(stderr, "pugixml: PARSE FAILED\n"); exit(2); }
}

static size_t pugi_count_nodes(const xml_node& n) {
    size_t c = 1;
    for (xml_node cld = n.first_child(); cld; cld = cld.next_sibling())
        c += pugi_count_nodes(cld);
    return c;
}
#endif

static size_t leptris_count_nodes(const char* data, size_t len) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument d = leptris_parse_string(data, len, &st);
    if (!d) return 0;
    LeptrisXPathResult r = leptris_xpath_eval(d, NULL, "count(//node())");
    size_t n = (size_t)leptris_xpath_result_number(r);
    leptris_xpath_result_free(r);
    leptris_document_free(d);
    return n;
}

static double min_of(int iters, void (*fn)(const char*, size_t),
                     const char* data, size_t len) {
    fn(data, len);  /* warm */
    std::vector<double> t;
    t.reserve((size_t)iters);
    for (int i = 0; i < iters; i++) {
        double t0 = bench_wall_us();
        fn(data, len);
        t.push_back(bench_wall_us() - t0);
    }
    std::sort(t.begin(), t.end());
    return t.front();
}

int main(int argc, char** argv) {
    const char* path = argc > 1 ? argv[1] : LEPTRIS_USERS_FIXTURE;
    const char* iters_env = getenv("LEPTRIS_BENCH_ITERS");
    const char* rounds_env = getenv("LEPTRIS_BENCH_ROUNDS");
    int iters = iters_env ? atoi(iters_env) : 30;
    int rounds = rounds_env ? atoi(rounds_env) : 3;

    size_t len = 0;
    char* data = slurp(path, &len);
    if (!data) return 2;

    printf("users PARSE op (leptris#2279) — %s: %zu bytes, min-of-%d, "
           "%d interleaved rounds; pugixml at ws_pcdata parity\n",
           path, len, iters, rounds);
    size_t ln = leptris_count_nodes(data, len);
#ifdef HAVE_PUGIXML
    {
        xml_document doc;
        doc.load_buffer(data, len, parse_default | parse_ws_pcdata);
        printf("tree check: leptris //node()=%zu  pugixml nodes=%zu\n",
               ln, pugi_count_nodes(doc) - 1);   /* minus the document node */
    }
#else
    printf("tree check: leptris //node()=%zu  (pugixml not built in)\n", ln);
#endif

    double best_l = 1e18, best_p = 1e18;
    for (int r = 0; r < rounds; r++) {
        double l = min_of(iters, run_leptris, data, len);
#ifdef HAVE_PUGIXML
        double p = min_of(iters, run_pugixml, data, len);
        printf("round %d: leptris %8.1f us (%7.0f ips)   pugixml %8.1f us "
               "(%7.0f ips)   ratio %.3fx\n",
               r, l, 1e6 / l, p, 1e6 / p, l / p);
        if (p < best_p) best_p = p;
#else
        printf("round %d: leptris %8.1f us (%7.0f ips)\n", r, l, 1e6 / l);
#endif
        if (l < best_l) best_l = l;
    }
#ifdef HAVE_PUGIXML
    printf("VERDICT (cross-round minima): leptris %.1f us / pugixml %.1f us "
           "= %.3fx  (%.0f vs %.0f ips)\n",
           best_l, best_p, best_l / best_p, 1e6 / best_l, 1e6 / best_p);
#endif
    free(data);
    return 0;
}
