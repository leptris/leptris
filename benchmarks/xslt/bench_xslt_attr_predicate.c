/* benchmarks/xslt/bench_xslt_attr_predicate.c — fused
 * `[@attr OP number]` predicate vs its generic twin (#2486).
 *
 * `//book[@price > 100]` (the transform-predicate-fan scorecard row)
 * used to stay on the AST interpreter: per candidate element the
 * evaluator walked the attribute axis, built a SYNTHETIC attribute
 * node (three heap allocations: node, name copy, value copy), wrapped
 * it in a nodeset and a result, compared, and disposed the lot. The
 * fused predicate opcode reads each element's attribute value in place
 * — no synthetic node, no result wrapper, no AST re-evaluation.
 *
 * Protocol: apply-only PROCESS CPU time per transform (wall clock is
 * garbage on a loaded runner), best-of-7, two stylesheets measured in
 * ABBA order in this one process back to back so the RATIO is the
 * signal:
 *
 *   fused   — for-each select="//book[@price > 100]"
 *   generic — for-each select="//book[@price > 100 + 0]" — the same
 *             comparison with the numeric literal written as an
 *             EXPRESSION, which the predicate classifier never lowers,
 *             so it keeps the old synthetic-attribute-node path.
 *
 * Both sides emit identical output (checked below).
 *
 * Gate: generic / fused < 1.5 fails. The pre-fix engine measured ~1.0x
 * here (both sides paid the synthetic-node path); with the fused
 * opcode the fused side measures ~3x faster.
 *
 * usage: bench_xslt_attr_predicate
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "leptris.h"
#include "utils.h"
#include "bench_time.h"  /* bench_cpu_us */

#define REPS 7
#define ITERS 20
#define GATE 1.5

static const char* XSL_FUSED =
    "<xsl:stylesheet xmlns:xsl='http://www.w3.org/1999/XSL/Transform'"
    " version='1.0'><xsl:template match='/'>"
    "<out><xsl:for-each select=\"//book[@price > 100]\">"
    "<b><xsl:value-of select='@id'/></b></xsl:for-each></out>"
    "</xsl:template></xsl:stylesheet>";

static const char* XSL_GENERIC =
    "<xsl:stylesheet xmlns:xsl='http://www.w3.org/1999/XSL/Transform'"
    " version='1.0'><xsl:template match='/'>"
    "<out><xsl:for-each select=\"//book[@price > 100 + 0]\">"
    "<b><xsl:value-of select='@id'/></b></xsl:for-each></out>"
    "</xsl:template></xsl:stylesheet>";

/* The scorecard fixture: 499-book catalog, select-heavy for-each. */
static char* build_books(size_t books) {
    size_t cap = books * 128 + 64;
    char* s = (char*)malloc(cap);
    if (!s) return NULL;
    size_t n = (size_t)snprintf(s, 64, "<catalog>");
    for (size_t i = 0; i < books; i++) {
        n += (size_t)snprintf(s + n, cap - n,
            "<book id='%zu' price='%zu'><title>Book %zu</title></book>",
            i, i % 200, i);
    }
    snprintf(s + n, cap - n, "</catalog>");
    return s;
}

typedef struct { LeptrisXslt x; LeptrisDocument d; } xf_t;

static double apply_ms(const xf_t* c) {
    double best = 1e18;
    for (int rep = 0; rep < REPS; rep++) {
        double t0 = bench_cpu_us();
        for (int i = 0; i < ITERS; i++) {
            char* o = leptris_xslt_apply_string(c->x, c->d);
            leptris_free_string(o);
        }
        double per = (bench_cpu_us() - t0) / (double)ITERS / 1000.0;
        if (per < best) best = per;
    }
    return best;
}

int main(void) {
    enum { BOOKS = 499 };
    char* xml = build_books(BOOKS);
    if (!xml) return 1;
    LeptrisDocument d = leptris_parse_string(xml, strlen(xml), NULL);
    free(xml);
    LeptrisXslt xf = leptris_xslt_parse(XSL_FUSED, strlen(XSL_FUSED));
    LeptrisXslt xg = leptris_xslt_parse(XSL_GENERIC, strlen(XSL_GENERIC));
    if (!d || !xf || !xg) { printf("setup failed\n"); return 1; }

    /* Correctness: the two stylesheets must produce the same tree. */
    char* of = leptris_xslt_apply_string(xf, d);
    char* og = leptris_xslt_apply_string(xg, d);
    int same = of && og && strcmp(of, og) == 0;
    leptris_free_string(of);
    leptris_free_string(og);
    if (!same) {
        printf("FAIL: fused and generic stylesheets produce different "
               "output\n");
        return 1;
    }

    xf_t cf = { xf, d };
    xf_t cg = { xg, d };
    /* ABBA: interleave the two engines to cancel frequency drift. */
    double f1 = apply_ms(&cf);
    double g1 = apply_ms(&cg);
    double g2 = apply_ms(&cg);
    double f2 = apply_ms(&cf);
    double fused = f1 < f2 ? f1 : f2;
    double generic = g1 < g2 ? g1 : g2;
    double ratio = generic / fused;

    printf("xslt attr-numeric predicate //book[@price > 100]\n");
    printf("  fused   (%d books): %8.4f ms/apply (best of %d)\n",
           BOOKS, fused, REPS);
    printf("  generic (%d books): %8.4f ms/apply (best of %d)\n",
           BOOKS, generic, REPS);
    printf("  generic/fused:      %8.2fx (gate %.1fx)\n", ratio, GATE);

    leptris_xslt_free(xf);
    leptris_xslt_free(xg);
    leptris_document_free(d);
    if (ratio < GATE) {
        printf("FAIL: the [@attr OP number] predicate is not fused — "
               "fused and generic cost the same (#2486)\n");
        return 1;
    }
    return 0;
}
