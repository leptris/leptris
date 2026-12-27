/* benchmarks/xslt/bench_xslt_cache_pressure.c — transform-vs-cache-
 * pressure canary (#2460), on the canonical serialbench `xslt` op
 * (medium.xml + transform.xsl).
 *
 * The compiled-expression VM image used to live only inside the
 * process-wide 16-slot XPath AST cache, so an eval had to HIT a slot to
 * get a bytecode at all; a miss silently dropped the transform onto the
 * AST interpreter (~6x slower apply). Any process that evaluated more
 * than 16 distinct expressions in its lifetime pushed every LATER
 * transform permanently onto the interpreter — serialbench runs its
 * xslt leg after its xml leg, which is exactly how "leptris is 2.8x
 * behind libxslt" got published while the same op in a fresh process
 * measured 2.7x AHEAD.
 *
 * Protocol: apply-only PROCESS CPU time per op (wall clock is garbage
 * on a loaded runner), best-of-7, measured cold and then again after 64
 * distinct compiled expressions churn the cache. Both run in this one
 * process back to back, so the RATIO is the signal.
 *
 * Gate: ratio > 2.0 fails. The pre-fix engine measured 6.7x here; with
 * the handle-owned image it measures 1.0x.
 *
 * usage: bench_xslt_cache_pressure [fixture.xml]
 *   (the fixture defaults to the serialbench users medium document)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "leptris.h"
#include "utils.h"
#include "bench_time.h"  /* bench_cpu_us */

#ifndef XSLT_PRESSURE_FIXTURE
#define XSLT_PRESSURE_FIXTURE \
    "benchmarks/fixtures/serialbench_users_medium.xml"
#endif

#define REPS 7
#define GATE 2.0

/* The serialbench `xslt` op's stylesheet, verbatim. */
static const char* XSL =
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
    "<xsl:stylesheet xmlns:xsl=\"http://www.w3.org/1999/XSL/Transform\" "
    "version=\"1.0\">\n"
    "  <xsl:output method=\"xml\" indent=\"yes\"/>\n"
    "  <xsl:template match=\"/\">\n"
    "    <report>\n"
    "      <xsl:apply-templates select=\"//user | //record | //database "
    "| //cache\"/>\n"
    "      <total><xsl:value-of select=\"count(//user) + count(//record)\"/>"
    "</total>\n"
    "    </report>\n"
    "  </xsl:template>\n"
    "  <xsl:template match=\"user\">"
    "<row kind=\"user\" id=\"{@id}\" label=\"{name}\"/></xsl:template>\n"
    "  <xsl:template match=\"record\">"
    "<row kind=\"record\" id=\"{@id}\" label=\"{data/field1}\"/></xsl:template>\n"
    "  <xsl:template match=\"database\">"
    "<row kind=\"database\" label=\"{name}\"/></xsl:template>\n"
    "  <xsl:template match=\"cache\">"
    "<row kind=\"cache\" label=\"{ttl}\"/></xsl:template>\n"
    "</xsl:stylesheet>";

static char* read_file(const char* path, size_t* out_len) {
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long n = ftell(f);
    if (n < 0) { fclose(f); return NULL; }
    rewind(f);
    char* b = (char*)malloc((size_t)n + 1);
    if (!b) { fclose(f); return NULL; }
    if (fread(b, 1, (size_t)n, f) != (size_t)n) {
        free(b); fclose(f); return NULL;
    }
    b[n] = 0;
    fclose(f);
    if (out_len) *out_len = (size_t)n;
    return b;
}

/* apply-only per-op CPU ms, best of REPS. */
static double apply_ms(LeptrisXslt x, LeptrisDocument d, int iters) {
    double best = 1e18;
    for (int rep = 0; rep < REPS; rep++) {
        double t0 = bench_cpu_us();
        for (int i = 0; i < iters; i++) {
            LeptrisDocument out = leptris_xslt_apply(x, d);
            leptris_document_free(out);
        }
        double per = (bench_cpu_us() - t0) / (double)iters / 1000.0;
        if (per < best) best = per;
    }
    return best;
}

int main(int argc, char** argv) {
    const char* path = argc > 1 ? argv[1] : XSLT_PRESSURE_FIXTURE;
    size_t xml_len = 0;
    char* xml = read_file(path, &xml_len);
    if (!xml) {
        printf("cannot read %s\n", path);
        return 1;
    }

    LeptrisDocument d = leptris_parse_string(xml, xml_len, NULL);
    LeptrisXslt x = leptris_xslt_parse(XSL, strlen(XSL));
    free(xml);
    if (!d || !x) { printf("setup failed\n"); return 1; }

    double clean = apply_ms(x, d, 5);

    /* Churn the process AST cache: 64 distinct expressions, each
     * compiled and released — 4x the slot count, the way any
     * long-lived process (or serialbench's earlier legs) does. */
    char expr[96];
    for (int i = 0; i < 64; i++) {
        snprintf(expr, sizeof expr, "//user[@id='%d']/profile/city", i);
        LeptrisXPathCompiled c = leptris_xpath_compile(expr);
        leptris_xpath_compiled_free(c);
    }

    double pressured = apply_ms(x, d, 5);
    double ratio = pressured / clean;

    printf("xslt apply %s\n", path);
    printf("  cache clean:     %8.2f ms (best of %d)\n", clean, REPS);
    printf("  cache pressured: %8.2f ms (best of %d)\n", pressured, REPS);
    printf("  pressure ratio:  %8.2fx (gate %.1fx)\n", ratio, GATE);

    leptris_xslt_free(x);
    leptris_document_free(d);
    if (ratio > GATE) {
        printf("FAIL: the transform slowed %.2fx after cache pressure — "
               "compiled handles are losing their VM image (#2460)\n", ratio);
        return 1;
    }
    return 0;
}
