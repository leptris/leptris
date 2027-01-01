// bench_simdxml.cpp — the "beat simdxml" benchmark driver (C++11).
//
// Measures the shapes simdxml publishes (see gen_shapes.py / README.md):
//   parse <file>   parse-only in-process cost: leptris DOM (leptris_parse_string),
//                  leptris in-place (memcpy + parse_string_inplace), SAX push
//                  (no-op handler), pull drain, bulk SAX records, pugixml,
//                  libxml2.
//   query <file> <expr>
//                  end-to-end query cost: parse fresh + evaluate a pre-compiled
//                  expression (leptris, pugixml, libxml2), plus an eval-only
//                  mode (parse once, evaluate N times) for diagnosis.
//   sizes          struct sizes for the footprint comparison (bytes/tag).
//
// Timing: interleaved-median discipline with BOTH wall and CPU time per
// iteration (getrusage RUSAGE_SELF). The CPU column (median and min) is the
// primary figure on shared/loaded machines; wall is reported alongside.
// One timed calibration iteration picks K so a round costs ~30 ms CPU; then
// --rounds rounds of K iterations each.
//
// Output: TSV rows, one per tool:
//   parse <tool> <label> <file> <bytes> <wall_med_ms> <cpu_med_ms> <cpu_min_ms> <mb_per_s_cpu> <iters> <rounds> <status>
//   query <tool> <label> <expr> <file> <kind> <val> <wall_med_ms> <cpu_med_ms> <cpu_min_ms> <mb_per_s_cpu> <mode> <iters> <rounds> <status>
//
// Build: benchmarks/CMakeLists.txt target bench_simdxml (leptris + optional
// pugixml / libxml2).
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <sys/resource.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "leptris.h"
#include "leptris/sax/sax.h"
#include "leptris/flat/il_scan.h"
#include "leptris/index/index.h"

#ifdef HAVE_PUGIXML
#include "pugixml.hpp"
#endif
#ifdef HAVE_LIBXML2
#include <libxml/parser.h>
#include <libxml/xpath.h>
#endif

using Clock = std::chrono::steady_clock;

static double wall_ms() {
    static Clock::time_point start = Clock::now();
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

static double cpu_ms() {
#ifdef _WIN32
    /* Process CPU time (user + kernel), 100-ns units -> ms. */
    FILETIME creation, exit_time, kernel_time, user_time;
    if (GetProcessTimes(GetCurrentProcess(), &creation, &exit_time, &kernel_time,
                        &user_time)) {
        ULARGE_INTEGER k, u;
        k.LowPart = kernel_time.dwLowDateTime;
        k.HighPart = kernel_time.dwHighDateTime;
        u.LowPart = user_time.dwLowDateTime;
        u.HighPart = user_time.dwHighDateTime;
        return (double)(k.QuadPart + u.QuadPart) / 10000.0;
    }
    return 0.0;
#else
    struct rusage ru;
    getrusage(RUSAGE_SELF, &ru);
    return (double)ru.ru_utime.tv_sec * 1000.0 + (double)ru.ru_utime.tv_usec / 1000.0 +
           (double)ru.ru_stime.tv_sec * 1000.0 + (double)ru.ru_stime.tv_usec / 1000.0;
#endif
}

static volatile uint64_t g_sink = 0;

static std::vector<char> read_file(const char* path, std::string& err) {
    FILE* f = std::fopen(path, "rb");
    if (!f) { err = std::string("cannot open ") + path; return {}; }
    std::fseek(f, 0, SEEK_END);
    long sz = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    std::vector<char> buf((size_t)sz + 2, '\0');
    size_t got = std::fread(buf.data(), 1, (size_t)sz, f);
    std::fclose(f);
    if ((long)got != sz) { err = "short read"; return {}; }
    buf[(size_t)sz] = '\0';
    return buf;
}

// ---------------------------------------------------------------- parse tools
// returns 0 = ok (*out = record/element count), 1 = error, 2 = unsupported
typedef int (*parse_fn)(const char* data, size_t len, uint64_t* out);

static int parse_leptris(const char* data, size_t len, uint64_t* out) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(data, len, &st);
    if (!doc) return 1;
    *out = 1;
    leptris_document_free(doc);
    return 0;
}

static int parse_leptris_inplace(const char* data, size_t len, uint64_t* out) {
    // Caller-owned writable buffer: the copy is part of the cost (the
    // block-document parser copies its input too), then in-place parse.
    static std::vector<char> scratch;
    if (scratch.size() < len + 1) scratch.resize(len + 1);
    std::memcpy(scratch.data(), data, len);
    scratch[len] = '\0';
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string_inplace(scratch.data(), len, &st);
    if (!doc) return 1;
    *out = 1;
    leptris_document_free(doc);
    return 0;
}

static int parse_leptris_sax(const char* data, size_t len, uint64_t* out) {
    LeptrisSAXHandler h;
    std::memset(&h, 0, sizeof h);
    int rc = leptris_sax_parse(data, len, &h, NULL);
    *out = 1;
    return rc == 0 ? 0 : 1;
}

static int parse_leptris_pull(const char* data, size_t len, uint64_t* out) {
    LeptrisPullParser p = leptris_pull_new(data, len);
    if (!p) return 1;
    uint64_t n = 0;
    const LeptrisPullEvent* ev;
    while ((ev = leptris_pull_next(p)) != NULL) {
        n++;
        if (ev->type == LEPTRIS_PULL_END_DOCUMENT) break;
        if (ev->type == LEPTRIS_PULL_ERROR) { leptris_pull_free(p); return 1; }
    }
    leptris_pull_free(p);
    *out = n;
    return 0;
}

static int parse_leptris_records(const char* data, size_t len, uint64_t* out) {
    LeptrisSaxRecords* recs = NULL;
    LeptrisStatus st = leptris_sax_records_parse(data, len, 0, &recs);
    if (st == LEPTRIS_ERROR_NOT_SUPPORTED) return 2;
    if (st != LEPTRIS_OK || !recs) return 1;
    *out = (uint64_t)leptris_sax_records_count(recs);
    leptris_sax_records_free(recs);
    return 0;
}

// Structural index (leptris/leptris#2611 phase 2): flat parse, no DOM.
static int parse_leptris_index(const char* data, size_t len, uint64_t* out) {
    LeptrisIndex* ix = NULL;
    LeptrisStatus st = leptris_index_parse(data, len, 0, &ix);
    if (st == LEPTRIS_ERROR_NOT_SUPPORTED) return 2;
    if (st != LEPTRIS_OK || !ix) return 1;
    *out = (uint64_t)leptris_index_tag_count(ix);
    leptris_index_free(ix);
    return 0;
}

// Phase 3: borrowed-input index (no copy of the caller's buffer; the
// buffer outlives each call in the timing loop).
static int parse_leptris_index_borrow(const char* data, size_t len, uint64_t* out) {
    LeptrisIndex* ix = NULL;
    LeptrisStatus st = leptris_index_parse(data, len, LEPTRIS_INDEX_BORROW_INPUT, &ix);
    if (st == LEPTRIS_ERROR_NOT_SUPPORTED) return 2;
    if (st != LEPTRIS_OK || !ix) return 1;
    *out = (uint64_t)leptris_index_tag_count(ix);
    leptris_index_free(ix);
    return 0;
}

// Phase 3: parallel index parse (4 worker threads, chunked at markup-token
// boundaries; identical result to the single-thread index). Phase 10 adds
// 2- and 8-thread rows for the scaling table.
static int parse_leptris_index_par_n(const char* data, size_t len,
                                     unsigned threads, uint64_t* out) {
    LeptrisIndex* ix = NULL;
    LeptrisStatus st =
        leptris_index_parse_parallel(data, len, 0, threads, &ix);
    if (st == LEPTRIS_ERROR_NOT_SUPPORTED) return 2;
    if (st != LEPTRIS_OK || !ix) return 1;
    *out = (uint64_t)leptris_index_tag_count(ix);
    leptris_index_free(ix);
    return 0;
}

static int parse_leptris_index_par(const char* data, size_t len, uint64_t* out) {
    return parse_leptris_index_par_n(data, len, 4, out);
}

static int parse_leptris_index_par2(const char* data, size_t len, uint64_t* out) {
    return parse_leptris_index_par_n(data, len, 2, out);
}

static int parse_leptris_index_par8(const char* data, size_t len, uint64_t* out) {
    return parse_leptris_index_par_n(data, len, 8, out);
}

// Phase 10: 4-thread parallel parse over borrowed input (no copy).
static int parse_leptris_index_par_borrow(const char* data, size_t len,
                                          uint64_t* out) {
    LeptrisIndex* ix = NULL;
    LeptrisStatus st =
        leptris_index_parse_parallel(data, len, LEPTRIS_INDEX_BORROW_INPUT, 4,
                                     &ix);
    if (st == LEPTRIS_ERROR_NOT_SUPPORTED) return 2;
    if (st != LEPTRIS_OK || !ix) return 1;
    *out = (uint64_t)leptris_index_tag_count(ix);
    leptris_index_free(ix);
    return 0;
}

#ifdef HAVE_PUGIXML
static int parse_pugixml(const char* data, size_t len, uint64_t* out) {
    pugi::xml_document doc;
    pugi::xml_parse_result r = doc.load_buffer(data, len);
    if (!r) return 1;
    *out = 1;
    return 0;
}
#endif

#ifdef HAVE_LIBXML2
static int parse_libxml2(const char* data, size_t len, uint64_t* out) {
    xmlDocPtr doc = xmlReadMemory(data, (int)len, NULL, NULL, 0);
    if (!doc) return 1;
    *out = 1;
    xmlFreeDoc(doc);
    return 0;
}
#endif

// ---------------------------------------------------------------- query tools
struct QueryOutcome {
    bool ok;
    std::string kind;   // nodeset / number / boolean / string / error
    std::string val;
};

struct QueryTool {
    virtual ~QueryTool() {}
    virtual bool prepare(const char* expr, std::string& err) = 0;
    virtual bool run_e2e(const char* data, size_t len, QueryOutcome& out) = 0;
    virtual bool run_eval_only(QueryOutcome& out) { out.ok = false; return false; }
    virtual bool setup_parsed(const char* data, size_t len) { (void)data; (void)len; return false; }
    virtual void teardown_parsed() {}
};

struct LeptrisQuery : QueryTool {
    LeptrisXPathCompiled compiled = NULL;
    LeptrisDocument parsed = NULL;
    bool prepare(const char* expr, std::string& err) override {
        compiled = leptris_xpath_compile(expr);
        if (!compiled) { err = "leptris xpath compile failed"; return false; }
        return true;
    }
    static QueryOutcome summarize(LeptrisXPathResult res) {
        QueryOutcome o{false, "error", ""};
        if (!res) return o;
        o.ok = true;
        char buf[64];
        switch (leptris_xpath_result_type(res)) {
            case LEPTRIS_XPATH_NODESET:
                o.kind = "nodeset";
                std::snprintf(buf, sizeof buf, "%zu", leptris_xpath_result_count(res));
                o.val = buf;
                break;
            case LEPTRIS_XPATH_NUMBER:
                o.kind = "number";
                std::snprintf(buf, sizeof buf, "%.6g", leptris_xpath_result_number(res));
                o.val = buf;
                break;
            case LEPTRIS_XPATH_BOOLEAN:
                o.kind = "boolean";
                o.val = leptris_xpath_result_boolean(res) ? "true" : "false";
                break;
            case LEPTRIS_XPATH_STRING: {
                o.kind = "string";
                char* s = leptris_xpath_result_string(res);
                if (s) {
                    std::snprintf(buf, sizeof buf, "len=%zu", std::strlen(s));
                    o.val = buf;
                    leptris_free_string(s);
                }
                break;
            }
            default:
                o.kind = "other";
                break;
        }
        return o;
    }
    bool run_e2e(const char* data, size_t len, QueryOutcome& out) override {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument doc = leptris_parse_string(data, len, &st);
        if (!doc) { out = {false, "error", "parse"}; return false; }
        LeptrisXPathResult res = leptris_xpath_compiled_eval(compiled, doc, NULL);
        out = summarize(res);
        leptris_xpath_result_free(res);
        leptris_document_free(doc);
        return out.ok;
    }
    bool setup_parsed(const char* data, size_t len) override {
        LeptrisStatus st = LEPTRIS_OK;
        parsed = leptris_parse_string(data, len, &st);
        return parsed != NULL;
    }
    void teardown_parsed() override {
        if (parsed) leptris_document_free(parsed);
        parsed = NULL;
    }
    bool run_eval_only(QueryOutcome& out) override {
        LeptrisXPathResult res = leptris_xpath_compiled_eval(compiled, parsed, NULL);
        out = summarize(res);
        leptris_xpath_result_free(res);
        return out.ok;
    }
};

// Structural index query lane: parse into the flat index and evaluate the
// documented XPath subset directly over it (leptris_index_eval).
struct LeptrisIndexQuery : QueryTool {
    LeptrisIndex* parsed = NULL;
    std::string expr_;
    bool prepare(const char* expr, std::string& err) override {
        expr_ = expr;
        // Probe the expression against a tiny index so expressions outside
        // the supported subset report a compile error like the other tools.
        LeptrisIndex* probe = NULL;
        if (leptris_index_parse("<p/>", 4, 0, &probe) != LEPTRIS_OK || !probe) {
            err = "probe parse failed";
            return false;
        }
        LeptrisIndexValue v;
        std::memset(&v, 0, sizeof v);
        LeptrisStatus st = leptris_index_eval(probe, expr, NULL, 0, &v);
        if (v.string) leptris_free_string(v.string);
        leptris_index_free(probe);
        if (st != LEPTRIS_OK) {
            err = "outside the index query subset";
            return false;
        }
        return true;
    }
    static QueryOutcome summarize(LeptrisIndexValue& v) {
        QueryOutcome o{true, "", ""};
        char buf[64];
        switch (v.type) {
            case LEPTRIS_INDEX_VALUE_NODESET:
                o.kind = "nodeset";
                std::snprintf(buf, sizeof buf, "%zu", v.count);
                o.val = buf;
                break;
            case LEPTRIS_INDEX_VALUE_NUMBER:
                o.kind = "number";
                std::snprintf(buf, sizeof buf, "%.6g", v.number);
                o.val = buf;
                break;
            case LEPTRIS_INDEX_VALUE_BOOLEAN:
                o.kind = "boolean";
                o.val = v.boolean ? "true" : "false";
                break;
            case LEPTRIS_INDEX_VALUE_STRING:
                o.kind = "string";
                std::snprintf(buf, sizeof buf, "len=%zu", v.string_len);
                o.val = buf;
                if (v.string) leptris_free_string(v.string);
                v.string = NULL;
                break;
            default:
                o.kind = "other";
                break;
        }
        return o;
    }
    bool eval_expr(const LeptrisIndex* ix, QueryOutcome& out) {
        LeptrisIndexValue v;
        std::memset(&v, 0, sizeof v);
        LeptrisStatus st = leptris_index_eval(ix, expr_.c_str(), NULL, 0, &v);
        if (st != LEPTRIS_OK) {
            if (v.string) leptris_free_string(v.string);
            return false;
        }
        out = summarize(v);
        return out.ok;
    }
    bool run_e2e(const char* data, size_t len, QueryOutcome& out) override {
        LeptrisIndex* ix = NULL;
        if (leptris_index_parse(data, len, 0, &ix) != LEPTRIS_OK || !ix) {
            out = {false, "error", "parse"};
            return false;
        }
        bool ok = eval_expr(ix, out);
        leptris_index_free(ix);
        return ok;
    }
    bool setup_parsed(const char* data, size_t len) override {
        parsed = NULL;
        if (leptris_index_parse(data, len, 0, &parsed) != LEPTRIS_OK) parsed = NULL;
        return parsed != NULL;
    }
    void teardown_parsed() override {
        if (parsed) leptris_index_free(parsed);
        parsed = NULL;
    }
    bool run_eval_only(QueryOutcome& out) override {
        return parsed != NULL && eval_expr(parsed, out);
    }
};

// Phase 3: streaming scalar pushdown — one scan, no index tables
// (leptris_index_stream_eval; supported for the scalar expressions
// count(//x), string(//x[N]), contains(string(//x[N]), 'lit')).
struct LeptrisIndexStreamQuery : QueryTool {
    std::string expr_;
    bool prepare(const char* expr, std::string& err) override {
        expr_ = expr;
        LeptrisIndexValue v;
        std::memset(&v, 0, sizeof v);
        LeptrisStatus st = leptris_index_stream_eval("<p/>", 4, expr, &v);
        if (v.string) leptris_free_string(v.string);
        if (st != LEPTRIS_OK) {
            err = "outside the streaming scalar subset";
            return false;
        }
        return true;
    }
    bool run_e2e(const char* data, size_t len, QueryOutcome& out) override {
        LeptrisIndexValue v;
        std::memset(&v, 0, sizeof v);
        LeptrisStatus st = leptris_index_stream_eval(data, len, expr_.c_str(), &v);
        if (st != LEPTRIS_OK) {
            if (v.string) leptris_free_string(v.string);
            out = {false, "error", "parse"};
            return false;
        }
        QueryOutcome o{true, "", ""};
        char buf[64];
        switch (v.type) {
            case LEPTRIS_INDEX_VALUE_NUMBER:
                o.kind = "number";
                std::snprintf(buf, sizeof buf, "%.6g", v.number);
                o.val = buf;
                break;
            case LEPTRIS_INDEX_VALUE_BOOLEAN:
                o.kind = "boolean";
                o.val = v.boolean ? "true" : "false";
                break;
            case LEPTRIS_INDEX_VALUE_STRING:
                o.kind = "string";
                std::snprintf(buf, sizeof buf, "len=%zu", v.string_len);
                o.val = buf;
                if (v.string) leptris_free_string(v.string);
                break;
            default:
                o.kind = "other";
                break;
        }
        out = o;
        return out.ok;
    }
};

#ifdef HAVE_PUGIXML
struct PugiQuery : QueryTool {
    pugi::xpath_query* q = NULL;
    pugi::xml_document* parsed = NULL;
    bool prepare(const char* expr, std::string& err) override {
        try { q = new pugi::xpath_query(expr); }
        catch (const pugi::xpath_exception& e) { err = e.what(); return false; }
        return true;
    }
    static QueryOutcome summarize(pugi::xml_document& doc, pugi::xpath_query* q) {
        QueryOutcome o{true, "", ""};
        char buf[64];
        pugi::xpath_node xn(doc);
        try {
            switch (q->return_type()) {
                case pugi::xpath_type_node_set: {
                    pugi::xpath_node_set ns = q->evaluate_node_set(xn);
                    o.kind = "nodeset";
                    std::snprintf(buf, sizeof buf, "%zu", ns.size());
                    o.val = buf;
                    break;
                }
                case pugi::xpath_type_number: {
                    o.kind = "number";
                    std::snprintf(buf, sizeof buf, "%.6g", q->evaluate_number(xn));
                    o.val = buf;
                    break;
                }
                case pugi::xpath_type_boolean:
                    o.kind = "boolean";
                    o.val = q->evaluate_boolean(xn) ? "true" : "false";
                    break;
                case pugi::xpath_type_string: {
                    o.kind = "string";
                    pugi::string_t s = q->evaluate_string(xn);
                    std::snprintf(buf, sizeof buf, "len=%zu", (size_t)s.size());
                    o.val = buf;
                    break;
                }
                default:
                    o.kind = "other";
                    break;
            }
        } catch (const pugi::xpath_exception&) {
            return {false, "error", ""};
        }
        return o;
    }
    bool run_e2e(const char* data, size_t len, QueryOutcome& out) override {
        pugi::xml_document doc;
        pugi::xml_parse_result r = doc.load_buffer(data, len);
        if (!r) { out = {false, "error", "parse"}; return false; }
        out = summarize(doc, q);
        return out.ok;
    }
    bool setup_parsed(const char* data, size_t len) override {
        parsed = new pugi::xml_document();
        pugi::xml_parse_result r = parsed->load_buffer(data, len);
        if (!r) { delete parsed; parsed = NULL; return false; }
        return true;
    }
    void teardown_parsed() override { delete parsed; parsed = NULL; }
    bool run_eval_only(QueryOutcome& out) override {
        out = summarize(*parsed, q);
        return out.ok;
    }
};
#endif

#ifdef HAVE_LIBXML2
struct Libxml2Query : QueryTool {
    xmlXPathCompExprPtr comp = NULL;
    xmlDocPtr parsed = NULL;
    bool prepare(const char* expr, std::string& err) override {
        comp = xmlXPathCompile((const xmlChar*)expr);
        if (!comp) { err = "libxml2 xpath compile failed"; return false; }
        return true;
    }
    static QueryOutcome summarize(xmlXPathObjectPtr obj) {
        QueryOutcome o{false, "error", ""};
        if (!obj) return o;
        o.ok = true;
        char buf[64];
        switch (obj->type) {
            case XPATH_NODESET:
                o.kind = "nodeset";
                std::snprintf(buf, sizeof buf, "%d",
                              obj->nodesetval ? obj->nodesetval->nodeNr : 0);
                o.val = buf;
                break;
            case XPATH_NUMBER:
                o.kind = "number";
                std::snprintf(buf, sizeof buf, "%.6g", obj->floatval);
                o.val = buf;
                break;
            case XPATH_BOOLEAN:
                o.kind = "boolean";
                o.val = obj->boolval ? "true" : "false";
                break;
            case XPATH_STRING:
                o.kind = "string";
                std::snprintf(buf, sizeof buf, "len=%zu",
                              obj->stringval ? std::strlen((const char*)obj->stringval) : 0u);
                o.val = buf;
                break;
            default:
                o.kind = "other";
                break;
        }
        return o;
    }
    bool run_e2e(const char* data, size_t len, QueryOutcome& out) override {
        xmlDocPtr doc = xmlReadMemory(data, (int)len, NULL, NULL, 0);
        if (!doc) { out = {false, "error", "parse"}; return false; }
        xmlXPathContextPtr ctx = xmlXPathNewContext(doc);
        xmlXPathObjectPtr obj = xmlXPathCompiledEval(comp, ctx);
        out = summarize(obj);
        xmlXPathFreeObject(obj);
        xmlXPathFreeContext(ctx);
        xmlFreeDoc(doc);
        return out.ok;
    }
    bool setup_parsed(const char* data, size_t len) override {
        parsed = xmlReadMemory(data, (int)len, NULL, NULL, 0);
        return parsed != NULL;
    }
    void teardown_parsed() override {
        if (parsed) xmlFreeDoc(parsed);
        parsed = NULL;
    }
    bool run_eval_only(QueryOutcome& out) override {
        xmlXPathContextPtr ctx = xmlXPathNewContext(parsed);
        xmlXPathObjectPtr obj = xmlXPathCompiledEval(comp, ctx);
        out = summarize(obj);
        xmlXPathFreeObject(obj);
        xmlXPathFreeContext(ctx);
        return out.ok;
    }
};
#endif

// ---------------------------------------------------------------- timing core
static double median_of(std::vector<double>& v) {
    std::sort(v.begin(), v.end());
    size_t n = v.size();
    return n % 2 ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
}
static double min_of(const std::vector<double>& v) {
    return v.empty() ? 0.0 : *std::min_element(v.begin(), v.end());
}

// K per round: ~30 ms of measured CPU, hard-capped at 200 so a fast-but-
// slow-to-start tool (or a CPU-time/wall mismatch under heavy contention)
// can never spin for long. The caller additionally honours --timebox.
static long pick_k(double cpu_one_ms) {
    long K = 1;
    if (cpu_one_ms > 0.0) {
        double want = 30.0 / cpu_one_ms;
        if (want > 200) want = 200;
        if (want < 1) want = 1;
        K = (long)std::ceil(want);
    }
    return K;
}

// Wall-clock timebox (seconds since process start), 0 = none.
static double g_timebox_s = 120.0;
static bool timebox_hit() {
    return g_timebox_s > 0.0 && wall_ms() > g_timebox_s * 1000.0;
}

struct ParseRow {
    const char* name;
    parse_fn fn;
};

static void run_parse_tool(const char* tool, parse_fn fn, const char* file,
                           const char* label, const std::vector<char>& buf,
                           size_t len, int rounds) {
    uint64_t cnt = 0;
    double c0 = cpu_ms(), w0 = wall_ms();
    int rc = fn(buf.data(), len, &cnt);
    double c1 = cpu_ms() - c0, w1 = wall_ms() - w0;
    (void)w1;
    if (rc != 0) {
        std::printf("parse\t%s\t%s\t%s\t%zu\t-\t-\t-\t-\t-\t-\t%s\n", tool, label, file,
                    len, rc == 2 ? "unsupported" : "error");
        return;
    }
    long K = pick_k(c1);
    std::vector<double> wall_per, cpu_per;
    for (int rd = 0; rd < rounds; rd++) {
        if (rd > 0 && timebox_hit()) break;
        double cw0 = wall_ms(), cc0 = cpu_ms();
        uint64_t acc = 0;
        bool bad = false;
        bool tb = false;
        for (long i = 0; i < K; i++) {
            if ((i & 15) == 15 && timebox_hit()) { tb = true; break; }
            uint64_t x = 0;
            if (fn(buf.data(), len, &x) != 0) { bad = true; break; }
            acc += x;
        }
        double cw1 = wall_ms() - cw0, cc1 = cpu_ms() - cc0;
        if (tb) break;
        if (bad) {
            std::printf("parse\t%s\t%s\t%s\t%zu\t-\t-\t-\t-\t-\t-\tunsupported\n", tool,
                        label, file, len);
            return;
        }
        g_sink += acc;
        wall_per.push_back(cw1 / (double)K);
        cpu_per.push_back(cc1 / (double)K);
    }
    if (wall_per.empty()) {
        std::printf("parse\t%s\t%s\t%s\t%zu\t-\t-\t-\t-\t%ld\t%d\ttimebox\n",
                    tool, label, file, len, K, (int)wall_per.size());
        return;
    }
    double wmed = median_of(wall_per), cmed = median_of(cpu_per);
    double cmin = min_of(cpu_per);
    double mbps = cmed > 0 ? ((double)len / (1024.0 * 1024.0)) / (cmed / 1000.0) : 0.0;
    std::printf("parse\t%s\t%s\t%s\t%zu\t%.6f\t%.6f\t%.6f\t%.2f\t%ld\t%d\tok\n",
                tool, label, file, len, wmed, cmed, cmin, mbps, K, (int)wall_per.size());
}

static void run_query_tool(QueryTool* qt, const char* tool, const char* file,
                           const char* label, const char* expr,
                           const std::vector<char>& buf, size_t len,
                           int rounds, bool eval_only) {
    QueryOutcome io{false, "error", ""};
    bool ok;
    double c0 = cpu_ms();
    if (eval_only) {
        if (!qt->setup_parsed(buf.data(), len)) {
            std::printf("query\t%s\t%s\t%s\t%s\t-\t-\t-\t-\t-\t-\t%s\t-\t-\tunsupported\n",
                        tool, label, expr, file, eval_only ? "evalonly" : "e2e");
            return;
        }
        ok = qt->run_eval_only(io);
    } else {
        ok = qt->run_e2e(buf.data(), len, io);
    }
    double c1 = cpu_ms() - c0;
    if (!ok) {
        std::printf("query\t%s\t%s\t%s\t%s\t-\t-\t-\t-\t-\t-\t%s\t-\t-\tunsupported\n",
                    tool, label, expr, file, eval_only ? "evalonly" : "e2e");
        if (eval_only) qt->teardown_parsed();
        return;
    }
    long K = pick_k(c1);
    std::vector<double> wall_per, cpu_per;
    for (int rd = 0; rd < rounds; rd++) {
        if (rd > 0 && timebox_hit()) break;
        double cw0 = wall_ms(), cc0 = cpu_ms();
        bool bad = false;
        bool tb = false;
        for (long i = 0; i < K; i++) {
            if ((i & 15) == 15 && timebox_hit()) { tb = true; break; }
            QueryOutcome o;
            bool good = eval_only ? qt->run_eval_only(o) : qt->run_e2e(buf.data(), len, o);
            if (!good) { bad = true; break; }
            g_sink += (uint64_t)o.val.size();
        }
        double cw1 = wall_ms() - cw0, cc1 = cpu_ms() - cc0;
        if (tb) break;
        if (bad) { K = 0; break; }
        wall_per.push_back(cw1 / (double)K);
        cpu_per.push_back(cc1 / (double)K);
    }
    if (eval_only) qt->teardown_parsed();
    if (K == 0 || cpu_per.empty()) {
        std::printf("query\t%s\t%s\t%s\t%s\t-\t-\t-\t-\t-\t-\t%s\t-\t-\t%s\n",
                    tool, label, expr, file, eval_only ? "evalonly" : "e2e",
                    K == 0 ? "unsupported" : "timebox");
        return;
    }
    double wmed = median_of(wall_per), cmed = median_of(cpu_per);
    double cmin = min_of(cpu_per);
    double mbps = cmed > 0 ? ((double)len / (1024.0 * 1024.0)) / (cmed / 1000.0) : 0.0;
    std::printf("query\t%s\t%s\t%s\t%s\t%s\t%s\t%.6f\t%.6f\t%.6f\t%.2f\t%s\t%ld\t%d\tok\n",
                tool, label, expr, file, io.kind.c_str(), io.val.c_str(),
                wmed, cmed, cmin, mbps, eval_only ? "evalonly" : "e2e", K, (int)wall_per.size());
}

// bigquery (phase 10): mmap'd large-file end-to-end rows. Parses with
// LEPTRIS_INDEX_BORROW_INPUT over the mapped bytes (no input copy), times
// parse and eval separately, and prints median/min wall + CPU per round
// (one parse per round, no calibration). Variants:
//   leptris_index_mmap      single-thread borrow parse + eval
//   leptris_index_mmap_par  parallel borrow parse (--threads, default 4) + eval
//   leptris_index_stream    streaming scalar pushdown (scalar expressions)
static int run_bigquery(const char* file, const char* expr, const char* label,
                        unsigned threads, int rounds) {
#ifdef _WIN32
    (void)file; (void)expr; (void)label; (void)threads; (void)rounds;
    std::fprintf(stderr, "bigquery (mmap) is not supported on Windows\n");
    return 2;
#else
    if (rounds < 1) rounds = 1;
    int fd = open(file, O_RDONLY);
    if (fd < 0) { std::fprintf(stderr, "cannot open %s\n", file); return 2; }
    struct stat fst;
    if (fstat(fd, &fst) != 0 || fst.st_size <= 0) {
        close(fd);
        std::fprintf(stderr, "cannot stat %s\n", file);
        return 2;
    }
    size_t len = (size_t)fst.st_size;
    void* map = mmap(NULL, len, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (map == MAP_FAILED) { std::fprintf(stderr, "mmap failed\n"); return 2; }
    const char* data = (const char*)map;

    bool stream_ok = true;
    {
        LeptrisIndexValue v;
        std::memset(&v, 0, sizeof v);
        LeptrisStatus ps = leptris_index_stream_eval("<p/>", 4, expr, &v);
        if (v.string) leptris_free_string(v.string);
        if (ps != LEPTRIS_OK) stream_ok = false;
    }
    char valbuf[64];
    auto summarize = [&](LeptrisIndexValue& v, std::string& val) -> bool {
        switch (v.type) {
            case LEPTRIS_INDEX_VALUE_NODESET:
                val = "nodeset:" + std::to_string(v.count);
                return true;
            case LEPTRIS_INDEX_VALUE_NUMBER:
                std::snprintf(valbuf, sizeof valbuf, "%.6g", v.number);
                val = valbuf;
                return true;
            case LEPTRIS_INDEX_VALUE_BOOLEAN:
                val = v.boolean ? "true" : "false";
                return true;
            case LEPTRIS_INDEX_VALUE_STRING: {
                std::snprintf(valbuf, sizeof valbuf, "len=%zu", v.string_len);
                val = valbuf;
                if (v.string) { leptris_free_string(v.string); v.string = NULL; }
                return true;
            }
            default:
                return false;
        }
    };

    for (int variant = 0; variant < 3; variant++) {
        const char* tool = variant == 0 ? "leptris_index_stream"
                           : variant == 1 ? "leptris_index_mmap"
                                          : "leptris_index_mmap_par";
        if (variant == 0 && !stream_ok) {
            std::printf("bigquery\t%s\t%s\t%s\t%s\t%zu\t-\t-\t-\t-\t-\t-\t-\tunsupported\n",
                        tool, label, expr, file, len);
            continue;
        }
        std::vector<double> pw, ew, tw, wmin, cp;
        std::string val;
        bool bad = false;
        LeptrisStatus st = LEPTRIS_OK;
        for (int rd = 0; rd < rounds; rd++) {
            double t0 = wall_ms(), c0 = cpu_ms();
            double t1 = t0, t2 = t0;
            st = LEPTRIS_OK;
            if (variant == 0) {
                LeptrisIndexValue v;
                std::memset(&v, 0, sizeof v);
                st = leptris_index_stream_eval(data, len, expr, &v);
                t1 = wall_ms();
                if (st != LEPTRIS_OK || !summarize(v, val)) bad = true;
                t2 = t1;
            } else {
                LeptrisIndex* ix = NULL;
                st = variant == 1
                    ? leptris_index_parse(data, len, LEPTRIS_INDEX_BORROW_INPUT, &ix)
                    : leptris_index_parse_parallel(data, len, LEPTRIS_INDEX_BORROW_INPUT,
                                                   threads, &ix);
                t1 = wall_ms();
                if (st != LEPTRIS_OK || !ix) {
                    bad = true;
                } else {
                    LeptrisIndexValue v;
                    std::memset(&v, 0, sizeof v);
                    LeptrisStatus es = leptris_index_eval(ix, expr, NULL, 0, &v);
                    t2 = wall_ms();
                    if (es != LEPTRIS_OK || !summarize(v, val)) bad = true;
                    leptris_index_free(ix);
                }
            }
            double t3 = wall_ms(), c3 = cpu_ms();
            if (bad) break;
            pw.push_back(t1 - t0);
            ew.push_back(t2 - t1);
            tw.push_back(t3 - t0);
            wmin.push_back(t3 - t0);
            cp.push_back(c3 - c0);
        }
        if (bad || tw.empty()) {
            std::printf("bigquery\t%s\t%s\t%s\t%s\t%zu\t-\t-\t-\t-\t-\t-\t%s\n",
                        tool, label, expr, file, len,
                        (st == LEPTRIS_ERROR_NOT_SUPPORTED ? "unsupported" : "error"));
            continue;
        }
        double pmed = variant == 0 ? 0.0 : median_of(pw);
        double emed = median_of(ew);
        double twmed = median_of(tw), twmin = min_of(wmin), cmed = median_of(cp);
        std::printf("bigquery\t%s\t%s\t%s\t%s\t%zu\t%.3f\t%.3f\t%.3f\t%.3f\t%.3f\t%s\tok\n",
                    tool, label, expr, file, len, pmed, emed, twmed, twmin, cmed,
                    val.c_str());
    }
    munmap(map, len);
    return 0;
#endif
}

static void usage() {
    std::fprintf(stderr,
        "usage: bench_simdxml parse <file> [--label L] [--rounds R] [--tools a,b,c]\n"
        "       bench_simdxml query <file> <expr> [--label L] [--rounds R] [--tools a,b,c] [--eval-only] [--timebox SECS]\n"
        "       bench_simdxml index <file> [--label L]\n"
        "       bench_simdxml bigquery <file> <expr> [--label L] [--rounds R] [--threads N]\n"
        "       bench_simdxml sizes\n");
}

int main(int argc, char** argv) {
    if (argc < 2) { usage(); return 2; }
    std::string cmd = argv[1];
    if (cmd == "sizes") {
        std::printf("sizes\tLeptrisSaxRecord\t%zu\n", sizeof(LeptrisSaxRecord));
        std::printf("sizes\tLeptrisSaxAttr\t%zu\n", sizeof(LeptrisSaxAttr));
        std::printf("sizes\tIlRec\t%zu\n", sizeof(IlRec));
        std::printf("sizes\tIlAttr\t%zu\n", sizeof(IlAttr));
        std::printf("sizes\tLeptrisIndexTag\t%zu\n", sizeof(LeptrisIndexTag));
        std::printf("sizes\tLeptrisIndexAttr\t%zu\n", sizeof(LeptrisIndexAttr));
        std::printf("sizes\tLeptrisIndexText\t%zu\n", sizeof(LeptrisIndexText));
        std::printf("sizes\tLeptrisIndexMisc\t%zu\n", sizeof(LeptrisIndexMisc));
        std::printf("sizes\tLeptrisIndexName\t%zu\n", sizeof(LeptrisIndexName));
        return 0;
    }
    if (cmd == "bigquery") {
        if (argc < 4) { usage(); return 2; }
        const char* bf = argv[2];
        const char* bexpr = argv[3];
        const char* blabel = bf;
        unsigned bthreads = 4;
        int brounds = 3;
        for (int i = 4; i < argc; i++) {
            std::string a = argv[i];
            if (a == "--label" && i + 1 < argc) blabel = argv[++i];
            else if (a == "--threads" && i + 1 < argc) bthreads = (unsigned)std::atoi(argv[++i]);
            else if (a == "--rounds" && i + 1 < argc) brounds = std::atoi(argv[++i]);
        }
        return run_bigquery(bf, bexpr, blabel, bthreads, brounds);
    }
    if (cmd == "index") {
        // structural index stats: parse once and report counts + bytes/tag
        if (argc < 3) { usage(); return 2; }
        const char* f = argv[2];
        const char* lbl = f;
        for (int i = 3; i < argc; i++) {
            std::string a = argv[i];
            if (a == "--label" && i + 1 < argc) lbl = argv[++i];
        }
        std::string err;
        std::vector<char> buf = read_file(f, err);
        if (buf.empty()) { std::fprintf(stderr, "%s\n", err.c_str()); return 2; }
        size_t n = buf.size() - 2;
        LeptrisIndex* ix = NULL;
        LeptrisStatus st = leptris_index_parse(buf.data(), n, 0, &ix);
        if (st != LEPTRIS_OK || !ix) {
            std::printf("index\t%s\t%s\t%zu\t-error\t%s\n", lbl, f, n,
                        st == LEPTRIS_ERROR_NOT_SUPPORTED ? "unsupported" : "error");
            return 1;
        }
        size_t na = 0, nt = 0, nm = 0, nn = 0;
        leptris_index_attrs(ix, &na);
        leptris_index_texts(ix, &nt);
        leptris_index_miscs(ix, &nm);
        leptris_index_names(ix, &nn);
        const size_t ntags = leptris_index_tag_count(ix);
        const size_t core = ntags * sizeof(LeptrisIndexTag);
        const size_t mem = leptris_index_memory_bytes(ix);
        const double d = ntags ? (double)ntags : 1.0;
        // label file input_bytes tags attrs texts miscs names
        //   bytes_per_tag_core bytes_per_tag_other bytes_per_tag_total input_bytes_per_tag
        std::printf("index\t%s\t%s\t%zu\t%zu\t%zu\t%zu\t%zu\t%zu\t%.2f\t%.2f\t%.2f\t%.2f\n",
                    lbl, f, n, ntags, na, nt, nm, nn,
                    ntags ? (double)core / d : 0.0,
                    ntags ? (double)(mem - core) / d : 0.0,
                    ntags ? (double)mem / d : 0.0,
                    ntags ? (double)n / d : 0.0);
        leptris_index_free(ix);
        return 0;
    }
    bool is_query = cmd == "query";
    int need = is_query ? 4 : 3;
    if (argc < need) { usage(); return 2; }
    const char* file = argv[2];
    const char* expr = is_query ? argv[3] : NULL;
    const char* label = file;
    int rounds = 7;
    bool eval_only = false;
    std::string tools = "leptris,leptris_inplace,leptris_sax,leptris_pull,leptris_records,leptris_index,leptris_index_borrow,leptris_index_par,leptris_index_stream,pugixml,libxml2";
    for (int i = need; i < argc; i++) {
        std::string a = argv[i];
        if (a == "--rounds" && i + 1 < argc) rounds = std::atoi(argv[++i]);
        else if (a == "--label" && i + 1 < argc) label = argv[++i];
        else if (a == "--tools" && i + 1 < argc) tools = argv[++i];
        else if (a == "--eval-only") eval_only = true;
        else if (a == "--timebox" && i + 1 < argc) g_timebox_s = std::atof(argv[++i]);
    }
    std::string err;
    std::vector<char> buf = read_file(file, err);
    if (buf.empty()) { std::fprintf(stderr, "%s\n", err.c_str()); return 2; }
    size_t len = buf.size() - 2;
    // exact token match against the comma-separated list (so "leptris" does
    // not match "leptris_sax" etc.)
    auto has = [&](const char* t) {
        if (tools == "all") return true;
        std::string tok(t);
        size_t pos = 0;
        while (pos <= tools.size()) {
            size_t comma = tools.find(',', pos);
            std::string item = tools.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos);
            if (item == tok) return true;
            if (comma == std::string::npos) break;
            pos = comma + 1;
        }
        return false;
    };
    if (!is_query) {
        ParseRow rows[] = {
            {"leptris", parse_leptris},
            {"leptris_inplace", parse_leptris_inplace},
            {"leptris_sax", parse_leptris_sax},
            {"leptris_pull", parse_leptris_pull},
            {"leptris_records", parse_leptris_records},
            {"leptris_index", parse_leptris_index},
            {"leptris_index_borrow", parse_leptris_index_borrow},
            {"leptris_index_par", parse_leptris_index_par},
            {"leptris_index_par2", parse_leptris_index_par2},
            {"leptris_index_par8", parse_leptris_index_par8},
            {"leptris_index_par_borrow", parse_leptris_index_par_borrow},
#ifdef HAVE_PUGIXML
            {"pugixml", parse_pugixml},
#endif
#ifdef HAVE_LIBXML2
            {"libxml2", parse_libxml2},
#endif
        };
        for (const ParseRow& row : rows) {
            if (has(row.name))
                run_parse_tool(row.name, row.fn, file, label, buf, len, rounds);
        }
        return 0;
    }
    // query mode
#ifdef HAVE_PUGIXML
    if (has("pugixml")) {
        PugiQuery q; std::string e;
        if (q.prepare(expr, e)) run_query_tool(&q, "pugixml", file, label, expr, buf, len, rounds, eval_only);
        else std::printf("query\tpugixml\t%s\t%s\t%s\t-\t-\t-\t-\t-\t-\t%s\t-\t-\tcompile-error:%s\n", label, expr, file, eval_only ? "evalonly" : "e2e", e.c_str());
    }
#endif
#ifdef HAVE_LIBXML2
    if (has("libxml2")) {
        Libxml2Query q; std::string e;
        if (q.prepare(expr, e)) run_query_tool(&q, "libxml2", file, label, expr, buf, len, rounds, eval_only);
        else std::printf("query\tlibxml2\t%s\t%s\t%s\t-\t-\t-\t-\t-\t-\t%s\t-\t-\tcompile-error:%s\n", label, expr, file, eval_only ? "evalonly" : "e2e", e.c_str());
    }
#endif
    if (has("leptris")) {
        LeptrisQuery q; std::string e;
        if (q.prepare(expr, e)) run_query_tool(&q, "leptris", file, label, expr, buf, len, rounds, eval_only);
        else std::printf("query\tleptris\t%s\t%s\t%s\t-\t-\t-\t-\t-\t-\t%s\t-\t-\tcompile-error:%s\n", label, expr, file, eval_only ? "evalonly" : "e2e", e.c_str());
    }
    if (has("leptris_index")) {
        LeptrisIndexQuery q; std::string e;
        if (q.prepare(expr, e)) run_query_tool(&q, "leptris_index", file, label, expr, buf, len, rounds, eval_only);
        else std::printf("query\tleptris_index\t%s\t%s\t%s\t-\t-\t-\t-\t-\t-\t%s\t-\t-\tcompile-error:%s\n", label, expr, file, eval_only ? "evalonly" : "e2e", e.c_str());
    }
    if (has("leptris_index_stream")) {
        LeptrisIndexStreamQuery q; std::string e;
        if (q.prepare(expr, e)) run_query_tool(&q, "leptris_index_stream", file, label, expr, buf, len, rounds, eval_only);
        else std::printf("query\tleptris_index_stream\t%s\t%s\t%s\t-\t-\t-\t-\t-\t-\t%s\t-\t-\tcompile-error:%s\n", label, expr, file, eval_only ? "evalonly" : "e2e", e.c_str());
    }
    return 0;
}
