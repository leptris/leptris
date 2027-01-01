/* test/xslt30/test_xslt30.cpp — self-hosted XSLT 3.0 conformance
 * runner (slices S6 of docs/XSLT30-STREAMING-DESIGN.md and S4 of
 * docs/XSLT30-SCHEMA-AWARE-DESIGN.md).
 *
 * The upstream saxon-xslt30tests corpus is not public on GitHub and is
 * not available on the build machines, so the cases under
 * test/xslt30/sets/ are authored from the XSLT 3.0 specification
 * semantics and the engine's verified behavior (see README.md and PIN).
 *
 * Each set is a <test-set> of <test-case> elements:
 *
 *   <test-case name="..." feature="..." apply="MODE"
 *              chunk="N" capture-limit="N" validation-mode="strict|lax">
 *     <description>...</description>
 *     <stylesheet file="..."/>  or  <stylesheet><![CDATA[...]]></stylesheet>
 *     <source file="..."/>      or  <source><![CDATA[...]]></source>
 *     <compile-option name="base-uri" value="..."/>
 *     <schema-resource location="..." file="..." expect-base-uri="..."/>
 *     <result compare="exact|normalized|substring"><![CDATA[...]]></result>
 *     <error code="XTSE3430" status="xpath"/>
 *   </test-case>
 *
 * apply modes:
 *   tree            compile + apply through leptris_xslt_apply_string
 *   stream          leptris_xslt_apply_stream (default chunk)
 *   stream-strict   leptris_xslt_apply_stream with require_streamable
 *   parity          tree and stream must agree byte-for-byte, and match
 *                   the expected result
 *   schema          compile (parse_ex when compile options/resources
 *                   are present), assert is_schema_aware, then tree apply
 *   check-streamable  compile + leptris_xslt_check_streamable
 *   validate-source   compile + leptris_xslt_validate_source (strict/lax)
 *   compile-error   compile must fail
 *
 * `file` paths are relative to LEPTRIS_XSLT30_DIR; base-uri values
 * support the token {dir} for that absolute directory.
 *
 * The runner gates: red == 0, every case is either adopted or named
 * excluded, and adopted == expected_adopted (the exact pin, as in
 * test/qt4). LEPTRIS_XSLT30_REPORT=1 prints one LEPT30PIN line per
 * excluded or red case. The per-set LEPT30SETSUM line is printed
 * always. */
#include "leptris.h"
#include "leptris/error.h"
#include <gtest/gtest.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#ifndef LEPTRIS_XSLT30_DIR
#define LEPTRIS_XSLT30_DIR "test/xslt30"
#endif

namespace {

std::string slurp(const std::string& path) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return "";
    std::string s;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) s.append(buf, n);
    fclose(f);
    return s;
}

std::string dir() { return LEPTRIS_XSLT30_DIR; }

std::string resolve_path(const std::string& p) {
    if (p.empty()) return p;
    if (p[0] == '/') return p;
#ifdef _WIN32
    if (p.size() > 1 && p[1] == ':') return p;
#endif
    return dir() + "/" + p;
}

std::string expand_dir(const std::string& s) {
    std::string out;
    const std::string tok = "{dir}";
    size_t i = 0;
    while (i < s.size()) {
        size_t f = s.find(tok, i);
        if (f == std::string::npos) {
            out.append(s, i, std::string::npos);
            break;
        }
        out.append(s, i, f - i);
        out += dir();
        i = f + tok.size();
    }
    return out;
}

const char* local_name(const char* name) {
    const char* c = name ? strchr(name, ':') : NULL;
    return c ? c + 1 : name;
}

LeptrisElement first_child_elem(LeptrisElement e) {
    for (LeptrisElement c = leptris_element_first_child_any(e); c;
         c = leptris_element_next_sibling_any(c)) {
        if (leptris_node_get_type((LeptrisNodeRef)c) ==
            LEPTRIS_NODE_TYPE_ELEMENT)
            return c;
    }
    return NULL;
}

LeptrisElement next_elem(LeptrisElement e) {
    for (LeptrisElement c = leptris_element_next_sibling_any(e); c;
         c = leptris_element_next_sibling_any(c)) {
        if (leptris_node_get_type((LeptrisNodeRef)c) ==
            LEPTRIS_NODE_TYPE_ELEMENT)
            return c;
    }
    return NULL;
}

LeptrisElement find_child(LeptrisElement e, const char* ln) {
    for (LeptrisElement c = first_child_elem(e); c; c = next_elem(c))
        if (strcmp(local_name(leptris_element_name(c)), ln) == 0) return c;
    return NULL;
}

std::string attr(LeptrisElement e, const char* name) {
    const char* v = leptris_element_attribute(e, name);
    return v ? std::string(v) : std::string();
}

bool has_attr(LeptrisElement e, const char* name) {
    return leptris_element_attribute(e, name) != NULL;
}

std::string elem_text(LeptrisElement e) {
    const char* t = e ? leptris_element_text(e) : NULL;
    return t ? std::string(t) : std::string();
}

std::string trim_copy(const std::string& s) {
    size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return "";
    size_t e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

std::string normalize_ws(const std::string& s) {
    std::string out;
    bool pending_space = false;
    for (size_t i = 0; i < s.size(); i++) {
        char c = s[i];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            pending_space = !out.empty();
            continue;
        }
        if (pending_space) out += ' ';
        pending_space = false;
        out += c;
    }
    return out;
}

bool status_from_name(const std::string& name, LeptrisStatus* out) {
    if (name.empty()) return false;
    if (name == "ok") *out = LEPTRIS_OK;
    else if (name == "memory") *out = LEPTRIS_ERROR_MEMORY;
    else if (name == "parse") *out = LEPTRIS_ERROR_PARSE;
    else if (name == "xpath") *out = LEPTRIS_ERROR_XPATH;
    else if (name == "null-arg") *out = LEPTRIS_ERROR_NULL_ARG;
    else if (name == "invalid-arg") *out = LEPTRIS_ERROR_INVALID_ARG;
    else if (name == "not-found") *out = LEPTRIS_ERROR_NOT_FOUND;
    else if (name == "io") *out = LEPTRIS_ERROR_IO;
    else if (name == "not-implemented") *out = LEPTRIS_ERROR_NOT_IMPLEMENTED;
    else if (name == "not-supported") *out = LEPTRIS_ERROR_NOT_SUPPORTED;
    else return false;
    return true;
}

bool code_matches(const std::string& msg, const std::string& code) {
    if (code.empty() || code == "*") return true;
    return msg.find(code) != std::string::npos;
}

struct SchemaResource {
    std::string location;
    std::string bytes;
    std::string file;
    std::string expect_base_uri;
};

struct ResolverState {
    std::vector<SchemaResource> resources;
    std::vector<std::pair<std::string, std::string> > calls;
};

int test_resolver(void* ud, const char* location, const char* base_uri,
                  char** out_bytes, size_t* out_len) {
    ResolverState* st = (ResolverState*)ud;
    std::string loc = location ? location : "";
    std::string base = base_uri ? base_uri : "";
    st->calls.push_back(std::make_pair(loc, base));
    for (size_t i = 0; i < st->resources.size(); i++) {
        if (st->resources[i].location != loc) continue;
        const std::string& b = st->resources[i].bytes;
        *out_bytes = (char*)malloc(b.size() + 1);
        if (!*out_bytes) return 0;
        memcpy(*out_bytes, b.data(), b.size());
        (*out_bytes)[b.size()] = '\0';
        *out_len = b.size();
        return 1;
    }
    return 0;
}

struct Sink {
    std::string out;
    size_t calls = 0;
    size_t max_chunk = 0;
};

size_t sink_write(void* ud, const char* data, size_t len) {
    Sink* s = (Sink*)ud;
    s->calls++;
    if (len > s->max_chunk) s->max_chunk = len;
    s->out.append(data, len);
    return len;
}

struct ErrorExpect {
    bool present = false;
    std::string code;
    std::string status;
};

struct CaseResult {
    bool ok = false;
    std::string why;
};

bool compare_expected(const std::string& actual, const std::string& expected,
                      const std::string& rule, std::string* why) {
    if (rule == "normalized" || rule == "normalize-space") {
        if (normalize_ws(actual) == normalize_ws(expected)) return true;
        *why = "normalized mismatch";
        return false;
    }
    if (rule == "substring" || rule == "contains") {
        if (actual.find(expected) != std::string::npos) return true;
        *why = "expected substring not found";
        return false;
    }
    if (actual == expected) return true;
    *why = "output mismatch";
    return false;
}

/* One catalog test-case description after catalog parsing. */
struct TestCase {
    std::string name;
    std::string feature;
    std::string apply;
    std::string compare_rule;
    std::string stylesheet;
    std::string source;
    std::string expected;
    bool has_result = false;
    ErrorExpect error;
    size_t chunk = 0;
    size_t capture_limit = 0;
    std::string validation_mode;
    std::string base_uri;
    unsigned compile_flags = 0;
    std::vector<SchemaResource> resources;
};

bool parse_case(LeptrisElement tc, TestCase* out, std::string* why) {
    out->name = has_attr(tc, "name") ? attr(tc, "name") : "";
    if (out->name.empty()) {
        *why = "test-case missing @name";
        return false;
    }
    out->feature = attr(tc, "feature");
    out->apply = has_attr(tc, "apply") ? attr(tc, "apply") : "tree";
    if (has_attr(tc, "chunk")) out->chunk = (size_t)strtoul(attr(tc, "chunk").c_str(), NULL, 10);
    if (has_attr(tc, "capture-limit"))
        out->capture_limit = (size_t)strtoul(attr(tc, "capture-limit").c_str(), NULL, 10);
    out->validation_mode = has_attr(tc, "validation-mode")
                               ? attr(tc, "validation-mode")
                               : "strict";

    LeptrisElement ss = find_child(tc, "stylesheet");
    if (!ss) {
        *why = "missing <stylesheet>";
        return false;
    }
    if (has_attr(ss, "file")) {
        out->stylesheet = slurp(resolve_path(attr(ss, "file")));
        if (out->stylesheet.empty()) {
            *why = "stylesheet file unreadable: " + attr(ss, "file");
            return false;
        }
    } else {
        out->stylesheet = elem_text(ss);
    }
    if (out->stylesheet.empty()) {
        *why = "empty stylesheet";
        return false;
    }

    LeptrisElement src = find_child(tc, "source");
    if (src) {
        if (has_attr(src, "file")) {
            out->source = slurp(resolve_path(attr(src, "file")));
            if (out->source.empty()) {
                *why = "source file unreadable: " + attr(src, "file");
                return false;
            }
        } else {
            out->source = elem_text(src);
        }
    }

    LeptrisElement res = find_child(tc, "result");
    if (res) {
        out->has_result = true;
        out->compare_rule = has_attr(res, "compare") ? attr(res, "compare")
                                                     : "exact";
        if (has_attr(res, "file")) {
            out->expected = slurp(resolve_path(attr(res, "file")));
            if (out->expected.empty()) {
                *why = "result file unreadable: " + attr(res, "file");
                return false;
            }
        } else {
            out->expected = elem_text(res);
        }
    }

    LeptrisElement err = find_child(tc, "error");
    if (err) {
        out->error.present = true;
        out->error.code = attr(err, "code");
        out->error.status = attr(err, "status");
        if (out->error.code.empty() && out->error.status.empty()) {
            *why = "<error> needs @code or @status";
            return false;
        }
    }
    if (!out->has_result && !out->error.present) {
        *why = "test-case needs <result> or <error>";
        return false;
    }
    if (out->has_result && out->error.present) {
        *why = "test-case cannot carry both <result> and <error>";
        return false;
    }

    for (LeptrisElement co = first_child_elem(tc); co;
         co = next_elem(co)) {
        if (strcmp(local_name(leptris_element_name(co)),
                   "compile-option") != 0)
            continue;
        std::string nm = attr(co, "name");
        std::string val = attr(co, "value");
        if (nm == "base-uri") {
            out->base_uri = expand_dir(val);
        } else if (nm == "xsd11") {
            if (val == "1" || val == "yes" || val == "true")
                out->compile_flags |= 1u;
        } else {
            *why = "unknown compile-option: " + nm;
            return false;
        }
    }
    for (LeptrisElement sr = first_child_elem(tc); sr;
         sr = next_elem(sr)) {
        if (strcmp(local_name(leptris_element_name(sr)),
                   "schema-resource") != 0)
            continue;
        SchemaResource r;
        r.location = attr(sr, "location");
        r.file = attr(sr, "file");
        r.expect_base_uri = expand_dir(attr(sr, "expect-base-uri"));
        if (r.location.empty() || r.file.empty()) {
            *why = "<schema-resource> needs @location and @file";
            return false;
        }
        r.bytes = slurp(resolve_path(r.file));
        if (r.bytes.empty()) {
            *why = "schema-resource file unreadable: " + r.file;
            return false;
        }
        out->resources.push_back(r);
    }
    return true;
}

std::string error_detail(const ErrorExpect& e, const std::string& msg) {
    return "expected error code [" + e.code + "] status [" + e.status +
           "], got [" + msg + "]";
}

CaseResult run_case(const TestCase& tc) {
    CaseResult cr;
    const std::string& mode = tc.apply;

    /* ---- compile ---- */
    ResolverState rs;
    rs.resources = tc.resources;
    LeptrisXsltCompileOptions opts;
    memset(&opts, 0, sizeof(opts));
    opts.struct_size = sizeof(opts);
    const bool use_ex = !tc.base_uri.empty() || !tc.resources.empty() ||
                        tc.compile_flags != 0;
    LeptrisXslt x = NULL;
    if (use_ex) {
        if (!tc.base_uri.empty()) opts.base_uri = tc.base_uri.c_str();
        if (!tc.resources.empty()) {
            opts.resolve_schema = test_resolver;
            opts.schema_user_data = &rs;
        }
        opts.flags = tc.compile_flags;
        x = leptris_xslt_parse_ex(tc.stylesheet.data(), tc.stylesheet.size(),
                                  &opts);
    } else {
        x = leptris_xslt_parse(tc.stylesheet.data(), tc.stylesheet.size());
    }

    for (size_t i = 0; i < tc.resources.size(); i++) {
        if (tc.resources[i].expect_base_uri.empty()) continue;
        bool found = false;
        for (size_t c = 0; c < rs.calls.size(); c++)
            if (rs.calls[c].first == tc.resources[i].location &&
                rs.calls[c].second == tc.resources[i].expect_base_uri)
                found = true;
        if (!found) {
            if (x) leptris_xslt_free(x);
            cr.why = "resolver not called with location [" +
                     tc.resources[i].location + "] base-uri [" +
                     tc.resources[i].expect_base_uri + "]";
            return cr;
        }
    }

    if (!x) {
        std::string err =
            leptris_last_error() ? leptris_last_error() : std::string();
        if (tc.error.present && tc.error.status.empty() &&
            code_matches(err, tc.error.code)) {
            cr.ok = true;
            return cr;
        }
        cr.why = "compile failed: " + err;
        if (tc.error.present) cr.why = error_detail(tc.error, err);
        return cr;
    }

    if (mode == "compile-error") {
        leptris_xslt_free(x);
        cr.why = "expected compile failure, stylesheet compiled";
        return cr;
    }

    if (mode == "check-streamable") {
        char errbuf[1024];
        errbuf[0] = 0;
        LeptrisStatus st =
            leptris_xslt_check_streamable(x, errbuf, sizeof(errbuf));
        leptris_xslt_free(x);
        if (tc.error.present) {
            if (st == LEPTRIS_OK) {
                cr.why = "check-streamable returned OK, expected error";
                return cr;
            }
            if (!tc.error.status.empty()) {
                LeptrisStatus want = LEPTRIS_OK;
                if (!status_from_name(tc.error.status, &want)) {
                    cr.why = "bad expected status name: " + tc.error.status;
                    return cr;
                }
                if (st != want) {
                    cr.why = error_detail(tc.error, errbuf);
                    return cr;
                }
            }
            if (!code_matches(errbuf, tc.error.code)) {
                cr.why = error_detail(tc.error, errbuf);
                return cr;
            }
            cr.ok = true;
            return cr;
        }
        if (st != LEPTRIS_OK) {
            cr.why = std::string("check-streamable rejected: ") + errbuf;
            return cr;
        }
        cr.ok = true;
        return cr;
    }

    if (mode == "schema") {
        if (!leptris_xslt_is_schema_aware(x)) {
            leptris_xslt_free(x);
            cr.why = "stylesheet is not schema-aware";
            return cr;
        }
    }

    if (tc.source.empty()) {
        leptris_xslt_free(x);
        cr.why = "missing <source>";
        return cr;
    }

    if (mode == "validate-source") {
        LeptrisDocument doc =
            leptris_parse_string(tc.source.data(), tc.source.size(), NULL);
        if (!doc) {
            std::string e =
                leptris_last_error() ? leptris_last_error() : std::string();
            leptris_xslt_free(x);
            cr.why = "source parse failed: " + e;
            return cr;
        }
        unsigned vm = 0;
        if (tc.validation_mode == "lax") vm = 1;
        else if (tc.validation_mode == "strict") vm = 0;
        else {
            leptris_document_free(doc);
            leptris_xslt_free(x);
            cr.why = "bad validation-mode: " + tc.validation_mode;
            return cr;
        }
        char errbuf[1024];
        errbuf[0] = 0;
        LeptrisStatus st =
            leptris_xslt_validate_source(x, doc, vm, errbuf, sizeof(errbuf));
        leptris_document_free(doc);
        leptris_xslt_free(x);
        if (tc.error.present) {
            if (st == LEPTRIS_OK) {
                cr.why = "validate-source returned OK, expected error";
                return cr;
            }
            if (!tc.error.status.empty()) {
                LeptrisStatus want = LEPTRIS_OK;
                if (!status_from_name(tc.error.status, &want)) {
                    cr.why = "bad expected status name: " + tc.error.status;
                    return cr;
                }
                if (st != want) {
                    cr.why = error_detail(tc.error, errbuf);
                    return cr;
                }
            }
            if (!code_matches(errbuf, tc.error.code)) {
                cr.why = error_detail(tc.error, errbuf);
                return cr;
            }
            cr.ok = true;
            return cr;
        }
        if (st != LEPTRIS_OK) {
            cr.why = std::string("validate-source failed: ") + errbuf;
            return cr;
        }
        std::string want = trim_copy(tc.expected);
        if (!want.empty() && want != "OK" && want != "ok") {
            cr.why = "unexpected <result> text for validate-source: " + want;
            return cr;
        }
        cr.ok = true;
        return cr;
    }

    bool is_stream = (mode == "stream" || mode == "stream-strict" ||
                      mode == "parity");
    bool is_schema_tree = (mode == "schema");
    bool is_tree = (mode == "tree" || is_schema_tree || mode == "parity");
    if (!is_stream && !is_tree) {
        leptris_xslt_free(x);
        cr.why = "unknown apply mode: " + mode;
        return cr;
    }

    std::string stream_out;
    std::string tree_out;
    bool have_stream = false, have_tree = false;

    if (is_stream) {
        Sink sink;
        LeptrisXsltOutputStream os;
        os.write = sink_write;
        os.user_data = &sink;
        LeptrisXsltStreamOptions sopts;
        memset(&sopts, 0, sizeof(sopts));
        sopts.struct_size = sizeof(sopts);
        sopts.flags = (mode == "stream-strict") ? 1u : 0u;
        sopts.output_chunk = tc.chunk;
        sopts.capture_limit = tc.capture_limit;
        char errbuf[1024];
        errbuf[0] = 0;
        LeptrisStatus st = leptris_xslt_apply_stream(
            x, tc.source.data(), tc.source.size(), &os, &sopts, errbuf,
            sizeof(errbuf));
        if (tc.error.present) {
            if (st == LEPTRIS_OK) {
                leptris_xslt_free(x);
                cr.why = "stream apply succeeded, expected error";
                return cr;
            }
            if (!tc.error.status.empty()) {
                LeptrisStatus want = LEPTRIS_OK;
                if (!status_from_name(tc.error.status, &want)) {
                    leptris_xslt_free(x);
                    cr.why = "bad expected status name: " + tc.error.status;
                    return cr;
                }
                if (st != want) {
                    leptris_xslt_free(x);
                    cr.why = error_detail(tc.error, errbuf);
                    return cr;
                }
            }
            if (!code_matches(errbuf, tc.error.code)) {
                leptris_xslt_free(x);
                cr.why = error_detail(tc.error, errbuf);
                return cr;
            }
            leptris_xslt_free(x);
            cr.ok = true;
            return cr;
        }
        if (st != LEPTRIS_OK) {
            leptris_xslt_free(x);
            cr.why = std::string("stream apply failed: ") + errbuf;
            return cr;
        }
        stream_out = sink.out;
        have_stream = true;
    }

    if (is_tree) {
        LeptrisDocument doc =
            leptris_parse_string(tc.source.data(), tc.source.size(), NULL);
        if (!doc) {
            std::string e =
                leptris_last_error() ? leptris_last_error() : std::string();
            leptris_xslt_free(x);
            cr.why = "source parse failed: " + e;
            return cr;
        }
        char* out = leptris_xslt_apply_string(x, doc);
        if (tc.error.present && !is_stream) {
            if (out) {
                leptris_free_string(out);
                leptris_document_free(doc);
                leptris_xslt_free(x);
                cr.why = "apply succeeded, expected error";
                return cr;
            }
            std::string err =
                leptris_last_error() ? leptris_last_error() : std::string();
            leptris_document_free(doc);
            leptris_xslt_free(x);
            if (!tc.error.status.empty()) {
                /* tree apply exposes no status; the code diagnostic rides
                 * leptris_last_error. */
                if (!code_matches(err, tc.error.code)) {
                    cr.why = error_detail(tc.error, err);
                    return cr;
                }
            } else if (!code_matches(err, tc.error.code)) {
                cr.why = error_detail(tc.error, err);
                return cr;
            }
            cr.ok = true;
            return cr;
        }
        if (!out) {
            std::string err =
                leptris_last_error() ? leptris_last_error() : std::string();
            leptris_document_free(doc);
            leptris_xslt_free(x);
            cr.why = "tree apply failed: " + err;
            if (tc.error.present) cr.why = error_detail(tc.error, err);
            return cr;
        }
        tree_out = out;
        leptris_free_string(out);
        leptris_document_free(doc);
        have_tree = true;
    }

    leptris_xslt_free(x);

    if (tc.error.present) {
        /* parity / schema tree error path handled above; reaching here
         * with an expectation means something succeeded. */
        cr.why = "operation succeeded, expected error";
        return cr;
    }

    if (mode == "parity") {
        if (!(have_tree && have_stream)) {
            cr.why = "parity run missing an output";
            return cr;
        }
        if (tree_out != stream_out) {
            cr.why = "tree and stream outputs differ; tree [" +
                     tree_out.substr(0, 200) + "] stream [" +
                     stream_out.substr(0, 200) + "]";
            return cr;
        }
        std::string why;
        if (!compare_expected(stream_out, tc.expected, tc.compare_rule,
                              &why)) {
            cr.why = why + "; stream [" + stream_out + "] expected [" +
                     tc.expected + "]";
            return cr;
        }
        cr.ok = true;
        return cr;
    }

    const std::string& actual = have_stream ? stream_out : tree_out;
    std::string why;
    if (!compare_expected(actual, tc.expected, tc.compare_rule, &why)) {
        cr.why = why + "; got [" + actual + "] expected [" + tc.expected + "]";
        return cr;
    }
    cr.ok = true;
    return cr;
}

/* Run one self-hosted catalog set. `excluded_cases` is the named
 * exclusion list; expected_adopted is the exact pin (cases - excluded). */
static void run_test_set(
    const char* set_path, int expected_adopted,
    const std::vector<const char*>& excluded_cases = {}) {
    std::string xml = slurp(resolve_path(set_path));
    ASSERT_FALSE(xml.empty()) << "cannot read set " << set_path;
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument ts = leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(ts, nullptr) << "set parse failed: " << set_path;

    const int report = getenv("LEPTRIS_XSLT30_REPORT") != NULL;
    int cases = 0, adopted = 0, excluded = 0;
    int excluded_matched = 0;
    std::vector<std::string> red;

    for (LeptrisElement tc = find_child(leptris_document_root(ts),
                                        "test-case");
         tc; tc = next_elem(tc)) {
        if (strcmp(local_name(leptris_element_name(tc)), "test-case") != 0)
            continue;
        cases++;
        const std::string cname = has_attr(tc, "name") ? attr(tc, "name")
                                                       : std::string("?");
        bool named_out = false;
        for (size_t i = 0; i < excluded_cases.size(); i++) {
            if (cname == excluded_cases[i]) {
                named_out = true;
                break;
            }
        }
        if (named_out) {
            excluded++;
            excluded_matched++;
            if (report)
                fprintf(stderr, "LEPT30PIN %s %s named-exclude\n", set_path,
                        cname.c_str());
            continue;
        }
        TestCase c;
        std::string why;
        if (!parse_case(tc, &c, &why)) {
            red.push_back(cname + ": " + why);
            continue;
        }
        CaseResult r = run_case(c);
        if (r.ok) {
            adopted++;
        } else {
            if (report)
                fprintf(stderr, "LEPT30PIN %s %s red: %s\n", set_path,
                        cname.c_str(), r.why.c_str());
            red.push_back(cname + ": " + r.why);
        }
    }

    printf("LEPT30SETSUM %s cases=%d adopted=%d excluded=%d red=%zu\n",
           set_path, cases, adopted, excluded, red.size());
    for (size_t i = 0; i < red.size(); i++) ADD_FAILURE() << red[i];
    EXPECT_EQ((int)red.size(), 0);
    EXPECT_EQ(excluded, (int)excluded_cases.size());
    EXPECT_EQ(excluded_matched, (int)excluded_cases.size());
    EXPECT_EQ(cases, adopted + excluded);
    EXPECT_EQ(adopted, expected_adopted);
    leptris_document_free(ts);
}

}  // namespace

/* ---- self-hosted XSLT 3.0 sets (see README.md) ---- */

TEST(Xslt30Suite, StreamModes) {
    run_test_set("sets/stream-modes.xml", 31);
}

TEST(Xslt30Suite, StreamWalker) {
    run_test_set("sets/stream-walker.xml", 29);
}

TEST(Xslt30Suite, StreamAccumulators) {
    run_test_set("sets/stream-accumulators.xml", 19);
}

TEST(Xslt30Suite, Serializer) {
    run_test_set("sets/serializer.xml", 19);
}

TEST(Xslt30Suite, SchemaAware) {
    run_test_set("sets/schema-aware.xml", 40);
}

TEST(Xslt30Suite, TreeStreamParity) {
    run_test_set("sets/tree-stream-parity.xml", 12);
}
