/* generation_users_pugixml.cpp — the pugixml lane of serialbench's
 * `generation` op on the canonical users fixture (leptris#2279), plus the
 * paired driver (main). The leptris lane lives in generation_users_leptris.c;
 * both include generation_users_fixture.h — one generator, one byte-identical
 * document, both lanes in ONE process so the interleaved rounds see the
 * same machine load.
 *
 * Op definition — serialbench-c src/bench_cpp.cpp, bench_cpp(), the
 * g_cur_op = "generation" block over {size}.xml (pugi_opts is the
 * lane's parse flag, fixed at the top of that block):
 *
 *     const unsigned pugi_opts = pugi::parse_default | pugi::parse_ws_pcdata;
 *     pugi::xml_document doc; doc.load_buffer(data, len, pugi_opts);
 *     pugi_buf_writer w;
 *     doc.print(w);
 *
 * with, verbatim from that file:
 *     struct pugi_buf_writer : pugi::xml_writer {
 *       void write(const void* data, size_t size) override { n += size; (void)data; }
 *       size_t n = 0;
 *     };
 *
 * parse_ws_pcdata keeps whitespace-only text nodes — the same 29003-node
 * tree the leptris lane carries (the same-tree law, leptris#1842). The
 * writer COUNTS the bytes and never materializes them: the lane pays the
 * walk and the escape scans, not an output buffer (load_buffer copies the
 * input into pugixml's pages; print's default is indent="\t",
 * format_default — on this document both reproduce the input bytes, see
 * --check).
 *
 * Driver: min-of-N per phase, R interleaved rounds (leptris, then
 * pugixml, per phase, per round), load average printed per round.
 *   --iters N   iterations per phase per round (default 30)
 *   --rounds N  interleaved rounds (default 3)
 *   --phases s  comma list of gen,parse,ser,free (default all)
 *   --check     output byte-identity against the pinned compact-default
 *               contract + element-count parity, no timing
 *   --dump      write the generated fixture to stdout (shasum check)
 *   --dump-out  write the leptris lane's GEN output to stdout (cmp the
 *               dumps of two builds: the lever's byte-identity witness)
 */

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "../common/bench_time.h"
#include <pugixml.hpp>

#include "generation_users_fixture.h"

extern "C" double gu_leptris_min(const char* data, size_t len, int phase,
                                 int iters);
extern "C" int gu_leptris_check(const char* data, size_t len, char* out,
                                size_t cap, size_t* out_len,
                                long* element_count);

struct pugi_buf_writer : pugi::xml_writer {
  void write(const void* data, size_t size) override { n += size; (void)data; }
  size_t n = 0;
};

static const unsigned pugi_opts = pugi::parse_default | pugi::parse_ws_pcdata;

/* One iteration of a phase; `held` is the document parsed outside the
 * timer for SER. Returns the writer's byte count (SER/GEN). */
static size_t gu_pugixml_once(const char* data, size_t len, int phase,
                              pugi::xml_document* held) {
  if (phase == GU_PHASE_FREE) {
    delete held;
    return 0;
  }
  if (phase == GU_PHASE_SER) {
    pugi_buf_writer w;
    held->print(w);
    return w.n;
  }
  pugi::xml_document doc;
  doc.load_buffer(data, len, pugi_opts);
  if (phase == GU_PHASE_GEN) {
    pugi_buf_writer w;
    doc.print(w);
    return w.n;
  }
  return 0;
}

double gu_pugixml_min(const char* data, size_t len, int phase, int iters) {
  double best = 1e18;
  pugi::xml_document* held = NULL;
  if (phase == GU_PHASE_SER) {
    held = new pugi::xml_document();
    held->load_buffer(data, len, pugi_opts);
  }
  for (int i = 0; i < iters + 1; i++) {   /* iteration 0 warms */
    pugi::xml_document* d = held;
    if (phase == GU_PHASE_FREE) {
      d = new pugi::xml_document();
      d->load_buffer(data, len, pugi_opts);
    }
    double t0 = bench_wall_us();
    gu_pugixml_once(data, len, phase, d);
    double dt = bench_wall_us() - t0;
    if (i > 0 && dt < best) best = dt;
  }
  return best;
}

static double load_avg(void) {
#if defined(_WIN32)
  return 0.0;
#else
  double v[1] = {0.0};
  if (getloadavg(v, 1) != 1) return 0.0;
  return v[0];
#endif
}

static const char* phase_names[GU_PHASE_COUNT] = {"gen", "parse", "ser", "free"};

/* --check: the leptris lane's GEN output against the pinned contract
 * (the fixture minus the newline after the declaration and the final
 * newline), plus element-count parity with the pugixml lane. With
 * `ref` set, the output goes to stdout instead (--dump-out: the before/
 * after byte-identity witness for a lever — cmp the two dumps). */
static int run_check(const char* data, size_t len, int dump_out) {
  static char out[GU_FIXTURE_CAP];
  size_t out_len = 0;
  long l_elems = -1;
  int rc = gu_leptris_check(data, len, out, sizeof out, &out_len, &l_elems);
  if (rc != 0) {
    printf("CHECK leptris generation FAILED (rc=%d)\n", rc);
    return 1;
  }
  if (dump_out) {
    fwrite(out, 1, out_len, stdout);
    return 0;
  }
  /* Expected: fixture without the byte after "?>" and without its last
   * byte (both '\n' in the canonical fixture). */
  static char expect[GU_FIXTURE_CAP];
  size_t decl_nl = (size_t)-1;
  for (size_t i = 0; i + 1 < len; i++) {        /* the declaration is the first node */
    if (data[i] == '?' && data[i + 1] == '>') { decl_nl = i + 2; break; }
  }
  size_t n = 0;
  for (size_t i = 0; i < len; i++) {
    if (i == decl_nl || i + 1 == len) continue;
    expect[n++] = data[i];
  }
  size_t first_diff = (size_t)-1;
  size_t common = out_len < n ? out_len : n;
  for (size_t i = 0; i < common; i++)
    if (out[i] != expect[i]) { first_diff = i; break; }
  if (first_diff == (size_t)-1 && out_len != n) first_diff = common;
  int same = first_diff == (size_t)-1;
  printf("CHECK leptris  generation: %zu bytes (contract %zu), elements=%ld, "
         "byte-identical to the compact-default contract: %s",
         out_len, n, l_elems, same ? "YES" : "NO");
  if (!same) printf(" (first diff at %zu)", first_diff);
  printf("\n");
  pugi::xml_document doc;
  pugi::xml_parse_result r = doc.load_buffer(data, len, pugi_opts);
  long p_elems = r ? (long)doc.select_nodes("//*").size() : -1;
  pugi_buf_writer w;
  doc.print(w);
  printf("CHECK pugixml generation: %zu bytes (counting writer), elements=%ld, "
         "parse=%s\n",
         w.n, p_elems, r ? "ok" : "FAILED");
  int ok = same && r && p_elems == l_elems;
  printf("CHECK %s\n", ok ? "ALL OK" : "FAILED");
  return ok ? 0 : 1;
}

int main(int argc, char** argv) {
  int iters = 30;
  int rounds = 3;
  int want[GU_PHASE_COUNT] = {1, 1, 1, 1};
  int check = 0, dump = 0, dump_out = 0;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--iters") && i + 1 < argc) iters = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--rounds") && i + 1 < argc) rounds = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--check")) check = 1;
    else if (!strcmp(argv[i], "--dump")) dump = 1;
    else if (!strcmp(argv[i], "--dump-out")) { check = 1; dump_out = 1; }
    else if (!strcmp(argv[i], "--phases") && i + 1 < argc) {
      for (int p = 0; p < GU_PHASE_COUNT; p++) want[p] = 0;
      const char* s = argv[++i];
      for (int p = 0; p < GU_PHASE_COUNT; p++)
        if (strstr(s, phase_names[p])) want[p] = 1;
    }
  }

  static char data[GU_FIXTURE_CAP];
  size_t len = gu_generate_users_xml(data);
  if (dump) {
    fwrite(data, 1, len, stdout);
    return 0;
  }
  if (check) return run_check(data, len, dump_out);

  double lmin[GU_PHASE_COUNT], pmin[GU_PHASE_COUNT];
  for (int p = 0; p < GU_PHASE_COUNT; p++) { lmin[p] = 1e18; pmin[p] = 1e18; }
  printf("serialbench generation op, users fixture: %zu bytes, min-of-%d, "
         "%d interleaved rounds (leptris then pugixml per phase)\n",
         len, iters, rounds);
  for (int r = 0; r < rounds; r++) {
    printf("round %d  load %.1f\n", r, load_avg());
    for (int p = 0; p < GU_PHASE_COUNT; p++) {
      if (!want[p]) continue;
      double l = gu_leptris_min(data, len, p, iters);
      double q = gu_pugixml_min(data, len, p, iters);
      lmin[p] = std::min(lmin[p], l);
      pmin[p] = std::min(pmin[p], q);
      printf("  %-5s  leptris %8.1f us   pugixml %8.1f us   ratio %.3fx  %s\n",
             phase_names[p], l, q, l / q, l <= q ? "AHEAD" : "behind");
    }
    fflush(stdout);
  }
  for (int p = 0; p < GU_PHASE_COUNT; p++) {
    if (!want[p]) continue;
    printf("MIN %-5s  leptris %8.1f us (%6.0f ips)   pugixml %8.1f us (%6.0f ips)   "
           "ratio %.3fx  %s\n",
           phase_names[p], lmin[p], 1e6 / lmin[p], pmin[p], 1e6 / pmin[p],
           lmin[p] / pmin[p], lmin[p] <= pmin[p] ? "AHEAD" : "BEHIND");
  }
  return 0;
}
