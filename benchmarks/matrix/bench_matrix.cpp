// benchmarks/matrix/bench_matrix.cpp — Full feature matrix: leptris vs pugixml vs libxml2.
//
// Produces one YAML file per library (build/bench-matrix/<library>.yaml) with
// latency (min/median), throughput, CPU (user/sys) and peak-RSS metrics for
// every benchmark shape. Combine with scripts/bench2html.py to generate an
// HTML report with comparison tables and bar charts.
//
// Not every library supports every feature (pugixml has no SAX; libxml2's
// DOM API differs). Unsupported cells are omitted from that library's YAML —
// the HTML generator renders them as N/A.
//
// Usage: bench_matrix [output_dir] [--iterations N]

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>
#include <algorithm>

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
    return {"text-heavy-2MB", b};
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
    return {"attr-heavy-5k", b};
}

static Fixture gen_pretty() {
    size_t cap = 1u << 20;
    std::string b;
    b.reserve(cap);
    b += "<r>\n";
    while (b.size() < cap - 32) b += "  <a/>\n";
    b += "</r>\n";
    return {"pretty-ws-1MB", b};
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
    return {"escape-heavy", b};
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
    return {"ns-heavy", b};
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
    return {"pretty-tree-3.6k", b};
}

static Fixture gen_catalog(int n_items) {
    std::string b;
    b.reserve(n_items * 64 + 16);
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
    return {lbl, b};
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

struct SerShape {
    const Fixture* fx;
    const char* label;
    int indent;
};

static void bench_serialize(Library& lib, const SerShape* shapes,
                            size_t n_shapes, int iters) {
    for (size_t si = 0; si < n_shapes; si++) {
        const SerShape& sh = shapes[si];
        char id[128];
        snprintf(id, sizeof(id), "serialize_%s", sh.label);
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
        "//item[@cat='3']",
        "count(//item)",
        "//item[price > 50.00]",
    };
    size_t len = catalog.xml.size();
    const char* data = catalog.xml.data();

    for (int q = 0; q < 3; q++) {
        char id[128];
        snprintf(id, sizeof(id), "xpath_q%d", q);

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
// Main

int main(int argc, char** argv) {
    const char* out_dir = "bench-matrix-results";
    int iters = 20;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--iterations") == 0 && i + 1 < argc) {
            iters = atoi(argv[++i]);
        } else {
            out_dir = argv[i];
        }
    }

    printf("bench_matrix — full feature matrix (iterations=%d)\n", iters);
    printf("output: %s/\n\n", out_dir);

#ifdef HAVE_LIBXML2
    xmlInitParser();
#endif

    // Generate fixtures
    std::vector<Fixture> parse_fixtures;
    parse_fixtures.push_back(gen_text_heavy());
    parse_fixtures.push_back(gen_attr_heavy());
    parse_fixtures.push_back(gen_pretty());
    parse_fixtures.push_back(gen_catalog(5000));

    Fixture attr_heavy = gen_attr_heavy();
    Fixture text_heavy = gen_text_heavy();
    Fixture escape_heavy = gen_escape_heavy();
    Fixture ns_heavy = gen_ns_heavy();
    Fixture pretty_tree = gen_pretty_tree();
    Fixture catalog = gen_catalog(5000);

    SerShape ser_shapes[] = {
        {&attr_heavy, "attr", 0},
        {&text_heavy, "text", 0},
        {&escape_heavy, "escape", 0},
        {&ns_heavy, "ns", 0},
        {&pretty_tree, "pretty", 2},
    };
    const size_t n_ser_shapes = sizeof(ser_shapes) / sizeof(ser_shapes[0]);

    std::vector<Library> libraries;

    // leptris
    {
        Library lib;
        lib.name = "leptris";
        lib.version = LEPTRIS_BENCH_VERSION;  // from PROJECT_VERSION via CMake
        printf("running leptris...\n");
        bench_dom_parse(lib, parse_fixtures, iters);
        bench_sax_parse(lib, parse_fixtures, iters);
        bench_serialize(lib, ser_shapes, n_ser_shapes, iters);
        bench_mutation(lib, iters);
        bench_xpath(lib, catalog, iters);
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
        bench_dom_parse(lib, parse_fixtures, iters);
        bench_serialize(lib, ser_shapes, n_ser_shapes, iters);
        bench_mutation(lib, iters);
        bench_xpath(lib, catalog, iters);
        libraries.push_back(lib);
    }
#endif

#ifdef HAVE_LIBXML2
    {
        Library lib;
        lib.name = "libxml2";
        lib.version = LIBXML_DOTTED_VERSION;  // the header we compile against
        printf("running libxml2...\n");
        bench_dom_parse(lib, parse_fixtures, iters);
        bench_sax_parse(lib, parse_fixtures, iters);
        bench_serialize(lib, ser_shapes, n_ser_shapes, iters);
        bench_mutation(lib, iters);
        bench_xpath(lib, catalog, iters);
        libraries.push_back(lib);
    }
#endif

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
            if (std::find(ids.begin(), ids.end(), r.id) == ids.end())
                ids.push_back(r.id);
        }
    }
    for (const auto& id : ids) {
        printf("%-30s", id.c_str());
        for (const auto& lib : libraries) {
            const BenchResult* found = nullptr;
            for (const auto& r : lib.results) {
                if (r.id == id) { found = &r; break; }
            }
            if (found)
                printf("%9.0f/%5.1f", found->latency_us_min, found->throughput_mbs);
            else
                printf("%16s", "—");
        }
        printf("\n");
    }

    printf("\nDone. Run: python3 benchmarks/matrix/bench2html.py %s/*.yaml "
           "--output bench_report.html\n", out_dir);
    return 0;
}
