/* test/xpath/test_attr_numeric_predicate.cpp — the fused
 * `[@attr OP number]` predicate opcode (#2486).
 *
 * The compiler lowers a relational comparison between a plain attribute
 * step and a numeric literal (`//book[@price > 100]`) to
 * XPATH_BC_PRED_ATTR_NUM_CMP: the VM finds each element's attribute,
 * parses its string-value with strtod and applies the operator in
 * place — no synthetic attribute node, no result wrapper, no AST
 * re-evaluation. The specs pin the fused answer against the generic
 * evaluator's answer for the identical comparison (the `OP 100 + 0`
 * twins are NOT classified and stay on the interpreter path) and
 * against explicit expectations, for every operator and for the shapes
 * the compiler fuses (absolute //name, wildcard, relative, a//b, and
 * chained predicates). */

#include <gtest/gtest.h>

#include "leptris.h"

#include <cstring>
#include <string>

namespace {

constexpr const char* kXml =
    "<catalog>"
    "<book id='b0' price='99.5'/>"
    "<book id='b1' price='100'/>"
    "<book id='b2' price='150'/>"
    "<book id='b3' price='42'/>"
    "<book id='b4'/>"                  /* no price attribute */
    "<book id='b5' price=''/>"         /* empty -> strtod 0 */
    "<book id='b6' price='abc'/>"      /* non-numeric -> strtod 0 */
    "<book id='b7' price='&#49;00'/>"  /* entity-bearing -> 100 */
    "<book id='b8' price=' 200 '/>"    /* surrounding whitespace */
    "<book id='b9' price='100.0'/>"    /* numeric 100, string 100.0 */
    "</catalog>";

LeptrisDocument parse_doc() {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(kXml, std::strlen(kXml), &st);
    EXPECT_EQ(st, LEPTRIS_OK);
    return doc;
}

std::string result_values(LeptrisXPathResult r) {
    if (!r) return "(null)";
    std::string out;
    size_t n = leptris_xpath_result_count(r);
    for (size_t i = 0; i < n; i++) {
        if (i) out += ",";
        const char* v = leptris_xpath_result_node_value(r, i);
        out += v ? v : "";
    }
    leptris_xpath_result_free(r);
    return out;
}

std::string ids(LeptrisDocument doc, const char* expr) {
    return result_values(leptris_xpath_eval(doc, nullptr, expr));
}

std::string eval_string(LeptrisDocument doc, LeptrisElement ctx,
                        const char* expr, LeptrisXPathNsSet ns) {
    LeptrisXPathResult r = ns
        ? leptris_xpath_eval_ns(doc, ctx, expr, ns)
        : leptris_xpath_eval(doc, ctx, expr);
    if (!r) return "(null)";
    char* s = leptris_xpath_result_string(r);
    std::string out = s ? s : "";
    leptris_free_string(s);
    leptris_xpath_result_free(r);
    return out;
}

/* Every relational operator: fused vs explicit expectation vs the
 * generic (interpreter) twin that cannot classify (numeric literal
 * expression `N + 0` instead of a literal). */
TEST(XPathAttrNumericPredicate, RelationalOpsMatchGenericAndExpected) {
    LeptrisDocument doc = parse_doc();
    ASSERT_NE(doc, nullptr);
    struct Row {
        const char* fused;
        const char* generic;
        const char* expected;
    };
    const Row rows[] = {
        {"//book[@price > 100]/@id",
         "//book[@price > 100 + 0]/@id",
         "b2,b8"},
        {"//book[@price >= 100]/@id",
         "//book[@price >= 100 + 0]/@id",
         "b1,b2,b7,b8,b9"},
        {"//book[@price < 100]/@id",
         "//book[@price < 100 + 0]/@id",
         "b0,b3,b5,b6"},
        {"//book[@price <= 100]/@id",
         "//book[@price <= 100 + 0]/@id",
         "b0,b1,b3,b5,b6,b7,b9"},
    };
    for (const Row& row : rows) {
        std::string fused = ids(doc, row.fused);
        EXPECT_EQ(fused, row.expected) << row.fused;
        EXPECT_EQ(ids(doc, row.generic), fused) << row.generic;
    }
    leptris_document_free(doc);
}

/* Equality keeps the generic string comparison — `@k = 100` converts
 * the literal to the string "100" and compares, it does NOT numerify
 * ("100.0" must not match, though 100.0 == 100 numerically). Pins that
 * the fused numeric opcode never captures the equality operators. */
TEST(XPathAttrNumericPredicate, EqualityKeepsStringSemantics) {
    constexpr const char* xml =
        "<r><i k='100'/><i k='100.0'/><i k='5'/><i k='105'/></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_string(doc, nullptr, "count(//i[@k = 100])", nullptr),
              "1");
    EXPECT_EQ(eval_string(doc, nullptr, "count(//i[@k = '100'])", nullptr),
              "1");
    EXPECT_EQ(eval_string(doc, nullptr, "count(//i[@k = '100.0'])",
                          nullptr), "1");
    /* != is the string negation: every k other than "100". */
    EXPECT_EQ(eval_string(doc, nullptr, "count(//i[@k != 100])", nullptr),
              "3");
    /* The relational twin DOES numerify: 100.0 >= 100. */
    EXPECT_EQ(eval_string(doc, nullptr, "count(//i[@k >= 100])", nullptr),
              "3");
    leptris_document_free(doc);
}

/* The other compiler shapes that accept the fused predicate. */
TEST(XPathAttrNumericPredicate, FusedAcrossCompilerShapes) {
    LeptrisDocument doc = parse_doc();
    ASSERT_NE(doc, nullptr);

    /* Wildcard child step (`//*[@price > 100]`). */
    EXPECT_EQ(ids(doc, "//*[@price > 100]/@id"), "b2,b8");
    /* Relative double-slash fusion (`a//b[...]`). */
    EXPECT_EQ(ids(doc, "//catalog//book[@price > 100]/@id"), "b2,b8");
    /* Chained predicates: two fused in sequence. */
    EXPECT_EQ(ids(doc, "//book[@price >= 100][@price < 200]/@id"),
              "b1,b2,b7,b9");
    /* A position predicate after the fused one forces the generic
     * per-context path (positions are per parent) — must stay right. */
    EXPECT_EQ(ids(doc, "//book[@price > 100][1]/@id"), "b2");

    /* Relative step through a compiled handle rooted at <catalog>. */
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    LeptrisXPathCompiled c =
        leptris_xpath_compile("book[@price > 100]/@id");
    ASSERT_NE(c, nullptr);
    EXPECT_EQ(result_values(leptris_xpath_compiled_eval(c, doc, root)),
              "b2,b8");
    leptris_xpath_compiled_free(c);

    /* Count form (the predicate feeds a scalar). */
    EXPECT_EQ(eval_string(doc, nullptr, "count(//book[@price > 100])",
                          nullptr), "2");
    EXPECT_EQ(eval_string(doc, nullptr, "count(//book[@price < 100])",
                          nullptr), "4");
    leptris_document_free(doc);
}

/* A namespace-prefixed attribute test is NOT classified (it resolves
 * through the binding set), so `[@p:k > 10]` stays on the generic
 * path and must keep working beside its fused unprefixed sibling. */
TEST(XPathAttrNumericPredicate, PrefixedAttrStaysGeneric) {
    constexpr const char* xml =
        "<r xmlns:p='urn:p'><i p:k='5' k='6'/><i p:k='50' k='4'/></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    LeptrisXPathNsSet ns = leptris_xpath_ns_set_new();
    ASSERT_NE(ns, nullptr);
    ASSERT_EQ(leptris_xpath_ns_set_add(ns, "p", "urn:p"), LEPTRIS_OK);

    EXPECT_EQ(eval_string(doc, nullptr, "count(//i[@p:k > 10])", ns), "1");
    /* The unprefixed sibling rides the fused opcode. */
    EXPECT_EQ(eval_string(doc, nullptr, "count(//i[@k > 5])", nullptr),
              "1");
    leptris_xpath_ns_set_free(ns);
    leptris_document_free(doc);
}

}  // namespace
