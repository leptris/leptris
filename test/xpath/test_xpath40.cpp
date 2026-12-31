/* test/xpath/test_xpath40.cpp — XPath 4.0 syntax slice (QT4CG drafts):
 *   - `A otherwise B` (OtherwiseExpr; precedence between comparison
 *     and string-concat, short-circuiting on a non-empty left)
 *   - string templates  `lit {expr} lit`  (escapes {{ }} ``, atomized
 *     variable part joined with single spaces)
 *   - GNode comparisons: is-not, precedes / follows (synonyms of << >>),
 *     precedes-or-is, follows-or-is (empty operand -> empty sequence)
 *
 * Ground truth: QT4CG XPath 4.0 WG Review Draft grammar
 * (OtherwiseExpr ::= StringConcatExpr ("otherwise" StringConcatExpr)*;
 *  StringTemplate;  NodeComp ::= is | is-not | precedes | follows |
 *  precedes-or-is | follows-or-is) and the qt4tests cases vendored under
 * test/qt4/. */

#include <gtest/gtest.h>

#include "leptris.h"
#include "leptris/xquery/xquery.h"

#include <cstdlib>
#include <cstring>
#include <string>

namespace {

constexpr const char* kXml =
    "<root>"
    "<a id='1'>alpha</a>"
    "<b id='2'>beta</b>"
    "<a id='3'>gamma</a>"
    "</root>";

LeptrisDocument parse(const char* xml) {
    LeptrisStatus st = LEPTRIS_OK;
    return leptris_parse_string(xml, std::strlen(xml), &st);
}

std::string eval_string(LeptrisDocument doc, const char* expr) {
    LeptrisXPathResult r = leptris_xpath_eval(doc, nullptr, expr);
    if (!r) return "(null)";
    char* s = leptris_xpath_result_string(r);
    std::string out = s ? s : "";
    leptris_free_string(s);
    leptris_xpath_result_free(r);
    return out;
}

/* NULL result means the evaluation raised an error. */
bool eval_fails(LeptrisDocument doc, const char* expr) {
    LeptrisXPathResult r = leptris_xpath_eval(doc, nullptr, expr);
    if (!r) return true;
    leptris_xpath_result_free(r);
    return false;
}

/* ---------- otherwise ---------- */

TEST(XPath40Otherwise, BasicAndFallback) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    /* left non-empty -> left */
    EXPECT_EQ(eval_string(doc, "string(//b otherwise //a)"), "beta");
    /* left empty -> right */
    EXPECT_EQ(eval_string(doc, "string(//zz otherwise //a)"), "alpha");
    EXPECT_EQ(eval_string(doc, "count(//a otherwise //b)"), "2");
    EXPECT_EQ(eval_string(doc, "count(//zz otherwise //b)"), "1");
    leptris_document_free(doc);
}

TEST(XPath40Otherwise, LeftAssociativeChain) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_string(doc, "string(//zz otherwise //yy otherwise //b)"),
              "beta");
    EXPECT_EQ(eval_string(doc, "string(//zz otherwise //yy otherwise //xx)"),
              "");
    leptris_document_free(doc);
}

TEST(XPath40Otherwise, ShortCircuitsOnNonEmptyLeft) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    /* xs:integer('nope') raises FORG0001; it must not evaluate when the
     * left operand is non-empty ("No error if not evaluated",
     * qt4tests otherwise-003). */
    EXPECT_EQ(eval_string(doc, "string(//a otherwise xs:integer('nope'))"),
              "alpha");
    /* and it does raise when the left is empty */
    EXPECT_TRUE(eval_fails(doc, "//zz otherwise xs:integer('nope')"));
    leptris_document_free(doc);
}

TEST(XPath40Otherwise, PrecedenceTighterThanComparisons) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    /* otherwise binds tighter than = (ComparisonExpr ::= OtherwiseExpr
     * (comp OtherwiseExpr)?) */
    EXPECT_EQ(eval_string(doc, "(//zz otherwise 'a') = 'a'"), "true");
    EXPECT_EQ(eval_string(doc, "//zz otherwise 'a' = 'a'"), "true");
    leptris_document_free(doc);
}

TEST(XPath40Otherwise, PrecedenceLooserThanUnionAndArithmetic) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    /* "Precedence less than union operator": A | B otherwise C | D
     * parses ((A|B) otherwise (C|D)). */
    EXPECT_EQ(eval_string(doc, "count(//a | //b otherwise //a)"), "3");
    EXPECT_EQ(eval_string(doc, "count(//zz | //yy otherwise //b)"), "1");
    /* "Precedence relative to multiplication operator":
     * A otherwise B * 2 parses A otherwise (B * 2). */
    EXPECT_EQ(eval_string(doc, "string(//zz otherwise 2 * 3)"), "6");
    EXPECT_EQ(eval_string(doc, "string(//zz otherwise 4 + 1)"), "5");
    leptris_document_free(doc);
}

TEST(XPath40Otherwise, PrecedenceLooserThanStringConcat) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    /* || binds tighter than otherwise (OtherwiseExpr ::= StringConcatExpr
     * ("otherwise" StringConcatExpr)*). */
    EXPECT_EQ(eval_string(doc, "//zz otherwise 'y' || 'z'"), "yz");
    EXPECT_EQ(eval_string(doc, "'x' otherwise 'y' || 'z'"), "x");
    leptris_document_free(doc);
}

TEST(XPath40Otherwise, KeywordIsStillAnElementName) {
    LeptrisDocument doc = parse("<root><otherwise>x</otherwise></root>");
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_string(doc, "string(//otherwise)"), "x");
    EXPECT_EQ(eval_string(doc, "count(/root/otherwise)"), "1");
    leptris_document_free(doc);
}

/* ---------- string templates ---------- */

TEST(XPath40StringTemplate, PlainAndInterpolated) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_string(doc, "`hello`"), "hello");
    EXPECT_EQ(eval_string(doc, "`Hello {1+1}!`"), "Hello 2!");
    EXPECT_EQ(eval_string(doc, "`total: {1 + 2 * 3}`"), "total: 7");
    EXPECT_EQ(eval_string(doc, "`{$n + 1}`"), "(null)"); /* $n unbound: error */
    leptris_document_free(doc);
}

TEST(XPath40StringTemplate, Escapes) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_string(doc, "`a{{b}}c`"), "a{b}c");
    EXPECT_EQ(eval_string(doc, "`{{literal}}`"), "{literal}");
    EXPECT_EQ(eval_string(doc, "`a``b`"), "a`b");
    /* quotes and ampersands are literal in a template (no entity refs) */
    EXPECT_EQ(eval_string(doc, "`he said \"hi\" & 'bye'`"),
              "he said \"hi\" & 'bye'");
    leptris_document_free(doc);
}

TEST(XPath40StringTemplate, EmptyVariablePart) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_string(doc, "`a{}b`"), "ab");
    EXPECT_EQ(eval_string(doc, "`a{   }b`"), "ab");
    EXPECT_EQ(eval_string(doc, "`{()}`"), "");
    EXPECT_EQ(eval_string(doc, "`x{()}y`"), "xy");
    leptris_document_free(doc);
}

TEST(XPath40StringTemplate, SequenceJoinedWithSingleSpace) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_string(doc, "`{1, 2, 3}`"), "1 2 3");
    EXPECT_EQ(eval_string(doc, "`{('a', 'b')}`"), "a b");
    /* atomization of a nodeset yields every node's string value */
    EXPECT_EQ(eval_string(doc, "`{//a}`"), "alpha gamma");
    EXPECT_EQ(eval_string(doc, "`{//a/@id}`"), "1 3");
    leptris_document_free(doc);
}

TEST(XPath40StringTemplate, NestingAndExpressionForms) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_string(doc, "`a{`b{1+1}c`}d`"), "ab2cd");
    EXPECT_EQ(eval_string(doc, "`{if (true()) then 'yes' else 'no'}`"), "yes");
    EXPECT_EQ(eval_string(doc, "`{concat('a', 'b')}`"), "ab");
    /* a brace inside a string literal in the variable part is not a
     * delimiter */
    EXPECT_EQ(eval_string(doc, "`x{'}'}y`"), "x}y");
    leptris_document_free(doc);
}

TEST(XPath40StringTemplate, ActsAsStringOperand) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_string(doc, "count(`abc`)"), "1");
    EXPECT_EQ(eval_string(doc, "`a` || `b`"), "ab");
    EXPECT_EQ(eval_string(doc, "`a` = 'a'"), "true");
    EXPECT_EQ(eval_string(doc, "string-length(`abcd`)"), "4");
    leptris_document_free(doc);
}

TEST(XPath40StringTemplate, XQueryPathStillWorks) {
    LeptrisDocument doc = parse("<e/>");
    ASSERT_NE(doc, nullptr);
    const char* q = "let $n := 10 return `There were {$n} green bottles`";
    LeptrisXQuery xq = leptris_xquery_parse(q, std::strlen(q));
    ASSERT_NE(xq, nullptr);
    LeptrisXPathResult r = leptris_xquery_eval(xq, doc, nullptr);
    ASSERT_NE(r, nullptr);
    char* s = leptris_xpath_result_string(r);
    EXPECT_EQ(std::string(s ? s : ""), "There were 10 green bottles");
    leptris_free_string(s);
    leptris_xpath_result_free(r);
    leptris_xquery_free(xq);
    leptris_document_free(doc);
}

/* ---------- GNode comparisons: is-not / precedes / follows ---------- */

TEST(XPath40NodeCompare, IsNot) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_string(doc, "string(//a[1] is-not //a[1])"), "false");
    EXPECT_EQ(eval_string(doc, "string(//a[1] is-not //b[1])"), "true");
    EXPECT_EQ(eval_string(doc, "string(//b[1] is-not //a[1])"), "true");
    /* empty operand -> empty sequence (not false) */
    EXPECT_EQ(eval_string(doc, "count(() is-not ())"), "0");
    EXPECT_EQ(eval_string(doc, "empty(//zz is-not //a[1])"), "true");
    EXPECT_EQ(eval_string(doc, "empty(//a[1] is-not //zz)"), "true");
    /* non-node operand is a type error (XPTY0004) */
    EXPECT_TRUE(eval_fails(doc, "1 is-not 1"));
    leptris_document_free(doc);
}

TEST(XPath40NodeCompare, PrecedesFollowsSynonyms) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_string(doc, "string(//a[1] precedes //b[1])"), "true");
    EXPECT_EQ(eval_string(doc, "string(//b[1] precedes //a[1])"), "false");
    EXPECT_EQ(eval_string(doc, "string(//a[1] precedes //a[2])"), "true");
    EXPECT_EQ(eval_string(doc, "string(//b[1] follows //a[1])"), "true");
    EXPECT_EQ(eval_string(doc, "string(//a[1] follows //b[1])"), "false");
    EXPECT_EQ(eval_string(doc, "string(//a[2] follows //b[1])"), "true");
    /* synonyms of << and >> */
    EXPECT_EQ(eval_string(doc, "string(//a[1] << //b[1])"), "true");
    EXPECT_EQ(eval_string(doc, "string(//b[1] >> //a[1])"), "true");
    leptris_document_free(doc);
}

TEST(XPath40NodeCompare, PrecedesOrIsFollowsOrIs) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_string(doc, "string(//a[1] precedes-or-is //a[1])"), "true");
    EXPECT_EQ(eval_string(doc, "string(//a[1] precedes-or-is //a[2])"), "true");
    EXPECT_EQ(eval_string(doc, "string(//a[2] precedes-or-is //a[1])"), "false");
    EXPECT_EQ(eval_string(doc, "string(//a[1] follows-or-is //a[1])"), "true");
    EXPECT_EQ(eval_string(doc, "string(//a[2] follows-or-is //a[1])"), "true");
    EXPECT_EQ(eval_string(doc, "string(//a[1] follows-or-is //a[2])"), "false");
    /* empty operand -> empty sequence */
    EXPECT_EQ(eval_string(doc, "empty(//zz precedes-or-is //a[1])"), "true");
    EXPECT_EQ(eval_string(doc, "empty(//a[1] follows-or-is //zz)"), "true");
    leptris_document_free(doc);
}

TEST(XPath40NodeCompare, KeywordIsStillAnElementName) {
    LeptrisDocument doc = parse(
        "<root><precedes>p</precedes><follows>f</follows>"
        "<is-not>n</is-not></root>");
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_string(doc, "string(//precedes)"), "p");
    EXPECT_EQ(eval_string(doc, "string(//follows)"), "f");
    EXPECT_EQ(eval_string(doc, "string(//is-not)"), "n");
    leptris_document_free(doc);
}

/* ---------- versioned mode unchanged ---------- */

TEST(XPath40Versioned, Strict10RejectsTemplate) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXPathResult r = leptris_xpath_eval_versioned(
        doc, nullptr, "`tpl`", LEPTRIS_XPATH_10, &st);
    EXPECT_EQ(r, nullptr);
    if (r) leptris_xpath_result_free(r);
    /* 3.1/full mode accepts it */
    r = leptris_xpath_eval_versioned(doc, nullptr, "`tpl`",
                                     LEPTRIS_XPATH_31, &st);
    ASSERT_NE(r, nullptr);
    char* s = leptris_xpath_result_string(r);
    EXPECT_EQ(std::string(s ? s : ""), "tpl");
    leptris_free_string(s);
    leptris_xpath_result_free(r);
    leptris_document_free(doc);
}

}  // namespace
