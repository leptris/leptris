/* benchmarks/xslt/bench_xslt_iterate_scaling.c — xsl:iterate sequence
 * threading scaling gate (#2475).
 *
 * An xsl:iterate that threads a growing xs:string* param through
 * xsl:next-iteration used to pay O(n^2) WORK beyond its own body:
 * every pass deep-copied the accumulated sequence two to three times
 * (the pushed param binding, the scratch varset materialization in
 * xslt_eval — rebuilt on every push/pop — and the variable lookup),
 * plus one xpath_nodeset_add per carried member for the
 * `($labels, $label)` concatenation. On the serialbench large fixture
 * (10000 records) the iteration body cost 23 ms while the iterate row
 * cost 914 ms.
 *
 * The engine's #1548 resource law applies: a sequence binding is
 * immutable, so a copy must SHARE the item array and materialize it
 * only on the first mutating add (copy-on-write), and the scratch
 * varset must stay valid across a push/pop that shadows nothing.
 *
 * Protocol: apply-only PROCESS CPU time per op (wall clock is garbage
 * on a loaded runner), best-of-REPS, measured on generated documents
 * of N and 2N records in this one process, plus a for-each twin of
 * the same body as the body-cost reference.
 *
 * Gates (both must hold):
 *   scaling  = t_iter(2N) / t_iter(N)  < 3.0   (linear ~2.0, the
 *                                              pre-fix quadratic ~4.0)
 *   overhead = t_iter(big) / t_body(big) <= 4.0 (the pre-fix engine
 *                                              measures ~40x here)
 *
 * usage: bench_xslt_iterate_scaling [records_for_the_big_row]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "leptris.h"
#include "bench_time.h"  /* bench_cpu_us */

#ifndef ITERATE_SCALING_BIG
#define ITERATE_SCALING_BIG 10000
#endif

#define REPS 5
#define GATE_SCALING 3.0
#define GATE_OVERHEAD 4.0

/* The serialbench `xslt30` op's stylesheet shape, verbatim in its
 * param threading: the accumulated sequence rides xsl:next-iteration
 * and on-completion reads it back. */
static const char* XSL_ITERATE =
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
    "<xsl:stylesheet xmlns:xsl=\"http://www.w3.org/1999/XSL/Transform\"\n"
    "                xmlns:xs=\"http://www.w3.org/2001/XMLSchema\"\n"
    "                exclude-result-prefixes=\"xs\"\n"
    "                version=\"3.0\">\n"
    "  <xsl:output method=\"xml\" indent=\"yes\"/>\n"
    "  <xsl:template match=\"/\">\n"
    "    <report30>\n"
    "      <xsl:iterate select=\"//record\">\n"
    "        <xsl:param name=\"labels\" as=\"xs:string*\" select=\"()\"/>\n"
    "        <xsl:on-completion>\n"
    "          <joined><xsl:value-of select=\"string-join($labels, ', ')\"/>"
    "</joined>\n"
    "          <count><xsl:value-of select=\"count($labels)\"/></count>\n"
    "        </xsl:on-completion>\n"
    "        <xsl:variable name=\"label\" select=\"string((name, data/field1, "
    "ttl)[1])\"/>\n"
    "        <xsl:if test=\"$label != ''\">\n"
    "          <row kind=\"{local-name()}\" label=\"{upper-case($label)}\"/>\n"
    "        </xsl:if>\n"
    "        <xsl:next-iteration>\n"
    "          <xsl:with-param name=\"labels\" select=\"if ($label != '') "
    "then ($labels, $label) else $labels\"/>\n"
    "        </xsl:next-iteration>\n"
    "      </xsl:iterate>\n"
    "    </report30>\n"
    "  </xsl:template>\n"
    "</xsl:stylesheet>";

/* The for-each twin: same body, no carried sequence. This is the
 * iteration body's own cost — the iterate row's floor. */
static const char* XSL_FOREACH =
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
    "<xsl:stylesheet xmlns:xsl=\"http://www.w3.org/1999/XSL/Transform\" "
    "version=\"3.0\">\n"
    "  <xsl:output method=\"xml\" indent=\"yes\"/>\n"
    "  <xsl:template match=\"/\">\n"
    "    <report30>\n"
    "      <xsl:for-each select=\"//record\">\n"
    "        <xsl:variable name=\"label\" select=\"string((name, data/field1, "
    "ttl)[1])\"/>\n"
    "        <xsl:if test=\"$label != ''\">\n"
    "          <row kind=\"{local-name()}\" label=\"{upper-case($label)}\"/>\n"
    "        </xsl:if>\n"
    "      </xsl:for-each>\n"
    "    </report30>\n"
    "  </xsl:template>\n"
    "</xsl:stylesheet>";

/* A generated record shaped like the serialbench users/records
 * fixture: the label comes from data/field1 (no name/ttl children). */
static char* make_doc(size_t records) {
    size_t cap = records * 96 + 64;
    char* buf = (char*)malloc(cap);
    if (!buf) return NULL;
    size_t len = (size_t)snprintf(buf, cap, "<dataset>");
    for (size_t i = 0; i < records && len < cap; i++) {
        len += (size_t)snprintf(buf + len, cap - len,
                                "<record id='%zu'><data>"
                                "<field1>Value %zu</field1>"
                                "</data></record>",
                                i + 1, i + 1);
    }
    if (len < cap) len += (size_t)snprintf(buf + len, cap - len,
                                           "</dataset>");
    return buf;
}

/* apply-only per-op CPU ms, best of REPS. */
static double apply_ms(LeptrisXslt x, LeptrisDocument d) {
    double best = 1e18;
    for (int rep = 0; rep < REPS; rep++) {
        double t0 = bench_cpu_us();
        LeptrisDocument out = leptris_xslt_apply(x, d);
        double per = bench_cpu_us() - t0;
        leptris_document_free(out);
        if (per < best) best = per;
    }
    return best / 1000.0;
}

int main(int argc, char** argv) {
    size_t big = argc > 1 ? (size_t)atoi(argv[1]) : ITERATE_SCALING_BIG;
    size_t n = big / 4;
    size_t n2 = big / 2;

    char* xml_n = make_doc(n);
    char* xml_n2 = make_doc(n2);
    char* xml_big = make_doc(big);
    if (!xml_n || !xml_n2 || !xml_big) {
        printf("out of memory\n");
        free(xml_n); free(xml_n2); free(xml_big);
        return 1;
    }

    LeptrisDocument d_n = leptris_parse_string(xml_n, strlen(xml_n), NULL);
    LeptrisDocument d_n2 = leptris_parse_string(xml_n2, strlen(xml_n2), NULL);
    LeptrisDocument d_big = leptris_parse_string(xml_big, strlen(xml_big),
                                                 NULL);
    LeptrisXslt xi = leptris_xslt_parse(XSL_ITERATE, strlen(XSL_ITERATE));
    LeptrisXslt xf = leptris_xslt_parse(XSL_FOREACH, strlen(XSL_FOREACH));
    free(xml_n); free(xml_n2); free(xml_big);
    if (!d_n || !d_n2 || !d_big || !xi || !xf) {
        printf("setup failed (doc_n=%d doc_n2=%d doc_big=%d xsl_iterate=%d "
               "xsl_foreach=%d)\n",
               d_n != NULL, d_n2 != NULL, d_big != NULL,
               xi != NULL, xf != NULL);
        return 1;
    }

    /* Result sanity: the carried sequence must hold every label —
     * a silently empty accumulation would make the timing row a
     * no-op and the gate meaningless. Assert the FIRST and LAST
     * labels in the joined output plus the exact count. */
    char first[64], last[64], count[64];
    snprintf(first, sizeof first, "Value 1, Value 2");
    snprintf(last, sizeof last, "Value %zu", n);
    snprintf(count, sizeof count, "<count>%zu</count>", n);
    LeptrisDocument probe = leptris_xslt_apply(xi, d_n);
    char* probe_str = probe ? leptris_document_serialize(probe, NULL) : NULL;
    int carried = probe_str && strstr(probe_str, first) &&
                  strstr(probe_str, last) && strstr(probe_str, count);
    leptris_free_string(probe_str);
    leptris_document_free(probe);

    double it_n = apply_ms(xi, d_n);
    double it_n2 = apply_ms(xi, d_n2);
    double it_big = apply_ms(xi, d_big);
    double body_big = apply_ms(xf, d_big);

    double scaling = it_n2 / it_n;
    double overhead = it_big / body_big;

    printf("xsl:iterate sequence threading (apply-only CPU ms, best of %d)\n",
           REPS);
    printf("  %6zu records: iterate %8.2f ms\n", n, it_n);
    printf("  %6zu records: iterate %8.2f ms\n", n2, it_n2);
    printf("  %6zu records: iterate %8.2f ms\n", big, it_big);
    printf("  %6zu records: for-each twin %8.2f ms\n", big, body_big);
    printf("  scaling  (2N / N): %6.2fx (gate < %.1fx)\n", scaling,
           GATE_SCALING);
    printf("  overhead (iterate / body): %6.2fx (gate <= %.1fx)\n",
           overhead, GATE_OVERHEAD);
    printf("  carried labels: %s\n", carried ? "yes" : "NO");

    leptris_xslt_free(xi);
    leptris_xslt_free(xf);
    leptris_document_free(d_n);
    leptris_document_free(d_n2);
    leptris_document_free(d_big);

    int failed = 0;
    if (!carried) {
        printf("FAIL: the iterate did not carry its labels through "
               "xsl:next-iteration\n");
        failed = 1;
    }
    if (scaling >= GATE_SCALING) {
        printf("FAIL: doubling the record count multiplied the iterate "
               "cost by %.2fx — sequence threading is still super-linear "
               "(#2475)\n", scaling);
        failed = 1;
    }
    if (overhead > GATE_OVERHEAD) {
        printf("FAIL: the iterate row costs %.2fx its own body — the "
               "carried sequence is being copied per pass (#2475)\n",
               overhead);
        failed = 1;
    }
    return failed;
}
