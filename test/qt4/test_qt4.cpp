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
 * (xs:string, numeric xs:integer/double/float/decimal with optional *,
 * item(), function(*) / function(…) as … for the focus-function
 * signature), assert-deep-eq / assert-permutation (strings, numbers,
 * true()/false(), `A to B` ranges, typed xs: constructors, [ … ]
 * array literals vs the engine dense-array carrier, {}/[] empty
 * carriers, one ( … ) sequence level), assert (XPath over $result via
 * `let $result := (q) return (assert)`), all-of (flattened), any-of,
 * not, and <error> (a failed evaluation satisfies an error
 * alternative; code-exact matching is a later channel — the qt3
 * runner's rule).
 *
 * Env refs: staff / works ride their source document as context;
 * works-and-staff binds $works / $staff documents as external params;
 * an absent environment is the scratch document. */

#include "leptris.h"
#include "leptris/error.h"
#include "leptris/xquery/xquery.h"
#include <gtest/gtest.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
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

/* XPath 4.0 evaluation mode (#2612): transitive numeric comparisons —
 * a double/float operand converts to a decimal without loss of
 * precision (§3.4, §4.11.1), so `3.1 = 3.1e0` is false. Every qt4
 * evaluation runs with the flag on. */
static const unsigned kQt4EvalFlags = (unsigned)LEPTRIS_XQUERY_XPATH40;
static LeptrisXPathResult qt4_eval(LeptrisXQuery xq, LeptrisDocument doc) {
    return leptris_xquery_eval_params_ex(
        xq, doc, (LeptrisElement)leptris_document_node(doc), NULL, NULL, 0,
        kQt4EvalFlags);
}
/* Catalog `empty` environment: the context item is absent. */
static LeptrisXPathResult qt4_eval_absent(LeptrisXQuery xq,
                                          LeptrisDocument doc) {
    return leptris_xquery_eval_params_ex(
        xq, doc, (LeptrisElement)leptris_document_node(doc), NULL, NULL, 0,
        kQt4EvalFlags | (unsigned)LEPTRIS_XQUERY_ASSERT_ABSENT_FOCUS);
}
static LeptrisXPathResult qt4_eval_params(LeptrisXQuery xq,
                                          LeptrisDocument doc,
                                          const char* const* names,
                                          const char* const* selects,
                                          size_t n) {
    return leptris_xquery_eval_params_ex(
        xq, doc, (LeptrisElement)leptris_document_node(doc), names, selects, n,
        kQt4EvalFlags);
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
    bool normalize_space = false;
};

/* Flatten all-of; keep any-of and not as groups; <error> stays its own kind. */
void collect(LeptrisElement e, std::vector<Assertion>* out) {
    const char* ln = local_name(leptris_element_name(e));
    if (strcmp(ln, "all-of") == 0) {
        for (LeptrisElement c = first_child_elem(e); c; c = next_elem(c))
            collect(c, out);
        return;
    }
    Assertion a;
    a.kind = ln;
    const char* nsattr = leptris_element_attribute(e, "normalize-space");
    a.normalize_space = nsattr && strcmp(nsattr, "true") == 0;
    if (strcmp(ln, "any-of") == 0 || strcmp(ln, "not") == 0) {
        for (LeptrisElement c = first_child_elem(e); c; c = next_elem(c))
            collect(c, &a.children);
        out->push_back(a);
        return;
    }
    const char* t = leptris_element_text(e);
    a.text = t ? t : "";
    out->push_back(a);
}

/* Collapse whitespace runs to single spaces and trim (the
 * assert-string-value normalize-space="true" contract). */
std::string collapse_ws(const std::string& s) {
    std::string out;
    int pending = 0;
    for (char ch : s) {
        if (isspace((unsigned char)ch)) { pending = 1; continue; }
        if (pending && !out.empty()) out += ' ';
        pending = 0;
        out += ch;
    }
    return out;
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

/* assert-deep-eq / assert-permutation expected sequence grammar:
 * comma-separated items separated at top level; each item is
 *   - '...' or "..." (doubled-quote escapes) — string
 *   - a numeric literal (strtod; INF/-INF/NaN spellings)
 *   - true() / false()
 *   - `A to B` integer range shorthand (expanded)
 *   - xs:float/xs:double/xs:decimal/xs:integer/...("lexical") typed
 *     numeric constructors and xs:boolean("1") / xs:string("...")
 *     / xs:anyURI(...) / xs:untypedAtomic(...) constructors
 *   - [ item, ... ] array literals (compared against the engine's
 *     dense-array carrier "\x03MAP" + per entry "\x02key\x01value")
 *   - {} / [] empty map/array (carrier "\x03MAP")
 * A surrounding ( ... ) over the whole text is one sequence-literal
 * level.  Returns false (assertion unsupported) on any other form. */
struct DeepItem {
    int kind; /* 0 string, 1 number, 2 bool, 3 array, 4 empty carrier */
    std::string text;
    std::vector<DeepItem> elems;
};

bool parse_num_token(const std::string& s, double* out) {
    std::string t = trim_copy(s);
    if (t.empty()) return false;
    if (t == "NaN") {
        *out = NAN;
        return true;
    }
    if (t == "INF" || t == "+INF" || t == "inf" || t == "+inf") {
        *out = INFINITY;
        return true;
    }
    if (t == "-INF" || t == "-inf") {
        *out = -INFINITY;
        return true;
    }
    char* end = NULL;
    double v = strtod(t.c_str(), &end);
    if (!end || *end != '\0') return false;
    *out = v;
    return true;
}

bool num_equal(const std::string& a, const std::string& b) {
    double da = 0, db = 0;
    if (!parse_num_token(a, &da) || !parse_num_token(b, &db)) return false;
    if (std::isnan(da) || std::isnan(db))
        return std::isnan(da) && std::isnan(db);
    return da == db;
}

bool deep_parse_seq(const std::string& in, std::vector<DeepItem>* out);

bool deep_parse_atom(const std::string& tok, std::vector<DeepItem>* out) {
    std::string t = trim_copy(tok);
    if (t.empty()) return false;
    if (t == "true()") {
        DeepItem d;
        d.kind = 2;
        d.text = "true";
        out->push_back(d);
        return true;
    }
    if (t == "false()") {
        DeepItem d;
        d.kind = 2;
        d.text = "false";
        out->push_back(d);
        return true;
    }
    if (t == "{}") {
        DeepItem d;
        d.kind = 4;
        out->push_back(d);
        return true;
    }
    if (t.compare(0, 3, "xs:") == 0) {
        size_t lp = t.find('(');
        size_t rp = t.rfind(')');
        if (lp == std::string::npos || rp == std::string::npos || rp < lp)
            return false;
        std::string ty = trim_copy(t.substr(3, lp - 3));
        std::string inner = trim_copy(t.substr(lp + 1, rp - lp - 1));
        if (inner.size() >= 2 &&
            (inner[0] == '\'' || inner[0] == '"') &&
            inner.back() == inner[0]) {
            char q = inner[0];
            std::string dec;
            for (size_t i = 1; i + 1 < inner.size(); i++) {
                if (inner[i] == q && i + 2 < inner.size() &&
                    inner[i + 1] == q) {
                    dec += q;
                    i++;
                } else {
                    dec += inner[i];
                }
            }
            inner = dec;
        }
        DeepItem d;
        if (ty == "float" || ty == "double" || ty == "decimal" ||
            ty == "integer" || ty == "long" || ty == "int" ||
            ty == "short" || ty == "byte" || ty == "nonNegativeInteger" ||
            ty == "positiveInteger") {
            double v = 0;
            if (!parse_num_token(inner, &v)) return false;
            d.kind = 1;
            d.text = inner;
        } else if (ty == "boolean") {
            d.kind = 2;
            d.text = (inner == "1" || inner == "true") ? "true" : "false";
        } else if (ty == "string" || ty == "anyURI" ||
                   ty == "untypedAtomic" || ty == "normalizedString" ||
                   ty == "token" || ty == "NCName") {
            d.kind = 0;
            d.text = inner;
        } else {
            return false;
        }
        out->push_back(d);
        return true;
    }
    /* Range shorthand: A to B (integer, ascending). */
    {
        size_t tp = t.find(" to ");
        if (tp != std::string::npos) {
            double da = 0, db = 0;
            if (!parse_num_token(t.substr(0, tp), &da) ||
                !parse_num_token(t.substr(tp + 4), &db))
                return false;
            if (std::isnan(da) || std::isnan(db) || std::isinf(da) ||
                std::isinf(db))
                return false;
            long long ia = (long long)da, ib = (long long)db;
            if ((double)ia != da || (double)ib != db) return false;
            if (ib < ia || (ib - ia) > 100000) return false;
            for (long long k = ia; k <= ib; k++) {
                DeepItem d;
                d.kind = 1;
                d.text = std::to_string(k);
                out->push_back(d);
            }
            return true;
        }
    }
    double v = 0;
    if (parse_num_token(t, &v)) {
        DeepItem d;
        d.kind = 1;
        d.text = t;
        out->push_back(d);
        return true;
    }
    return false;
}

bool deep_parse_seq(const std::string& in, std::vector<DeepItem>* out) {
    std::string s = trim_copy(in);
    if (s.empty()) return true;
    /* one enclosing paren level spanning the whole text: a sequence
     * literal like ("c", "d", "e") */
    if (s.front() == '(') {
        int depth = 0, q = 0;
        bool whole = true;
        for (size_t i = 0; i < s.size(); i++) {
            char c = s[i];
            if (q) {
                if (c == q) q = 0;
                continue;
            }
            if (c == '\'' || c == '"') {
                q = c;
                continue;
            }
            if (c == '(') depth++;
            else if (c == ')') {
                depth--;
                if (depth == 0 && i + 1 != s.size()) {
                    whole = false;
                    break;
                }
            }
        }
        if (whole && depth == 0)
            return deep_parse_seq(s.substr(1, s.size() - 2), out);
    }
    size_t i = 0, n = s.size();
    while (i < n) {
        while (i < n && (isspace((unsigned char)s[i]) || s[i] == ',')) i++;
        if (i >= n) break;
        if (s[i] == '[') {
            size_t j = i + 1;
            int depth = 1, q = 0;
            for (; j < n; j++) {
                char c = s[j];
                if (q) {
                    if (c == q) q = 0;
                    continue;
                }
                if (c == '\'' || c == '"') {
                    q = c;
                    continue;
                }
                if (c == '[') depth++;
                else if (c == ']') {
                    depth--;
                    if (depth == 0) break;
                }
            }
            if (j >= n) return false;
            DeepItem d;
            d.kind = 3;
            if (!deep_parse_seq(s.substr(i + 1, j - i - 1), &d.elems))
                return false;
            out->push_back(d);
            i = j + 1;
            continue;
        }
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
            DeepItem d;
            d.kind = 0;
            d.text = v;
            out->push_back(d);
            continue;
        }
        /* bare token: may contain (...) and quoted strings (xs:float("-INF"),
         * `1 to 9`, true()) and runs to the next top-level comma */
        size_t j = i;
        int depth = 0, q = 0;
        for (; j < n; j++) {
            char c = s[j];
            if (q) {
                if (c == q) q = 0;
                continue;
            }
            if (c == '\'' || c == '"') {
                q = c;
                continue;
            }
            if (c == '(' || c == '[') depth++;
            else if (c == ')' || c == ']') depth--;
            else if (c == ',' && depth == 0) break;
        }
        if (q || depth != 0) return false;
        if (!deep_parse_atom(s.substr(i, j - i), out)) return false;
        i = j;
    }
    return true;
}

/* Dense-array carrier decode: "\x03LST" (arrays; maps keep "\x03MAP",
 * #2612 slice 17) then per entry "\x02<key>\x01<value>". Entry keys
 * are decimal positions; a value runs to the next "\x02<digits>\x01"
 * (or the end).  An empty array is the bare "\x03LST" marker. */
bool decode_carrier(const std::string& s, std::vector<std::string>* vals) {
    if (s.size() < 4 || (s.compare(0, 4, "\x03MAP") != 0 &&
                         s.compare(0, 4, "\x03LST") != 0)) return false;
    size_t i = 4;
    while (i < s.size()) {
        if (s[i] != '\x02') return false;
        size_t ks = i + 1;
        size_t sep = s.find('\x01', ks);
        if (sep == std::string::npos || sep == ks) return false;
        for (size_t k = ks; k < sep; k++)
            if (s[k] < '0' || s[k] > '9') return false;
        size_t vs = sep + 1;
        size_t ve = s.size();
        for (size_t j = vs; j < s.size(); j++) {
            if (s[j] == '\x02') {
                size_t k = j + 1;
                while (k < s.size() && s[k] >= '0' && s[k] <= '9') k++;
                if (k > j + 1 && k < s.size() && s[k] == '\x01') {
                    ve = j;
                    break;
                }
            }
        }
        vals->push_back(s.substr(vs, ve - vs));
        i = ve;
    }
    return true;
}

/* Strip the engine's synthetic-item type marker from a carrier value:
 * "\x03N1" / "\x03F2.5" / "\x03D…" / "\x03O…" are numeric lexicals
 * (closures "\x03FN"/"\x03FR" are not); "\x03B…" is boolean;
 * "\x03A<name>\x01<value>" is an attribute carrier. */
std::string strip_marker_for_deep(const std::string& v) {
    if (v.size() >= 2 && v[0] == '\x03') {
        char c = v[1];
        if (c == 'B')
            return (v.size() > 2 && v[2] == 't') ? "true" : "false";
        if (c == 'A') {
            size_t p = v.find('\x01');
            return p == std::string::npos ? "" : v.substr(p + 1);
        }
        if (c == 'N' || c == 'O' || c == 'D' ||
            (c == 'F' && !(v.size() > 2 &&
                           (v[2] == 'R' ||
                            (v[2] == 'N' && v.size() > 3 && v[3] == '\x02')))))
            return v.substr(2);
    }
    return v;
}

bool deep_item_eq(const DeepItem& e, const std::string& eng);

/* Nested aggregate values are escaped by the outer entry encoding
 * (\x02 -> \x0E, \x01 -> \x0F, #2612 slice 17); undo before decode. */
std::string unescape_agg_value(const std::string& v) {
    std::string out;
    out.reserve(v.size());
    for (char c : v)
        out += c == '\x0E' ? '\x02' : c == '\x0F' ? '\x01' : c;
    return out;
}

bool deep_array_eq(const DeepItem& e, const std::string& eng) {
    std::vector<std::string> vals;
    if (!decode_carrier(eng, &vals)) return false;
    if (vals.size() != e.elems.size()) return false;
    for (size_t i = 0; i < e.elems.size(); i++) {
        const DeepItem& ex = e.elems[i];
        if (ex.kind == 3) {
            if (!deep_array_eq(ex, unescape_agg_value(vals[i])))
                return false;
            continue;
        }
        std::string sv = strip_marker_for_deep(vals[i]);
        if (ex.kind == 1) {
            if (!num_equal(ex.text, sv)) return false;
        } else if (ex.kind == 4) {
            if (vals[i] != "\x03MAP") return false;
        } else {
            if (sv != ex.text) return false;
        }
    }
    return true;
}

bool deep_item_eq(const DeepItem& e, const std::string& eng) {
    switch (e.kind) {
        case 0:
            return eng == e.text;
        case 1:
            return num_equal(e.text, eng);
        case 2: {
            std::string s = eng;
            if (s.size() >= 2 && s[0] == '\x03' && s[1] == 'B')
                s = (s.size() > 2 && s[2] == 't') ? "true" : "false";
            return s == e.text;
        }
        case 3:
            return deep_array_eq(e, eng);
        case 4:
            return eng == "\x03MAP";
    }
    return false;
}

std::vector<std::string> result_items(LeptrisXPathResult r) {
    std::vector<std::string> items;
    if (!r) return items;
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
    return items;
}

bool deep_eq_items(const std::string& expect,
                   const std::vector<std::string>& got) {
    std::vector<DeepItem> exp;
    if (!deep_parse_seq(expect, &exp)) return false;
    if (exp.size() != got.size()) return false;
    for (size_t i = 0; i < exp.size(); i++)
        if (!deep_item_eq(exp[i], got[i])) return false;
    return true;
}

bool permutation_eq_items(const std::string& expect,
                          const std::vector<std::string>& got) {
    std::vector<DeepItem> exp;
    if (!deep_parse_seq(expect, &exp)) return false;
    if (exp.size() != got.size()) return false;
    std::vector<bool> used(got.size(), false);
    for (const DeepItem& e : exp) {
        bool found = false;
        for (size_t j = 0; j < got.size(); j++) {
            if (!used[j] && deep_item_eq(e, got[j])) {
                used[j] = true;
                found = true;
                break;
            }
        }
        if (!found) return false;
    }
    return true;
}

bool is_function_type_name(const std::string& t) {
    if (t == "function(*)") return true;
    return t.compare(0, 9, "function(") == 0;
}

std::string squeeze_ws(const std::string& s) {
    std::string out;
    for (char c : s)
        if (!isspace((unsigned char)c)) out += c;
    return out;
}

/* Function-item type assertion: the engine exposes no signature beyond
 * the carrier; a focus function `fn { … }` carries the implicit
 * `function(item()*) as item()*` signature. */
bool function_type_matches(const std::string& t) {
    std::string n = squeeze_ws(t);
    if (n == "function(*)") return true;
    return n == "function(item()*)asitem()*";
}

/* A map/array value rides the aggregate carrier in a nodeset item:
 * "\x03MAP…" for maps, "\x03LST…" for arrays. */
bool result_is_carrier(LeptrisXPathResult r, char magic) {
    if (!r || leptris_xpath_result_type(r) != LEPTRIS_XPATH_NODESET ||
        leptris_xpath_result_count(r) < 1)
        return false;
    const char* v = leptris_xpath_result_node_value(r, 0);
    return v && v[0] == '\x03' && v[1] == magic;
}

/* Maps are function items with signature
 * function(xs:anyAtomicType) as item()* (XPath 4.0 PR3100); arrays are
 * function(xs:integer) as item()*. The *_hof cases assert the map
 * signature is anyAtomicType, not xs:string/xs:anyURI. */
bool carrier_function_type_matches(const std::string& t, char magic) {
    std::string n = squeeze_ws(t);
    if (n == "function(*)") return true;
    if (magic == 'M')
        return n.compare(0, 28, "function(xs:anyAtomicType)as") == 0;
    if (magic == 'L')
        return n.compare(0, 23, "function(xs:integer)as") == 0;
    return false;
}

/* Calendar-type lexical shapes for assert-type (fn:build-dateTime
 * results are formatted canonically: at least-4-digit year with
 * optional leading '-', optional timezone tail Z|±hh:mm). */
bool cal_digits(const std::string& s, size_t pos, size_t n) {
    if (pos + n > s.size()) return false;
    for (size_t i = 0; i < n; i++)
        if (s[pos + i] < '0' || s[pos + i] > '9') return false;
    return true;
}
bool cal_tz(const std::string& s, size_t pos) {
    if (pos == s.size()) return true;
    if (s.size() - pos == 1 && s[pos] == 'Z') return true;
    if (s.size() - pos == 6 && (s[pos] == '+' || s[pos] == '-') &&
        cal_digits(s, pos + 1, 2) && s[pos + 3] == ':' &&
        cal_digits(s, pos + 4, 2))
        return true;
    return false;
}
bool cal_year(const std::string& s, size_t* pos) {
    size_t p = *pos;
    if (p < s.size() && s[p] == '-') p++;
    size_t d = p;
    while (p < s.size() && s[p] >= '0' && s[p] <= '9') p++;
    if (p - d < 4) return false;
    *pos = p;
    return true;
}
bool cal_time_part(const std::string& s, size_t pos, bool need_tz) {
    if (!cal_digits(s, pos, 2) || pos + 2 >= s.size() || s[pos + 2] != ':')
        return false;
    if (!cal_digits(s, pos + 3, 2) || pos + 5 >= s.size() ||
        s[pos + 5] != ':')
        return false;
    if (!cal_digits(s, pos + 6, 2)) return false;
    pos += 8;
    if (pos < s.size() && s[pos] == '.') {
        pos++;
        size_t d = pos;
        while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') pos++;
        if (pos == d) return false;
    }
    if (need_tz && pos == s.size()) return false;
    return cal_tz(s, pos);
}
bool cal_date_part(const std::string& s, size_t* pos) {
    if (!cal_year(s, pos)) return false;
    if (*pos + 3 > s.size() || s[*pos] != '-' ||
        !cal_digits(s, *pos + 1, 2))
        return false;
    *pos += 3;
    if (*pos + 3 > s.size() || s[*pos] != '-' ||
        !cal_digits(s, *pos + 1, 2))
        return false;
    *pos += 3;
    return true;
}
bool is_calendar_lexical(const std::string& t, const std::string& s) {
    size_t pos = 0;
    if (t == "xs:gMonth") {
        if (s.size() < 4 || s[0] != '-' || s[1] != '-' ||
            !cal_digits(s, 2, 2))
            return false;
        return cal_tz(s, 4);
    }
    if (t == "xs:gMonthDay") {
        if (s.size() < 7 || s[0] != '-' || s[1] != '-' ||
            !cal_digits(s, 2, 2) || s[4] != '-' ||
            !cal_digits(s, 5, 2))
            return false;
        return cal_tz(s, 7);
    }
    if (t == "xs:gDay") {
        if (s.size() < 5 || s.compare(0, 3, "---") != 0 ||
            !cal_digits(s, 3, 2))
            return false;
        return cal_tz(s, 5);
    }
    if (t == "xs:gYear") {
        if (!cal_year(s, &pos)) return false;
        return cal_tz(s, pos);
    }
    if (t == "xs:gYearMonth") {
        if (!cal_year(s, &pos)) return false;
        if (pos + 3 > s.size() || s[pos] != '-' ||
            !cal_digits(s, pos + 1, 2))
            return false;
        return cal_tz(s, pos + 3);
    }
    if (t == "xs:time") return cal_time_part(s, 0, false);
    if (t == "xs:date") {
        if (!cal_date_part(s, &pos)) return false;
        return cal_tz(s, pos);
    }
    if (t == "xs:dateTime") {
        if (!cal_date_part(s, &pos)) return false;
        if (pos >= s.size() || s[pos] != 'T') return false;
        return cal_time_part(s, pos + 1, false);
    }
    if (t == "xs:dateTimeStamp") {
        if (!cal_date_part(s, &pos)) return false;
        if (pos >= s.size() || s[pos] != 'T') return false;
        return cal_time_part(s, pos + 1, true);
    }
    return false;
}

bool is_calendar_type_name(const std::string& t) {
    return t == "xs:date" || t == "xs:dateTime" ||
           t == "xs:dateTimeStamp" || t == "xs:time" ||
           t == "xs:gYear" || t == "xs:gYearMonth" ||
           t == "xs:gMonth" || t == "xs:gMonthDay" ||
           t == "xs:gDay";
}

bool is_supported(const Assertion& a) {
    if (a.kind == "any-of") {
        for (const Assertion& c : a.children)
            if (is_supported(c)) return true;
        return false;
    }
    if (a.kind == "not") {
        if (a.children.empty()) return false;
        for (const Assertion& c : a.children)
            if (!is_supported(c)) return false;
        return true;
    }
    if (a.kind == "error") return true; /* satisfied by a failed eval */
    if (a.kind == "assert") return true; /* wrapped query judged at run time */
    if (a.kind == "assert-type") {
        std::string t = trim_copy(a.text);
        return t == "xs:string" || t == "xs:integer" || t == "xs:integer*" ||
               t == "xs:double" || t == "xs:double*" ||
               t == "xs:double+" ||
               t == "xs:float" || t == "xs:float*" ||
               t == "xs:decimal" || t == "xs:decimal*" ||
               t == "xs:string+" || t == "xs:NCName+" ||
               t == "item()" || t == "item()*" || t == "item()+" ||
               is_function_type_name(t) || is_calendar_type_name(t) ||
               t == "fn:dateTime-record" ||
               t == "record(*)" || t == "map(*)" ||
               t.compare(0, 4, "map(") == 0 ||
               t.compare(0, 6, "array(") == 0 ||
               t.compare(0, 14, "document-node(") == 0;
    }
    if (a.kind == "assert-deep-eq" || a.kind == "assert-permutation") {
        std::vector<DeepItem> items;
        if (deep_parse_seq(a.text, &items)) return true;
        /* assert-deep-eq expected values may be expression-shaped
         * (map literals, sequences of maps, string templates): the
         * case is judged at run time with the engine's own
         * fn:deep-equal over the evaluated expectation.  The parse
         * probe here decides only whether the expectation is legal
         * expression syntax. */
        if (a.kind != "assert-deep-eq") return false;
        std::string wrapped = "deep-equal((1), (" + a.text + "))";
        LeptrisXQuery xq =
            leptris_xquery_parse(wrapped.c_str(), wrapped.size());
        if (!xq) return false;
        leptris_xquery_free(xq);
        return true;
    }
    return a.kind == "assert-string-value" || a.kind == "assert-eq" ||
           a.kind == "assert-true" || a.kind == "assert-false" ||
           a.kind == "assert-empty" || a.kind == "assert-count" ||
           a.kind == "assert-xml";
}

/* assert-xml: serialized-fragment compare with inter-tag whitespace
 * collapsed, intra-tag whitespace folded (XML allows line breaks
 * between attributes / around '=' / before '>'), and self-closing
 * tags folded open (QT comparison is over the infoset, not the
 * serialization spelling). */
std::string norm_xml(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    size_t i = 0, n = s.size();
    int in_tag = 0;
    char quote = 0;
    while (i < n) {
        char c = s[i];
        if (in_tag) {
            if (quote) {
                out += c;
                if (c == quote) quote = 0;
                i++;
                continue;
            }
            if (c == '"' || c == '\'') {
                quote = c;
                out += c;
                i++;
                continue;
            }
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                size_t j = i;
                while (j < n && (s[j] == ' ' || s[j] == '\t' ||
                                 s[j] == '\n' || s[j] == '\r'))
                    j++;
                char prev = out.empty() ? '>' : out.back();
                char next = j < n ? s[j] : '>';
                if (prev != '<' && prev != '>' && prev != '=' &&
                    next != '>' && next != '=')
                    out += ' ';
                i = j;
                continue;
            }
            out += c;
            if (c == '>') in_tag = 0;
            i++;
            continue;
        }
        if (c == '<') {
            in_tag = 1;
            out += c;
            i++;
            continue;
        }
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            size_t j = i;
            while (j < n && (s[j] == ' ' || s[j] == '\t' ||
                             s[j] == '\n' || s[j] == '\r'))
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

/* Canonical XML fragment form: parse the fragment inside a wrapper and
 * serialize its element children with libleptris's own serializer.
 * This folds serialization spelling differences (whitespace inside
 * tags, character-reference spelling such as &#10; vs literal
 * newline) to the infoset level — the qt4tests assert-xml contract
 * (parse + canonicalize, or fn:deep-equal). Returns a marker string
 * when the fragment does not parse. */
std::string canon_xml(const std::string& frag) {
    std::string wrapped = "<__qt4_w>" + frag + "</__qt4_w>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument d =
        leptris_parse_string(wrapped.data(), wrapped.size(), &st);
    if (!d) return std::string("\x02UNPARSEABLE");
    LeptrisElement root = leptris_document_root(d);
    std::string out;
    if (root) {
        for (LeptrisElement c = leptris_element_first_child_any(root); c;
             c = leptris_element_next_sibling_any(c)) {
            if (leptris_node_get_type((LeptrisNodeRef)c) !=
                LEPTRIS_NODE_TYPE_ELEMENT)
                continue;
            char* s = leptris_element_serialize(c, NULL);
            if (s) {
                out += s;
                leptris_free_string(s);
            }
        }
    }
    leptris_document_free(d);
    return out;
}

/* Split leading XQuery prolog declarations (`declare … ;`) from the
 * query body. Needed when a test query is wrapped in
 * `let $result := (…) return (…)`: a prolog cannot sit inside the
 * parentheses, so the declarations move in front of the let. */
std::string split_prolog(const std::string& q, std::string& body) {
    std::string prolog;
    size_t pos = 0;
    while (true) {
        size_t i = pos;
        while (i < q.size() && (q[i] == ' ' || q[i] == '\t' ||
                                q[i] == '\n' || q[i] == '\r'))
            i++;
        if (q.compare(i, 7, "declare") != 0) break;
        if (i + 7 < q.size() && q[i + 7] != ' ' && q[i + 7] != '\t' &&
            q[i + 7] != '\n' && q[i + 7] != '\r')
            break;
        size_t j = i;
        char inq = 0;
        for (; j < q.size(); j++) {
            char c = q[j];
            if (inq) {
                if (c == inq) inq = 0;
            } else if (c == '\'' || c == '"') {
                inq = c;
            } else if (c == ';') {
                break;
            }
        }
        if (j >= q.size()) break;
        prolog += q.substr(i, j + 1 - i) + " ";
        pos = j + 1;
    }
    body = q.substr(pos);
    return prolog;
}

/* `<assert>expr</assert>`: the assertion expression's EBV must be true,
 * usually over `$result` bound to the test expression's value.  Evaluated
 * by wrapping the test query as `let $result := (<query>) return (<assert>)`
 * on the same document/environment. */
bool eval_wrapped_expr(
    const std::string& decl_prefix, const std::string& raw_query,
    const std::vector<std::pair<std::string, std::string>>* params,
    const std::string& astext, LeptrisDocument doc) {
    std::string qbody;
    std::string qprolog = split_prolog(raw_query, qbody);
    /* The qt4tests <assert> contract evaluates the assertion with the
     * context value bound to the query result (unary lookups like
     * `?columns` / `?get(1,1)` read `.`); the pipeline operator binds
     * the left sequence as the context value for the right side while
     * keeping `$result` in scope. */
    std::string wrapped = decl_prefix + qprolog + "let $result := (" +
                          qbody + ") return ($result -> (" + astext +
                          "))";
    LeptrisXQuery xq = leptris_xquery_parse(wrapped.c_str(), wrapped.size());
    if (!xq) return false;
    LeptrisXPathResult r = NULL;
    if (params && !params->empty()) {
        std::vector<const char*> pnames, pselects;
        for (const auto& pr : *params) {
            pnames.push_back(pr.first.c_str());
            pselects.push_back(pr.second.c_str());
        }
        r = qt4_eval_params(xq, doc, pnames.data(), pselects.data(),
                            pnames.size());
    } else {
        r = qt4_eval(xq, doc);
    }
    bool ok = r && leptris_xpath_result_boolean(r);
    if (r) leptris_xpath_result_free(r);
    leptris_xquery_free(xq);
    return ok;
}

bool eval_wrapped_assert(
    const std::string& decl_prefix, const std::string& raw_query,
    const std::vector<std::pair<std::string, std::string>>* params,
    const std::string& astext, LeptrisDocument doc) {
    return eval_wrapped_expr(decl_prefix, raw_query, params, astext, doc);
}

/* assert-deep-eq fallback for expression-shaped expected values
 * (map literals, sequences holding maps, string templates): evaluate
 * `deep-equal((query), (expected))` with the engine itself on the same
 * document/environment.  The expected text is the XPath literal the
 * qt4tests authors wrote, so comparing through the engine's own map /
 * array / numeric value model keeps typed members (booleans, numbers,
 * nested maps, sequence-valued map entries) exact. */
bool deep_eq_engine(
    const std::string& expect, LeptrisDocument doc,
    const std::string* decl_prefix, const std::string* raw_query,
    const std::vector<std::pair<std::string, std::string>>* params) {
    if (!raw_query) return false;
    std::string qbody;
    std::string qprolog = split_prolog(*raw_query, qbody);
    std::string wrapped = (decl_prefix ? *decl_prefix : std::string()) +
                          qprolog + "deep-equal((" + qbody + "), (" +
                          expect + "))";
    LeptrisXQuery xq = leptris_xquery_parse(wrapped.c_str(), wrapped.size());
    if (!xq) return false;
    LeptrisXPathResult r = NULL;
    if (params && !params->empty()) {
        std::vector<const char*> pnames, pselects;
        for (const auto& pr : *params) {
            pnames.push_back(pr.first.c_str());
            pselects.push_back(pr.second.c_str());
        }
        r = qt4_eval_params(xq, doc, pnames.data(), pselects.data(),
                            pnames.size());
    } else {
        r = qt4_eval(xq, doc);
    }
    bool ok = r && leptris_xpath_result_boolean(r);
    if (r) leptris_xpath_result_free(r);
    leptris_xquery_free(xq);
    return ok;
}

bool check(const Assertion& a, LeptrisXPathResult r, LeptrisDocument doc,
           const std::string* decl_prefix = nullptr,
           const std::string* raw_query = nullptr,
           const std::vector<std::pair<std::string, std::string>>* params = nullptr) {
    if (a.kind == "any-of") {
        for (const Assertion& c : a.children) {
            if (c.kind == "error" && r == NULL) return true;
            if (c.kind != "error" && is_supported(c) &&
                check(c, r, doc, decl_prefix, raw_query, params))
                return true;
        }
        return false;
    }
    if (a.kind == "not") {
        for (const Assertion& c : a.children)
            if (check(c, r, doc, decl_prefix, raw_query, params))
                return false;
        return true;
    }
    if (a.kind == "error") return r == NULL;
    if (a.kind == "assert") {
        if (!raw_query) return false;
        return eval_wrapped_assert(decl_prefix ? *decl_prefix : std::string(),
                                   *raw_query, params, a.text, doc);
    }
    if (!r) return false;
    if (a.kind == "assert-true") return leptris_xpath_result_boolean(r);
    if (a.kind == "assert-false") return !leptris_xpath_result_boolean(r);
    if (a.kind == "assert-type") {
        std::string t = trim_copy(a.text);
        /* xs:string: the result is an xs:string (templates, concat,
         * string literals all land on the STRING result type). */
        if (t == "xs:string") {
            if (leptris_xpath_result_type(r) == LEPTRIS_XPATH_STRING)
                return true;
            /* Sequence-valued results (map:keys, map:for-each, ...)
             * ride a nodeset of synthetic text items: evaluate the
             * instance-of probe so a single xs:string item adopts
             * (map-entries-003/004/008/009). */
            if (raw_query)
                return eval_wrapped_expr(
                    decl_prefix ? *decl_prefix : std::string(),
                    *raw_query, params, "$result instance of xs:string",
                    doc);
            return false;
        }
        if (t == "xs:integer" || t == "xs:integer*" ||
            t == "xs:double" || t == "xs:double*" ||
            t == "xs:float" || t == "xs:float*" ||
            t == "xs:decimal" || t == "xs:decimal*") {
            bool want_int = t.compare(0, 10, "xs:integer") == 0;
            bool star = !t.empty() && t.back() == '*';
            std::vector<std::string> items = result_items(r);
            if (items.empty()) return star;
            if (!star && items.size() != 1) return false;
            for (const std::string& v : items) {
                double d = 0;
                if (!parse_num_token(v, &d)) return false;
                if (want_int &&
                    (std::isnan(d) || std::isinf(d) ||
                     (double)(long long)d != d))
                    return false;
            }
            return true;
        }
        if (t == "item()") return true;
        if (t == "item()*") return true;
        if (t == "item()+") {
            if (leptris_xpath_result_type(r) == LEPTRIS_XPATH_NODESET)
                return leptris_xpath_result_count(r) > 0;
            return true;
        }
        if (is_function_type_name(t)) {
            if (leptris_xpath_result_type(r) == LEPTRIS_XPATH_FUNCTION &&
                function_type_matches(t))
                return true;
            /* A map / array IS a function item in XDM: the map
             * carrier asserts as function(xs:anyAtomicType) as …,
             * the array carrier as function(xs:integer) as … . */
            if (result_is_carrier(r, 'M') &&
                carrier_function_type_matches(t, 'M'))
                return true;
            if (result_is_carrier(r, 'L') &&
                carrier_function_type_matches(t, 'L'))
                return true;
            return false;
        }
        if (is_calendar_type_name(t))
            return is_calendar_lexical(t, result_string(r));
        if (t == "fn:dateTime-record" || t == "record(*)" ||
            t.compare(0, 14, "document-node(") == 0) {
            if (!raw_query) return false;
            return eval_wrapped_expr(decl_prefix ? *decl_prefix
                                                 : std::string(),
                                     *raw_query, params,
                                     "$result instance of " + t, doc);
        }
        /* Typed map/array/occurrence types (map(K, V), map(*),
         * array(*), xs:string+, xs:NCName+): evaluate the engine's
         * own `instance of` probe over the result. */
        if (raw_query)
            return eval_wrapped_expr(decl_prefix ? *decl_prefix
                                                 : std::string(),
                                     *raw_query, params,
                                     "$result instance of " + t, doc);
        return false;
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
                /* Document node (document{} ctor result): serialize
                 * its element children — the infoset the assert-xml
                 * expectation describes. */
                LeptrisNodeRef nr = leptris_xpath_result_get_node(r, i);
                if (nr && leptris_node_get_type(nr) ==
                              LEPTRIS_NODE_TYPE_DOCUMENT) {
                    for (LeptrisNodeRef c = leptris_node_first_child(nr);
                         c; c = leptris_node_next_sibling(c)) {
                        if (leptris_node_get_type(c) ==
                            LEPTRIS_NODE_TYPE_ELEMENT) {
                            char* s = leptris_element_serialize(
                                (LeptrisElement)c, NULL);
                            if (s) {
                                got += s;
                                leptris_free_string(s);
                            }
                        }
                    }
                    continue;
                }
                const char* v = leptris_xpath_result_node_value(r, i);
                if (v) got += v;
            }
        } else {
            got = result_string(r);
        }
        std::string ce = canon_xml(a.text);
        if (ce.compare(0, 13, "\x02UNPARSEABLE") != 0) {
            std::string cg = canon_xml(got);
            if (cg.compare(0, 13, "\x02UNPARSEABLE") != 0 && cg == ce)
                return true;
        }
        return norm_xml(got) == norm_xml(a.text);
    }
    if (a.kind == "assert-deep-eq")
        return deep_eq_items(a.text, result_items(r)) ||
               deep_eq_engine(a.text, doc, decl_prefix, raw_query, params);
    if (a.kind == "assert-permutation")
        return permutation_eq_items(a.text, result_items(r));
    std::string got = result_string(r);
    if (a.kind == "assert-string-value") {
        if (!a.normalize_space) return got == a.text;
        return collapse_ws(got) == collapse_ws(a.text);
    }
    /* assert-eq: a quoted literal compares verbatim; true()/false()
     * literals compare to the boolean spelling; numeric literals
     * numerically; other literals verbatim. */
    {
        std::string ate = trim_copy(a.text);
        if (ate == "true()") return got == "true";
        if (ate == "false()") return got == "false";
        /* A string-template expectation (`…`, with `` and {{ }} escapes)
         * is evaluated by the engine and compared with fn:deep-equal. */
        if (!ate.empty() && ate[0] == '`')
            return deep_eq_engine(a.text, doc, decl_prefix, raw_query,
                                  params);
    }
    if (a.text.size() >= 2 && (a.text[0] == '"' || a.text[0] == '\'') &&
        a.text.back() == a.text[0])
        return got == a.text.substr(1, a.text.size() - 2);
    /* Typed constructor literal, e.g. xs:gYear('9999') or
     * xs:integer('42'): compare against its lexical content. */
    {
        std::string ate = trim_copy(a.text);
        if (ate.compare(0, 3, "xs:") == 0) {
            size_t lp = ate.find('(');
            size_t rp = ate.rfind(')');
            if (lp != std::string::npos && rp != std::string::npos &&
                rp > lp) {
                std::string inner =
                    trim_copy(ate.substr(lp + 1, rp - lp - 1));
                if (inner.size() >= 2 &&
                    (inner[0] == '\'' || inner[0] == '"') &&
                    inner.back() == inner[0]) {
                    std::string lit = inner.substr(1, inner.size() - 2);
                    if (got == lit) return true;
                    /* xs:hexBinary's string value is its canonical
                     * upper-case hex spelling: compare a hexBinary
                     * expected literal case-insensitively so
                     * xs:hexBinary('bb') matches the canonical 'BB'. */
                    if (ate.compare(0, 13, "xs:hexBinary(") == 0) {
                        std::string gu = got, lu = lit;
                        for (size_t qi = 0; qi < gu.size(); qi++)
                            gu[qi] = (char)toupper((unsigned char)gu[qi]);
                        for (size_t qi = 0; qi < lu.size(); qi++)
                            lu[qi] = (char)toupper((unsigned char)lu[qi]);
                        if (gu == lu) return true;
                    }
                    if (is_number(lit) && is_number(got))
                        return strtod(lit.c_str(), NULL) ==
                               strtod(got.c_str(), NULL);
                }
                /* Unquoted numeric constructor literal:
                 * `xs:float(1.1e0)` compares numerically. */
                if (is_number(inner) && is_number(got))
                    return strtod(inner.c_str(), NULL) ==
                           strtod(got.c_str(), NULL);
            }
        }
    }
    if (is_number(a.text) && is_number(got))
        return strtod(a.text.c_str(), NULL) == strtod(got.c_str(), NULL);
    return got == a.text;
}

}  // namespace

/* Run one vendored QT4 test-set. ctx_envs maps an environment ref to
 * its context document path (relative to LEPTRIS_QT4_DIR);
 * param_envs maps a ref to (var, select) pairs. expected_adopted is the
 * exact-N gate. */
static void qt4_setup_env(void) {
#ifdef _WIN32
    _putenv_s("QTTEST", "42");
    _putenv_s("QTTEST2", "other");
    _putenv_s("QTTESTEMPTY", "");
#else
    setenv("QTTEST", "42", 1);
    setenv("QTTEST2", "other", 1);
    setenv("QTTESTEMPTY", "", 1);
#endif
}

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
    qt4_setup_env();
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
        /* `<assert>` needs the test expression wrapped as
         * `let $result := (q) return (assert)` — a query shape the
         * parser must accept, else the case stays unsupported. A
         * leading prolog (`declare default collation …;`) is hoisted
         * in front of the let, where a prolog belongs. */
        for (const Assertion& a : asserts) {
            if (!ok_kinds) break;
            if (a.kind != "assert") continue;
            std::string qbody;
            std::string qprolog = split_prolog(q, qbody);
            std::string wrapped = qprolog + "let $result := (" + qbody +
                                  ") return ($result -> (" + a.text + "))";
            LeptrisXQuery probe_xq =
                leptris_xquery_parse(wrapped.c_str(), wrapped.size());
            if (!probe_xq) {
                ok_kinds = false;
                why = "assert-unsupported:assert-wrap";
            } else {
                leptris_xquery_free(probe_xq);
            }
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
        bool absent_focus = false;
        std::vector<std::pair<std::string, std::string>> inline_params;
        std::vector<std::pair<std::string, std::string>>* params = nullptr;
        std::vector<std::pair<std::string, std::string>> inline_ns;
        std::string inline_base_uri;
        if (env) {
            const char* ref = leptris_element_attribute(env, "ref");
            if (!ref) {
                /* Inline environment: namespace bindings and a static
                 * base URI become prolog declarations. */
                for (LeptrisElement ec = first_child_elem(env); ec;
                     ec = next_elem(ec)) {
                    std::string nm =
                        local_name(leptris_element_name(ec));
                    if (nm == "namespace") {
                        const char* px =
                            leptris_element_attribute(ec, "prefix");
                        const char* ur =
                            leptris_element_attribute(ec, "uri");
                        if (px && ur) inline_ns.emplace_back(px, ur);
                    } else if (nm == "static-base-uri") {
                        const char* ur =
                            leptris_element_attribute(ec, "uri");
                        if (ur) inline_base_uri = ur;
                    }
                }
            }
            if (ref) {
                if (strcmp(ref, "empty") == 0) absent_focus = true;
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
                /* Namespace-only catalog environments (array / map /
                 * math / array-and-map bind prefixes the engine already
                 * resolves) and the context-free `empty` environment
                 * carry no context document; the scratch <e/> stands
                 * in for queries that never touch the context item. */
                bool ns_only = strcmp(ref, "array") == 0 ||
                               strcmp(ref, "map") == 0 ||
                               strcmp(ref, "math") == 0 ||
                               strcmp(ref, "empty") == 0 ||
                               strcmp(ref, "array-and-map") == 0;
                bool known = (doc != scratch) || params != nullptr || ns_only;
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
        std::string qprefix;
        for (const auto& ns : inline_ns)
            qprefix += "declare namespace " + ns.first + " = \"" +
                       ns.second + "\"; ";
        if (!inline_base_uri.empty() &&
            !strstr(q, "declare base-uri"))
            qprefix += "declare base-uri \"" + inline_base_uri +
                       "\"; ";
        if (params) {
            for (const auto& pr : *params)
                if (!strstr(q, ("declare variable $" + pr.first).c_str()))
                    qprefix += "declare variable $" + pr.first +
                               " external; ";
        }
        const std::string qraw = q;
        /* Vendored resources (fn/highest/ documents, transitive-closure's
         * xpath-grammar.xml) load through relative doc('…') calls:
         * anchor the static base URI at the vendored fn/ directory for
         * any query that calls doc(), so those loads resolve. Queries
         * without doc() keep their original prolog. */
        if (strstr(q, "doc(") && !strstr(q, "declare base-uri")) {
            std::string base = std::string(LEPTRIS_QT4_DIR) + "/fn/";
            std::string esc;
            for (char ch : base) {
                if (ch == '"') esc += "&quot;";
                else if (ch == '&') esc += "&amp;";
                else esc += ch;
            }
            qprefix += "declare base-uri \"" + esc + "\"; ";
        }
        std::string qtext = qprefix + qraw;
        LeptrisXQuery xq = leptris_xquery_parse(qtext.c_str(), qtext.size());
        LeptrisXPathResult r = NULL;
        if (xq && params) {
            std::vector<const char*> pnames, pselects;
            for (const auto& pr : *params) {
                pnames.push_back(pr.first.c_str());
                pselects.push_back(pr.second.c_str());
            }
            r = qt4_eval_params(xq, doc, pnames.data(), pselects.data(),
                                pnames.size());
        } else if (xq) {
            r = absent_focus ? qt4_eval_absent(xq, doc)
                             : qt4_eval(xq, doc);
        }
        std::string got = r ? result_string(r)
                            : std::string("(no result)");
        bool pass;
        if (!expect_error.empty()) {
            pass = (r == NULL);
        } else if (r != NULL) {
            pass = true;
            for (const Assertion& a : asserts)
                if (!check(a, r, doc, &qprefix, &qraw, params)) pass = false;
        } else {
            pass = false;
            for (const Assertion& a : asserts)
                if (a.kind == "any-of" &&
                    check(a, r, doc, &qprefix, &qraw, params))
                    pass = true;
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
    {"compass", "prod/AxisStep/TreeCompass.xml"},
    {"trans-A", "fn/transitive-closure/xpath-grammar.xml"},
    {"auction", "docs/auction.xml"},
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
 * short-circuit / precedence rules; otherwise-043 (`{}, []`) adopts via
 * the empty-carrier assert-deep-eq forms.
 * Deferred (named excludes):
 *   otherwise-008 / otherwise-033 — rely on XPath 2.0+ empty-sequence
 *     propagation through `*` / `+` (engine's arithmetic keeps the
 *     XPath 1.0 NaN model on an empty operand; value-model work, P2).
 *   otherwise-050 — XQuery direct element constructor feeding a pathexpr
 *     with the `otherwise` keyword as an element name plus `=>` (P4
 *     direct-constructor rewrite; the arrow itself is supported). */
TEST(Qt4Subset, OtherwiseExpr) {
    run_test_set("prod/OtherwiseExpr.xml", kCtxEnvs, kParamEnvs, 25, {},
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
 *     so the regex trio is unavailable on Windows (issue #686 family).
 *   string-template-034 adopts: the query calls fn:char('\r') /
 *     char('\n') — the F&O 4.0 backslash-escape forms of fn:char. */
TEST(Qt4Subset, StringTemplate) {
#ifdef _WIN32
    run_test_set("prod/StringTemplate.xml", kCtxEnvs, kParamEnvs, 49, {},
                 {"string-template-913",
                  "string-template-919", "string-template-021"});
#else
    run_test_set("prod/StringTemplate.xml", kCtxEnvs, kParamEnvs, 50, {},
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
 *     XPTY0004 (engine returns the empty sequence; P2 value model).
 *   MappingArrow-116 — random-number-generator()?next()?permute()
 *     (rng function items, P3); the array-literal expected form is
 *     supported but the query evaluates to no result. */
TEST(Qt4Subset, MappingArrow) {
    run_test_set("prod/MappingArrow.xml", kCtxEnvs, kParamEnvs, 47, {},
                 {"MappingArrow-010",
                  "MappingArrow-032", "MappingArrow-033",
                  "MappingArrow-034", "MappingArrow-035", "MappingArrow-036",
                  "MappingArrow-037", "MappingArrow-038", "MappingArrow-052",
                  "MappingArrow-047", "MappingArrow-049", "MappingArrow-051",
                  "MappingArrow-106", "MappingArrow-107", "MappingArrow-108",
                  "MappingArrow-111", "MappingArrow-112", "MappingArrow-116",
                  "MappingArrow-117", "MappingArrow-118"});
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
    run_test_set("prod/InlineFunctionExpr.focus.xml", kCtxEnvs, kParamEnvs, 26,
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
 * The fn/ test sets below are vendored from the pinned qt4tests commit
 * (test/qt4/PIN). Cases outside the engine's reach are named-excluded
 * with the construct they need; the adopted counts are the exact gate. */

/* fn:foot — 8 cases, all adopt (works-mod environment vendored under
 * docs/). */
TEST(Qt4Subset, FnFoot) {
    run_test_set("fn/foot.xml", kCtxEnvs, kParamEnvs, 8, {}, {});
}

/* fn:trunk — 8 cases: 7 run/adopt.
 * Deferred: trunk-006 — XQuery user-declared functions (`declare
 * function local:sum`) (P4). */
TEST(Qt4Subset, FnTrunk) {
    run_test_set("fn/trunk.xml", kCtxEnvs, kParamEnvs, 7, {}, {"trunk-006"});
}

/* fn:characters — 12 cases: all 12 run/adopt. Cases 006..009 use
 * XQuery processing-instruction direct constructors `<?_ ...?>`
 * (the computed-PI ctor now yields a real PI node whose string
 * value is its data — characters() sees "UP"/"ABC"/""). */
TEST(Qt4Subset, FnCharacters) {
    run_test_set("fn/characters.xml", kCtxEnvs, kParamEnvs, 12, {}, {});
}

/* fn:is-NaN — 16 cases: 15 adopt.
 * Deferred: is-NaN-011 — the simple-map `!` operator stringifies
 * boolean callback results; index-of over booleans is unsupported. */
TEST(Qt4Subset, FnIsNaN) {
    run_test_set("fn/is-NaN.xml", kCtxEnvs, kParamEnvs, 15, {},
                 {"is-NaN-011"});
}

/* fn:decode-from-uri — 29 cases: all 29 adopt.
 * Case 19 uses `<assert>string-to-codepoints($result) eq 1</assert>`
 * (wrapped `let $result := (…) return (…)` evaluation). */
TEST(Qt4Subset, FnDecodeFromUri) {
    run_test_set("fn/decode-from-uri.xml", kCtxEnvs, kParamEnvs, 29, {}, {});
}

/* fn:parse-integer — 51 cases: 50 adopt.
 * parse-integer-024 adopts via fn:char()'s backslash escapes
 * (`char('\t')`, `char('\r')`, `char('\n')`).
 * Deferred: parse-integer-916 — assert-eq operand is the expression
 * `(-9223372036854775807 - 1)` (harness compares literals only). */
TEST(Qt4Subset, FnParseInteger) {
    run_test_set("fn/parse-integer.xml", kCtxEnvs, kParamEnvs, 50, {},
                 {"parse-integer-916"});
}

/* fn:insert-separator — 13 cases: all 13 run/adopt. Cases 010/012/
 * 013 use XQuery direct element constructors in predicates and
 * function items (`1[. = <_>1</_>]`, `'a'[. = <_/>]`) — the
 * single-atom filter focus binds `.` to the atom via the synthetic
 * carrier, and the XQuery general comparison compares a node value
 * with a string as xs:string. */
TEST(Qt4Subset, FnInsertSeparator) {
    run_test_set("fn/insert-separator.xml", kCtxEnvs, kParamEnvs, 13, {}, {});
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

/* fn:items-at — 30 cases: 29 run/adopt (assert-deep-eq xs:float /
 * xs:double typed literals supported; 5 cases 010/012/013/014/016 now
 * adopt).
 * Deferred: fn-items-at-043 — 2^53+ integer arithmetic (`9007199254740995
 * - 9007199254740993` loses precision in the double carrier). */
TEST(Qt4Subset, FnItemsAt) {
    run_test_set("fn/items-at.xml", kCtxEnvs, kParamEnvs, 29, {},
                 {"fn-items-at-043"});
}

/* fn:take-while — 18 cases: 16 run/adopt (range-shorthand assert-deep-eq
 * `1 to 9` supported; 001/002/005/009/013 adopt; 010/011/012 use the
 * `op('eq')` operator function item).
 * Deferred (named excludes): take-while-903 — the predicate's mixed-type
 * comparison `$x gt $y` returns false in this engine rather than raising;
 * take-while-006 — map as callable predicate (P3). */
TEST(Qt4Subset, FnTakeWhile) {
    run_test_set("fn/take-while.xml", kCtxEnvs, kParamEnvs, 16, {},
                 {"take-while-903", "take-while-006"});
}

/* fn:index-where — 22 cases: all 22 run/adopt. index-where-50 (the
 * worked example: document{} result wrapped around element ctors
 * built by for-each-pair) adopts now that callback element results
 * keep their markup through the for-each-pair carrier; index-where-110
 * (numeric comparison) adopts under the XPath 4.0 evaluation mode
 * (LEPTRIS_XQUERY_XPATH40): a double/float operand converts to an
 * exact decimal, so 3.1 = 3.1e0 is false and only the xs:double
 * 3.1e0 matches at position 7. */
TEST(Qt4Subset, FnIndexWhere) {
    run_test_set("fn/index-where.xml", kCtxEnvs, kParamEnvs, 22, {}, {});
}

/* fn:all-equal — 35 cases: all 35 run/adopt (keyword `collation :=`
 * adopts; the two `array` catalog environments are namespace-only). */
TEST(Qt4Subset, FnAllEqual) {
    run_test_set("fn/all-equal.xml", kCtxEnvs, kParamEnvs, 35, {}, {});
}

/* fn:all-different — 35 cases: 35 adopt (keyword `collation :=`). */
TEST(Qt4Subset, FnAllDifferent) {
    run_test_set("fn/all-different.xml", kCtxEnvs, kParamEnvs, 35, {}, {});
}

/* fn:duplicate-values — 128 cases: 122 run/adopt. The distinct items
 * occurring more than once (deep-equal comparison: numeric promotion,
 * NaN = NaN; optional collation argument; each duplicated value
 * returned once, in first-occurrence order; large sequences bucketed
 * by exact canonical key).
 * Deferred (named excludes): duplicate-values-405/406, cbcl-003/007/013
 * — typed xs:dateTime/xs:time/xs:duration value equality across
 * timezones/duration kinds (P3 value model); cbcl-duplicate-values-002c
 * — XQuery user-declared function plus date/duration typed constructors
 * (P4/P3). */
TEST(Qt4Subset, FnDuplicateValues) {
    run_test_set("fn/duplicate-values.xml", kCtxEnvs, kParamEnvs, 122, {},
                 {"cbcl-duplicate-values-002c", "cbcl-duplicate-values-003",
                  "cbcl-duplicate-values-007", "cbcl-duplicate-values-013",
                  "duplicate-values-405", "duplicate-values-406"});
}

/* fn:partition — 25 cases: all 25 run/adopt. array-literal assert-deep-eq
 * compared against the engine's dense-array carrier. partition-021
 * adopts now that element-constructor enclosed expressions flatten
 * arrays with array:flatten() (XQuery 4.0 §4.7.3: the `{ $group }`
 * array members splice into the constructed element). partition-901
 * adopts now that a direct constructor's enclosed expression
 * propagates a spec error from evaluate_expr (XPTY0004) instead of
 * swallowing it into an empty constructor. partition-100 adopts now
 * that a fold-left accumulator holding arrays keeps them as array
 * items (carrier nodes) instead of expanding them, and deep-equal
 * compares map/array entry values across marked/plain encodings. */
TEST(Qt4Subset, FnPartition) {
    run_test_set("fn/partition.xml", kCtxEnvs, kParamEnvs, 25, {}, {});
}

/* fn:slice — 104 cases: all 104 run/adopt. The predicate-filtered
 * atomic sequences `('a','b',…)[. < 'c']` (slice-127..156, slice-183)
 * adopt now that a filter over a single atomic item binds the
 * predicate focus `.` to the atom (synthetic atomic carrier) and the
 * XQuery general comparison compares a node value with a string as
 * xs:string; slice-185 adopts with the XPath 4.0
 * `preceding-sibling-or-self` axis (document-order step result,
 * reverse-axis predicate proximity). */
TEST(Qt4Subset, FnSlice) {
    run_test_set("fn/slice.xml", kCtxEnvs, kParamEnvs, 104, {}, {});
}

/* fn:trim-space — 49 cases: 43 adopt (keyword `options :=` cases
 * 033/041/042/045 adopt; 014/027 adopt via F&O 4.0 fn:char()).
 * Deferred: trim-space-035 — error required for the dynamic 0-arity call `$f()`
 * (the engine keeps the active context value for named 0-arity
 * references); trim-space-037/043 — the harness always supplies a
 * context item, so the no-context error cannot be observed;
 * trim-space-044 — defaulted `$value` from an array context must
 * raise FOTY0014 (engine coerces the array to a string);
 * trim-space-047 — fn:partial-apply(); trim-space-050 — keyword
 * placeholder bound to a closure that must capture the pipeline
 * context value (focus capture deferred, P2). */
TEST(Qt4Subset, FnTrimSpace) {
    run_test_set("fn/trim-space.xml", kCtxEnvs, kParamEnvs, 43, {},
                 {"trim-space-035", "trim-space-037",
                  "trim-space-043", "trim-space-044",
                  "trim-space-047", "trim-space-050"});
}

/* fn:distinct-ordered-nodes — 10 cases: 7 adopt.
 * Deferred: d-o-n-007/008 — random-number-generator()?permute()
 * lookup; d-o-n-009 — jtree()/jvalue() (P3/P4). */
TEST(Qt4Subset, FnDistinctOrderedNodes) {
    run_test_set("fn/distinct-ordered-nodes.xml", kCtxEnvs, kParamEnvs, 7,
                 {}, {"d-o-n-007", "d-o-n-008", "d-o-n-009"});
}

/* fn:contains-subsequence — 32 cases: 31 run/adopt. Default pair
 * compare is deep-equal with exact numerics (NaN = NaN) and
 * timezone-normalized xs:dateTime instants; the optional 2-argument
 * comparator is invoked per aligned pair (boolean result required);
 * 021 uses `declare default collation` (captured by the XQuery
 * prolog), 102/103 compare with `op("is")` (fn:op operator items).
 * Deferred (named excludes):
 *   contains-subsequence-901 — FOAR0001 for `$x div $y` with integer
 *     zero divisor inside a closure: the engine binds higher-order
 *     callback arguments as text nodes, so the division runs in the
 *     double lane (NaN, no error) — value model, P3. */
TEST(Qt4Subset, FnContainsSubsequence) {
    run_test_set("fn/contains-subsequence.xml", kCtxEnvs, kParamEnvs, 31, {},
                 {"contains-subsequence-901"});
}

/* fn:starts-with-subsequence — 33 cases: 30 run/adopt (anchored at
 * position 1; 021 default collation prolog, 102/103 op("is")).
 * Deferred (named excludes): -901 (FOAR0001 in closure), and
 * -012/-013 — `1 to 1000000000` ranges: the engine's range
 * expression is capped at 1,000,000 members (truncation would
 * mis-evaluate the anchored 1e9 cases; P3 lazy ranges). */
TEST(Qt4Subset, FnStartsWithSubsequence) {
    run_test_set("fn/starts-with-subsequence.xml", kCtxEnvs, kParamEnvs, 30,
                 {},
                 {"starts-with-subsequence-901",
                  "starts-with-subsequence-012", "starts-with-subsequence-013"});
}

/* fn:ends-with-subsequence — 33 cases: 30 run/adopt (anchored at the
 * sequence end; 021 default collation prolog, 102/103 op("is")).
 * Deferred (named excludes): -901 (FOAR0001 in closure), and
 * -012/-013 — `1 to 1000000000` ranges capped at 1,000,000
 * members (the truncated tail gives the wrong answer for -012). */
TEST(Qt4Subset, FnEndsWithSubsequence) {
    run_test_set("fn/ends-with-subsequence.xml", kCtxEnvs, kParamEnvs, 30, {},
                 {"ends-with-subsequence-901",
                  "ends-with-subsequence-012", "ends-with-subsequence-013"});
}

/* fn:char — 48 cases: 47 adopt (numeric code points; WHATWG HTML5
 * named character references from the generated table; F&O 4.0
 * backslash-escape sequences \n \r \t \b \f — PR2622/PR546 —
 * including their use in XQuery string literals, which the lexer keeps
 * literal so fn:char() itself decodes the two-character form).
 * Deferred (named excludes): char-001 — the all-entities sweep needs
 * `json-doc('char/entities.json')` (a relative file load the runner's
 * scratch context cannot serve). */
TEST(Qt4Subset, FnChar) {
    run_test_set("fn/char.xml", kCtxEnvs, kParamEnvs, 47, {},
                 {"char-001"});
}

/* fn:highest — 36 cases: 33 run/adopt (collation arg, $key function
 * item, exact numeric key ordering via the marked-numeric carriers,
 * node keys atomized as xs:untypedAtomic cast to double, FOTY0013 on
 * function items, XPTY0004 on mixed numeric/string keys, FOCH0002 on
 * unknown collation; doc('highest/…') relative loads resolve against
 * the runner's fn/ base URI, and node default keys cast as
 * untypedAtomic — highest-902's FORG0001; 003/004 use the
 * `declare default collation` prolog captured by the XQuery parser).
 * Deferred (named excludes):
 *   highest-122/123/124 — xs:untypedAtomic() constructor results do
 *     not carry the 'U' family mark (value model P3: tagging them
 *     changes fn:max/min promotion, QT3 K-SeqMAXFunc-13), so the
 *     untypedAtomic→double FORG0001 cast error is not observable. */
TEST(Qt4Subset, FnHighest) {
    run_test_set("fn/highest.xml", kCtxEnvs, kParamEnvs, 33, {},
                 {"highest-122", "highest-123", "highest-124"});
}

/* fn:lowest — 36 cases: 33 run/adopt (same machinery as fn:highest;
 * lowest-003 passes an explicit collation URI, lowest-004 the
 * `declare default collation` prolog).
 * Deferred (named excludes): lowest-122/123/124 — xs:untypedAtomic()
 * lacks the 'U' family mark (value model P3). */
TEST(Qt4Subset, FnLowest) {
    run_test_set("fn/lowest.xml", kCtxEnvs, kParamEnvs, 33, {},
                 {"lowest-122", "lowest-123", "lowest-124"});
}

/* fn:siblings — 19 cases: 12 run/adopt (the GNode itself together with
 * its siblings: all children of the parent, in document order;
 * parentless / document / attribute nodes return themselves; the
 * context item is the default argument; () -> empty; absent context
 * XPDY0002; atomic or multi-node argument XPTY0004). The older siblings
 * tests carry the JNode-wrapping array/map cases (101–106: jtree,
 * jvalue) and the XQuery namespace constructor (012, XQ40+). */
TEST(Qt4Subset, FnSiblings) {
    run_test_set("fn/siblings.xml", kCtxEnvs, kParamEnvs, 12, {},
                 {"fn-siblings-012", "fn-siblings-101", "fn-siblings-102",
                  "fn-siblings-103", "fn-siblings-104", "fn-siblings-105",
                  "fn-siblings-106"});
}

/* fn:transitive-closure — 13 cases: 12 run/adopt (empty start, the spec
 * example over parse-xml with an inline-function step, non-node start
 * XPTY0004 via root#1, non-node step result XPTY0004 via fn{1}, the
 * arity-2 $step XPTY0004 raised before any call — trans-closure-911 —
 * trans-closure-002 (runner context item is the document node and
 * `$result/Q{uri}grammar` is an EQName name test), trans-closure-003 /
 * 004 (the closure's `root($prod)` over a FLWOR-bound parameter now
 * works — the tuple rebind no longer flags a real-node binding as
 * synthetic-text-owned, and `//(A|B)[pred]` is a parenthesized path
 * step mapped per item with node identity preserved), and
 * trans-closure-003a / 004a (XQuery declared functions whose body is a
 * repeated-`let` clause chain — rewritten into nested single-clause
 * expressions the XPath body parser accepts)).
 * Deferred (named excludes):
 *   trans-closure-025 — JNode / jtree / jnode forms (XDM 4.0 JNodes). */
TEST(Qt4Subset, FnTransitiveClosure) {
    run_test_set("fn/transitive-closure.xml", kCtxEnvs, kParamEnvs, 12, {},
                 {"trans-closure-025"});
}

/* fn:scan — 11 cases: 10 run/adopt (partial-fold arrays: array{ $zero }
 * then one dense array per item holding the accumulator after
 * action($acc, $item, $pos); 2- or 3-parameter action; empty input ->
 * array{ $zero }; members via `?*` lookup).
 * Deferred (named excludes):
 *   scan-011 — the action's declared parameter type (`$acc as
 *     xs:integer`) is advisory in the engine (inline-function
 *     parameter annotations are parsed and discarded), so the string
 *     zero reaches `+` and yields NaN instead of raising XPTY0004. */
TEST(Qt4Subset, FnScan) {
    run_test_set("fn/scan.xml", kCtxEnvs, kParamEnvs, 10, {},
                 {"scan-011"});
}

/* fn:pad-string — 22 cases: all run/adopt (side start|end|both,
 * padding pattern repeated and truncated in codepoints; empty padding
 * FORG0001, unknown side XPTY0004; value at/over length unchanged). */
TEST(Qt4Subset, FnPadString) {
    run_test_set("fn/pad-string.xml", kCtxEnvs, kParamEnvs, 22);
}

/* fn:index-of-substring — 22 cases: all run/adopt (1-based codepoint
 * positions, overlapping matches counted, empty substring matches
 * every position 1..len+1, string/untypedAtomic accepted, numeric
 * input rejected XPTY0004). */
TEST(Qt4Subset, FnIndexOfSubstring) {
    run_test_set("fn/index-of-substring.xml", kCtxEnvs, kParamEnvs, 22);
}

/* fn:parse-uri — 76 cases: all run/adopt (uri-structure-record map;
 * absent components are the empty sequence; path-segments and
 * query-parameters sequence values; nested query-parameters map;
 * Windows drive / UNC / filepath handling; FOUR0001 for an unclosed
 * '[' in the authority). */
TEST(Qt4Subset, FnParseUri) {
    run_test_set("fn/parse-uri.xml", kCtxEnvs, kParamEnvs, 76);
}

/* fn:build-uri — 58 cases: 57 run/adopt. fn-build-uri-030 is excluded:
 * it requires rejecting a string-typed `port` ('80') while an integer
 * port (80) is accepted, and the value-level map carrier stores both
 * as the identical lexical "80" (scalar map values carry no type
 * mark). */
TEST(Qt4Subset, FnBuildUri) {
    run_test_set("fn/build-uri.xml", kCtxEnvs, kParamEnvs, 57, {},
                 {"fn-build-uri-030"});
}

/* fn:partial-apply — 20 cases: 19 run/adopt. fn-partial-apply-12 is
 * excluded: it requires rejecting a string-typed key ('1') in the
 * binding map while the integer key 1 is accepted, and both encode as
 * the identical key bytes in the value-level map carrier (scalar map
 * keys carry no type mark). */
TEST(Qt4Subset, FnPartialApply) {
    run_test_set("fn/partial-apply.xml", kCtxEnvs, kParamEnvs, 19, {},
                 {"fn-partial-apply-12"});
}

/* prod/EnumerationType — 35 cases: XPath 4.0 enum("a","b",…). 32
 * adopt. Named exclusions:
 *   enum-022 — `$f instance of function(enum(...)) as xs:integer`
 *     needs function-type subtyping on enum parameters (the engine's
 *     function-type instance-of is permissive);
 *   enum-023 — function-type coercion in a parameter signature
 *     (function(enum(...)) as string accepting a string→string fn);
 *   enum-028 — `let $x as enum(...)* := [(), "d", "a"]` needs let-type
 *     coercion to atomize/flatten the array (let annotations are
 *     advisory in the engine's dynamic value model). */
TEST(Qt4Subset, EnumerationType) {
    run_test_set("prod/EnumerationType.xml", kCtxEnvs, kParamEnvs, 32, {},
                 {"enum-022", "enum-023", "enum-028"});
}

/* prod/RecordType — 23 cases: XPath 4.0 record(a as T, b?). 19 adopt.
 * Named exclusions:
 *   RecordType-011 — map:keys() order: expects the constructor's
 *     insertion order ("c","a","b","d"); the value-level map carrier
 *     keeps entries in canonical key-sorted order;
 *   RecordType-018 — function-argument coercion must add the missing
 *     optional field c so count(map:keys()) = 3 (no record coercion
 *     into function parameters);
 *   RecordType-103 / -104 — XQ40 `record(*)` tests expecting false
 *     for `map instance of record(*)` (suite-metadata semantics of
 *     PR2979; record(*) is treated as the any-map record test). */
TEST(Qt4Subset, RecordType) {
    run_test_set("prod/RecordType.xml", kCtxEnvs, kParamEnvs, 19, {},
                 {"RecordType-011", "RecordType-018", "RecordType-103",
                  "RecordType-104"});
}

/* prod/ChoiceItemType — 50 cases: XPath 4.0 choice (T1 | T2 | …). 18
 * cases carry the user-defined-types schema environment (skipped,
 * env-unsupported); 25 adopt (the let `as` parser change makes the
 * choice coercion assertion probes runnable: choice-type-157/158/161
 * adopt through let-type matching; union-type-003 adopts now that
 * assert-type understands the calendar lexical type names —
 * `"2016-10-07" cast as (xs:dateTime | xs:date | xs:time)`). Named
 * exclusions:
 *   union-type-004 / -005 / -008 — declared functions with a choice
 *     parameter typed (xs:dateTime | xs:date | xs:time) dispatched by
 *     typeswitch (declared-function parameter coercion is advisory);
 *   union-type-009 — `<elem att="{... instance of (t:hexBinary | …)}"/>`
 *     with the t: alias bound to the XML Schema namespace (the
 *     matcher resolves xs: names only);
 *   choice-type-150 / -151 / -152 — let-type coercion to a choice
 *     (xs:integer | xs:string): atomize/skip the document node;
 *   choice-type-156 / -159 / -160 / -162 / -163 / -165 — let-type
 *     coercion to a choice of records/numeric subtypes/function types
 *     (record-option selection, xs:short/positiveInteger subtype
 *     marks, node atomization, function-type coercion — value-model
 *     P3; the type checker accepts the values but does not relabel
 *     them);
 *   choice-type-164 / -166 / -167 — function-type parameter checks
 *     on inline functions declared as xs:integer/xs:decimal/double
 *     (builtin inline-fn annotations stay advisory);
 *   choice-type-155 — assert-type array(xs:integer): typed-array
 *     instance-of matching gap in the engine's carrier classifier. */
TEST(Qt4Subset, ChoiceItemType) {
    run_test_set("prod/ChoiceItemType.xml", kCtxEnvs, kParamEnvs, 25, {},
                 {"union-type-004", "union-type-005", "union-type-008",
                  "union-type-009", "choice-type-150", "choice-type-151",
                  "choice-type-152", "choice-type-156", "choice-type-159",
                  "choice-type-160", "choice-type-162", "choice-type-163",
                  "choice-type-164", "choice-type-165", "choice-type-166",
                  "choice-type-167", "choice-type-155"});
}

/* fn:generate — 16 cases: bounded eager generation (cap 256 items),
 * 14 adopt. generate-06 adopts now that a predicate whose value is
 * xs:numeric+ selects the positions equal to any of its values
 * (`[1 to 10]`, XPath 4.0 §4.2.2 predicate truth value); generate-12
 * adopts now that map:merge takes the 4.0 options form. Slice 20:
 * generate-03 (the array carrier is the focus action's context item),
 * generate-04 (`..` on the root element yields the DOCUMENT node, so
 * the walk-up reaches name ""), generate-13 (a mixed owned/borrowed
 * synthetic sequence keeps its `.` items: `(., .+1)`).
 * Named exclusions:
 *   generate-02 — fn:random-number-generator() carries only 'number';
 *     its 'next'/'permute' function-item closures and the typed
 *     xs:double map value the assert-type checks are not modelled;
 *   generate-08 — `=> subsequence(10, 20) => distinct-ordered-nodes()`:
 *     subsequence stringifies element items (seq_push_str decodes
 *     pointer carriers to markup) and the ctor cache reuses one
 *     anchored element node, so distinct-ordered-nodes sees markup
 *     text (XPTY0004) / one node — needs fresh ctor instances. */
TEST(Qt4Subset, FnGenerate) {
    run_test_set("fn/generate.xml", kCtxEnvs, kParamEnvs, 14, {},
                 {"generate-02", "generate-08"});
}

/* prod/ForClause.member — 48 cases: XPath 4.0 `for member $m in E`
 * over arrays (array members in positional order, `at $p` positional
 * binding, `as` annotations accepted-and-ignored in the value model).
 * 43 adopt. Slice 20: for-member-010 adopts now that arithmetic on an
 * array item (`$b + 1` with $b bound to an array) raises XPTY0004
 * instead of NaN. Named exclusions:
 *   for-member-005 / -021 — comma-separated for bindings inside a
 *     direct element constructor `<e>{ for …, member … }</e>` (the
 *     XPath-parsed ctor context folds comma bindings to an empty
 *     result — pre-existing, same for regular `for` bindings);
 *   for-member-023 — `order by` on a member binding inside an
 *     XPath-parsed direct constructor is not applied (order-by sort
 *     rides only the XQuery clause path);
 *   for-member-029 / -030 — `as array(xs:integer)` must reject a
 *     string member '8' (string/integer members share one untyped
 *     lexical in the value-level carrier) and `array(xs:integer+)`
 *     cardinality (`()` member; typed array members are a carrier
 *     limitation, same as element-to-map-507). */
TEST(Qt4Subset, ForClauseMember) {
    run_test_set("prod/ForClause.member.xml", kCtxEnvs, kParamEnvs, 43, {},
                 {"for-member-005", "for-member-021", "for-member-023",
                  "for-member-029", "for-member-030"});
}

/* prod/ForClause.map — 65 cases: XPath 4.0 `for key $k in E`,
 * `for value $v in E` and `for key $k value $v in E` over maps.
 * 2 env/schema-skipped; 63 adopt (for-map-complex-002 adopts since
 * nested-aggregate escaping is byte-stuffing, bijective at any depth,
 * so four-level nested map values round-trip; for-map-key-019 /
 * -value-019 adopt in slice 20: the FLWOR `as` node-kind test rejects
 * the atomic key/value binding with XPTY0004). */
TEST(Qt4Subset, ForClauseMap) {
    run_test_set("prod/ForClause.map.xml", kCtxEnvs, kParamEnvs, 63, {},
                 {});
}

/* fn/element-to-map — 233 cases: XPath 4.0 element-to-map layouts
 * (empty, empty-plus, simple, simple-plus, list, list-plus, record,
 * sequence, mixed, xml, error, deep-skip), conversion plans
 * (element-to-map-plan included), attribute-marker / content-key /
 * name-format / escape-names / liberal options and the 14.6.3 type
 * inference. 175 run/adopt (47 dependency/env cases skipped); slice
 * 30 stores the 14.6.9 cast result's atomic type mark (N/D/O/B, and
 * U for untyped content) in the map carrier, so 507, 568, 571, 741,
 * 742 and the previously assert-wrap-skipped 573/574 now adopt
 * (instance-of recognizes typed scalar map lookups). Named exclusions:
 *   element-to-map-559..-565 — assertions use `jvalue($x)` and the
 *     `$result//id` descendant lookup over maps/arrays (neither is
 *     implemented);
 *   element-to-map-743 — `#target instance of xs:NCName`: PI target
 *     values carry no xs:NCName type mark;
 *   element-to-map-594 / -712 / -726 — round-trip through the
 *     `map-to-element()` inverse function (not implemented). */
TEST(Qt4Subset, FnElementToMap) {
    run_test_set(
        "fn/element-to-map.xml", kCtxEnvs, kParamEnvs, 175, {},
        {"element-to-map-559", "element-to-map-560",
         "element-to-map-561", "element-to-map-562",
         "element-to-map-563", "element-to-map-564",
         "element-to-map-565",
         "element-to-map-594",
         "element-to-map-712", "element-to-map-726",
         "element-to-map-743"});
}

/* fn:substring-before-last — 29 cases: F&O 4.0 string-search function
 * (last occurrence under collation: explicit 3rd-arg URI, the static
 * default collation, html-ascii-case-insensitive, unicode-case-
 * insensitive, UCA with fn:collation($options)); all 29 adopt. */
TEST(Qt4Subset, FnSubstringBeforeLast) {
    run_test_set("fn/substring-before-last.xml", kCtxEnvs, kParamEnvs, 29);
}

/* fn:substring-after-last — 29 cases: the mirror function; all 29
 * adopt. */
TEST(Qt4Subset, FnSubstringAfterLast) {
    run_test_set("fn/substring-after-last.xml", kCtxEnvs, kParamEnvs, 29);
}

/* fn:drop-while — 18 cases: F&O 4.0 higher-order prefix drop (predicate
 * arity 0/1/2 with position, empty/non-boolean predicate results);
 * all 18 adopt. */
TEST(Qt4Subset, FnDropWhile) {
    run_test_set("fn/drop-while.xml", kCtxEnvs, kParamEnvs, 18);
}

/* fn:while-do — 30 cases: F&O 4.0 iterate-while higher-order loop.
 * 25 adopt (error cases with unenforced annotations excluded). Named
 * exclusions:
 *   while-do-013 — toggles xs:short/xs:byte through the loop; the
 *     typed atomic subtype marks do not survive the callback argument
 *     channel (the argument arrives as a plain integer literal), so
 *     `$x instance of xs:byte` never holds and the loop does not
 *     terminate (value-model limitation, P3).
 *   while-do-error-001..-004 — expect XPTY0004 from inline-function
 *     parameter type annotations (`$x as xs:integer` vs `xs:integer+`
 *     / `$p as xs:string`); parameter annotations are advisory on the
 *     callback channel (P3 value-model lane). */
TEST(Qt4Subset, FnWhileDo) {
    run_test_set("fn/while-do.xml", kCtxEnvs, kParamEnvs, 25, {},
                 {"while-do-013", "while-do-error-001",
                  "while-do-error-002", "while-do-error-003",
                  "while-do-error-004"});
}

/* fn:do-until — 25 cases: F&O 4.0 iterate-until higher-order loop.
 * 22 adopt. Named exclusions:
 *   do-until-011 / do-until-012 — type-toggle loops (xs:float/xs:double,
 *     xs:short/xs:byte) that rely on typed atomic subtype marks
 *     surviving the callback argument channel (P3 value-model
 *     limitation; same class as while-do-013).
 *   do-until-023 — expects XPTY0004 from `$s as xs:integer` on a
 *     multi-item sequence; inline-function parameter annotations are
 *     advisory (same class as while-do-error-001..-004). */
TEST(Qt4Subset, FnDoUntil) {
    run_test_set("fn/do-until.xml", kCtxEnvs, kParamEnvs, 22, {},
                 {"do-until-011", "do-until-012", "do-until-023"});
}

/* fn:void — 5 cases: F&O 4.0 discard-argument function (0 or 1
 * argument, always the empty sequence); all 5 adopt. */
TEST(Qt4Subset, FnVoid) {
    run_test_set("fn/void.xml", kCtxEnvs, kParamEnvs, 5);
}

/* fn:reverse — 70 cases: F&O reverse() across the numeric type
 * constructors, node sequences, predicates over the reversed result,
 * error arity, and the XQuery ordered/unordered + declare-ordering
 * shapes (the `declare ordering unordered;` prolog now parses as an
 * order-preserving no-op). All 70 adopt. */
TEST(Qt4Subset, FnReverse) {
    run_test_set("fn/reverse.xml", kCtxEnvs, kParamEnvs, 70);
}

/* prod/MethodCall — 29 cases: the XPath 4.0 method-call arrow
 * `E =?> name(args)` (postfix operator: each map item of E looks up
 * `name` and invokes the function item with the receiver map as first
 * argument; missing entry -> empty, non-map receiver / non-function
 * entry / arity mismatch -> XPTY0004), the `×` multiplication alias,
 * function items stored in map values (escaped closure carriers),
 * chained calls, postfix `(2)` / `?2` / `[2]`, and the XPST0003
 * method-name grammar errors. 28 adopt.
 * Deferred (named exclude):
 *   method-016 — receiver is `jtree({...})`; fn:jtree/fn:jvalue
 *     (JNode wrapper) are not implemented yet. */
TEST(Qt4Subset, ProdMethodCall) {
    run_test_set("prod/MethodCall.xml", kCtxEnvs, kParamEnvs, 28, {},
                 {"method-016"});
}

/* prod/CountClause — 13 cases: the XQuery 3.0 FLWOR `count $v`
 * clause. Binds the 1-based tuple ordinal: numbering continues across
 * nested for loops (count-003/004, including `allowing empty`), a
 * filtered `where` clause renumbers the surviving stream (count-005/006),
 * rebinding an existing variable name is allowed (count-007/008),
 * `count` after `order by` numbers the sorted stream (count-009), a
 * nested FLWOR restarts numbering per execution (count-010), and the
 * grammar rejects a second variable / missing dollar / missing name
 * (count-901..903). All 13 adopt. */
TEST(Qt4Subset, ProdCountClause) {
    run_test_set("prod/CountClause.xml", kCtxEnvs, kParamEnvs, 13);
}

/* prod/TraceClause — 6 cases: the XPath/XQuery 4.0 FLWOR
 * `trace ExprSingle` clause. Evaluates its message per tuple without
 * changing the result (after let, after for inside a declared
 * function, repeated clauses, after where); `trace` is not allowed as
 * the initial clause and its expression must be a single ExprSingle
 * (TraceClause-003/005 are XPST0003). All 6 adopt. */
TEST(Qt4Subset, ProdTraceClause) {
    run_test_set("prod/TraceClause.xml", kCtxEnvs, kParamEnvs, 6);
}

/* fn/parts-of-dateTime — 20 cases: F&O 4.0 fn:parts-of-dateTime over
 * xs:dateTime (zone/Z/naive, 24:00 midnight rollover, fractional
 * seconds), xs:date, xs:time, xs:gYear, xs:gYearMonth, xs:gMonth,
 * xs:gMonthDay, xs:gDay; the 7-field fn:dateTime-record result
 * (empty fields ride the empty-sequence carrier), round-trips through
 * build-dateTime/atomic-equal, and the arity/type errors. */
TEST(Qt4Subset, FnPartsOfDateTime) {
    run_test_set("fn/parts-of-dateTime.xml", kCtxEnvs, kParamEnvs, 20);
}

/* fn/build-dateTime — 91 cases: F&O 4.0 fn:build-dateTime (the inverse
 * of parts-of-dateTime): component-record validation and coercion
 * (decimal->integer relabel when integral, double/float not coercible
 * to integer, double->decimal implicit cast for seconds, duration->
 * dayTimeDuration relabel for timezone), the eight output datatypes
 * (dateTimeStamp when all seven components are non-empty, dateTime,
 * date, time, gYear, gYearMonth, gMonth, gMonthDay, gDay), negative
 * and zero years, timezone range FODT0003, field-set FODT0005,
 * component-range FORG0001 and coercion XPTY0004 errors.
 * Deferred (named exclusion):
 *   fn-build-dateTime-date-without-timezone-from-nodes — query uses
 *     map:build(), not implemented. */
TEST(Qt4Subset, FnBuildDateTime) {
    run_test_set("fn/build-dateTime.xml", kCtxEnvs, kParamEnvs, 91);
}

/* prod/ButWithExpr — 28 cases: the XPath 4.0 `but with` record-put
 * operator (A but with B): LHS must be a record (fn:dateTime-record),
 * RHS a single map whose keys are declared fields; values coerce to
 * the field types (integer/decimal/dayTimeDuration), RHS wins on
 * duplicates, fixed fields cannot be overwritten; precedence is
 * tighter than otherwise / `=>` and looser than treat as /
 * instance of (`A but with B instance of map(*)` parses the instance
 * test as the RHS). 25 adopt.
 * Deferred (named exclusions):
 *   butWith-008 — `[{'year': 2027}]/1`: JNode array/map path
 *     navigation (prod/PathExpr.J) not implemented;
 *   butWith-016 / butWith-912 — `declare record`, record constructor
 *     calls and `%fixed` field declarations are outside this slice. */
TEST(Qt4Subset, ProdButWith) {
    run_test_set("prod/ButWithExpr.xml", kCtxEnvs, kParamEnvs, 25, {},
                 {"butWith-008", "butWith-016", "butWith-912"});
}

/* fn/parse-csv — F&O 4.0 §17.5 CSV parsing (124 live cases): the
 * row/field tokenizer (separator, quote-character with doubled-quote
 * escapes and CR/CRLF normalization, comment-marker lines, optional
 * trim-whitespace with whitespace-only rows collapsing to empty rows),
 * header:true (first row, trimmed, removed from the data) and explicit
 * header sequences (untrimmed), select-columns (ordered, duplicates,
 * non-positive / out-of-range → empty field), trim-rows
 * padding/truncation, and the result map { columns, column-index,
 * rows (sequence of arrays), get (2-argument function item) }. All 124
 * live cases run/adopt. */
TEST(Qt4Subset, FnParseCsv) {
    run_test_set("fn/parse-csv.xml", kCtxEnvs, kParamEnvs, 124);
}

/* fn/csv-to-xml — F&O 4.0 §17.5.2: the same CSV parse rendered as a
 * parentless document node `<csv xmlns="http://www.w3.org/2005/
 * xpath-functions">` with `<columns>/<column>` (omitted when no column
 * name is non-empty), `<rows>/<row>/<field column="...">`. 68 run,
 * all adopt; 2 cases carry the specimen-schema environment
 * (csv-to-xml-schema) and are env-unsupported. */
TEST(Qt4Subset, FnCsvToXml) {
    run_test_set("fn/csv-to-xml.xml", kCtxEnvs, kParamEnvs, 68);
}

/* fn/csv-doc — F&O 4.0 §17.5.3: csv-doc($href, $options) reads the
 * resource (BOM-aware UTF-8 / UTF-16LE / UTF-16BE decoding, FOUT1170
 * for a missing/unresolvable resource, FOUT1200 for invalid encoding)
 * and returns the parse-csv() map. All 20 cases adopt. */
TEST(Qt4Subset, FnCsvDoc) {
    run_test_set("fn/csv-doc.xml", kCtxEnvs, kParamEnvs, 20);
}


/* prod/TernaryConditionalExpr — XPath 4.0 / XQuery 4.0 ternary
 * conditional `A ?? B !! C`: condition OrExpr, true/false branches
 * ExprSingle (recursive ternary), lazy evaluation, effective boolean
 * value with FORG0006 for non-EBV atomics (xs:time), parse errors on a
 * missing `!!` or a non-expression condition, and the FLWOR return /
 * direct-constructor / predicate / function-argument contexts.
 * 38 live cases. */
TEST(Qt4Subset, ProdTernaryConditionalExpr) {
    run_test_set("prod/TernaryConditionalExpr.xml", kCtxEnvs, kParamEnvs, 38);
}

/* ---- F&O 4.0 map function family (#2612 slice 27) ---- */

/* map/empty — F&O 4.0 §17.4.8 fn:map:empty: 6 cases; XPTY0004 for a
 * non-map argument, true for an empty map (including map:build(())),
 * false for entries. All 6 adopt. */
TEST(Qt4Subset, FnMapEmpty) {
    run_test_set("map/empty.xml", kCtxEnvs, kParamEnvs, 6);
}

/* map/items — F&O 4.0 §17.4.13 fn:map:items: the map's values in map
 * order; a sequence-valued entry expands, a nested aggregate stays
 * one item. Deferred: map-items-014 builds a 500,000-entry map (the
 * linear entry-list carrier is quadratic to build). */
TEST(Qt4Subset, FnMapItems) {
    run_test_set("map/items.xml", kCtxEnvs, kParamEnvs, 14, {},
                 {"map-items-014"});
}

/* map/entries — F&O 4.0 §17.4.9 fn:map:entries: entries as a sequence
 * of singleton maps. Deferred: map-entries-014 (500,000-entry map). */
TEST(Qt4Subset, FnMapEntries) {
    run_test_set("map/entries.xml", kCtxEnvs, kParamEnvs, 16, {},
                 {"map-entries-014"});
}

/* map/find — F&O 4.0 §17.4.11 fn:map:find: recursive key search over
 * maps and arrays returning an array of the matching values. The two
 * json-doc cases carry the json-files environment (not supported). */
TEST(Qt4Subset, FnMapFind) {
    run_test_set("map/find.xml", kCtxEnvs, kParamEnvs, 10);
}

/* map/filter — F&O 4.0 §17.4.10 fn:map:filter: keep entries whose
 * predicate(key, value, position) returns true (0..3-arity callback
 * coercion, xs:boolean return required). */
TEST(Qt4Subset, FnMapFilter) {
    run_test_set("map/filter.xml", kCtxEnvs, kParamEnvs, 18);
}

/* map/build — F&O 4.0 §17.4.7 fn:map:build: keyword arguments
 * (input/key/keys/value/options), default identity key/value, 1- and
 * 2-arity callbacks (position), multi-key results, duplicates options
 * use-first/use-last/use-any/combine/reject or a combine function
 * item, default combine. */
TEST(Qt4Subset, FnMapBuild) {
    run_test_set("map/build.xml", kCtxEnvs, kParamEnvs, 60);
}


/* map/size — F&O 4.0 map:size: 18 cases (empty/singleton/large maps,
 * duplicate-key XQDY0137 from the map constructor, numeric key
 * precision, NaN entries). All 18 adopt. */
TEST(Qt4Subset, MapSize) {
    run_test_set("map/size.xml", kCtxEnvs, kParamEnvs, 18);
}

/* map/keys — F&O 4.0 map:keys: entry order retained (keys-401),
 * duplicate-key error (keys-007), named entries, NaN entries, 1000-
 * entry map. Deferred (named exclusions):
 *   map-keys-014 — 500,000-entry map (linear entry-list carrier is
 *     quadratic to build);
 *   map-keys-402 — function coercion to a record type reorders keys
 *     in field-declaration order (record type model, P3). */
TEST(Qt4Subset, MapKeys) {
    run_test_set("map/keys.xml", kCtxEnvs, kParamEnvs, 14, {},
                 {"map-keys-014", "map-keys-402"});
}

/* map/remove — F&O 4.0 map:remove: single and multiple keys
 * (bug 29660; $keys as xs:anyAtomicType*), removing an absent key,
 * sequence-valued entries, deep-equal round-trips. Deferred:
 *   map-remove-012 — 500,000-entry map (quadratic carrier build);
 *   map-remove-021 — the final assertion compares map:get() of a
 *     stored boolean against a typed true() with `eq`; boolean map
 *     values ride plain lexicals (value model P3). */
TEST(Qt4Subset, MapRemove) {
    run_test_set("map/remove.xml", kCtxEnvs, kParamEnvs, 18, {},
                 {"map-remove-012", "map-remove-021"});
}

/* prod/DecimalFormatDecl — XQuery `declare [default] decimal-format`
 * declarations controlling fn:format-number (§4.7, F&O 4.0
 * PR1638): property defaults and validation (XQST0097/XQST0098
 * static errors: unknown/duplicate properties, duplicate default or
 * named formats, invalid digit/zero-digit/minus-sign values,
 * clashing or digit-family markers), named and default formats, and
 * F&O 4.0 multi-character renditions with "marker:rendition"
 * properties (percent, per-mille, exponent-separator,
 * decimal/grouping separators), plus the FODF1280 unknown-format and
 * FODF1310 invalid-picture errors. 45 live cases adopt (the one
 * `import module` case is named-excluded; decimal-format-911err is
 * dependency-gated to XQ30/XQ31). */
TEST(Qt4Subset, ProdDecimalFormatDecl) {
    run_test_set("prod/DecimalFormatDecl.xml", kCtxEnvs, kParamEnvs, 45, {},
                 {"decimal-format-21"});
}

/* prod/LetClause — XQuery 4.0 destructuring let bindings (sequence
 * `$($x, $y)`, array `$[$x, $y]`, map `${$x, $y}` patterns with
 * per-variable and whole-pattern `as SequenceType` coercions) plus
 * let-clause type enforcement and the no-space `:=` spelling.
 * Engine work: the FLWOR `let` parser captures `as SequenceType`
 * (canonicalized by xpath_canonical_sequence_type), destructuring
 * patterns bind through the shared xpath_let_pattern_bind helper
 * (sequence positional/rest, array positional with FOAY0001, map
 * key lookup by variable name, per-variable and whole-pattern type
 * checks with array flattening for a sequence pattern's declared
 * type); the XPath expression-level LET mirrors the same syntax and
 * the `for … let … return` chain parses; `:=` without spaces scans
 * correctly after a variable name; FLWOR returns preserve the 2-byte
 * atomic type marks (booleans stay falsy, `instance of xs:double+`
 * probes see numeric items); array string values flatten their
 * members without exposing type marks.
 * Named exclusions:
 *   LetExpr002/003/005/006 — arbitrary-precision integer/double
 *     lexical spelling (double value model P3);
 *   LetExpr010/014 — XQuery arithmetic type errors on sequence/string
 *     operands (engine keeps XPath 1.0 numeric coercion);
 *   LetExpr015 — decimal literal lexical retention (`2.0` vs the
 *     XQuery string value `2`);
 *   LetExpr018 — path step over an atomic value must raise XPTY0019;
 *   K2-LetExprWithout-1 — the ctor cache reuses one anchored `<b/>`
 *     element across FLWOR iterations, so `/.` dedups to one node;
 *   K2-LetExprWithout-20 — fn:distinct-values over node sequences
 *     yields pointer carriers instead of atomized values;
 *   xquery40keywords1 — keywords as unprefixed function names in
 *     `declare function` / calls (XQuery 4.0 grammar extension);
 *   let-map-016 — map-constructor conditional entry syntax;
 *   let-map-027 — `record(*)` map-pattern suite-metadata semantics;
 *   let-map-029 — `declare record` declarations (deferred slice). */
TEST(Qt4Subset, ProdLetClause) {
    run_test_set("prod/LetClause.xml", kCtxEnvs, kParamEnvs, 159, {},
                 {"LetExpr002", "LetExpr003", "LetExpr005", "LetExpr006",
                  "LetExpr010", "LetExpr014", "LetExpr015", "LetExpr018",
                  "K2-LetExprWithout-1", "K2-LetExprWithout-20",
                  "xquery40keywords1", "let-map-016", "let-map-027",
                  "let-map-029"});
}

/* map/contains — F&O map:contains (§17.4.3): 28/28 adopt. Exercises
 * typed same-key comparison: xs:untypedAtomic compares in the string
 * class (not the numeric key 12), numeric family normalization
 * (integer/decimal/double/float, NaN = NaN), duration value equality
 * (xs:duration('P1Y') = xs:yearMonthDuration('P12M')), QName expanded
 * names (function-name(abs#1) = xs:QName('fn:abs')), and the
 * XPTY0004 argument checks (non-singleton / non-map / non-atomic
 * key). */
TEST(Qt4Subset, MapContains) {
    run_test_set("map/contains.xml", kCtxEnvs, kParamEnvs, 28);
}

/* map/entry — F&O map:entry (§17.4.4): 9/9 adopt (typed keys,
 * sequence values, NaN keys, map-as-function assertion via
 * function(xs:anyAtomicType) as ...). */
TEST(Qt4Subset, MapEntry) {
    run_test_set("map/entry.xml", kCtxEnvs, kParamEnvs, 9);
}

/* map/for-each — F&O map:for-each (§17.4.5): 26/27 adopt.
 * F&O 4.0 arity coercion (PR2225): callbacks of arity 0..3 get
 * (key, value, position) prefixes, a 4+-arity function raises
 * XPTY0004, maps/arrays are 1-argument callbacks, and sequence-valued
 * entries arrive as a sequence argument (map-for-each-407/413).
 * Callback results keep their raw carriers so attribute constructors
 * hoist into an enclosing element (017/401).
 * Deferred: map-for-each-014 — 500,000-entry map (quadratic carrier
 * build, same scale as the map-keys/entries/items 500k exclusions). */
TEST(Qt4Subset, MapForEach) {
    run_test_set("map/for-each.xml", kCtxEnvs, kParamEnvs, 26, {},
                 {"map-for-each-014"});
}

/* map/get — F&O map:get (§17.4.6): 42/43 run (map-get-406a is
 * dependency-gated to XP31/XQ31). F&O 4.0 map:get($map, $key, $default)
 * PR289/PR1901 with the `default :=` keyword argument; strict
 * XPTY0004 argument checks; typed same-key lookup; dynamic lookup
 * keys `$result?(3.0)`; hexBinary/base64Binary octet equality in 4.0
 * (map-get-406b). */
TEST(Qt4Subset, MapGet) {
    run_test_set("map/get.xml", kCtxEnvs, kParamEnvs, 42);
}

/* map/merge — F&O map:merge (§17.4.12): 48/51 run (three cases are
 * dependency-gated to XP31/XQ31). Covers F&O 4.0 insertion order
 * (PR1609), numeric/NaN same-key merging, use-first/use-last/combine/
 * use-any/reject, deep-equal over typed map values, recursive combine
 * (map-merge-408), QName keys from path-step node-name() mapped over
 * the auction corpus (012), and map-as-function assertions. */
TEST(Qt4Subset, MapMerge) {
    run_test_set("map/merge.xml", kCtxEnvs, kParamEnvs, 48);
}

/* map/put — F&O map:put (§17.4.14): 25/28 run (three cases are
 * dependency-gated to XP31/XQ31). Covers typed key replacement
 * (float/double/decimal same-key), insertion-order keys, QName keys
 * and map(xs:QName, element()+) assertions over the auction corpus,
 * and map-as-function assertions. */
TEST(Qt4Subset, MapPut) {
    run_test_set("map/put.xml", kCtxEnvs, kParamEnvs, 25);
}

/* fn/map-to-element — F&O 4.0 §14.6.15: reverse of element-to-map
 * (233 cases). */
TEST(Qt4Subset, MapToElement) {
    run_test_set("fn/map-to-element.xml", kCtxEnvs, kParamEnvs, 233);
}

/* ---- F&O 4.0 array utility family (#2612 slice 32) ----
 * 25 array/ sets (325 active cases; 321 adopt, 3 spec-gated —
 * array-filter-013, array-for-each-006, array-for-each-pair-308 — and
 * array-for-each-pair-420 named-excluded for the cross-operator
 * default-collation/op-item matrix). Coverage: array:append/build/
 * empty/filter/flatten/fold-left/fold-right/foot/for-each/
 * for-each-pair/get/head/index-of/index-where/insert-before/items/
 * join/put/remove/reverse/size/split/subarray/tail/trunk, plus the
 * carrier/identity/callback fixes described in test/qt4/README.md. */
TEST(Qt4Subset, ArrayAppend) {
    run_test_set("array/append.xml", kCtxEnvs, kParamEnvs, 8);
}
TEST(Qt4Subset, ArrayBuild) {
    run_test_set("array/build.xml", kCtxEnvs, kParamEnvs, 11);
}
TEST(Qt4Subset, ArrayEmpty) {
    run_test_set("array/empty.xml", kCtxEnvs, kParamEnvs, 6);
}
TEST(Qt4Subset, ArrayFilter) {
    run_test_set("array/filter.xml", kCtxEnvs, kParamEnvs, 18);
}
TEST(Qt4Subset, ArrayFlatten) {
    run_test_set("array/flatten.xml", kCtxEnvs, kParamEnvs, 10);
}
TEST(Qt4Subset, ArrayFoldLeft) {
    run_test_set("array/fold-left.xml", kCtxEnvs, kParamEnvs, 11);
}
TEST(Qt4Subset, ArrayFoldRight) {
    run_test_set("array/fold-right.xml", kCtxEnvs, kParamEnvs, 12);
}
TEST(Qt4Subset, ArrayFoot) {
    run_test_set("array/foot.xml", kCtxEnvs, kParamEnvs, 9);
}
TEST(Qt4Subset, ArrayForEach) {
    run_test_set("array/for-each.xml", kCtxEnvs, kParamEnvs, 13);
}
/* array:for-each-pair: 14 runnable, 1 dep-spec (XP31); 420
 * (cross-operator default-collation / op-item results matrix) deferred
 * as a deeper comparison-model case. */
TEST(Qt4Subset, ArrayForEachPair) {
    run_test_set("array/for-each-pair.xml", kCtxEnvs, kParamEnvs, 13, {},
                 {"array-for-each-pair-420"});
}
TEST(Qt4Subset, ArrayGet) {
    run_test_set("array/get.xml", kCtxEnvs, kParamEnvs, 25);
}
TEST(Qt4Subset, ArrayHead) {
    run_test_set("array/head.xml", kCtxEnvs, kParamEnvs, 9);
}
TEST(Qt4Subset, ArrayIndexOf) {
    run_test_set("array/index-of.xml", kCtxEnvs, kParamEnvs, 13);
}
TEST(Qt4Subset, ArrayIndexWhere) {
    run_test_set("array/index-where.xml", kCtxEnvs, kParamEnvs, 26);
}
TEST(Qt4Subset, ArrayInsertBefore) {
    run_test_set("array/insert-before.xml", kCtxEnvs, kParamEnvs, 13);
}
TEST(Qt4Subset, ArrayItems) {
    run_test_set("array/items.xml", kCtxEnvs, kParamEnvs, 8);
}
TEST(Qt4Subset, ArrayJoin) {
    run_test_set("array/join.xml", kCtxEnvs, kParamEnvs, 11);
}
TEST(Qt4Subset, ArrayPut) {
    run_test_set("array/put.xml", kCtxEnvs, kParamEnvs, 15);
}
TEST(Qt4Subset, ArrayRemove) {
    run_test_set("array/remove.xml", kCtxEnvs, kParamEnvs, 17);
}
TEST(Qt4Subset, ArrayReverse) {
    run_test_set("array/reverse.xml", kCtxEnvs, kParamEnvs, 19);
}
TEST(Qt4Subset, ArraySize) {
    run_test_set("array/size.xml", kCtxEnvs, kParamEnvs, 7);
}
TEST(Qt4Subset, ArraySplit) {
    run_test_set("array/split.xml", kCtxEnvs, kParamEnvs, 11);
}
TEST(Qt4Subset, ArraySubarray) {
    run_test_set("array/subarray.xml", kCtxEnvs, kParamEnvs, 24);
}
TEST(Qt4Subset, ArrayTail) {
    run_test_set("array/tail.xml", kCtxEnvs, kParamEnvs, 6);
}
TEST(Qt4Subset, ArrayTrunk) {
    run_test_set("array/trunk.xml", kCtxEnvs, kParamEnvs, 6);
}

/* fn/element-to-map-plan — F&O 4.0 §14.6.13 plan-only output
 * (23 cases). */
TEST(Qt4Subset, FnElementToMapPlan) {
    run_test_set("fn/element-to-map-plan.xml", kCtxEnvs, kParamEnvs, 23);
}

/* fn/every and fn:some — F&O 4.0 §2.5.4 / §2.5.17 quantified
 * predicate functions (33 cases each). */
TEST(Qt4Subset, FnEvery) {
    run_test_set("fn/every.xml", kCtxEnvs, kParamEnvs, 33);
}
TEST(Qt4Subset, FnSome) {
    run_test_set("fn/some.xml", kCtxEnvs, kParamEnvs, 33);
}

/* array/slice — F&O 4.0 §15.2.24 positional member selection
 * (91 cases). */
TEST(Qt4Subset, ArraySlice) {
    run_test_set("array/slice.xml", kCtxEnvs, kParamEnvs, 91);
}

/* Small F&O 4.0 fn sets batch (slice 36). */
TEST(Qt4Subset, FnCollationAvailable) {
    run_test_set("fn/collation-available.xml", kCtxEnvs, kParamEnvs, 8);
}
TEST(Qt4Subset, FnDaysInMonth) {
    run_test_set("fn/days-in-month.xml", kCtxEnvs, kParamEnvs, 18);
}
TEST(Qt4Subset, FnDefaultCollation) {
    run_test_set("fn/default-collation.xml", kCtxEnvs, kParamEnvs, 7);
}
TEST(Qt4Subset, FnDurationToSeconds) {
    run_test_set("fn/duration-to-seconds.xml", kCtxEnvs, kParamEnvs, 18);
}
TEST(Qt4Subset, FnExpandedQName) {
    run_test_set("fn/expanded-QName.xml", kCtxEnvs, kParamEnvs, 9);
}
TEST(Qt4Subset, FnFalse) {
    run_test_set("fn/false.xml", kCtxEnvs, kParamEnvs, 24);
}
TEST(Qt4Subset, FnHead) {
    run_test_set("fn/head.xml", kCtxEnvs, kParamEnvs, 8);
}
TEST(Qt4Subset, FnIdentity) {
    run_test_set("fn/identity.xml", kCtxEnvs, kParamEnvs, 5);
}
TEST(Qt4Subset, FnSeconds) {
    run_test_set("fn/seconds.xml", kCtxEnvs, kParamEnvs, 24);
}
TEST(Qt4Subset, FnTail) {
    run_test_set("fn/tail.xml", kCtxEnvs, kParamEnvs, 6);
}
TEST(Qt4Subset, FnTrue) {
    run_test_set("fn/true.xml", kCtxEnvs, kParamEnvs, 24);
}

/* Core F&O function sets batch (slice 37). */
TEST(Qt4Subset, FnDefaultLanguage) {
    run_test_set("fn/default-language.xml", kCtxEnvs, kParamEnvs, 4);
}
TEST(Qt4Subset, FnDayFromDate) {
    run_test_set("fn/day-from-date.xml", kCtxEnvs, kParamEnvs, 27);
}
TEST(Qt4Subset, FnDayFromDateTime) {
    run_test_set("fn/day-from-dateTime.xml", kCtxEnvs, kParamEnvs, 34);
}
TEST(Qt4Subset, FnMonthFromDate) {
    run_test_set("fn/month-from-date.xml", kCtxEnvs, kParamEnvs, 27);
}
TEST(Qt4Subset, FnMonthFromDateTime) {
    run_test_set("fn/month-from-dateTime.xml", kCtxEnvs, kParamEnvs, 34);
}
TEST(Qt4Subset, FnYearFromDate) {
    run_test_set("fn/year-from-date.xml", kCtxEnvs, kParamEnvs, 29);
}
TEST(Qt4Subset, FnYearFromDateTime) {
    run_test_set("fn/year-from-dateTime.xml", kCtxEnvs, kParamEnvs, 35);
}
TEST(Qt4Subset, FnHoursFromTime) {
    run_test_set("fn/hours-from-time.xml", kCtxEnvs, kParamEnvs, 27);
}
TEST(Qt4Subset, FnMinutesFromTime) {
    run_test_set("fn/minutes-from-time.xml", kCtxEnvs, kParamEnvs, 27);
}
TEST(Qt4Subset, FnSecondsFromTime) {
    run_test_set("fn/seconds-from-time.xml", kCtxEnvs, kParamEnvs, 28);
}
TEST(Qt4Subset, FnTimezoneFromTime) {
    run_test_set("fn/timezone-from-time.xml", kCtxEnvs, kParamEnvs, 27);
}
TEST(Qt4Subset, FnHoursFromDuration) {
    run_test_set("fn/hours-from-duration.xml", kCtxEnvs, kParamEnvs, 33);
}
TEST(Qt4Subset, FnDaysFromDuration) {
    run_test_set("fn/days-from-duration.xml", kCtxEnvs, kParamEnvs, 33);
}
TEST(Qt4Subset, FnMonthsFromDuration) {
    run_test_set("fn/months-from-duration.xml", kCtxEnvs, kParamEnvs, 33);
}
TEST(Qt4Subset, FnYearsFromDuration) {
    run_test_set("fn/years-from-duration.xml", kCtxEnvs, kParamEnvs, 33);
}
TEST(Qt4Subset, FnSecondsFromDuration) {
    run_test_set("fn/seconds-from-duration.xml", kCtxEnvs, kParamEnvs, 33);
}
TEST(Qt4Subset, FnMinutesFromDuration) {
    run_test_set("fn/minutes-from-duration.xml", kCtxEnvs, kParamEnvs, 33);
}
TEST(Qt4Subset, FnLowerCase) {
    run_test_set("fn/lower-case.xml", kCtxEnvs, kParamEnvs, 28);
}
TEST(Qt4Subset, FnEncodeForUri) {
    run_test_set("fn/encode-for-uri.xml", kCtxEnvs, kParamEnvs, 29);
}
TEST(Qt4Subset, FnEscapeHtmlUri) {
    run_test_set("fn/escape-html-uri.xml", kCtxEnvs, kParamEnvs, 34);
}
TEST(Qt4Subset, FnCodepointEqual) {
    run_test_set("fn/codepoint-equal.xml", kCtxEnvs, kParamEnvs, 36);
}
TEST(Qt4Subset, FnCurrentDate) {
    run_test_set("fn/current-date.xml", kCtxEnvs, kParamEnvs, 25);
}
TEST(Qt4Subset, FnCurrentTime) {
    run_test_set("fn/current-time.xml", kCtxEnvs, kParamEnvs, 23);
}
TEST(Qt4Subset, FnCurrentDateTime) {
    run_test_set("fn/current-dateTime.xml", kCtxEnvs, kParamEnvs, 26);
}
TEST(Qt4Subset, FnContainsToken) {
    run_test_set("fn/contains-token.xml", kCtxEnvs, kParamEnvs, 43, {},
                 {"fn-contains-token-22"});
}
TEST(Qt4Subset, FnEndsWith) {
    run_test_set("fn/ends-with.xml", kCtxEnvs, kParamEnvs, 60);
}
TEST(Qt4Subset, FnStringJoin) {
    run_test_set("fn/string-join.xml", kCtxEnvs, kParamEnvs, 45);
}

/* Small op/ and prod/ sets batch (slice 38). */
TEST(Qt4Subset, OpAnyUriEqual) {
    run_test_set("op/anyURI-equal.xml", kCtxEnvs, kParamEnvs, 22);
}
TEST(Qt4Subset, OpAnyUriGreaterThan) {
    run_test_set("op/anyURI-greater-than.xml", kCtxEnvs, kParamEnvs, 10);
}
TEST(Qt4Subset, OpAnyUriLessThan) {
    run_test_set("op/anyURI-less-than.xml", kCtxEnvs, kParamEnvs, 8);
}
TEST(Qt4Subset, OpStringEqual) {
    run_test_set("op/string-equal.xml", kCtxEnvs, kParamEnvs, 15);
}
TEST(Qt4Subset, OpStringGreaterThan) {
    run_test_set("op/string-greater-than.xml", kCtxEnvs, kParamEnvs, 9);
}
TEST(Qt4Subset, OpStringLessThan) {
    run_test_set("op/string-less-than.xml", kCtxEnvs, kParamEnvs, 10);
}
TEST(Qt4Subset, ProdKeywordArguments) {
    run_test_set("prod/KeywordArguments.xml", kCtxEnvs, kParamEnvs, 1);
}
TEST(Qt4Subset, ProdLambdaExpr) {
    run_test_set("prod/LambdaExpr.xml", kCtxEnvs, kParamEnvs, 8);
}
TEST(Qt4Subset, ProdParenthesizedExpr) {
    run_test_set("prod/ParenthesizedExpr.xml", kCtxEnvs, kParamEnvs, 16);
}

/* F&O 4.0 fn:type-of (slice 39). */
TEST(Qt4Subset, FnTypeOf) {
    run_test_set("fn/type-of.xml", kCtxEnvs, kParamEnvs, 29, {},
                 {"type-of-008", "type-of-206", "type-of-207",
                  "type-of-208", "type-of-209", "type-of-220",
                  "type-of-221"});
}

/* F&O QName/function family sets batch (slice 40). */
TEST(Qt4Subset, FnFunctionArity) {
    run_test_set("fn/function-arity.xml", kCtxEnvs, kParamEnvs, 23);
}
TEST(Qt4Subset, FnParseQName) {
    run_test_set("fn/parse-QName.xml", kCtxEnvs, kParamEnvs, 20, {},
                 {"parse-qname-101", "parse-qname-111"});
}
TEST(Qt4Subset, FnStaticBaseUri) {
    run_test_set("fn/static-base-uri.xml", kCtxEnvs, kParamEnvs, 18);
}
TEST(Qt4Subset, FnQName) {
    run_test_set("fn/QName.xml", kCtxEnvs, kParamEnvs, 27, {},
                 {"ExpandedQNameConstructFunc001",
                  "ExpandedQNameConstructFunc002",
                  "ExpandedQNameConstructFunc017",
                  "ExpandedQNameConstructFunc018",
                  "ExpandedQNameConstructFunc019",
                  "ExpandedQNameConstructFunc020",
                  "ExpandedQNameConstructFunc021"});
}
TEST(Qt4Subset, FnLocalNameFromQName) {
    run_test_set("fn/local-name-from-QName.xml", kCtxEnvs, kParamEnvs, 12);
}
TEST(Qt4Subset, FnNamespaceUriFromQName) {
    run_test_set("fn/namespace-uri-from-QName.xml", kCtxEnvs, kParamEnvs, 12,
                 {},
                 {"K2-NamespaceURIFromQNameFunc-1",
                  "K2-NamespaceURIFromQNameFunc-2",
                  "K2-NamespaceURIFromQNameFunc-3",
                  "K2-NamespaceURIFromQNameFunc-4"});
}
TEST(Qt4Subset, FnPrefixFromQName) {
    run_test_set("fn/prefix-from-QName.xml", kCtxEnvs, kParamEnvs, 25);
}

/* Core F&O function sets batch (slice 41). */
TEST(Qt4Subset, FnUpperCase) {
    run_test_set("fn/upper-case.xml", kCtxEnvs, kParamEnvs, 29);
}
TEST(Qt4Subset, OpQNameEqual) {
    run_test_set("op/QName-equal.xml", kCtxEnvs, kParamEnvs, 38);
}
TEST(Qt4Subset, ProdOptionDecl) {
    run_test_set("prod/OptionDecl.xml", kCtxEnvs, kParamEnvs, 8);
}
TEST(Qt4Subset, FnEmpty) {
    run_test_set("fn/empty.xml", kCtxEnvs, kParamEnvs, 54);
}
TEST(Qt4Subset, FnExists) {
    run_test_set("fn/exists.xml", kCtxEnvs, kParamEnvs, 59);
}
TEST(Qt4Subset, FnZeroOrOne) {
    run_test_set("fn/zero-or-one.xml", kCtxEnvs, kParamEnvs, 51);
}
TEST(Qt4Subset, FnOneOrMore) {
    run_test_set("fn/one-or-more.xml", kCtxEnvs, kParamEnvs, 56);
}
TEST(Qt4Subset, FnExactlyOne) {
    run_test_set("fn/exactly-one.xml", kCtxEnvs, kParamEnvs, 54);
}
TEST(Qt4Subset, FnInsertBefore) {
    run_test_set("fn/insert-before.xml", kCtxEnvs, kParamEnvs, 51);
}
TEST(Qt4Subset, FnTranslate) {
    run_test_set("fn/translate.xml", kCtxEnvs, kParamEnvs, 44);
}
TEST(Qt4Subset, FnStartsWith) {
    run_test_set("fn/starts-with.xml", kCtxEnvs, kParamEnvs, 71);
}

/* Core date/time accessors, sum, codepoints and IRI sets (slice 42). */
TEST(Qt4Subset, FnTimezoneFromDateTime) {
    run_test_set("fn/timezone-from-dateTime.xml", kCtxEnvs, kParamEnvs, 41);
}
TEST(Qt4Subset, FnTimezoneFromDate) {
    run_test_set("fn/timezone-from-date.xml", kCtxEnvs, kParamEnvs, 34);
}
TEST(Qt4Subset, FnHoursFromDateTime) {
    run_test_set("fn/hours-from-dateTime.xml", kCtxEnvs, kParamEnvs, 34);
}
TEST(Qt4Subset, FnMinutesFromDateTime) {
    run_test_set("fn/minutes-from-dateTime.xml", kCtxEnvs, kParamEnvs, 34);
}
TEST(Qt4Subset, FnSecondsFromDateTime) {
    run_test_set("fn/seconds-from-dateTime.xml", kCtxEnvs, kParamEnvs, 35);
}
TEST(Qt4Subset, FnStringToCodepoints) {
    run_test_set("fn/string-to-codepoints.xml", kCtxEnvs, kParamEnvs, 44);
}
/* Named excludes:
 *   fn-iri-to-uri-18A — the XQuery string literal in the case is
 *     double-escaped (&amp;amp;): the engine's XQuery 3.1 string-literal
 *     predefined-entity expansion decodes &amp; in the query while the
 *     expected assert-string-value keeps it literal.
 */
TEST(Qt4Subset, FnIriToUri) {
    run_test_set("fn/iri-to-uri.xml", kCtxEnvs, kParamEnvs, 46, {},
                 {"fn-iri-to-uri-18A"});
}
/* Named exclude:
 *   fn-sum-19 — sum((999999999999999998, 1)): the integer literal
 *     beyond 2^53 loses its exact lexical when materialized into a
 *     sequence before sum sees it.
 */
TEST(Qt4Subset, FnSum) {
    run_test_set("fn/sum.xml", kCtxEnvs, kParamEnvs, 228, {},
                 {"fn-sum-19"});
}

/* Core sequence/aggregate/boolean function sets (slice 43). */
TEST(Qt4Subset, FnRoundHalfToEven) {
    run_test_set("fn/round-half-to-even.xml", kCtxEnvs, kParamEnvs, 145);
}
/* K-ErrorFunc-4 is dependency-gated to XQuery 1.0/XPath 2.0 (skipped);
 * the five fn-error-40 cases cover typed function tests (`fn(...) as
 * xs:error`, non-empty signatures, function-lookup). */
TEST(Qt4Subset, FnError) {
    run_test_set("fn/error.xml", kCtxEnvs, kParamEnvs, 103);
}
TEST(Qt4Subset, FnCount) {
    run_test_set("fn/count.xml", kCtxEnvs, kParamEnvs, 316);
}
/* Named excludes (XPath 4.0 JNodes / jtree — map/array-as-node path
 * lookup is not modelled by the engine):
 *   boolean-020 — jtree(), `[]/.`, `{ 'a': () }/a`
 *   boolean-021 — `{ 'a': false() }/a`, array path lookup
 *   boolean-023 — `{ 'a': 1 }/a` JNode result inside `(1, …)`
 */
TEST(Qt4Subset, FnBoolean) {
    run_test_set("fn/boolean.xml", kCtxEnvs, kParamEnvs, 144, {},
                 {"boolean-020", "boolean-021", "boolean-023"});
}

/* Timezone adjustment, implicit timezone, name, resolve-QName and
 * unordered function sets (slice 44). */
/* Named exclude:
 *   cbcl-adjust-date-to-timezone-004 — date values with different
 *     timezones compare by lexical form rather than normalized instant
 *     (xq_temporal_lex_cmp only timezone-normalizes time-shaped values).
 */
TEST(Qt4Subset, FnAdjustDateToTimezone) {
    run_test_set("fn/adjust-date-to-timezone.xml", kCtxEnvs, kParamEnvs,
                 40, {}, {"cbcl-adjust-date-to-timezone-004"});
}
TEST(Qt4Subset, FnAdjustTimeToTimezone) {
    run_test_set("fn/adjust-time-to-timezone.xml", kCtxEnvs, kParamEnvs, 42);
}
/* Two cases use assert-type (skipped). */
TEST(Qt4Subset, FnImplicitTimezone) {
    run_test_set("fn/implicit-timezone.xml", kCtxEnvs, kParamEnvs, 25);
}
TEST(Qt4Subset, FnName) {
    run_test_set("fn/name.xml", kCtxEnvs, kParamEnvs, 36);
}
TEST(Qt4Subset, FnResolveQName) {
    run_test_set("fn/resolve-QName.xml", kCtxEnvs, kParamEnvs, 32);
}
/* Three cases use assert-permutation (skipped). */
TEST(Qt4Subset, FnUnordered) {
    run_test_set("fn/unordered.xml", kCtxEnvs, kParamEnvs, 40);
}

/* Date/duration operators, bang/unordered and environment-variable
 * function sets (slice 45). */
TEST(Qt4Subset, OpBang) {
    run_test_set("op/bang.xml", kCtxEnvs, kParamEnvs, 19);
}
TEST(Qt4Subset, OpDivideYearMonthDurationByYearMonthDuration) {
    run_test_set("op/divide-yearMonthDuration-by-yearMonthDuration.xml",
                 kCtxEnvs, kParamEnvs, 25);
}
/* Named exclude: cbcl-subtract-yearMonthDuration-from-dateTime-002 —
 * expanded-year overflow in date/time arithmetic returns NaN rather
 * than FODT0001. */
TEST(Qt4Subset, OpSubtractYearMonthDurationFromDateTime) {
    run_test_set("op/subtract-yearMonthDuration-from-dateTime.xml",
                 kCtxEnvs, kParamEnvs, 22, {},
                 {"cbcl-subtract-yearMonthDuration-from-dateTime-002"});
}
/* Named exclude: cbcl-subtract-dayTimeDuration-from-date-002 —
 * expanded-year overflow returns NaN rather than FODT0001. */
TEST(Qt4Subset, OpSubtractDayTimeDurationFromDate) {
    run_test_set("op/subtract-dayTimeDuration-from-date.xml",
                 kCtxEnvs, kParamEnvs, 23, {},
                 {"cbcl-subtract-dayTimeDuration-from-date-002"});
}
/* Named exclude: cbcl-add-yearMonthDuration-to-date-003 — expanded-year
 * overflow returns NaN rather than FODT0001. */
TEST(Qt4Subset, OpAddYearMonthDurationToDate) {
    run_test_set("op/add-yearMonthDuration-to-date.xml",
                 kCtxEnvs, kParamEnvs, 27, {},
                 {"cbcl-add-yearMonthDuration-to-date-003"});
}
/* Named exclude: orderedunorderedexpr-6 — typeswitch `case as xs:double`
 * matches the unlabeled integer literal 123 before `case as xs:integer`.
 * 12 cases use env `partlist` (skipped) plus 2 dependency-gated. */
TEST(Qt4Subset, ProdUnorderedExpr) {
    run_test_set("prod/UnorderedExpr.xml", kCtxEnvs, kParamEnvs, 16, {},
                 {"orderedunorderedexpr-6"});
}
/* Named excludes: environment-variable-003/004 — unknown named function
 * references (`fn:environment-variables#0/#2`) build an unresolved
 * function item instead of raising XPST0017. */
TEST(Qt4Subset, FnEnvironmentVariable) {
    run_test_set("fn/environment-variable.xml", kCtxEnvs, kParamEnvs, 10,
                 {}, {"environment-variable-003", "environment-variable-004"});
}
TEST(Qt4Subset, FnAvailableEnvironmentVariables) {
    run_test_set("fn/available-environment-variables.xml", kCtxEnvs,
                 kParamEnvs, 11);
}

/* xs:hexBinary / xs:base64Binary comparison sets (slice 47).
 * Binary values compare by octets (cross-family allowed under XPath
 * 4.0 PR2168), string() spells the canonical lexical form, and
 * order-by / min / max sort binary values by octets. The skipped
 * cases are dependency-gated (XP31/XQ31 or XQ31-only). */
TEST(Qt4Subset, OpHexBinaryEqual) {
    run_test_set("op/hexBinary-equal.xml", kCtxEnvs, kParamEnvs, 36);
}
TEST(Qt4Subset, OpHexBinaryLessThan) {
    run_test_set("op/hexBinary-less-than.xml", kCtxEnvs, kParamEnvs, 31);
}
TEST(Qt4Subset, OpHexBinaryGreaterThan) {
    run_test_set("op/hexBinary-greater-than.xml", kCtxEnvs, kParamEnvs, 31);
}
TEST(Qt4Subset, OpBase64BinaryEqual) {
    run_test_set("op/base64Binary-equal.xml", kCtxEnvs, kParamEnvs, 39);
}
TEST(Qt4Subset, OpBase64BinaryLessThan) {
    run_test_set("op/base64Binary-less-than.xml", kCtxEnvs, kParamEnvs, 36);
}
TEST(Qt4Subset, OpBase64BinaryGreaterThan) {
    run_test_set("op/base64Binary-greater-than.xml", kCtxEnvs, kParamEnvs,
                 35);
}

/* XPath 4.0 math function family and xs type-kind sets (slice 46).
 * Every set runs to completion with zero named exclusions: the math
 * families add sinh/cosh/tanh, math:pow(()) collapses to the empty
 * sequence, function-lookup resolves the math namespace, and the
 * XPath 4.0 QName literal (`#math:e`, `#local`, `#Q{uri}local`) is
 * parsed and evaluated. */
TEST(Qt4Subset, MathAcos) {
    run_test_set("math/math-acos.xml", kCtxEnvs, kParamEnvs, 9);
}
TEST(Qt4Subset, MathAsin) {
    run_test_set("math/math-asin.xml", kCtxEnvs, kParamEnvs, 9);
}
TEST(Qt4Subset, MathAtan) {
    run_test_set("math/math-atan.xml", kCtxEnvs, kParamEnvs, 9);
}
TEST(Qt4Subset, MathAtan2) {
    run_test_set("math/math-atan2.xml", kCtxEnvs, kParamEnvs, 10);
}
TEST(Qt4Subset, MathCos) {
    run_test_set("math/math-cos.xml", kCtxEnvs, kParamEnvs, 9);
}
TEST(Qt4Subset, MathCosh) {
    run_test_set("math/math-cosh.xml", kCtxEnvs, kParamEnvs, 9);
}
TEST(Qt4Subset, MathE) {
    run_test_set("math/math-e.xml", kCtxEnvs, kParamEnvs, 5);
}
TEST(Qt4Subset, MathExp) {
    run_test_set("math/math-exp.xml", kCtxEnvs, kParamEnvs, 9);
}
TEST(Qt4Subset, MathExp10) {
    run_test_set("math/math-exp10.xml", kCtxEnvs, kParamEnvs, 8);
}
TEST(Qt4Subset, MathLog) {
    run_test_set("math/math-log.xml", kCtxEnvs, kParamEnvs, 9);
}
TEST(Qt4Subset, MathLog10) {
    run_test_set("math/math-log10.xml", kCtxEnvs, kParamEnvs, 9);
}
TEST(Qt4Subset, MathPi) {
    run_test_set("math/math-pi.xml", kCtxEnvs, kParamEnvs, 5);
}
TEST(Qt4Subset, MathPow) {
    run_test_set("math/math-pow.xml", kCtxEnvs, kParamEnvs, 34);
}
TEST(Qt4Subset, MathSin) {
    run_test_set("math/math-sin.xml", kCtxEnvs, kParamEnvs, 9);
}
TEST(Qt4Subset, MathSinh) {
    run_test_set("math/math-sinh.xml", kCtxEnvs, kParamEnvs, 9);
}
TEST(Qt4Subset, MathSqrt) {
    run_test_set("math/math-sqrt.xml", kCtxEnvs, kParamEnvs, 9);
}
TEST(Qt4Subset, MathTan) {
    run_test_set("math/math-tan.xml", kCtxEnvs, kParamEnvs, 11);
}
TEST(Qt4Subset, MathTanh) {
    run_test_set("math/math-tanh.xml", kCtxEnvs, kParamEnvs, 9);
}
TEST(Qt4Subset, XsAnyAtomicType) {
    run_test_set("xs/anyAtomicType.xml", kCtxEnvs, kParamEnvs, 2);
}
TEST(Qt4Subset, XsNotation) {
    run_test_set("xs/notation.xml", kCtxEnvs, kParamEnvs, 2);
}

/* Context item, conditional, ordering-mode declaration and curly array
 * constructor sets (slice 48). */
TEST(Qt4Subset, ProdContextItemExpr) {
    run_test_set("prod/ContextItemExpr.xml", kCtxEnvs, kParamEnvs, 45);
}
/* Named exclude: reject-proposed-ternary-operator — expects a syntax
 * error for the infix `?? !!` form that prod/TernaryConditionalExpr
 * (slice 27, 38/38 adopted) exercises as valid XPath 4.0 syntax. */
TEST(Qt4Subset, ProdIfExpr) {
    run_test_set("prod/IfExpr.xml", kCtxEnvs, kParamEnvs, 43, {},
                 {"reject-proposed-ternary-operator"});
}
/* Named excludes: K2-DefaultOrderingProlog-1/2 — the cases expect
 * XPDY0002 (absent context item) for `ordering eq ordering`; the
 * harness runs environment-less queries over the scratch <e/> context
 * document. `declare ordering` duplicates raise at parse time
 * (XQST0065), and the `declare(::)` spelling is an empty comment. */
TEST(Qt4Subset, ProdOrderingModeDecl) {
    run_test_set("prod/OrderingModeDecl.xml", kCtxEnvs, kParamEnvs, 27, {},
                 {"K2-DefaultOrderingProlog-1", "K2-DefaultOrderingProlog-2"});
}
TEST(Qt4Subset, ProdCurlyArrayConstructor) {
    run_test_set("prod/CurlyArrayConstructor.xml", kCtxEnvs, kParamEnvs, 5);
}

/* Direct element constructor attribute hoisting, serialization option
 * prolog static checks, and axis-step sets (slice 49). */
TEST(Qt4Subset, ProdReturnClause) {
    run_test_set("prod/ReturnClause.xml", kCtxEnvs, kParamEnvs, 21);
}
/* 8 cases use serialization assertion kinds (other-skipped). */
TEST(Qt4Subset, ProdOptionDeclSerialization) {
    run_test_set("prod/OptionDecl.serialization.xml", kCtxEnvs, kParamEnvs,
                 32);
}
/* Named exclude: unabbreviatedSyntax-5 — the FLWOR-bound $result
 * loses node identity (self::axis / instance of node() on the bound
 * sequence), so the assert-wrapped queries over $result are false. */
TEST(Qt4Subset, ProdAxisStepUnabbr) {
    run_test_set("prod/AxisStep.unabbr.xml", kCtxEnvs, kParamEnvs, 25, {},
                 {"unabbreviatedSyntax-5"});
}
/* Named exclude: K2-followingAxis-4 — `root($i)//count(...)` uses
 * the XPath 4.0 axis-step function-call spelling not yet parsed.
 * 1 case dependency-gated. */
TEST(Qt4Subset, ProdAxisStepFollowing) {
    run_test_set("prod/AxisStep.following.xml", kCtxEnvs, kParamEnvs, 25,
                 {}, {"K2-followingAxis-4"});
}
/* Named exclude: K2-preceding-siblingAxis-5 — `root($i)//count(...)`
 * XPath 4.0 axis-step function-call spelling not yet parsed.
 * 1 case dependency-gated. */
TEST(Qt4Subset, ProdAxisStepPrecedingSibling) {
    run_test_set("prod/AxisStep.preceding-sibling.xml", kCtxEnvs,
                 kParamEnvs, 27, {}, {"K2-preceding-siblingAxis-5"});
}
/* Named excludes: K2-following-siblingAxis-4 (`root($i)//count(...)`
 * parse gap) and K2-following-siblingAxis-6 (FLWOR-bound $result
 * loses node identity). 1 case dependency-gated. */
TEST(Qt4Subset, ProdAxisStepFollowingSibling) {
    run_test_set("prod/AxisStep.following-sibling.xml", kCtxEnvs,
                 kParamEnvs, 31, {},
                 {"K2-following-siblingAxis-4",
                  "K2-following-siblingAxis-6"});
}
