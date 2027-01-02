/* test/xpath/test_xpath_versions.cpp — XPath 2.0/3.0 versioned
 * grammar selectors (#136): LEPTRIS_XPATH_20 rejects 3.0+ constructs,
 * LEPTRIS_XPATH_30 rejects 3.1+/4.0 constructs, LEPTRIS_XPATH_31
 * accepts the full grammar. */
#include <gtest/gtest.h>

#include "leptris.h"
#include <leptris/error.h>

#include <cstring>
#include <string>

namespace {

constexpr const char* kXml = "<r><a>1</a><a>2</a></r>";

LeptrisDocument parse_doc() {
    LeptrisStatus st = LEPTRIS_OK;
    return leptris_parse_string(kXml, std::strlen(kXml), &st);
}

std::string eval_ver(LeptrisDocument doc, const char* expr,
                     LeptrisXPathVersion ver, LeptrisStatus* status = nullptr) {
    LeptrisXPathResult r =
        leptris_xpath_eval_versioned(doc, nullptr, expr, ver, status);
    if (!r) return "(null)";
    char* s = leptris_xpath_result_string(r);
    std::string out = s ? s : "";
    leptris_free_string(s);
    leptris_xpath_result_free(r);
    return out;
}

bool rejects(LeptrisDocument doc, const char* expr, LeptrisXPathVersion ver) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXPathResult r =
        leptris_xpath_eval_versioned(doc, nullptr, expr, ver, &st);
    if (r) {
        leptris_xpath_result_free(r);
        return false;
    }
    return st == LEPTRIS_ERROR_INVALID_ARG;
}

TEST(XPathVersions, V20Accepts2xGrammar) {
    LeptrisDocument doc = parse_doc();
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_ver(doc, "for $x in (1, 2) return $x * 2",
                       LEPTRIS_XPATH_20),
              "2");
    EXPECT_EQ(eval_ver(doc, "if (1) then 2 else 3", LEPTRIS_XPATH_20), "2");
    EXPECT_EQ(eval_ver(doc, "(1, 2)[. > 1]", LEPTRIS_XPATH_20), "2");
    EXPECT_EQ(eval_ver(doc, "string-join(for $x in 1 to 3 return string($x), ',')",
                       LEPTRIS_XPATH_20),
              "1,2,3");
    EXPECT_EQ(eval_ver(doc, "some $x in (1, 2) satisfies $x = 2",
                       LEPTRIS_XPATH_20),
              "true");
    EXPECT_EQ(eval_ver(doc, "1 != 2", LEPTRIS_XPATH_20), "true");
    EXPECT_EQ(eval_ver(doc, "xs:date('2020-01-01')", LEPTRIS_XPATH_20),
              "2020-01-01");
    /* Single let is allowed at 2.0 (reference parity). */
    EXPECT_EQ(eval_ver(doc, "let $a := 1 return $a", LEPTRIS_XPATH_20), "1");
    /* Comment contents do not trigger the gate. */
    EXPECT_EQ(eval_ver(doc, "(: map { arrow => lookup ? :) 1 + 1",
                       LEPTRIS_XPATH_20),
              "2");
    EXPECT_EQ(eval_ver(doc, "(: nested (: ! :) comment :) 7",
                       LEPTRIS_XPATH_20),
              "7");
    leptris_document_free(doc);
}

TEST(XPathVersions, V20Rejects3xConstructs) {
    LeptrisDocument doc = parse_doc();
    ASSERT_NE(doc, nullptr);
    const char* bad[] = {
        "function($x) { $x }",
        "fn { . }",
        "upper-case#1",
        "(1, 2) ! .",
        "'a' || 'b'",
        "concat(?, 'x')",
        "map { 'a': 1 }",
        "[1, 2]",
        "array { 1 }",
        "1 => string()",
        "map:size(map { 'a': 1 })",
        "let $f := upper-case#1 return $f('a')",
        nullptr,
    };
    for (int i = 0; bad[i]; i++)
        EXPECT_TRUE(rejects(doc, bad[i], LEPTRIS_XPATH_20)) << bad[i];
    leptris_document_free(doc);
}

TEST(XPathVersions, V30Accepts3xGrammar) {
    LeptrisDocument doc = parse_doc();
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_ver(doc,
                       "let $f := function($x) { $x + 1 } return $f(2)",
                       LEPTRIS_XPATH_30),
              "3");
    EXPECT_EQ(eval_ver(doc, "let $f := upper-case#1 return $f('a')",
                       LEPTRIS_XPATH_30),
              "A");
    EXPECT_EQ(eval_ver(doc, "string-join((1, 2) ! string(. * 2), ',')",
                       LEPTRIS_XPATH_30),
              "2,4");
    EXPECT_EQ(eval_ver(doc, "'a' || 'b'", LEPTRIS_XPATH_30), "ab");
    {
        LeptrisXPathResult pr = leptris_xpath_eval_versioned(
            doc, nullptr, "concat(?, 'x')", LEPTRIS_XPATH_30, nullptr);
        EXPECT_NE(pr, nullptr);
        leptris_xpath_result_free(pr);
    }
    EXPECT_EQ(eval_ver(doc, "let $f := fn { . } return $f(5)",
                       LEPTRIS_XPATH_30),
              "5");
    leptris_document_free(doc);
}

TEST(XPathVersions, V30Rejects31And4xConstructs) {
    LeptrisDocument doc = parse_doc();
    ASSERT_NE(doc, nullptr);
    const char* bad[] = {
        "map { 'a': 1 }",
        "array { 1 }",
        "[1, 2]",
        "let $m := 1 return $m?a",
        "'a' => upper-case()",
        "`hello {1}`",
        nullptr,
    };
    for (int i = 0; bad[i]; i++)
        EXPECT_TRUE(rejects(doc, bad[i], LEPTRIS_XPATH_30)) << bad[i];
    leptris_document_free(doc);
}

TEST(XPathVersions, V10AcceptsWildcardPredicates) {
    constexpr const char* kDoc =
        "<r a='1' b='2'><a id='1'>x</a><b/></r>";
    LeptrisDocument doc =
        leptris_parse_string(kDoc, std::strlen(kDoc), nullptr);
    ASSERT_NE(doc, nullptr);
    /* A '[' after a wildcard '*' is a predicate, not a 3.1 square
     * array constructor (libxml2 differential oracle corpus). */
    EXPECT_EQ(eval_ver(doc, "count(//*[@id])", LEPTRIS_XPATH_10), "1");
    EXPECT_EQ(eval_ver(doc, "count(//*[@id='1'])", LEPTRIS_XPATH_10), "1");
    EXPECT_EQ(eval_ver(doc, "count(//*[1])", LEPTRIS_XPATH_10), "2");
    EXPECT_EQ(eval_ver(doc, "count(//*[last()])", LEPTRIS_XPATH_10), "2");
    EXPECT_EQ(eval_ver(doc, "count(*[1])", LEPTRIS_XPATH_10), "1");
    leptris_document_free(doc);
}

TEST(XPathVersions, V31AcceptsFullGrammar) {
    LeptrisDocument doc = parse_doc();
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_ver(doc, "map { 'a': 1 }?a", LEPTRIS_XPATH_31), "1");
    EXPECT_EQ(eval_ver(doc, "[10, 20]?2", LEPTRIS_XPATH_31), "20");
    EXPECT_EQ(eval_ver(doc, "'a' => upper-case()", LEPTRIS_XPATH_31), "A");
    EXPECT_EQ(eval_ver(doc, "let $f := upper-case#1 return $f('a')",
                       LEPTRIS_XPATH_31),
              "A");
    leptris_document_free(doc);
}

TEST(XPathVersions, EvalWithOptionsHonoursVersionGate) {
    LeptrisDocument doc = parse_doc();
    ASSERT_NE(doc, nullptr);
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXPathResult r = leptris_xpath_eval_with_options(
        doc, nullptr, "1 => string()", nullptr, nullptr, LEPTRIS_XPATH_20,
        nullptr, &st);
    EXPECT_EQ(r, nullptr);
    EXPECT_EQ(st, LEPTRIS_ERROR_INVALID_ARG);
    st = LEPTRIS_OK;
    r = leptris_xpath_eval_with_options(
        doc, nullptr, "let $f := upper-case#1 return $f('b')", nullptr,
        nullptr, LEPTRIS_XPATH_30, nullptr, &st);
    ASSERT_NE(r, nullptr);
    char* s = leptris_xpath_result_string(r);
    EXPECT_STREQ(s ? s : "", "B");
    leptris_free_string(s);
    leptris_xpath_result_free(r);
    leptris_document_free(doc);
}

TEST(XPathVersions, V10StillRejects2xButAllowsNotEqual) {
    LeptrisDocument doc = parse_doc();
    ASSERT_NE(doc, nullptr);
    EXPECT_TRUE(rejects(doc, "let $a := 1 return $a", LEPTRIS_XPATH_10));
    EXPECT_TRUE(rejects(doc, "upper-case#1", LEPTRIS_XPATH_10));
    EXPECT_EQ(eval_ver(doc, "1 != 2", LEPTRIS_XPATH_10), "true");
    leptris_document_free(doc);
}

}  // namespace
