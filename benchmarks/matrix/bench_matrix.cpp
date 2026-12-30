// benchmarks/matrix/bench_matrix.cpp — Full feature matrix: leptris vs pugixml vs libxml2.
//
// Produces one YAML file per library (build/bench-matrix/<library>.yaml) with
// latency (min/median), throughput, CPU (user/sys) and peak-RSS metrics for
// every benchmark shape. The peak-RSS row (#2536) is measured in a dedicated
// isolated child process per row (bench_matrix --mem-probe <lib> <row> <out>)
// so the process high-water mark belongs to that row alone; see
// bench_rows.h. Combine with benchmarks/matrix/bench2html.rb to generate an
// HTML report with comparison tables and bar charts.
//
// Not every library supports every feature (pugixml has no SAX; libxml2's
// DOM API differs). Unsupported cells are omitted from that library's YAML —
// the HTML generator renders them as N/A.
//
// Usage: bench_matrix [output_dir] [--iterations N] [--no-mem-probe] [--row ID]

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <utility>
#include <vector>
#include <algorithm>

#if defined(_WIN32)
#include <process.h>
#else
#include <unistd.h>
#include <sys/wait.h>
#include <fcntl.h>
#endif

#include "../common/bench_time.h"

#include "bench_rows.h"  /* BenchResult/Library/run_bench — shared core */

#include <leptris.h>
#include <leptris/sax/sax.h>

#ifdef HAVE_PUGIXML
#include <pugixml.hpp>
#endif

#ifdef HAVE_LIBXML2
#include <libxml/parser.h>
#include <libxml/xpath.h>
#endif

// ----------------------------------------------------------------------------
// Helpers

/* Probe-mode state (declared in bench_rows.h). */
const char* g_bench_row_filter = NULL;
int g_bench_probe_mode = 0;

static bool row_selected(const char* id) {
    return !g_bench_row_filter || strcmp(g_bench_row_filter, id) == 0;
}

static char* slurp(const char* path, size_t* len) {
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* b = (char*)malloc((size_t)n + 1);
    if (fread(b, 1, (size_t)n, f) != (size_t)n) { fclose(f); free(b); return NULL; }
    b[n] = 0;
    fclose(f);
    *len = (size_t)n;
    return b;
}

// ----------------------------------------------------------------------------
// Fixture generation

struct Fixture {
    std::string label;
    std::string xml;
};

static Fixture gen_text_heavy() {
    size_t cap = 2u << 20;
    std::string b;
    b.reserve(cap);
    b += "<r>";
    const char* word = "lorem_ipsum_dolor_sit_amet_";
    while (b.size() < cap - 64) { b += word; b += ' '; }
    b += "</r>";
    return {"text-heavy-2MB", std::move(b)};
}

static Fixture gen_attr_heavy() {
    size_t cap = 4u << 20;
    std::string b;
    b.reserve(cap);
    b += "<r>";
    char buf[64];
    for (int e = 0; e < 5000 && b.size() < cap - 4096; e++) {
        b += "<e";
        for (int a = 0; a < 10; a++) {
            snprintf(buf, sizeof(buf), " k%d='v%d'", a, e);
            b += buf;
        }
        b += "/>";
    }
    b += "</r>";
    return {"attr-heavy-5k", std::move(b)};
}

static Fixture gen_pretty() {
    size_t cap = 1u << 20;
    std::string b;
    b.reserve(cap);
    b += "<r>\n";
    while (b.size() < cap - 32) b += "  <a/>\n";
    b += "</r>\n";
    return {"pretty-ws-1MB", std::move(b)};
}

// Escaping-heavy (#2534): every item carries & < > " in attribute values
// and & < > in text, so the serializer's escape scan hits constantly on
// both paths (input entities are decoded at parse and re-escaped on
// output; apostrophes stay raw in double-quoted attributes, matching
// libxml2). Same document for every library.
static Fixture gen_escape_heavy() {
    size_t cap = 1u << 20;
    std::string b;
    b.reserve(cap);
    b += "<r>";
    char buf[256];
    for (int e = 0; e < 3000 && b.size() < cap - 1024; e++) {
        snprintf(buf, sizeof(buf),
                 "<e a=\"v&amp;%d&lt;x&gt;y&quot;z\" b='&#39;%d&#39;'>"
                 "alpha &amp; beta &lt;gamma&gt; &quot;delta&quot; %d</e>",
                 e, e, e);
        b += buf;
    }
    b += "</r>";
    return {"escape-heavy", std::move(b)};
}

// Namespace-laden (#2534): a default namespace plus two prefixes, with
// prefixed elements and attributes at every level. pugixml has no
// namespace model (it serializes the qualified names and xmlns
// declarations as text); libxml2 and leptris emit from their namespace
// structures — the same document, each library's own serializer.
static Fixture gen_ns_heavy() {
    size_t cap = 1u << 20;
    std::string b;
    b.reserve(cap);
    b += "<root xmlns=\"urn:example:root\" xmlns:p=\"urn:example:item\" "
         "xmlns:q=\"urn:example:meta\">";
    char buf[256];
    for (int e = 0; e < 5000 && b.size() < cap - 512; e++) {
        snprintf(buf, sizeof(buf),
                 "<p:item p:id=\"%d\" q:type=\"t%d\" q:rank=\"%d\">"
                 "<p:name>Item %d</p:name><q:value>%d</q:value></p:item>",
                 e, e % 10, e % 100, e, e);
        b += buf;
    }
    b += "</root>";
    return {"ns-heavy", std::move(b)};
}

// Nested tree for the pretty/indent row (#2534): element-only children
// at three levels with text-only leaves, so the formatter owns the
// layout (newline + indent per level) on both the structural path and
// the leaf fast path.
static Fixture gen_pretty_tree() {
    std::string b;
    b.reserve(1u << 20);
    b += "<root>";
    char buf[256], sbuf[64];
    for (int s = 0; s < 60; s++) {
        snprintf(sbuf, sizeof(sbuf), "<section id=\"s%d\">", s);
        b += sbuf;
        for (int i = 0; i < 60; i++) {
            int n = s * 60 + i;
            snprintf(buf, sizeof(buf),
                     "<item k=\"v%d\"><name>Item %d</name>"
                     "<value>%d</value></item>", n, n, n % 1000);
            b += buf;
        }
        b += "</section>";
    }
    b += "</root>";
    return {"pretty-tree-3.6k", std::move(b)};
}

static Fixture gen_catalog(int n_items) {
    std::string b;
    /* 80 bytes/item is the longest line the format produces (78) — the
     * old 64-byte reserve forced one realloc whose transient copy
     * raised the process RSS high-water and polluted the probe baseline. */
    b.reserve((size_t)n_items * 80 + 16);
    b += "<catalog>";
    char buf[128];
    for (int i = 0; i < n_items; i++) {
        snprintf(buf, sizeof(buf),
                 "<item id='%d' cat='c%d'><name>Item %d</name>"
                 "<price>%d.99</price></item>",
                 i, i % 10, i, i % 100);
        b += buf;
    }
    b += "</catalog>";
    char lbl[64];
    snprintf(lbl, sizeof(lbl), "catalog-%d", n_items);
    return {lbl, std::move(b)};
}

/* Serialize shape descriptor (#2534): one parsed fixture plus an indent
 * depth (0 = raw/compact, 2 = pretty). Lives before Fixtures so the
 * fixture bundle can own the shape table for both the timing parent and
 * the memory-probe child. */
struct SerShape {
    const Fixture* fx;
    const char* label;
    int indent;
};

struct Fixtures {
    std::vector<Fixture> parse_fixtures;
    Fixture attr_heavy;
    Fixture text_heavy;
    Fixture escape_heavy;
    Fixture ns_heavy;
    Fixture pretty_tree;
    Fixture catalog;
    SerShape ser_shapes[5];
    size_t n_ser_shapes;
};

static void build_fixtures(Fixtures& fx) {
    fx.parse_fixtures.push_back(gen_text_heavy());
    fx.parse_fixtures.push_back(gen_attr_heavy());
    fx.parse_fixtures.push_back(gen_pretty());
    fx.parse_fixtures.push_back(gen_catalog(5000));
    fx.attr_heavy = gen_attr_heavy();
    fx.text_heavy = gen_text_heavy();
    fx.escape_heavy = gen_escape_heavy();
    fx.ns_heavy = gen_ns_heavy();
    fx.pretty_tree = gen_pretty_tree();
    fx.catalog = gen_catalog(5000);
    fx.ser_shapes[0] = {&fx.attr_heavy, "attr", 0};
    fx.ser_shapes[1] = {&fx.text_heavy, "text", 0};
    fx.ser_shapes[2] = {&fx.escape_heavy, "escape", 0};
    fx.ser_shapes[3] = {&fx.ns_heavy, "ns", 0};
    fx.ser_shapes[4] = {&fx.pretty_tree, "pretty", 2};
    fx.n_ser_shapes = sizeof(fx.ser_shapes) / sizeof(fx.ser_shapes[0]);
}

// ----------------------------------------------------------------------------
// Result recording — BenchResult/Library/run_bench live in bench_rows.h

// ----------------------------------------------------------------------------
// YAML output

static void yaml_escape(const std::string& s, char* out, size_t out_sz) {
    size_t j = 0;
    for (size_t i = 0; i < s.size() && j < out_sz - 1; i++) {
        char c = s[i];
        if (c == '\'' ) { out[j++] = '\''; out[j++] = '\''; }
        else out[j++] = c;
    }
    out[j] = 0;
}

static void write_yaml(const Library& lib, const char* out_dir) {
    char path[512];
    snprintf(path, sizeof(path), "%s/%s.yaml", out_dir, lib.name.c_str());
    FILE* f = fopen(path, "w");
    if (!f) {
        fprintf(stderr, "cannot write %s\n", path);
        return;
    }
    char esc[256];

    time_t now = time(NULL);
    char ts[32];
    strftime(ts, sizeof(ts), "%Y-%m-%dT%H:%M:%S", localtime(&now));

    fprintf(f, "# Generated by bench_matrix — do not edit\n");
    fprintf(f, "meta:\n");
    yaml_escape(lib.name, esc, sizeof(esc));
    fprintf(f, "  library: '%s'\n", esc);
    yaml_escape(lib.version, esc, sizeof(esc));
    fprintf(f, "  version: '%s'\n", esc);
    fprintf(f, "  timestamp: '%s'\n", ts);
    fprintf(f, "  platform: '%s'\n",
#if defined(__APPLE__)
            "macOS-arm64"
#elif defined(__linux__)
            "Linux-x86_64"
#else
            "unknown"
#endif
    );
    fprintf(f, "\nbenchmarks:\n");

    for (const auto& r : lib.results) {
        if (!r.applicable) continue;
        yaml_escape(r.id, esc, sizeof(esc));
        fprintf(f, "  - id: '%s'\n", esc);
        yaml_escape(r.feature, esc, sizeof(esc));
        fprintf(f, "    feature: '%s'\n", esc);
        yaml_escape(r.input, esc, sizeof(esc));
        fprintf(f, "    input: '%s'\n", esc);
        fprintf(f, "    size_bytes: %zu\n", r.size_bytes);
        fprintf(f, "    iterations: %d\n", r.iterations);
        fprintf(f, "    metrics:\n");
        fprintf(f, "      latency_us:\n");
        fprintf(f, "        min: %.1f\n", r.latency_us_min);
        fprintf(f, "        median: %.1f\n", r.latency_us_median);
        if (r.throughput_mbs > 0.01)
            fprintf(f, "      throughput_mbs: %.2f\n", r.throughput_mbs);
        fprintf(f, "      cpu_user_ms: %.2f\n", r.cpu_user_ms);
        fprintf(f, "      cpu_sys_ms: %.2f\n", r.cpu_sys_ms);
        fprintf(f, "      memory_peak_kb: %zu\n", r.memory_peak_kb);
        fprintf(f, "      memory_rss_peak_kb: %zu\n", r.memory_rss_peak_kb);
        fprintf(f, "      memory_baseline_kb: %zu\n", r.memory_baseline_kb);
        fprintf(f, "      memory_measured: %s\n",
                r.memory_measured ? "true" : "false");
    }
    fclose(f);
    printf("  wrote %s\n", path);
}

// ----------------------------------------------------------------------------
// Benchmark implementations

// -- DOM Parse --

// The engine pins its parse hot path to the same boundary (LEPTRIS_HOT,
// src/leptris/common/port.h). The harness loop that drives it is pinned
// here so a measurement does not inherit this file's layout either:
// an unpinned harness moves with every unrelated edit in this file too.
#if defined(__GNUC__) || defined(__clang__)
#define BENCH_HOT __attribute__((aligned(64)))
#else
#define BENCH_HOT
#endif

BENCH_HOT static void bench_dom_parse(Library& lib, const std::vector<Fixture>& fixtures,
                            int iters) {
    for (const auto& fx : fixtures) {
        char id[128];
        snprintf(id, sizeof(id), "dom_parse_%s", fx.label.c_str());
        if (!row_selected(id)) continue;
        size_t len = fx.xml.size();
        const char* data = fx.xml.data();

        if (lib.name == "leptris") {
            lib.add(run_bench(id, "DOM parse", fx.label.c_str(), len, iters,
                [&]() {
                    LeptrisStatus st = (LeptrisStatus)0;
                    LeptrisDocument d = leptris_parse_string(data, len, &st);
                    if (d) leptris_document_free(d);
                }));
        }
#ifdef HAVE_PUGIXML
        else if (lib.name == "pugixml") {
            lib.add(run_bench(id, "DOM parse", fx.label.c_str(), len, iters,
                [&]() {
                    pugi::xml_document doc;
                    doc.load_buffer(data, len,
                        pugi::parse_default | pugi::parse_ws_pcdata);
                }));
        }
#endif
#ifdef HAVE_LIBXML2
        else if (lib.name == "libxml2") {
            lib.add(run_bench(id, "DOM parse", fx.label.c_str(), len, iters,
                [&]() {
                    xmlDocPtr doc = xmlReadMemory(data, (int)len, NULL, NULL, 0);
                    if (doc) xmlFreeDoc(doc);
                }));
        }
#endif
    }
}

// -- SAX Parse (leptris + libxml2) --

static volatile size_t g_sax_events;
static void ts_start(void* u, const char* n, const char** a) {
    (void)u; (void)n; (void)a; g_sax_events++;
}
static void ts_end(void* u, const char* n) { (void)u; (void)n; g_sax_events++; }
static void ts_chars(void* u, const char* t, size_t l) {
    (void)u; (void)t; (void)l; g_sax_events++;
}

static void xs_start(void* u, const xmlChar* local, const xmlChar* pfx,
                     const xmlChar* uri, int n_ns, const xmlChar** ns,
                     int n_attr, int n_def, const xmlChar** attr) {
    (void)u; (void)local; (void)pfx; (void)uri; (void)n_ns; (void)ns;
    (void)n_attr; (void)n_def; (void)attr;
    g_sax_events++;
}
static void xs_end(void* u, const xmlChar* local, const xmlChar* pfx,
                   const xmlChar* uri) {
    (void)u; (void)local; (void)pfx; (void)uri;
    g_sax_events++;
}
static void xs_chars(void* u, const xmlChar* t, int l) {
    (void)u; (void)t; (void)l; g_sax_events++;
}

static void bench_sax_parse(Library& lib, const std::vector<Fixture>& fixtures,
                            int iters) {
    for (const auto& fx : fixtures) {
        char id[128];
        snprintf(id, sizeof(id), "sax_parse_%s", fx.label.c_str());
        if (!row_selected(id)) continue;
        size_t len = fx.xml.size();
        const char* data = fx.xml.data();

        if (lib.name == "leptris") {
            lib.add(run_bench(id, "SAX parse", fx.label.c_str(), len, iters,
                [&]() {
                    LeptrisSAXHandler h;
                    memset(&h, 0, sizeof(h));
                    h.start_element = ts_start;
                    h.end_element = ts_end;
                    h.characters = ts_chars;
                    leptris_sax_parse(data, len, &h, NULL);
                }));
        }
#ifdef HAVE_LIBXML2
        else if (lib.name == "libxml2") {
            lib.add(run_bench(id, "SAX parse", fx.label.c_str(), len, iters,
                [&]() {
                    xmlSAXHandler sax;
                    memset(&sax, 0, sizeof(sax));
                    sax.initialized = XML_SAX2_MAGIC;
                    sax.startElementNs = xs_start;
                    sax.endElementNs = xs_end;
                    sax.characters = xs_chars;
                    xmlSAXUserParseMemory(&sax, NULL, data, (int)len);
                }));
        }
#endif
        // pugixml: no SAX interface — omitted
    }
}

// -- Serialize (leptris + pugixml + libxml2) --
//
// Five shapes (#2534): compact attr-heavy, compact text-heavy, compact
// escaping-heavy, compact namespace-laden, and pretty/indent (2 spaces)
// over a nested tree. Each library runs the same parsed document through
// its equivalent API: leptris_document_serialize with indent=0/NULL vs
// options.indent=2; pugixml save with format_raw vs format_indent and a
// two-space indent string; libxml2 xmlNodeDump format=0 vs format=1 (its
// default xmlTreeIndentString is two spaces). All omit the XML
// declaration (format_no_declaration / options.xml_declaration=0).
// SerShape itself is defined with Fixtures above.

static void bench_serialize(Library& lib, const SerShape* shapes,
                            size_t n_shapes, int iters) {
    for (size_t si = 0; si < n_shapes; si++) {
        const SerShape& sh = shapes[si];
        char id[128];
        snprintf(id, sizeof(id), "serialize_%s", sh.label);
        if (!row_selected(id)) continue;
        size_t len = sh.fx->xml.size();
        const char* data = sh.fx->xml.data();
        const int indent = sh.indent;

        if (lib.name == "leptris") {
            LeptrisStatus st = (LeptrisStatus)0;
            LeptrisDocument doc = leptris_parse_string(data, len, &st);
            LeptrisSerializeOptions opts;
            memset(&opts, 0, sizeof(opts));
            opts.indent = indent;
            lib.add(run_bench(id, "serialize", sh.label, len, iters,
                [&]() {
                    char* s = indent > 0
                        ? leptris_document_serialize(doc, &opts)
                        : leptris_document_serialize(doc, NULL);
                    if (s) free(s);
                }));
            leptris_document_free(doc);
        }
#ifdef HAVE_PUGIXML
        else if (lib.name == "pugixml") {
            pugi::xml_document doc;
            doc.load_buffer(data, len,
                pugi::parse_default | pugi::parse_ws_pcdata);
            struct Sink : pugi::xml_writer {
                std::string out;
                void write(const void* d, size_t sz) override {
                    out.append((const char*)d, sz);
                }
            };
            const unsigned flags = indent > 0
                ? (pugi::format_indent | pugi::format_no_declaration)
                : (pugi::format_raw | pugi::format_no_declaration);
            const char* indent_str = indent > 0 ? "  " : "";
            lib.add(run_bench(id, "serialize", sh.label, len, iters,
                [&]() {
                    Sink w;
                    doc.save(w, indent_str, flags);
                }));
        }
#endif
#ifdef HAVE_LIBXML2
        else if (lib.name == "libxml2") {
            xmlDocPtr doc = xmlReadMemory(data, (int)len, NULL, NULL, 0);
            if (!doc) continue;
            const int format = indent > 0 ? 1 : 0;
            lib.add(run_bench(id, "serialize", sh.label, len, iters,
                [&]() {
                    xmlBufferPtr buf = xmlBufferCreate();
                    xmlNodeDump(buf, doc, xmlDocGetRootElement(doc),
                                0, format);
                    xmlBufferFree(buf);
                }));
            xmlFreeDoc(doc);
        }
#endif
    }
}

// -- Mutation (leptris + pugixml) --

// The append-10k family compares DOM-BUILD capability. The primary row
// (mutation_append_10k) drives the fused single-call face — the
// capability-equivalent of pugixml's one root.append_child("c") per
// child — and lives in its own TU (bench_matrix_fused.cpp) so its
// codegen cannot re-roll the other rows' link-layout dice. The
// two-call pair stays as a second variant so both builder shapes stay
// visible on the scoreboard.

void bench_mutation_fused_row(Library& lib, int iters);

// #2535: the set-attr-2k inputs are formatted ONCE outside the timed
// lambda. The row used to snprintf both strings per attribute inside
// the timed region: 4000 libc printf calls (~190-215 us) were ~90% of
// the row and identical in every column, so the row measured the
// harness's own formatting and a 2x engine change moved its ratio
// from 1.00x to 1.08x. With the inputs precomputed — the same 2000
// "a%d"/"v%d" pairs — the timed region is the document create +
// 2000 attribute writes + free, the same basis the append rows use
// (literal / precomputed names; see bench_append_attr_pugixml's
// append-uniq row). Every library column rides the same arrays.
#define MUTATION_SET_ATTR_N 2000

static void bench_mutation(Library& lib, int iters) {
    char sa_names[MUTATION_SET_ATTR_N][16];
    char sa_values[MUTATION_SET_ATTR_N][16];
    for (int i = 0; i < MUTATION_SET_ATTR_N; i++) {
        snprintf(sa_names[i], sizeof(sa_names[i]), "a%d", i);
        snprintf(sa_values[i], sizeof(sa_values[i]), "v%d", i);
    }
    if (lib.name == "leptris") {
        bench_mutation_fused_row(lib, iters);
        lib.add(run_bench("mutation_append_10k_twocall", "mutation", "append-10k", 0, iters,
            [&]() {
                LeptrisStatus st = (LeptrisStatus)0;
                LeptrisDocument d = leptris_parse_string("<r/>", 4, &st);
                LeptrisElement root = leptris_document_root(d);
                for (int i = 0; i < 10000; i++) {
                    LeptrisElement c = leptris_element_create(d, "c");
                    leptris_element_append_child(root, c);
                }
                leptris_document_free(d);
            }));
        lib.add(run_bench("mutation_set_attr_2k", "mutation", "set-attr-2k", 0, iters,
            [&]() {
                LeptrisStatus st = (LeptrisStatus)0;
                LeptrisDocument d = leptris_parse_string("<r/>", 4, &st);
                LeptrisElement root = leptris_document_root(d);
                for (int i = 0; i < MUTATION_SET_ATTR_N; i++) {
                    leptris_element_set_attribute(root, sa_names[i],
                                                  sa_values[i]);
                }
                leptris_document_free(d);
            }));
    }
#ifdef HAVE_PUGIXML
    else if (lib.name == "pugixml") {
        lib.add(run_bench("mutation_append_10k", "mutation", "append-10k", 0, iters,
            [&]() {
                pugi::xml_document d;
                pugi::xml_node root = d.append_child("r");
                for (int i = 0; i < 10000; i++) root.append_child("c");
            }));
        lib.add(run_bench("mutation_set_attr_2k", "mutation", "set-attr-2k", 0, iters,
            [&]() {
                pugi::xml_document d;
                pugi::xml_node root = d.append_child("r");
                for (int i = 0; i < MUTATION_SET_ATTR_N; i++) {
                    root.append_attribute(sa_names[i]).set_value(sa_values[i]);
                }
            }));
    }
#endif
#ifdef HAVE_LIBXML2
    else if (lib.name == "libxml2") {
        lib.add(run_bench("mutation_append_10k", "mutation", "append-10k", 0, iters,
            [&]() {
                xmlDocPtr d = xmlNewDoc(NULL);
                xmlNodePtr root = xmlNewNode(NULL, (const xmlChar*)"r");
                xmlDocSetRootElement(d, root);
                for (int i = 0; i < 10000; i++) {
                    xmlNewTextChild(root, NULL, (const xmlChar*)"c", NULL);
                }
                xmlFreeDoc(d);
            }));
        lib.add(run_bench("mutation_set_attr_2k", "mutation", "set-attr-2k", 0, iters,
            [&]() {
                xmlDocPtr d = xmlNewDoc(NULL);
                xmlNodePtr root = xmlNewNode(NULL, (const xmlChar*)"r");
                xmlDocSetRootElement(d, root);
                for (int i = 0; i < MUTATION_SET_ATTR_N; i++) {
                    xmlSetProp(root, (const xmlChar*)sa_names[i],
                               (const xmlChar*)sa_values[i]);
                }
                xmlFreeDoc(d);
            }));
    }
#endif
}

// -- XPath (leptris + pugixml + libxml2) --

static void bench_xpath(Library& lib, const Fixture& catalog, int iters) {
    const char* queries[] = {
        /* gen_catalog emits cat='c%d' with i % 10, so the match lives
         * under 'c3' (a bare '3' matched nothing — #2574). */
        "//item[@cat='c3']",
        "count(//item)",
        "//item[price > 50.00]",
    };
    size_t len = catalog.xml.size();
    const char* data = catalog.xml.data();

    for (int q = 0; q < 3; q++) {
        char id[128];
        snprintf(id, sizeof(id), "xpath_q%d", q);
        if (!row_selected(id)) continue;

        if (lib.name == "leptris") {
            LeptrisStatus st = (LeptrisStatus)0;
            LeptrisDocument doc = leptris_parse_string(data, len, &st);
            lib.add(run_bench(id, "XPath", queries[q], len, iters,
                [&]() {
                    LeptrisXPathResult r = leptris_xpath_eval(doc, NULL, queries[q]);
                    if (r) leptris_xpath_result_free(r);
                }));
            leptris_document_free(doc);
        }
#ifdef HAVE_PUGIXML
        else if (lib.name == "pugixml") {
            pugi::xml_document doc;
            doc.load_buffer(data, len,
                pugi::parse_default | pugi::parse_ws_pcdata);
            lib.add(run_bench(id, "XPath", queries[q], len, iters,
                [&]() {
                    pugi::xpath_query qy(queries[q]);
                    if (strncmp(queries[q], "count(", 6) == 0) {
                        (void)qy.evaluate_number(doc);
                    } else {
                        pugi::xpath_node_set ns = qy.evaluate_node_set(doc);
                        (void)ns;
                    }
                }));
        }
#endif
#ifdef HAVE_LIBXML2
        else if (lib.name == "libxml2") {
            xmlDocPtr doc = xmlReadMemory(data, (int)len, NULL, NULL, 0);
            xmlXPathContextPtr ctx = xmlXPathNewContext(doc);
            lib.add(run_bench(id, "XPath", queries[q], len, iters,
                [&]() {
                    xmlXPathObjectPtr res =
                        xmlXPathEvalExpression((const xmlChar*)queries[q], ctx);
                    if (res) xmlXPathFreeObject(res);
                }));
            xmlXPathFreeContext(ctx);
            xmlFreeDoc(doc);
        }
#endif
    }
}

// ----------------------------------------------------------------------------
// Library dispatch (shared by the parent and the memory-probe child)

static void dispatch_library_rows(Library& lib, Fixtures& fx, int iters) {
    if (lib.name == "leptris") {
        bench_dom_parse(lib, fx.parse_fixtures, iters);
        bench_sax_parse(lib, fx.parse_fixtures, iters);
        bench_serialize(lib, fx.ser_shapes, fx.n_ser_shapes, iters);
        bench_mutation(lib, iters);
        bench_xpath(lib, fx.catalog, iters);
    }
#ifdef HAVE_PUGIXML
    else if (lib.name == "pugixml") {
        bench_dom_parse(lib, fx.parse_fixtures, iters);
        bench_serialize(lib, fx.ser_shapes, fx.n_ser_shapes, iters);
        bench_mutation(lib, iters);
        bench_xpath(lib, fx.catalog, iters);
    }
#endif
#ifdef HAVE_LIBXML2
    else if (lib.name == "libxml2") {
        bench_dom_parse(lib, fx.parse_fixtures, iters);
        bench_sax_parse(lib, fx.parse_fixtures, iters);
        bench_serialize(lib, fx.ser_shapes, fx.n_ser_shapes, iters);
        bench_mutation(lib, iters);
        bench_xpath(lib, fx.catalog, iters);
    }
#endif
}

// ----------------------------------------------------------------------------
// Isolated-process peak-RSS probe (#2536)

/* Fault the library's code pages and lazy globals on a tiny document so
 * the probe baseline is the loaded library, not its first-call paging. */
static void warm_library(const char* lib) {
    const char* tiny = "<r/>";
    if (strcmp(lib, "leptris") == 0) {
        LeptrisStatus st = (LeptrisStatus)0;
        LeptrisDocument d = leptris_parse_string(tiny, 4, &st);
        if (d) leptris_document_free(d);
    }
#ifdef HAVE_PUGIXML
    else if (strcmp(lib, "pugixml") == 0) {
        pugi::xml_document d;
        d.load_buffer(tiny, 4, pugi::parse_default | pugi::parse_ws_pcdata);
    }
#endif
#ifdef HAVE_LIBXML2
    else if (strcmp(lib, "libxml2") == 0) {
        xmlDocPtr d = xmlReadMemory(tiny, 4, NULL, NULL, 0);
        if (d) xmlFreeDoc(d);
    }
#endif
}

/* Child side: run ONE row with isolated-process probe semantics and
 * write "<peak_delta_kb> <rss_peak_kb> <baseline_kb>" to outfile.
 * Returns 0 only when the row exists for the library and was measured. */
static int run_mem_probe(const char* libname, const char* row,
                         const char* outfile) {
#ifdef HAVE_LIBXML2
    xmlInitParser();
#endif
    warm_library(libname);
    Fixtures fx;
    build_fixtures(fx);
    g_bench_row_filter = row;
    g_bench_probe_mode = 1;
    Library lib;
    lib.name = libname;
    dispatch_library_rows(lib, fx, 2);
    for (const auto& r : lib.results) {
        if (!r.applicable || r.id != row || !r.memory_measured) continue;
        FILE* f = fopen(outfile, "w");
        if (!f) return 1;
        fprintf(f, "%zu %zu %zu\n", r.memory_peak_kb, r.memory_rss_peak_kb,
                r.memory_baseline_kb);
        fclose(f);
        return 0;
    }
    return 1;
}

static int spawn_probe_child(const char* exe, const char* lib, const char* row,
                             const char* outfile) {
    const char* args[6];
    args[0] = exe;
    args[1] = "--mem-probe";
    args[2] = lib;
    args[3] = row;
    args[4] = outfile;
    args[5] = NULL;
#if defined(_WIN32)
    intptr_t rc = _spawnvp(_P_WAIT, exe, args);
    return rc == 0 ? 0 : -1;
#else
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        int fd = open("/dev/null", O_WRONLY);
        if (fd >= 0) {
            dup2(fd, 1);
            dup2(fd, 2);
            if (fd > 2) close(fd);
        }
        execvp(exe, (char* const*)args);
        _exit(127);
    }
    int status = 0;
    if (waitpid(pid, &status, 0) < 0) return -1;
    return (WIFEXITED(status) && WEXITSTATUS(status) == 0) ? 0 : -1;
#endif
}

static int probe_row_memory_once(const char* exe, const char* out_dir,
                                 const char* lib, const char* row,
                                 size_t* delta_kb, size_t* peak_kb,
                                 size_t* base_kb) {
    char path[768];
    snprintf(path, sizeof(path), "%s/.memprobe-%s-%s.txt",
             out_dir, lib, row);
    std::remove(path);
    if (spawn_probe_child(exe, lib, row, path) != 0) {
        std::remove(path);
        return 0;
    }
    FILE* f = fopen(path, "r");
    if (!f) return 0;
    unsigned long long d = 0, p = 0, b = 0;
    int n = fscanf(f, "%llu %llu %llu", &d, &p, &b);
    fclose(f);
    std::remove(path);
    if (n != 3) return 0;
    *delta_kb = (size_t)d;
    *peak_kb = (size_t)p;
    *base_kb = (size_t)b;
    return 1;
}

/* Three isolated runs per row, median delta: allocator page-reuse makes
 * a single process's high-water occasionally bimodal (pugixml/libxml2
 * pools read two stacked states on macOS), so one sample would put a
 * coin-flip in the scorecard. */
static int probe_row_memory(const char* exe, const char* out_dir,
                            const char* lib, const char* row,
                            size_t* delta_kb, size_t* peak_kb,
                            size_t* base_kb) {
    struct Sample { size_t d, p, b; };
    Sample s[3];
    int n = 0;
    for (int i = 0; i < 3; i++) {
        Sample t;
        if (!probe_row_memory_once(exe, out_dir, lib, row,
                                   &t.d, &t.p, &t.b))
            continue;
        s[n++] = t;
    }
    if (n == 0) return 0;
    for (int i = 1; i < n; i++) {
        Sample k = s[i];
        int j = i - 1;
        while (j >= 0 && s[j].d > k.d) { s[j + 1] = s[j]; j--; }
        s[j + 1] = k;
    }
    *delta_kb = s[n / 2].d;
    *peak_kb = s[n / 2].p;
    *base_kb = s[n / 2].b;
    return 1;
}

struct MemProbeRecord {
    std::string lib;
    std::string row;
    size_t delta_kb;
    size_t peak_kb;
    size_t base_kb;
};

/* The canonical row ids per library, in the order the dispatch emits
 * them. Mirrors the bench_* functions' id construction; used to drive
 * the memory probes BEFORE any benchmark work so the spawning parent
 * (and therefore the child's inherited RSS high-water) is still tiny. */
static void collect_row_ids(const char* lib, std::vector<std::string>& out) {
    static const char* const shapes[] = {
        "dom_parse_text-heavy-2MB", "dom_parse_attr-heavy-5k",
        "dom_parse_pretty-ws-1MB", "dom_parse_catalog-5000" };
    for (int i = 0; i < 4; i++) out.push_back(shapes[i]);
    const bool has_sax = strcmp(lib, "pugixml") != 0;
    if (has_sax) {
        static const char* const sax_shapes[] = {
            "sax_parse_text-heavy-2MB", "sax_parse_attr-heavy-5k",
            "sax_parse_pretty-ws-1MB", "sax_parse_catalog-5000" };
        for (int i = 0; i < 4; i++) out.push_back(sax_shapes[i]);
    } else {
        /* pugixml journaled rows sit at the same positions in the
         * latency table; keep the canonical order. */
    }
    out.push_back("serialize_attr");
    out.push_back("serialize_text");
    out.push_back("serialize_escape");
    out.push_back("serialize_ns");
    out.push_back("serialize_pretty");
    out.push_back("mutation_append_10k");
    if (strcmp(lib, "leptris") == 0)
        out.push_back("mutation_append_10k_twocall");
    out.push_back("mutation_set_attr_2k");
    out.push_back("xpath_q0");
    out.push_back("xpath_q1");
    out.push_back("xpath_q2");
}

static void probe_all_rows(const char* exe, const char* out_dir,
                           std::vector<MemProbeRecord>& recs) {
    const char* libs[3];
    int nlibs = 0;
    libs[nlibs++] = "leptris";
#ifdef HAVE_PUGIXML
    libs[nlibs++] = "pugixml";
#endif
#ifdef HAVE_LIBXML2
    libs[nlibs++] = "libxml2";
#endif
    for (int li = 0; li < nlibs; li++) {
        std::vector<std::string> rows;
        collect_row_ids(libs[li], rows);
        for (const auto& row : rows) {
            if (g_bench_row_filter && row != g_bench_row_filter) continue;
            size_t d = 0, p = 0, b = 0;
            if (probe_row_memory(exe, out_dir, libs[li], row.c_str(),
                                 &d, &p, &b)) {
                MemProbeRecord rec;
                rec.lib = libs[li];
                rec.row = row;
                rec.delta_kb = d;
                rec.peak_kb = p;
                rec.base_kb = b;
                recs.push_back(rec);
            }
        }
    }
}

static const MemProbeRecord* find_probe(const std::vector<MemProbeRecord>& recs,
                                        const std::string& lib,
                                        const std::string& row) {
    for (const auto& r : recs)
        if (r.lib == lib && r.row == row) return &r;
    return NULL;
}

// ----------------------------------------------------------------------------
// Main

int main(int argc, char** argv) {
    /* Isolated memory-probe child mode: bench_matrix --mem-probe <lib> <row> <out> */
    if (argc >= 5 && strcmp(argv[1], "--mem-probe") == 0)
        return run_mem_probe(argv[2], argv[3], argv[4]);

    const char* exe = argv[0];
    const char* out_dir = "bench-matrix-results";
    int iters = 20;
    int mem_probe = 1;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--iterations") == 0 && i + 1 < argc) {
            iters = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--no-mem-probe") == 0) {
            mem_probe = 0;
        } else if (strcmp(argv[i], "--row") == 0 && i + 1 < argc) {
            g_bench_row_filter = argv[++i];
        } else {
            out_dir = argv[i];
        }
    }

    printf("bench_matrix — full feature matrix (iterations=%d)\n", iters);
    printf("output: %s/\n\n", out_dir);

    /* Isolated-process memory probes (#2536) run FIRST, while this
     * process is still small: the probe child is forked+exec'd from
     * here, and macOS carries the parent's RSS high-water across
     * exec — spawning after the timing phases would seed every child
     * baseline with this process's benchmark footprint. */
    std::vector<MemProbeRecord> mem_recs;
    if (mem_probe) {
        printf("measuring isolated-process peak RSS...\n");
        probe_all_rows(exe, out_dir, mem_recs);
    }

#ifdef HAVE_LIBXML2
    xmlInitParser();
#endif

    Fixtures fx;
    build_fixtures(fx);

    std::vector<Library> libraries;

    // leptris
    {
        Library lib;
        lib.name = "leptris";
        lib.version = LEPTRIS_BENCH_VERSION;  // from PROJECT_VERSION via CMake
        printf("running leptris...\n");
        dispatch_library_rows(lib, fx, iters);
        libraries.push_back(lib);
    }

#ifdef HAVE_PUGIXML
    {
        Library lib;
        lib.name = "pugixml";
        {
            char vbuf[16];
            snprintf(vbuf, sizeof vbuf, "%d.%d",
                     PUGIXML_VERSION / 1000, (PUGIXML_VERSION % 1000) / 10);
            lib.version = vbuf;
        }
        printf("running pugixml...\n");
        dispatch_library_rows(lib, fx, iters);
        libraries.push_back(lib);
    }
#endif

#ifdef HAVE_LIBXML2
    {
        Library lib;
        lib.name = "libxml2";
        lib.version = LIBXML_DOTTED_VERSION;  // the header we compile against
        printf("running libxml2...\n");
        dispatch_library_rows(lib, fx, iters);
        libraries.push_back(lib);
    }
#endif

    /* Attach the isolated-process memory rows collected above. */
    for (auto& lib : libraries) {
        for (auto& r : lib.results) {
            if (!r.applicable) continue;
            const MemProbeRecord* rec =
                find_probe(mem_recs, lib.name, r.id);
            if (rec) {
                r.memory_peak_kb = rec->delta_kb;
                r.memory_rss_peak_kb = rec->peak_kb;
                r.memory_baseline_kb = rec->base_kb;
                r.memory_measured = 1;
            }
        }
    }

    // Write YAML files
    for (const auto& lib : libraries) {
        write_yaml(lib, out_dir);
    }

    // Print summary matrix
    printf("\n=== Summary (latency min µs / throughput MB/s) ===\n");
    printf("%-30s", "benchmark");
    for (const auto& lib : libraries) printf("%16s", lib.name.c_str());
    printf("\n");

    // Collect all unique benchmark ids in order
    std::vector<std::string> ids;
    for (const auto& lib : libraries) {
        for (const auto& r : lib.results) {
            if (!r.applicable) continue;
            if (std::find(ids.begin(), ids.end(), r.id) == ids.end())
                ids.push_back(r.id);
        }
    }
    for (const auto& id : ids) {
        printf("%-30s", id.c_str());
        for (const auto& lib : libraries) {
            const BenchResult* found = nullptr;
            for (const auto& r : lib.results) {
                if (r.id == id && r.applicable) { found = &r; break; }
            }
            if (found)
                printf("%9.0f/%5.1f", found->latency_us_min, found->throughput_mbs);
            else
                printf("%16s", "—");
        }
        printf("\n");
    }

    /* Memory scorecard (#2536). Printed after a blank line so the
     * latency table's parser (scripts/ab_compare.py) stops at the end
     * of the timing rows and ignores this section. */
    bool any_mem = false;
    for (const auto& lib : libraries)
        for (const auto& r : lib.results)
            if (r.applicable && r.memory_measured) any_mem = true;
    if (any_mem) {
        printf("\n=== Memory (isolated-process peak RSS delta, KiB) ===\n");
        printf("%-30s", "benchmark");
        for (const auto& lib : libraries) printf("%16s", lib.name.c_str());
        printf("\n");
        for (const auto& id : ids) {
            printf("%-30s", id.c_str());
            for (const auto& lib : libraries) {
                const BenchResult* found = nullptr;
                for (const auto& r : lib.results) {
                    if (r.id == id && r.applicable) { found = &r; break; }
                }
                if (found && found->memory_measured)
                    printf("%16zu", found->memory_peak_kb);
                else
                    printf("%16s", "—");
            }
            printf("\n");
        }
    }

    printf("\nDone. Run: ruby benchmarks/matrix/bench2html.rb %s/*.yaml "
           "--output bench_report.html\n", out_dir);
    return 0;
}
