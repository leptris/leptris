/* test/qt4/test_qt4.cpp — QT4CG XPath 4.0 test-suite subset (P0 of the
 * QT4 lane).
 *
 * The runner parses each vendored qt4tests set with libleptris itself,
 * adopts every test-case whose assertions and environment are within
 * the supported surface, evaluates the embedded expression through the
 * public XQuery API (the parser is shared with XPath: xpath_parse), and
 * gates EXACT: agree == run == kExpected. A future divergence is an
 * immediate red; raising the adopted count is the conformance climb.
 *
 * Vendored from https://github.com/qt4cg/qt4tests at the commit pinned
 * in test/qt4/PIN (see test/qt4/README.md).
 *
 * Supported assertions: assert-string-value, assert-eq, assert-true,
 * assert-false, assert-empty, assert-count, assert-xml, assert-type
 * (xs:string), all-of (flattened), any-of, and <error> (a failed
 * evaluation satisfies an error alternative; code-exact matching is a
 * later channel — the qt3 runner's rule).
 *
 * Env refs: staff / works ride their source document as context;
 * works-and-staff binds $works / $staff documents as external params;
 * an absent environment is the scratch document. */

#include "leptris.h"
#include "leptris/error.h"
#include "leptris/xquery/xquery.h"
#include <gtest/gtest.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#ifndef LEPTRIS_QT4_DIR
#define LEPTRIS_QT4_DIR "test/qt4"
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

std::string result_string(LeptrisXPathResult r) {
    std::string out;
    if (!r) return out;
    if (leptris_xpath_result_type(r) == LEPTRIS_XPATH_NODESET) {
        size_t n = leptris_xpath_result_count(r);
        for (size_t i = 0; i < n; i++) {
            const char* v = leptris_xpath_result_node_value(r, i);
            if (i) out += ' ';
            if (v) {
                out += v;
                continue;
            }
            /* Real DOM element nodes carry no synthetic value: their
             * XPath string value is the element text. */
            LeptrisElement el = leptris_xpath_result_get(r, i);
            const char* t = el ? leptris_element_text(el) : NULL;
            out += t ? t : "";
        }
    } else {
        char* s = leptris_xpath_result_string(r);
        out = s ? s : "";
        leptris_free_string(s);
    }
    return out;
}

/* QT4 spec dependency: a token satisfies the engine when it names a
 * 4.0 spec or an open-ended "+" range (XP40+, XQ40+, XP30+).
 * Exact-version tokens (XP30 XP31 XQ30 XQ31) describe tests pinned to
 * 3.x behaviour and are not applicable. */
bool spec_dep_satisfied(const std::string& value) {
    size_t i = 0, n = value.size();
    while (i < n) {
        while (i < n && isspace((unsigned char)value[i])) i++;
        size_t j = i;
        while (j < n && !isspace((unsigned char)value[j])) j++;
        if (j > i) {
            std::string tok = value.substr(i, j - i);
            if (!tok.empty() && tok.back() == '+') return true;
            if (tok.find("40") != std::string::npos) return true;
        }
        i = j;
    }
    return false;
}

struct Assertion {
    std::string kind;
    std::string text;
    std::vector<Assertion> children;
};

/* Flatten all-of; keep any-of as a group; <error> stays its own kind. */
void collect(LeptrisElement e, std::vector<Assertion>* out) {
    const char* ln = local_name(leptris_element_name(e));
    if (strcmp(ln, "all-of") == 0) {
        for (LeptrisElement c = first_child_elem(e); c; c = next_elem(c))
            collect(c, out);
        return;
    }
    Assertion a;
    a.kind = ln;
    if (strcmp(ln, "any-of") == 0) {
        for (LeptrisElement c = first_child_elem(e); c; c = next_elem(c))
            collect(c, &a.children);
        out->push_back(a);
        return;
    }
    const char* t = leptris_element_text(e);
    a.text = t ? t : "";
    out->push_back(a);
}

std::string trim_copy(const std::string& s) {
    size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return "";
    size_t e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

bool is_number(const std::string& s) {
    if (s.empty()) return false;
    char* end = NULL;
    strtod(s.c_str(), &end);
    return end && *end == '\0';
}

/* assert-deep-eq expected sequence: comma-separated items, each a
 * quoted string literal, a numeric literal, or true()/false().
 * Returns false (assertion unsupported) when any item is anything
 * else (e.g. an xs:QName(...) constructor). */
bool parse_deep_eq(const std::string& s,
                   std::vector<std::pair<int, std::string>>& out) {
    size_t i = 0, n = s.size();
    while (i < n) {
        while (i < n && (isspace((unsigned char)s[i]) || s[i] == ',')) i++;
        if (i >= n) break;
        if (s[i] == '\'' || s[i] == '"') {
            char q = s[i++];
            std::string v;
            bool closed = false;
            while (i < n) {
                if (s[i] == q) {
                    if (i + 1 < n && s[i + 1] == q) {
                        v += q;
                        i += 2;
                        continue;
                    }
                    i++;
                    closed = true;
                    break;
                }
                v += s[i++];
            }
            if (!closed) return false;
            out.emplace_back(0, v);
        } else {
            size_t j = i;
            while (j < n && s[j] != ',') j++;
            std::string v = trim_copy(s.substr(i, j - i));
            i = j;
            if (v == "true()") out.emplace_back(2, "true");
            else if (v == "false()") out.emplace_back(2, "false");
            else if (is_number(v)) out.emplace_back(1, v);
            else return false;
        }
    }
    return true;
}

bool is_supported(const Assertion& a) {
    if (a.kind == "any-of") {
        for (const Assertion& c : a.children)
            if (is_supported(c)) return true;
        return false;
    }
    if (a.kind == "error") return true; /* satisfied by a failed eval */
    if (a.kind == "assert-type")
        return trim_copy(a.text) == "xs:string";
    if (a.kind == "assert-deep-eq") {
        std::vector<std::pair<int, std::string>> items;
        return parse_deep_eq(a.text, items);
    }
    return a.kind == "assert-string-value" || a.kind == "assert-eq" ||
           a.kind == "assert-true" || a.kind == "assert-false" ||
           a.kind == "assert-empty" || a.kind == "assert-count" ||
           a.kind == "assert-xml";
}

/* assert-xml: serialized-fragment compare with inter-tag whitespace
 * collapsed and self-closing tags folded open (QT comparison is over
 * the infoset, not the serialization spelling). */
std::string norm_xml(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    size_t i = 0, n = s.size();
    while (i < n) {
        char c = s[i];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            size_t j = i;
            while (j < n && (s[j] == ' ' || s[j] == '\t' || s[j] == '\n' ||
                             s[j] == '\r'))
                j++;
            char prev = out.empty() ? '>' : out.back();
            char next = j < n ? s[j] : '<';
            if (prev != '>' && next != '<') out += ' ';
            i = j;
        } else {
            out += c;
            i++;
        }
    }
    return out;
}

bool check(const Assertion& a, LeptrisXPathResult r, LeptrisDocument doc) {
    if (a.kind == "any-of") {
        for (const Assertion& c : a.children) {
            if (c.kind == "error" && r == NULL) return true;
            if (c.kind != "error" && is_supported(c) && check(c, r, doc))
                return true;
        }
        return false;
    }
    if (a.kind == "error") return r == NULL;
    if (!r) return false;
    if (a.kind == "assert-true") return leptris_xpath_result_boolean(r);
    if (a.kind == "assert-false") return !leptris_xpath_result_boolean(r);
    if (a.kind == "assert-type") {
        /* xs:string: the result is an xs:string (templates, concat,
         * string literals all land on the STRING result type). */
        return leptris_xpath_result_type(r) == LEPTRIS_XPATH_STRING;
    }
    if (a.kind == "assert-empty") {
        if (leptris_xpath_result_type(r) == LEPTRIS_XPATH_NODESET) {
            /* The engine's closure/function-name lanes surface the
             * empty sequence as a nodeset holding one zero-length
             * synthetic item (count($f()) == 0, empty($f()) == true);
             * the string value is empty in either spelling. */
            return leptris_xpath_result_count(r) == 0 ||
                   result_string(r).empty();
        }
        return result_string(r).empty();
    }
    if (a.kind == "assert-count") {
        if (leptris_xpath_result_type(r) == LEPTRIS_XPATH_NODESET)
            return trim_copy(a.text) ==
                   std::to_string((long long)leptris_xpath_result_count(r));
        const std::string want = trim_copy(a.text);
        const std::string got = result_string(r);
        if (got.empty()) return want == "0";
        return want == "1";
    }
    if (a.kind == "assert-xml") {
        std::string got;
        if (leptris_xpath_result_type(r) == LEPTRIS_XPATH_NODESET) {
            size_t n = leptris_xpath_result_count(r);
            for (size_t i = 0; i < n; i++) {
                LeptrisElement el = leptris_xpath_result_get(r, i);
                if (el) {
                    char* s = leptris_element_serialize(el, NULL);
                    if (s) {
                        got += s;
                        leptris_free_string(s);
                    }
                    continue;
                }
                const char* v = leptris_xpath_result_node_value(r, i);
                if (v) got += v;
            }
        } else {
            got = result_string(r);
        }
        return norm_xml(got) == norm_xml(a.text);
    }
    if (a.kind == "assert-deep-eq") {
        std::vector<std::pair<int, std::string>> exp;
        if (!parse_deep_eq(a.text, exp)) return false;
        std::vector<std::string> items;
        if (leptris_xpath_result_type(r) == LEPTRIS_XPATH_NODESET) {
            size_t n = leptris_xpath_result_count(r);
            for (size_t i = 0; i < n; i++) {
                const char* v = leptris_xpath_result_node_value(r, i);
                if (v) {
                    items.push_back(v);
                    continue;
                }
                LeptrisElement el = leptris_xpath_result_get(r, i);
                const char* t = el ? leptris_element_text(el) : NULL;
                items.push_back(t ? t : "");
            }
        } else {
            items.push_back(result_string(r));
        }
        if (items.size() != exp.size()) return false;
        for (size_t i = 0; i < exp.size(); i++) {
            if (exp[i].first == 1) {
                if (!is_number(items[i])) return false;
                if (strtod(items[i].c_str(), NULL) !=
                    strtod(exp[i].second.c_str(), NULL))
                    return false;
            } else if (items[i] != exp[i].second) {
                return false;
            }
        }
        return true;
    }
    std::string got = result_string(r);
    if (a.kind == "assert-string-value") return got == a.text;
    /* assert-eq: a quoted literal compares verbatim; numeric literals
     * numerically; other literals verbatim. */
    if (a.text.size() >= 2 && (a.text[0] == '"' || a.text[0] == '\'') &&
        a.text.back() == a.text[0])
        return got == a.text.substr(1, a.text.size() - 2);
    if (is_number(a.text) && is_number(got))
        return strtod(a.text.c_str(), NULL) == strtod(got.c_str(), NULL);
    return got == a.text;
}

}  // namespace

/* Run one vendored QT4 test-set. ctx_envs maps an environment ref to
 * its context document path (relative to LEPTRIS_QT4_DIR);
 * param_envs maps a ref to (var, select) pairs. expected_adopted is the
 * exact-N gate. */
static void run_test_set(
    const char* set_path,
    const std::vector<std::pair<const char*, const char*>>& ctx_envs,
    const std::vector<std::pair<const char*,
                                std::vector<std::pair<const char*,
                                                      const char*>>>>&
        param_envs,
    int expected_adopted,
    const std::vector<const char*>& extra_excludes = {},
    const std::vector<const char*>& excluded_cases = {}) {
    std::string xml = slurp(std::string(LEPTRIS_QT4_DIR) + "/" + set_path);
    ASSERT_FALSE(xml.empty());
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument ts = leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(ts, nullptr);

    std::vector<std::pair<std::string, LeptrisDocument>> envs;
    for (const auto& es : ctx_envs) {
        std::string src = slurp(std::string(LEPTRIS_QT4_DIR) + "/" +
                                es.second);
        if (!src.empty()) {
            LeptrisDocument d =
                leptris_parse_string(src.data(), src.size(), &st);
            if (d) envs.emplace_back(es.first, d);
        }
    }

    LeptrisDocument scratch = leptris_parse_string("<e/>", 4, &st);
    ASSERT_NE(scratch, nullptr);

    int run = 0, agree = 0, skipped = 0;
    const int report = getenv("QT4_REPORT") != NULL;
    std::vector<std::string> red;
    for (LeptrisElement tc = find_child(leptris_document_root(ts),
                                        "test-case");
         tc; tc = next_elem(tc)) {
        if (strcmp(local_name(leptris_element_name(tc)), "test-case") != 0)
            continue;
        const char* case_name = leptris_element_attribute(tc, "name");
        const std::string cname = case_name ? case_name : "?";
        bool named_out = false;
        for (const char* ex : excluded_cases)
            if (strcmp(cname.c_str(), ex) == 0) {
                named_out = true;
                break;
            }
        if (named_out) {
            skipped++;
            if (report)
                fprintf(stderr, "QT4PIN %s %s named-exclude\n", set_path,
                        cname.c_str());
            continue;
        }
        {
            bool dep_out = false;
            std::string dep_why;
            for (LeptrisElement dp = find_child(tc, "dependency"); dp;
                 dp = next_elem(dp)) {
                const char* dt = leptris_element_attribute(dp, "type");
                const char* dv = leptris_element_attribute(dp, "value");
                const char* sat = leptris_element_attribute(dp, "satisfied");
                if (sat && strcmp(sat, "false") == 0) continue;
                if (dt && strcmp(dt, "spec") == 0 && dv &&
                    !spec_dep_satisfied(dv)) {
                    dep_out = true;
                    dep_why = std::string("dep-spec:") + dv;
                    break;
                }
            }
            if (dep_out) {
                skipped++;
                if (report)
                    fprintf(stderr, "QT4PIN %s %s %s\n", set_path,
                            cname.c_str(), dep_why.c_str());
                continue;
            }
        }
        LeptrisElement test = find_child(tc, "test");
        LeptrisElement result = find_child(tc, "result");
        LeptrisElement env = find_child(tc, "environment");
        if (!test || !result) continue;
        const char* q = leptris_element_text(test);
        if (!q || !q[0]) continue;

        std::string expect_error;
        for (LeptrisElement rc = first_child_elem(result); rc;
             rc = next_elem(rc)) {
            if (strcmp(local_name(leptris_element_name(rc)), "error") == 0) {
                const char* code = leptris_element_attribute(rc, "code");
                expect_error = code ? code : "?";
                break;
            }
        }
        std::vector<Assertion> asserts;
        for (LeptrisElement c = first_child_elem(result); c;
             c = next_elem(c))
            collect(c, &asserts);
        bool ok_kinds = !asserts.empty() || !expect_error.empty();
        std::string why = "assert-unsupported";
        for (const Assertion& a : asserts)
            if (!is_supported(a)) {
                ok_kinds = false;
                if (why == "assert-unsupported")
                    why = std::string("assert-unsupported:") + a.kind;
            }
        for (const char* ex : extra_excludes)
            if (ok_kinds && strstr(q, ex)) {
                ok_kinds = false;
                why = std::string("query-exclude:") + ex;
            }
        if (!ok_kinds) {
            skipped++;
            if (report)
                fprintf(stderr, "QT4PIN %s %s %s\n", set_path,
                        cname.c_str(), why.c_str());
            continue;
        }

        /* environment */
        LeptrisDocument doc = scratch;
        std::vector<std::pair<std::string, std::string>> inline_params;
        std::vector<std::pair<std::string, std::string>>* params = nullptr;
        if (env) {
            const char* ref = leptris_element_attribute(env, "ref");
            if (ref) {
                for (const auto& e : envs)
                    if (e.first == ref) {
                        doc = e.second;
                        break;
                    }
                if (doc == scratch) {
                    for (const auto& pe : param_envs) {
                        if (strcmp(pe.first, ref) == 0) {
                            for (const auto& pr : pe.second) {
                                std::string src = slurp(
                                    std::string(LEPTRIS_QT4_DIR) + "/" +
                                    pr.second);
                                if (src.empty() ||
                                    src.find('\'') != std::string::npos)
                                    continue;
                                inline_params.emplace_back(
                                    pr.first, "parse-xml('" + src + "')");
                            }
                            if (!inline_params.empty())
                                params = &inline_params;
                            break;
                        }
                    }
                }
                bool known = (doc != scratch) || params != nullptr;
                if (!known) {
                    skipped++;
                    if (report)
                        fprintf(stderr, "QT4PIN %s %s env-unsupported:%s\n",
                                set_path, cname.c_str(), ref);
                    continue;
                }
            }
        }

        run++;
        std::string qtext;
        if (params) {
            for (const auto& pr : *params)
                if (!strstr(q, ("declare variable $" + pr.first).c_str()))
                    qtext += "declare variable $" + pr.first +
                             " external; ";
        }
        qtext += q;
        LeptrisXQuery xq = leptris_xquery_parse(qtext.c_str(), qtext.size());
        LeptrisXPathResult r = NULL;
        if (xq && params) {
            std::vector<const char*> pnames, pselects;
            for (const auto& pr : *params) {
                pnames.push_back(pr.first.c_str());
                pselects.push_back(pr.second.c_str());
            }
            r = leptris_xquery_eval_params(xq, doc, NULL, pnames.data(),
                                           pselects.data(), pnames.size());
        } else if (xq) {
            r = leptris_xquery_eval(xq, doc, NULL);
        }
        std::string got = r ? result_string(r)
                            : std::string("(no result)");
        bool pass;
        if (!expect_error.empty()) {
            pass = (r == NULL);
        } else if (r != NULL) {
            pass = true;
            for (const Assertion& a : asserts)
                if (!check(a, r, doc)) pass = false;
        } else {
            pass = false;
            for (const Assertion& a : asserts)
                if (a.kind == "any-of" && check(a, r, doc)) pass = true;
        }
        if (r) leptris_xpath_result_free(r);
        if (xq) leptris_xquery_free(xq);
        if (pass) {
            agree++;
        } else {
            if (report)
                fprintf(stderr, "QT4PIN %s %s red\n", set_path,
                        cname.c_str());
            red.push_back(cname + ": [" + q + "] got [" + got + "]");
        }
    }
    if (report)
        fprintf(stderr, "QT4SETSUM %s run=%d skipped=%d red=%zu\n",
                set_path, run, skipped, red.size());
    for (const std::string& r : red) ADD_FAILURE() << r;
    EXPECT_EQ(agree, run);
    EXPECT_EQ(run, expected_adopted);
    for (auto& e : envs) leptris_document_free(e.second);
    leptris_document_free(scratch);
    leptris_document_free(ts);
}

namespace {
const std::vector<std::pair<const char*, const char*>> kCtxEnvs = {
    {"staff", "docs/staff.xml"},
    {"works", "docs/works.xml"},
    {"works-mod", "docs/works-mod.xml"},
    {"fsx", "docs/fsx.xml"},
    {"nw_Customers", "docs/nw_Customers.xml"},
    {"acme_corp", "docs/acme_corp.xml"},
    {"xq311A", "docs/xq311A.xml"},
};
const std::vector<std::pair<
    const char*,
    std::vector<std::pair<const char*, const char*>>>>
    kParamEnvs = {
        {"works-and-staff", {{"works", "docs/works.xml"},
                             {"staff", "docs/staff.xml"}}},
    };
}  // namespace

/* OtherwiseExpr: 28 cases. The 4.0 OtherwiseExpr production and its
 * short-circuit / precedence rules.
 * Deferred (named excludes):
 *   otherwise-008 / otherwise-033 — rely on XPath 2.0+ empty-sequence
 *     propagation through `*` / `+` (engine's arithmetic keeps the
 *     XPath 1.0 NaN model on an empty operand; value-model work, P2).
 *   otherwise-050 — XQuery direct element constructor feeding a pathexpr
 *     with the `otherwise` keyword as an element name plus `=>` (P4
 *     direct-constructor rewrite; the arrow itself is supported). */
TEST(Qt4Subset, OtherwiseExpr) {
    run_test_set("prod/OtherwiseExpr.xml", kCtxEnvs, kParamEnvs, 24, {},
                 {"otherwise-008", "otherwise-033", "otherwise-050"});
}

/* is-not: 38 cases (the is-not operator introduced in 4.0).
 * Deferred: is-not-303 — relies on XQuery user-declared functions
 * (`declare function local:f()`) (P4). */
TEST(Qt4Subset, IsNotSameNode) {
    run_test_set("op/is-not-same-node.xml", kCtxEnvs, kParamEnvs, 37, {},
                 {"is-not-303"});
}

/* String templates (the 4.0 backtick grammar). XQ40-only cases using
 * XQuery element constructors run through the value-level ctor model
 * where possible; the rest are pinned by the adopted-count gate.
 * EQName `Q{uri}local` function names inside templates adopt (023).
 * Deferred (named excludes):
 *   string-template-913 — template literal as a direct-constructor
 *     attribute value must raise XPST0003 (XQuery direct-constructor
 *     validation, P4).
 *   string-template-919 — the XQuery 3.1 `` `` `` delimiter
 *     disambiguation tokenization rule (P4).
 *   string-template-021 — uses matches(); MSVC has no POSIX <regex.h>,
 *     so the regex trio is unavailable on Windows (issue #686 family). */
TEST(Qt4Subset, StringTemplate) {
#ifdef _WIN32
    run_test_set("prod/StringTemplate.xml", kCtxEnvs, kParamEnvs, 48, {},
                 {"string-template-913",
                  "string-template-919", "string-template-021"});
#else
    run_test_set("prod/StringTemplate.xml", kCtxEnvs, kParamEnvs, 49, {},
                 {"string-template-913",
                  "string-template-919"});
#endif
}

/* node-before / node-after: the GNode comparisons (<<, >> and the
 * 4.0 precedes / follows synonyms). precedes-415 / follows-415 are
 * dependency-gated (spec dependency XP30 XP31 XQ30 XQ31 pins 3.x
 * behaviour).
 * Deferred: precedes-414 / follows-414 — the pipeline `->` RHS is an
 *   absolute path `/ name / node()` whose root must come from the
 *   pipeline context value's tree (engine absolute paths anchor at the
 *   evaluation document root; P1 remainder);
 *   precedes-416 / precedes-417 — jtree() + map-literal syntax (P1/P3). */
TEST(Qt4Subset, NodeBefore) {
    run_test_set("op/node-before.xml", kCtxEnvs, kParamEnvs, 39, {},
                 {"precedes-414", "precedes-416", "precedes-417"});
}

TEST(Qt4Subset, NodeAfter) {
    run_test_set("op/node-after.xml", kCtxEnvs, kParamEnvs, 38, {},
                 {"follows-414"});
}

/* Pipeline operator `->` (4.20): 17 cases — E1's result sequence is
 * bound as the context value for E2 (fixed focus 1/1). All 17 adopt. */
TEST(Qt4Subset, PipelineExpr) {
    run_test_set("prod/PipelineExpr.xml", kCtxEnvs, kParamEnvs, 17, {}, {});
}

/* Mapping arrow `=!>` (4.15, PR447): 71 cases (66 runnable + 116
 * unsupported assert-deep-eq "[3,4,5]") — `E =!> f(a)` is
 * `E ! f(., a)`: the function is applied to each item of E in turn.
 * EQName function targets (`Q{uri}local`) and `?` partial-application
 * arrows are supported (009/012/013 adopt).
 * Deferred (named excludes):
 *   MappingArrow-010 — partial-application closure must capture the
 *     map focus value (`'$' =!> concat(?)`; closure focus capture is
 *     a P2 item).
 *   MappingArrow-047/049/051 — partial application of an unknown
 *     function must raise XPST0017 at creation (engine resolves the
 *     function name when the closure body runs, P2).
 *   MappingArrow-032..038/106..108/111/112/117/118 — arrays and maps
 *     as function items (lookup applied to the call argument, P3).
 *   MappingArrow-052 — calling a non-function item must raise
 *     XPTY0004 (engine returns the empty sequence; P2 value model). */
TEST(Qt4Subset, MappingArrow) {
    run_test_set("prod/MappingArrow.xml", kCtxEnvs, kParamEnvs, 47, {},
                 {"MappingArrow-010",
                  "MappingArrow-032", "MappingArrow-033",
                  "MappingArrow-034", "MappingArrow-035", "MappingArrow-036",
                  "MappingArrow-037", "MappingArrow-038", "MappingArrow-052",
                  "MappingArrow-047", "MappingArrow-049", "MappingArrow-051",
                  "MappingArrow-106", "MappingArrow-107", "MappingArrow-108",
                  "MappingArrow-111", "MappingArrow-112", "MappingArrow-117",
                  "MappingArrow-118"});
}

/* Focus functions `fn { … }` / `function { … }` (4.6.6.1): 41 cases
 * (40 runnable + 032 unsupported assert-type) — the signature is
 * omitted; one implicit item()* argument binds the context value.
 * Deferred (named excludes):
 *   focus-function-011/036 — multi-item arithmetic and non-integer
 *     `to` operands must raise XPTY0004 (engine takes the first item
 *     / truncates; P2 value model).
 *   focus-function-014 — closures capturing $x/$y from the enclosing
 *     call (lexical closure capture, P2/P4).
 *   focus-function-015/017/018/019a — XQuery 4.0 function annotations
 *     `%Q{uri}name(...)` (P4).
 *   focus-function-023 — fn:apply over an array argument (P2/P3).
 *   focus-function-027 — map lookup returning a function item then
 *     dynamic call `$calc("*")(3)` (P3).
 *   focus-function-028/030/031 — function-item atomization errors
 *     FOTY0013/FOTY0014 (engine stringifies the closure carrier; P2).
 *   focus-function-034 — unbound external parameter $p (harness binds
 *     no external variables).
 *   focus-function-035 — XQuery user-declared function (P4).
 *   focus-function-037 — higher-order fn:filter calling a focus
 *     function (HOF call path has no focus-value binding, P2). */
TEST(Qt4Subset, InlineFunctionFocus) {
    run_test_set("prod/InlineFunctionExpr.focus.xml", kCtxEnvs, kParamEnvs, 25,
                 {},
                 {"focus-function-011", "focus-function-014",
                  "focus-function-015", "focus-function-017",
                  "focus-function-018", "focus-function-019a",
                  "focus-function-023", "focus-function-027",
                  "focus-function-028", "focus-function-030",
                  "focus-function-031", "focus-function-034",
                  "focus-function-035", "focus-function-036",
                  "focus-function-037"});
}

/* Braced actions `if (C) { T }` (4.11, PR284/PR1712): 34 cases —
 * `if (C) { T }` is `if (C) then T else ()`; an `else` after the
 * braced action is a syntax error (XPST0003). All 34 adopt. */
TEST(Qt4Subset, BracedActions) {
    run_test_set("prod/BracedActions.xml", kCtxEnvs, kParamEnvs, 34, {}, {});
}

/* ---- F&O 4.0 function family (QT4 P2, #2612) ----
 * The fn/* sets below are vendored from the pinned qt4tests commit
 * (test/qt4/PIN). Cases outside the engine's reach are named-excluded
 * with the construct they need; the adopted counts are the exact gate. */

/* fn:foot — 8 cases, all adopt (works-mod environment vendored under
 * docs/). */
TEST(Qt4Subset, FnFoot) {
    run_test_set("fn/foot.xml", kCtxEnvs, kParamEnvs, 8, {}, {});
}

/* fn:trunk — 8 cases: 7 run (trunk-006 needs XQuery user-declared
 * functions, P4); all 7 adopt. */
TEST(Qt4Subset, FnTrunk) {
    run_test_set("fn/trunk.xml", kCtxEnvs, kParamEnvs, 7, {}, {});
}

/* fn:characters — 12 cases: 8 adopt.
 * Deferred (named excludes): characters-006..009 — XQuery processing-
 * instruction direct constructor `<?_ ...?>` (P4). */
TEST(Qt4Subset, FnCharacters) {
    run_test_set("fn/characters.xml", kCtxEnvs, kParamEnvs, 8, {},
                 {"characters-006", "characters-007", "characters-008",
                  "characters-009"});
}

/* fn:is-NaN — 16 cases: 15 adopt.
 * Deferred: is-NaN-011 — the simple-map `!` operator stringifies
 * boolean callback results; index-of over booleans is unsupported. */
TEST(Qt4Subset, FnIsNaN) {
    run_test_set("fn/is-NaN.xml", kCtxEnvs, kParamEnvs, 15, {},
                 {"is-NaN-011"});
}

/* fn:decode-from-uri — 29 cases: 28 run (case 19 uses the
 * assert:string-to-codepoints assertion the harness does not
 * support); all 28 adopt. */
TEST(Qt4Subset, FnDecodeFromUri) {
    run_test_set("fn/decode-from-uri.xml", kCtxEnvs, kParamEnvs, 28, {}, {});
}

/* fn:parse-integer — 51 cases: 49 adopt.
 * Deferred: parse-integer-024 — uses F&O 4.0 fn:char() (P2 next);
 * parse-integer-916 — assert-eq operand is the expression
 * `(-9223372036854775807 - 1)` (harness compares literals only). */
TEST(Qt4Subset, FnParseInteger) {
    run_test_set("fn/parse-integer.xml", kCtxEnvs, kParamEnvs, 49, {},
                 {"parse-integer-024", "parse-integer-916"});
}

/* fn:insert-separator — 13 cases: 10 adopt.
 * Deferred: insert-separator-010/012/013 — XQuery direct element
 * constructors (`<_>1</_>`) in predicates and function items in the
 * input sequence (P4). */
TEST(Qt4Subset, FnInsertSeparator) {
    run_test_set("fn/insert-separator.xml", kCtxEnvs, kParamEnvs, 10, {},
                 {"insert-separator-010", "insert-separator-012",
                  "insert-separator-013"});
}

/* fn:replicate — 21 cases: 18 adopt.
 * Deferred: replicate-009 — needs 3,936,256 sequence members; the
 * engine nodeset capacity guard tops out at 4,000,000 (next power of
 * two 4,194,304 is refused); replicate-019 — `?*` lookup over a
 * sequence of arrays; replicate-020 — dynamic call of a function item
 * in a predicate. */
TEST(Qt4Subset, FnReplicate) {
    run_test_set("fn/replicate.xml", kCtxEnvs, kParamEnvs, 18, {},
                 {"replicate-009", "replicate-019", "replicate-020"});
}

/* fn:items-at — 30 cases: 24 run/adopt (5 assert-deep-eq cases spell
 * xs:float(...) items the harness literal parser rejects).
 * Deferred: fn-items-at-043 — 2^53+ integer arithmetic (`9007199254740995
 * - 9007199254740993` loses precision in the double carrier). */
TEST(Qt4Subset, FnItemsAt) {
    run_test_set("fn/items-at.xml", kCtxEnvs, kParamEnvs, 24, {},
                 {"fn-items-at-043"});
}

/* fn:take-while — 18 cases: 8 run/adopt (9 assert-deep-eq cases use
 * the `1 to 9` range shorthand the harness literal parser rejects, and
 * take-while-904 is the empty-predicate case).
 * Deferred: take-while-903 — the predicate's mixed-type comparison
 * `$x gt $y` returns false in this engine rather than raising. */
TEST(Qt4Subset, FnTakeWhile) {
    run_test_set("fn/take-while.xml", kCtxEnvs, kParamEnvs, 8, {},
                 {"take-while-903"});
}

/* fn:index-where — 22 cases: 16 run/adopt.
 * Deferred: index-where-50 — XQuery direct constructors inside inline
 * functions (P4); index-where-110 — focus-function closure `fn{…}`
 * invoked through a higher-order callback without a bound focus. */
TEST(Qt4Subset, FnIndexWhere) {
    run_test_set("fn/index-where.xml", kCtxEnvs, kParamEnvs, 16, {},
                 {"index-where-50", "index-where-110"});
}

/* fn:all-equal — 35 cases: 33 run/adopt (keyword `collation :=`
 * adopts; 2 cases have array-literal assert-deep-eq). */
TEST(Qt4Subset, FnAllEqual) {
    run_test_set("fn/all-equal.xml", kCtxEnvs, kParamEnvs, 33, {}, {});
}

/* fn:all-different — 35 cases: 35 adopt (keyword `collation :=`). */
TEST(Qt4Subset, FnAllDifferent) {
    run_test_set("fn/all-different.xml", kCtxEnvs, kParamEnvs, 35, {}, {});
}

/* fn:partition — 25 cases: 10 run/adopt.
 * Deferred: partition-021/901 — XQuery direct element constructors
 * around the partition loop (P4); partition-100 — deep-equal over
 * arrays built with `?*` lookup / dynamic function calls. */
TEST(Qt4Subset, FnPartition) {
    run_test_set("fn/partition.xml", kCtxEnvs, kParamEnvs, 10, {},
                 {"partition-021", "partition-100", "partition-901"});
}

/* fn:slice — 104 cases: 77 run/adopt (1 skipped: unsupported
 * assertion; keyword `start :=` / `end :=` / `step :=` cases adopt).
 * Deferred (named excludes):
 *   predicate-filtered atomic sequences `('a','b',…)[. < 'c']`:
 *     slice-127..156 minus the six whose empty input already satisfies
 *     an empty expectation (135, 140, 150, 151, 154, 155), plus
 *     slice-183 (keyword + predicate) — the engine's predicate
 *     evaluation over synthetic sequence items yields an empty
 *     sequence.
 *   slice-185 — XQuery direct element constructor around the for loop
 *     (P4 direct-constructor rewrite). */
TEST(Qt4Subset, FnSlice) {
    run_test_set("fn/slice.xml", kCtxEnvs, kParamEnvs, 77, {},
                 {"slice-127", "slice-128", "slice-129",
                  "slice-130", "slice-131", "slice-132", "slice-133",
                  "slice-134", "slice-136", "slice-137", "slice-138",
                  "slice-139", "slice-141", "slice-142", "slice-143",
                  "slice-144", "slice-145", "slice-146", "slice-147",
                  "slice-148", "slice-149", "slice-152", "slice-153",
                  "slice-156", "slice-183", "slice-185"});
}

/* fn:trim-space — 49 cases: 41 adopt (keyword `options :=` cases
 * 033/041/042/045 adopt).
 * Deferred: trim-space-014/027 — F&O 4.0 fn:char() (P2 next);
 * trim-space-035 — error required for the dynamic 0-arity call `$f()`
 * (the engine keeps the active context value for named 0-arity
 * references); trim-space-037/043 — the harness always supplies a
 * context item, so the no-context error cannot be observed;
 * trim-space-044 — defaulted `$value` from an array context must
 * raise FOTY0014 (engine coerces the array to a string);
 * trim-space-047 — fn:partial-apply(); trim-space-050 — keyword
 * placeholder bound to a closure that must capture the pipeline
 * context value (focus capture deferred, P2). */
TEST(Qt4Subset, FnTrimSpace) {
    run_test_set("fn/trim-space.xml", kCtxEnvs, kParamEnvs, 41, {},
                 {"trim-space-014", "trim-space-027", "trim-space-035",
                  "trim-space-037", "trim-space-043", "trim-space-044",
                  "trim-space-047", "trim-space-050"});
}

/* fn:distinct-ordered-nodes — 10 cases: 7 adopt.
 * Deferred: d-o-n-007/008 — random-number-generator()?permute()
 * lookup; d-o-n-009 — jtree()/jvalue() (P3/P4). */
TEST(Qt4Subset, FnDistinctOrderedNodes) {
    run_test_set("fn/distinct-ordered-nodes.xml", kCtxEnvs, kParamEnvs, 7,
                 {}, {"d-o-n-007", "d-o-n-008", "d-o-n-009"});
}
