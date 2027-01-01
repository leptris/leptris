/* test/xpath/test_xpath40.cpp — XPath 4.0 syntax slice (QT4CG drafts):
 *   - `A otherwise B` (OtherwiseExpr; precedence between comparison
 *     and string-concat, short-circuiting on a non-empty left)
 *   - string templates  `lit {expr} lit`  (escapes {{ }} ``, atomized
 *     variable part joined with single spaces)
 *   - GNode comparisons: is-not, precedes / follows (synonyms of << >>),
 *     precedes-or-is, follows-or-is (empty operand -> empty sequence)
 *   - numeric literals: 0x hex, 0b binary, `_` digit separators
 *   - braced `if (C) { T }` (== if (C) then T else (); no `else`)
 *   - brace map constructor `{ k: v }` (`map` keyword omitted)
 *   - mapping arrow `=!>` (E ! f(., a)) and restricted dynamic arrow
 *     targets (`$f()`, inline function items, `fn { … }()`)
 *   - focus functions `fn { body }` / `function { body }` (implicit
 *     item()* argument bound to the context value, fixed focus 1/1)
 *   - pipeline operator `->` (E1's sequence becomes the context value)
 *   - keyword arguments `name := ExprSingle` in static calls
 *   - EQName function names `Q{uri}local` and name tests `Q{uri}local`
 *     (literal namespace URI; Q{} = no namespace) + `*:local` wildcard
 *     steps (any namespace, given local name)
 *   - partial application `?`: positional, keyword-argument, and
 *     arrow-target placeholders
 *   - F&O 4.0 helpers exercised here: fn:identity, math:e, fn:op
 *     operator function items (`op("eq")`, `op("is")`, …), XQuery
 *     `declare default collation` captured by the prolog
 *
 * Ground truth: QT4CG XPath 4.0 WG Review Draft grammar and the
 * qt4tests cases vendored under test/qt4/. */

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

/* Join a result's items with single spaces (nodeset members via their
 * string values; scalar results via result_string). */
std::string eval_items(LeptrisDocument doc, const char* expr) {
    LeptrisXPathResult r = leptris_xpath_eval(doc, nullptr, expr);
    if (!r) return "(null)";
    std::string out;
    if (leptris_xpath_result_type(r) == LEPTRIS_XPATH_NODESET) {
        size_t n = leptris_xpath_result_count(r);
        for (size_t i = 0; i < n; i++) {
            if (i) out += ' ';
            const char* v = leptris_xpath_result_node_value(r, i);
            if (v) { out += v; continue; }
            LeptrisElement el = leptris_xpath_result_get(r, i);
            const char* t = el ? leptris_element_text(el) : NULL;
            out += t ? t : "";
        }
    } else {
        char* s = leptris_xpath_result_string(r);
        out = s ? s : "";
        leptris_free_string(s);
    }
    leptris_xpath_result_free(r);
    return out;
}

/* Join an xquery-evaluated result's items the same way. */
std::string join_result(LeptrisXPathResult r) {
    if (!r) return "(null)";
    std::string out;
    if (leptris_xpath_result_type(r) == LEPTRIS_XPATH_NODESET) {
        size_t n = leptris_xpath_result_count(r);
        for (size_t i = 0; i < n; i++) {
            if (i) out += ' ';
            const char* v = leptris_xpath_result_node_value(r, i);
            if (v) { out += v; continue; }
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

/* ---------- numeric literals (4.0 §4.3.1.1) ---------- */

TEST(XPath40Literal, HexBinaryAndUnderscores) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_string(doc, "0xff"), "255");
    EXPECT_EQ(eval_string(doc, "0x00"), "0");
    EXPECT_EQ(eval_string(doc, "0xFFFFFFFF = 4294967295"), "true");
    EXPECT_EQ(eval_string(doc, "0xFFFF_ffff = 4294967295"), "true");
    EXPECT_EQ(eval_string(doc, "0xcafe_babe = 3405691582"), "true");
    EXPECT_EQ(eval_string(doc, "0xCafe_Babe = 0xcafebabe"), "true");
    EXPECT_EQ(eval_string(doc, "0xff"), "255");
    EXPECT_EQ(eval_string(doc, "0xffff - 0xfffe"), "1");
    EXPECT_EQ(eval_string(doc, "0b101"), "5");
    EXPECT_EQ(eval_string(doc, "0b1111_1111"), "255");
    EXPECT_EQ(eval_string(doc, "1_000_000"), "1000000");
    EXPECT_EQ(eval_string(doc, "1_0__0__0_0__0__0"), "1000000");
    EXPECT_EQ(eval_string(doc, "1_000.000_001"), "1000.000001");
    EXPECT_EQ(eval_string(doc, "1.000_001e0_2"), "100.0001");
    EXPECT_EQ(eval_string(doc, "(0x10 + 0b10) * 2"), "36");
    /* hex/binary literals are integers (not xs:double) */
    EXPECT_EQ(eval_string(doc, "string(0x10)"), "16");
    leptris_document_free(doc);
}

TEST(XPath40Literal, InvalidSeparatorAndDigitErrors) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_TRUE(eval_fails(doc, "0x"));
    EXPECT_TRUE(eval_fails(doc, "0x_ff"));
    EXPECT_TRUE(eval_fails(doc, "0xff_"));
    EXPECT_TRUE(eval_fails(doc, "0b_010_101"));
    EXPECT_TRUE(eval_fails(doc, "0b010_101_"));
    EXPECT_TRUE(eval_fails(doc, "0b1212121"));
    EXPECT_TRUE(eval_fails(doc, "0x123456789abcdefg"));
    EXPECT_TRUE(eval_fails(doc, "123._256"));
    EXPECT_TRUE(eval_fails(doc, "123.256e_04"));
    EXPECT_TRUE(eval_fails(doc, "0.001_e-3"));
    EXPECT_TRUE(eval_fails(doc, "123_ + 234_"));
    EXPECT_TRUE(eval_fails(doc, "0xaa.0xaa"));
    EXPECT_TRUE(eval_fails(doc, ".0xaa"));
    EXPECT_TRUE(eval_fails(doc, "0.0xaa"));
    EXPECT_TRUE(eval_fails(doc, "1xffff"));
    /* named function reference arity: hex/binary tokens are not
     * IntegerLiteral (fn:true#0x0 is a syntax error) */
    EXPECT_TRUE(eval_fails(doc, "fn:true#0x0()"));
    leptris_document_free(doc);
}

/* ---------- braced `if` (4.0 §4.11: BracedAction) ---------- */

TEST(XPath40BracedIf, Basic) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_string(doc, "string(if (true()) { 'yes' })"), "yes");
    /* false condition: the implicit else arm is the empty sequence */
    EXPECT_EQ(eval_string(doc, "string(if (false()) { 'yes' })"), "");
    EXPECT_EQ(eval_string(doc, "count(if (false()) { 'yes' })"), "0");
    EXPECT_EQ(eval_string(doc, "string(if (count(//a) = 2) { //b })"), "beta");
    /* nested braced ifs, and braced if in then/else branches */
    EXPECT_EQ(eval_string(doc,
        "string(if (2 gt 1) then if (3 gt 2) { 'a' } else 'b')"), "a");
    EXPECT_EQ(eval_string(doc,
        "string(if (2 gt 1) then 'a' else if (3 gt 2) { 'b' })"), "a");
    EXPECT_EQ(eval_string(doc,
        "string(if (1 gt 2) then 'a' else if (3 gt 2) { 'b' })"), "b");
    /* EnclosedExpr with no content expression is () */
    EXPECT_EQ(eval_string(doc, "string(if (true()) { })"), "");
    /* the 4.0 brace map constructor {} may sit in an else arm */
    EXPECT_EQ(eval_string(doc, "string(if (2 gt 1) then if (3 gt 2) { 23 } else {})"),
              "23");
    leptris_document_free(doc);
}

TEST(XPath40BracedIf, ElseAfterBracedActionIsSyntaxError) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_TRUE(eval_fails(doc, "if (true()) { 12 } else { 42 }"));
    EXPECT_TRUE(eval_fails(doc, "if (true()) { 12 } else 42"));
    EXPECT_TRUE(eval_fails(doc, "if (true()) { 12 } else if (true()) { 42 }"));
    EXPECT_TRUE(eval_fails(doc, "if (true()) then { 12 } else 42"));
    /* unbraced form unchanged */
    EXPECT_EQ(eval_string(doc, "string(if (1 = 1) then 't' else 'f')"), "t");
    EXPECT_EQ(eval_string(doc, "string(if (1 = 2) then 't' else 'f')"), "f");
    leptris_document_free(doc);
}

TEST(XPath40BracedIf, MathEWithBracedAction) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    const char* q =
        "declare namespace math='http://www.w3.org/2005/xpath-functions/math';"
        " if (math:pi() lt 4) then if (math:e() gt 2) { 23 } else {}";
    LeptrisXQuery xq = leptris_xquery_parse(q, std::strlen(q));
    ASSERT_NE(xq, nullptr);
    LeptrisXPathResult r = leptris_xquery_eval(xq, doc, nullptr);
    ASSERT_NE(r, nullptr);
    char* s = leptris_xpath_result_string(r);
    EXPECT_EQ(std::string(s ? s : ""), "23");
    leptris_free_string(s);
    leptris_xpath_result_free(r);
    leptris_xquery_free(xq);
    leptris_document_free(doc);
}

/* ---------- brace map constructor (`map` keyword omitted) ---------- */

TEST(XPath40MapCtor, KeywordOmitted) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_string(doc, "{ 'a': 1 }?a"), "1");
    EXPECT_EQ(eval_string(doc, "{ 'a': 1, 'b': 2 }?b"), "2");
    leptris_document_free(doc);
}

/* ---------- mapping arrow `=!>` ---------- */

TEST(XPath40MappingArrow, PerItemApplication) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_string(doc, "string-join((1, 2, 3) =!> string(), ' ')"),
              "1 2 3");
    /* avg applied per item: each item averages to itself */
    EXPECT_EQ(eval_string(doc, "string-join((1, 2, 3) =!> avg(), ' ')"),
              "1 2 3");
    EXPECT_EQ(eval_string(doc, "string-join((0 to 5) =!> fn { . + 1 }(), ' ')"),
              "1 2 3 4 5 6");
    EXPECT_EQ(eval_string(doc, "'abc' =!> upper-case()"), "ABC");
    EXPECT_EQ(eval_string(doc, "string-join(('no', 'yes') =!> identity(), ' ')"),
              "no yes");
    EXPECT_EQ(eval_string(doc, "string(('no', 'yes') =!> identity() => count())"),
              "2");
    /* map/reduce chain from the spec examples */
    EXPECT_EQ(eval_string(doc,
        "string-join('The cat sat' => tokenize() =!> concat('.')"
        " =!> upper-case(), ' ')"), "THE. CAT. SAT.");
    EXPECT_EQ(eval_string(doc,
        "(1 to 9) =!> count() => count()"), "9");
    EXPECT_EQ(eval_string(doc,
        "(1 to 9) => count() =!> count()"), "1");
    leptris_document_free(doc);
}

TEST(XPath40MappingArrow, PrecedenceAndUnary) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    /* arrow binds tighter than comparison: 2 > (3 =!> f()) */
    EXPECT_EQ(eval_string(doc, "2 > 3 =!> function { 1 }()"), "true");
    EXPECT_EQ(eval_string(doc, "-1=!>function{.*.}()"), "1");
    EXPECT_EQ(eval_string(doc, "-5 =!> abs()"), "5");
    /* focus function call as arrow target (RestrictedDynamicCall) */
    EXPECT_EQ(eval_string(doc, "4.54 =!> fn($x){$x+1}() =!> ceiling()"), "6");
    leptris_document_free(doc);
}

/* ---------- focus functions `fn { … }` / `function { … }` ---------- */

TEST(XPath40FocusFunction, Basic) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    const char* q1 = "let $f := fn { . + 1 } return $f(4)";
    LeptrisXQuery xq = leptris_xquery_parse(q1, std::strlen(q1));
    ASSERT_NE(xq, nullptr);
    LeptrisXPathResult r = leptris_xquery_eval(xq, doc, nullptr);
    ASSERT_NE(r, nullptr);
    char* s = leptris_xpath_result_string(r);
    EXPECT_EQ(std::string(s ? s : ""), "5");
    leptris_free_string(s);
    leptris_xpath_result_free(r);
    leptris_xquery_free(xq);

    EXPECT_EQ(eval_string(doc, "fn { . }(5)"), "5");
    EXPECT_EQ(eval_string(doc, "function { . * 2 }(21)"), "42");
    const char* q2 = "let $f := fn{ distinct-values(.) }"
                     " return $f(('x', 'r', 'x', 'j'))";
    xq = leptris_xquery_parse(q2, std::strlen(q2));
    ASSERT_NE(xq, nullptr);
    r = leptris_xquery_eval(xq, doc, nullptr);
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(join_result(r), "x r j");
    leptris_xpath_result_free(r);
    leptris_xquery_free(xq);
    leptris_document_free(doc);
}

TEST(XPath40FocusFunction, ArityAndEmptyBody) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    /* a focus function takes exactly one argument; two is a type error */
    EXPECT_TRUE(eval_fails(doc, "fn { . }(1, 2)"));
    EXPECT_TRUE(eval_fails(doc, "fn { . }()"));
    /* empty body: () */
    EXPECT_EQ(eval_string(doc, "count(fn { }(3))"), "0");
    /* position()/last() see the fixed focus 1/1 inside the body */
    EXPECT_EQ(eval_items(doc, "fn { position(), last() }(('a','b','c'))"),
              "1 1");
    EXPECT_EQ(eval_string(doc, "fn { count(.) }((1, 2, 3))"), "3");
    EXPECT_EQ(eval_string(doc, "fn { count(.) }(())"), "0");
    EXPECT_EQ(eval_string(doc, "fn { fn { . * 2 }(. + 1) }(1)"), "4");
    leptris_document_free(doc);
}

/* ---------- pipeline operator `->` ---------- */

TEST(XPath40Pipeline, ContextValueBinding) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_string(doc, "23 -> ."), "23");
    EXPECT_EQ(eval_string(doc, "string-join((23, 24) -> ., ' ')"), "23 24");
    EXPECT_EQ(eval_string(doc, "count(() -> .)"), "0");
    EXPECT_EQ(eval_string(doc, "count(() -> name())"), "1");
    /* fixed focus: position/last are 1/1 */
    EXPECT_EQ(eval_string(doc, "(1, 2, 3) -> position()"), "1");
    EXPECT_EQ(eval_string(doc, "(1, 2, 3) -> last()"), "1");
    /* precedence: pipeline tighter than cast, looser than => */
    EXPECT_EQ(eval_string(doc, "-3 -> abs(.) cast as xs:string"), "3");
    EXPECT_EQ(eval_string(doc,
        "-1 => abs() -> string() => string-length()"), "1");
    EXPECT_EQ(eval_string(doc,
        "(1, 2, 3) -> data() -> string-join(.) -> string-length(.)"), "3");
    EXPECT_EQ(eval_string(doc, "5 -> (1, 2, .) -> sum(.)"), "8");
    EXPECT_EQ(eval_string(doc,
        "string-join((1, 2) ! (((10, 20) -> sum(.)) + .), ' ')"), "31 32");
    EXPECT_EQ(eval_string(doc,
        "string-join((1 to 5)[. -> . mod 2 = 0], ' ')"), "2 4");
    EXPECT_EQ(eval_string(doc,
        "string-join((1, 2) -> . ! (. * 2), ' ')"), "2 4");
    leptris_document_free(doc);
}

TEST(XPath40Pipeline, PathsAndFunctionsOverContextValue) {
    LeptrisDocument doc = parse(
        "<a><b id='1'/><b id='2'/><b id='3'/></a>");
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_string(doc, "string-join(//b -> @id -> data(), ' ')"),
              "1 2 3");
    /* multi-item context value: name() has no context item (XPTY0004) */
    EXPECT_TRUE(eval_fails(doc, "//b -> name()"));
    /* empty context value: name() is the zero-length string */
    EXPECT_EQ(eval_string(doc, "string-join(//c -> name(), ' ')"), "");
    leptris_document_free(doc);
}

/* ---------- F&O 4.0 function family (QT4 P2, #2612) ---------- */

TEST(XPath40Functions, FootTrunk) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_items(doc, "foot((1, 2, 3))"), "3");
    EXPECT_EQ(eval_items(doc, "foot(())"), "");
    EXPECT_EQ(eval_items(doc, "trunk((1, 2, 3))"), "1 2");
    EXPECT_EQ(eval_items(doc, "trunk(1 to 4)"), "1 2 3");
    EXPECT_EQ(eval_string(doc, "count(trunk('a'))"), "0");
    /* node identity survives foot() */
    EXPECT_EQ(eval_string(doc, "(foot(//a) is (//a)[last()])"), "true");
    leptris_document_free(doc);
}

TEST(XPath40Functions, Characters) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_items(doc, "characters('UP')"), "U P");
    EXPECT_EQ(eval_items(doc, "characters('')"), "");
    EXPECT_EQ(eval_items(doc, "characters(())"), "");
    EXPECT_EQ(eval_string(doc, "count(characters('äöüẞ'))"), "4");
    EXPECT_EQ(eval_string(doc, "subsequence(characters('இ௵'), 2)"), "௵");
    EXPECT_TRUE(eval_fails(doc, "characters(1)"));
    leptris_document_free(doc);
}

TEST(XPath40Functions, IsNaN) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_string(doc, "is-NaN(number('NaN'))"), "true");
    EXPECT_EQ(eval_string(doc, "is-NaN(xs:float('NaN'))"), "true");
    EXPECT_EQ(eval_string(doc, "is-NaN(23)"), "false");
    EXPECT_EQ(eval_string(doc, "is-NaN('xyz')"), "false");
    EXPECT_EQ(eval_string(doc, "is-NaN([number('NaN')])"), "true");
    EXPECT_TRUE(eval_fails(doc, "is-NaN(())"));
    EXPECT_TRUE(eval_fails(doc, "is-NaN((1, 2))"));
    leptris_document_free(doc);
}

TEST(XPath40Functions, DecodeFromUri) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_string(doc, "decode-from-uri('A%42%20C')"), "AB C");
    EXPECT_EQ(eval_string(doc, "decode-from-uri('+')"), "+");
    EXPECT_EQ(eval_string(doc, "decode-from-uri('%F0%9F%92%A1')"),
              "\xF0\x9F\x92\xA1");
    /* malformed escapes emit U+FFFD and consume up to two bytes */
    EXPECT_EQ(eval_string(doc, "decode-from-uri('%XX')"),
              "\xEF\xBF\xBD");
    EXPECT_EQ(eval_string(doc, "decode-from-uri('%XX!')"),
              "\xEF\xBF\xBD!");
    EXPECT_EQ(eval_string(doc, "decode-from-uri('%00')"),
              "\xEF\xBF\xBD");
    leptris_document_free(doc);
}

TEST(XPath40Functions, ParseInteger) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_string(doc, "parse-integer('1_234')"), "1234");
    EXPECT_EQ(eval_string(doc, "parse-integer(' +1234 ')"), "1234");
    EXPECT_EQ(eval_string(doc, "parse-integer('-fffff', 16)"), "-1048575");
    EXPECT_EQ(eval_string(doc, "parse-integer(' 10 ', 2)"), "2");
    EXPECT_EQ(eval_items(doc, "parse-integer(())"), "");
    EXPECT_TRUE(eval_fails(doc, "parse-integer('1.234')"));
    EXPECT_TRUE(eval_fails(doc, "parse-integer('+-1234')"));
    EXPECT_TRUE(eval_fails(doc, "parse-integer('42', 42)"));
    leptris_document_free(doc);
}

TEST(XPath40Functions, SequenceOps) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_items(doc, "insert-separator((1, 2), 'a')"), "1 a 2");
    EXPECT_EQ(eval_items(doc, "insert-separator((1, 2), ('a', 'b'))"),
              "1 a b 2");
    EXPECT_EQ(eval_items(doc, "insert-separator((), 'a')"), "");
    EXPECT_EQ(eval_items(doc, "insert-separator(1, 'a')"), "1");
    EXPECT_EQ(eval_items(doc, "replicate(('a', 'b'), 2)"), "a b a b");
    EXPECT_EQ(eval_string(doc, "count(replicate('a', 3))"), "3");
    EXPECT_EQ(eval_items(doc, "replicate((), 5)"), "");
    EXPECT_TRUE(eval_fails(doc, "replicate('a', -3)"));
    EXPECT_EQ(eval_items(doc, "items-at(('a', 'b', 'c'), (3, 1))"), "c a");
    EXPECT_EQ(eval_items(doc, "items-at(('a', 'b', 'c'), 2 to 9)"), "b c");
    EXPECT_EQ(eval_items(doc, "items-at(('a', 'b'), (2, 2, 2))"), "b b b");
    leptris_document_free(doc);
}

TEST(XPath40Functions, HigherOrder) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_items(doc, "take-while(1 to 5, function($x){$x lt 3})"),
              "1 2");
    EXPECT_EQ(eval_items(doc, "take-while(1 to 5, fn($it, $pos){$pos le 2})"),
              "1 2");
    EXPECT_EQ(eval_items(doc, "index-where(1 to 6, function($x){$x mod 2 = 0})"),
              "2 4 6");
    EXPECT_EQ(eval_string(doc,
        "count(partition((1, 2, 3, 4), function($s, $n){count($s) = 2}))"),
        "2");
    EXPECT_EQ(eval_string(doc,
        "count(partition((1, 2, 3), function($s, $n){true()}))"), "3");
    leptris_document_free(doc);
}

TEST(XPath40Functions, AllEqualAllDifferent) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_string(doc, "all-equal((1, 1.0, 1e0))"), "true");
    EXPECT_EQ(eval_string(doc, "all-equal((1, '1'))"), "false");
    EXPECT_EQ(eval_string(doc, "all-equal(())"), "true");
    EXPECT_EQ(eval_string(doc, "all-equal([1, 1])"), "true");
    EXPECT_EQ(eval_string(doc, "all-equal([1, 2])"), "false");
    EXPECT_EQ(eval_string(doc, "all-different((1, 2, 3))"), "true");
    EXPECT_EQ(eval_string(doc, "all-different((1, 1))"), "false");
    EXPECT_EQ(eval_string(doc,
        "all-different((xs:float('1.2'), xs:double('1.2')))"), "true");
    EXPECT_EQ(eval_string(doc,
        "all-equal(('A', 'a'), 'http://www.w3.org/2005/xpath-functions/"
        "collation/html-ascii-case-insensitive')"), "true");
    leptris_document_free(doc);
}

TEST(XPath40Functions, Slice) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_items(doc, "slice(('a', 'b', 'c', 'd', 'e'), 2, 4)"),
              "b c d");
    EXPECT_EQ(eval_items(doc, "slice(('a', 'b', 'c', 'd', 'e'), 4, 2)"),
              "d c b");
    EXPECT_EQ(eval_items(doc, "slice(('a', 'b', 'c'), -1)"), "c");
    EXPECT_EQ(eval_items(doc, "slice(('a', 'b', 'c', 'd'), (), (), -1)"),
              "d c b a");
    EXPECT_EQ(eval_items(doc, "slice(('a', 'b', 'c', 'd'), 2, -2)"), "b c");
    EXPECT_EQ(eval_items(doc, "slice(())"), "");
    EXPECT_EQ(eval_string(doc, "count(slice((1 to 1000), 1001))"), "1");
    leptris_document_free(doc);
}

TEST(XPath40Functions, TrimSpace) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_string(doc, "trim-space(' abc ')"), "abc");
    EXPECT_EQ(eval_string(doc, "trim-space(())"), "");
    EXPECT_EQ(eval_string(doc, "trim-space(12)"), "12");
    EXPECT_EQ(eval_string(doc, "trim-space(' abc ', {'side':'start'})"), "abc ");
    EXPECT_EQ(eval_string(doc, "trim-space(' abc ', {'side':'end'})"), " abc");
    EXPECT_EQ(eval_string(doc, "trim-space([ ' a ' ])"), "a");
    EXPECT_TRUE(eval_fails(doc, "trim-space(('a', 'b'))"));
    EXPECT_TRUE(eval_fails(doc, "trim-space('abc', {'side':'middle'})"));
    EXPECT_EQ(eval_string(doc, "' abc ' ! trim-space()"), "abc");
    leptris_document_free(doc);
}

TEST(XPath40Functions, DistinctOrderedNodes) {
    LeptrisDocument doc = parse("<x><a/><b/><c/></x>");
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_string(doc,
        "string-join(distinct-ordered-nodes((//c, //a, //b, //a)) ! local-name(), ' ')"),
        "a b c");
    EXPECT_EQ(eval_items(doc, "distinct-ordered-nodes(())"), "");
    EXPECT_TRUE(eval_fails(doc, "distinct-ordered-nodes(42)"));
    leptris_document_free(doc);
}

/* XPath 4.0 keyword arguments (§4.1): `name := ExprSingle` arguments
 * are canonicalised onto the callee's parameter positions; omitted
 * parameters take their default (empty sequence, or the context item
 * for fn:trim-space's $value). */
TEST(XPath40KeywordArgs, StaticCallReordering) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_items(doc, "slice(('a','b','c','d','e'), start := 3)"),
              "c d e");
    EXPECT_EQ(eval_items(doc,
        "slice(('a','b','c','d','e'), end := 2)"), "a b");
    EXPECT_EQ(eval_items(doc,
        "slice(('a','b','c','d','e'), start := 2, end := 4)"), "b c d");
    EXPECT_EQ(eval_items(doc,
        "('a','b','c','d','e') => slice(step := -1)"), "e d c b a");
    EXPECT_EQ(eval_items(doc, "() => slice(step := -1)"), "");
    EXPECT_EQ(eval_items(doc, "slice((), start := 1)"), "");
    EXPECT_EQ(eval_string(doc,
        "trim-space(' abc ', options := {'side':'start'})"), "abc ");
    EXPECT_EQ(eval_string(doc, "' abc ' ! trim-space(options := {'side':'end'})"),
              " abc");
    EXPECT_EQ(eval_string(doc, "all-equal(('A', 'B'), collation := ())"),
              "false");
    EXPECT_EQ(eval_string(doc, "all-different(('A', 'B'), collation := ())"),
              "true");
    EXPECT_EQ(eval_string(doc,
        "all-equal(('A', 'a'), collation := 'http://www.w3.org/2005/xpath-functions/collation/html-ascii-case-insensitive')"),
        "true");
    leptris_document_free(doc);
}

TEST(XPath40KeywordArgs, Errors) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_TRUE(eval_fails(doc, "slice(('a','b'), bogus := 1)"));
    EXPECT_TRUE(eval_fails(doc, "slice(('a','b'), 1, start := 2)"));
    EXPECT_TRUE(eval_fails(doc, "slice(('a','b'), start := 1, start := 2)"));
    EXPECT_TRUE(eval_fails(doc, "all-equal(collation := ())"));
    leptris_document_free(doc);
}

/* Partial application `?` placeholders: positional holes, keyword-
 * argument holes, and holes inside arrow targets desugar to an inline
 * function over the hole parameters. */
TEST(XPath40PartialApplication, HolesWithKeywordArgs) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_string(doc,
        "let $trim := fn:trim-space(?, options := {'side':'both'}) "
        "return $trim('  abc  ')"), "abc");
    EXPECT_EQ(eval_items(doc,
        "let $s := fn:slice(?, 2, 2) return $s(('a','b','c'))"), "b");
    EXPECT_EQ(eval_items(doc,
        "let $f := fn:slice#2 return $f(('a','b','c'), 2)"), "b c");
    leptris_document_free(doc);
}

/* XPath 4.0 EQName `Q{uri}local` (#2612): lexed whole as a QName
 * (braced URI literal) and resolved to the registry function name. */
TEST(XPath40EQName, FunctionCalls) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_string(doc,
        "Q{http://www.w3.org/2005/xpath-functions}contains('abc', 'b')"),
        "true");
    EXPECT_EQ(eval_string(doc,
        "round(Q{http://www.w3.org/2005/xpath-functions/math}pi(), 4)"),
        "3.1416");
    EXPECT_EQ(eval_items(doc,
        "(1, 4, 9) =!> Q{http://www.w3.org/2005/xpath-functions/math}sqrt()"),
        "1 2 3");
    EXPECT_EQ(eval_string(doc,
        "Q{http://www.w3.org/2005/xpath-functions}string-length('abc')"),
        "3");
    EXPECT_TRUE(eval_fails(doc,
        "Q{http://example.com/ns}unknown()"));
    leptris_document_free(doc);
}

/* F&O 4.0 fn:duplicate-values (#2612): the distinct items occurring
 * more than once; numeric promotion / NaN = NaN; optional collation;
 * function items rejected (FOTY0013); large sequences via the
 * canonical-key buckets. */
TEST(XPath40Functions, DuplicateValues) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_items(doc, "duplicate-values((1, 2, 1, 1))"), "1");
    EXPECT_EQ(eval_items(doc, "duplicate-values((1, 1.0e0))"), "1");
    EXPECT_EQ(eval_items(doc,
        "duplicate-values(('a', 'b', 'a', 'c', 'b'))"), "a b");
    EXPECT_EQ(eval_items(doc, "duplicate-values(())"), "");
    EXPECT_EQ(eval_items(doc,
        "duplicate-values((xs:float('NaN'), xs:double('NaN')))"), "NaN");
    EXPECT_EQ(eval_items(doc,
        "duplicate-values(('A', 'a', 'B'), collation := "
        "'http://www.w3.org/2005/xpath-functions/collation/"
        "html-ascii-case-insensitive')"), "A");
    EXPECT_EQ(eval_items(doc,
        "count(duplicate-values((1 to 400, 200 to 500)))"), "201");
    EXPECT_TRUE(eval_fails(doc, "duplicate-values((1, true#0))"));
    EXPECT_TRUE(eval_fails(doc,
        "duplicate-values(('a'), "
        "'http://www.example.com/COLLATION/NOT/SUPPORTED')"));
    EXPECT_TRUE(eval_fails(doc, "duplicate-values()"));
    EXPECT_TRUE(eval_fails(doc, "duplicate-values((1), (), ())"));
    leptris_document_free(doc);
}

/* fn:sort orders typed numeric items by value (20 < 100), not by their
 * atomized string spelling. */
TEST(XPath40Functions, SortNumericOrder) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_items(doc, "sort((20, 5, 100))"), "5 20 100");
    EXPECT_EQ(eval_items(doc, "sort((1 to 3, 100))"), "1 2 3 100");
    EXPECT_EQ(eval_items(doc, "sort(('b', 'a'))"), "a b");
    leptris_document_free(doc);
}

/* F&O 4.0 subsequence family (#2612): contains/starts-with/ends-with
 * anchored/unanchored subsequence match; deep-equal default compare
 * (exact numerics, NaN = NaN, timezone-normalized dateTime); optional
 * 2-argument comparator (boolean required, arity/type errors); empty
 * pattern. */
TEST(XPath40Functions, SubsequenceFamily) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_string(doc, "contains-subsequence(1 to 29, 18 to 23)"),
              "true");
    EXPECT_EQ(eval_string(doc, "contains-subsequence(1 to 29, 18 to 30)"),
              "false");
    EXPECT_EQ(eval_string(doc, "contains-subsequence(1 to 29, ())"), "true");
    EXPECT_EQ(eval_string(doc, "contains-subsequence((), 1 to 29)"), "false");
    EXPECT_EQ(eval_string(doc, "contains-subsequence((), ())"), "true");
    EXPECT_EQ(eval_string(doc,
        "contains-subsequence(number('NaN'), number('NaN'))"), "true");
    EXPECT_EQ(eval_string(doc, "contains-subsequence(1 to 10, (5e0, 6e0))"),
              "true");
    EXPECT_EQ(eval_string(doc, "starts-with-subsequence(1 to 29, 1 to 10)"),
              "true");
    EXPECT_EQ(eval_string(doc, "starts-with-subsequence(1 to 29, 2 to 10)"),
              "false");
    EXPECT_EQ(eval_string(doc, "ends-with-subsequence(1 to 29, 18 to 29)"),
              "true");
    EXPECT_EQ(eval_string(doc, "ends-with-subsequence(1 to 10, 1 to 20)"),
              "false");
    EXPECT_EQ(eval_string(doc,
        "contains-subsequence(1 to 100, 290 to 295, "
        "function($x, $y){$x mod 100 = $y mod 100})"), "true");
    EXPECT_EQ(eval_string(doc,
        "contains-subsequence(('Alpha','Beta','Gamma','Delta'), ('B','G'), "
        "fn:starts-with#2)"), "true");
    EXPECT_EQ(eval_string(doc, "contains-subsequence(1 to 3, 2, ())"),
              "true");
    EXPECT_TRUE(eval_fails(doc,
        "contains-subsequence(-10 to 10, -10 to 10, "
        "function($x, $y, $z){$x eq $y})"));
    EXPECT_TRUE(eval_fails(doc,
        "contains-subsequence(-10 to 10, -10 to 10, "
        "function($x, $y){if ($x eq $y) then 1 else 0})"));
    EXPECT_EQ(eval_string(doc,
        "contains-subsequence((xs:dateTime('2022-10-27T12:00:00Z'), 'x'), "
        "xs:dateTime('2022-10-27T13:00:00+01:00'))"), "true");
    leptris_document_free(doc);
}

/* F&O 4.0 fn:char (#2612): numeric code points, HTML5 named character
 * references, invalid code points / unknown names. */
TEST(XPath40Functions, Char) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_string(doc, "char(60)"), "<");
    EXPECT_EQ(eval_string(doc, "char('lt')"), "<");
    EXPECT_EQ(eval_string(doc, "string-to-codepoints(char('nbsp'))"), "160");
    EXPECT_EQ(eval_items(doc, "string-to-codepoints(char('NotEqualTilde'))"),
              "8770 824");
    EXPECT_EQ(eval_string(doc, "char(0x10FFFF) = codepoints-to-string(1114111)"),
              "true");
    EXPECT_TRUE(eval_fails(doc, "char(0)"));
    EXPECT_TRUE(eval_fails(doc, "char(-1)"));
    EXPECT_TRUE(eval_fails(doc, "char(0xD800)"));
    EXPECT_TRUE(eval_fails(doc, "char(1114112)"));
    EXPECT_TRUE(eval_fails(doc, "char('Unknown')"));
    EXPECT_TRUE(eval_fails(doc, "char('NBSP')"));
    EXPECT_TRUE(eval_fails(doc, "char(())"));
    EXPECT_TRUE(eval_fails(doc, "char(('lt', 'gt'))"));
    leptris_document_free(doc);
}

/* F&O 4.0 fn:highest / fn:lowest (#2612): items whose key equals the
 * max/min key in input order; optional $collation and $key function
 * item; exact numeric key order; FOTY0013/XPTY0004/FOCH0002 errors;
 * node keys atomized as untypedAtomic cast to double. */
TEST(XPath40Functions, HighestLowest) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_items(doc, "highest((1e0, 2e0))"), "2");
    EXPECT_EQ(eval_items(doc, "highest(8 to 11)"), "11");
    EXPECT_EQ(eval_items(doc, "lowest(8 to 11)"), "8");
    EXPECT_EQ(eval_items(doc, "highest(reverse(8 to 11))"), "11");
    EXPECT_EQ(eval_items(doc, "lowest(reverse(8 to 11))"), "8");
    EXPECT_EQ(eval_items(doc, "highest((8 to 11), (), string#1)"), "9");
    EXPECT_EQ(eval_items(doc, "lowest((8 to 11), (), string#1)"), "10");
    EXPECT_EQ(eval_items(doc,
        "highest((3, 2, 1), (), function($k) { true() })"), "3 2 1");
    EXPECT_EQ(eval_items(doc,
        "highest((8 to 11), (), function($k) { string-length(string($k)) })"),
        "10 11");
    EXPECT_EQ(eval_items(doc,
        "lowest(reverse(8 to 11), (), "
        "function($k) { string-length(string($k)) })"), "9 8");
    EXPECT_EQ(eval_items(doc, "highest(replicate(5, 2))"), "5 5");
    EXPECT_EQ(eval_items(doc, "lowest(replicate('a', 2))"), "a a");
    EXPECT_EQ(eval_items(doc, "highest(())"), "");
    EXPECT_EQ(eval_items(doc, "lowest(())"), "");
    EXPECT_EQ(eval_items(doc,
        "highest(('a', 'B', 'b'), "
        "'http://www.w3.org/2005/xpath-functions/collation/"
        "html-ascii-case-insensitive')"), "B b");
    EXPECT_TRUE(eval_fails(doc, "highest((1, 'x'))"));
    EXPECT_TRUE(eval_fails(doc, "highest((true#0, false#0))"));
    EXPECT_TRUE(eval_fails(doc,
        "highest(('a', 'b'), 'http://example.com/unknown-collation')"));
    EXPECT_TRUE(eval_fails(doc,
        "highest((8 to 11), (), function($a, $b) { $a eq $b })"));
    leptris_document_free(doc);
}

/* ---------- fn:op (F&O 4.0 §17.3.4): operator function items ---------- */

TEST(XPath40Functions, OpOperatorItems) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    /* arithmetic */
    EXPECT_EQ(eval_string(doc, "string(op('+')(2, 3))"), "5");
    EXPECT_EQ(eval_string(doc, "string(op('-')(10, 4))"), "6");
    EXPECT_EQ(eval_string(doc, "string(op('*')(3, 4))"), "12");
    EXPECT_EQ(eval_string(doc, "string(op('div')(9, 2))"), "4.5");
    EXPECT_EQ(eval_string(doc, "string(op('idiv')(9, 2))"), "4");
    EXPECT_EQ(eval_string(doc, "string(op('mod')(9, 4))"), "1");
    /* comparisons (value + general share the operator) */
    EXPECT_EQ(eval_string(doc, "string(op('eq')(1, 1))"), "true");
    EXPECT_EQ(eval_string(doc, "string(op('lt')(1, 2))"), "true");
    EXPECT_EQ(eval_string(doc, "string(op('=')(1, 2))"), "false");
    EXPECT_EQ(eval_string(doc, "string(op('!=')(1, 2))"), "true");
    /* arity is 2 for every permitted operator */
    EXPECT_EQ(eval_string(doc, "string(function-arity(op('+')))"), "2");
    EXPECT_EQ(eval_string(doc,
        "string(function-arity(op('otherwise')))"), "2");
    /* unknown operator / empty or untrimmed string -> XPTY0004 */
    EXPECT_TRUE(eval_fails(doc, "op('!')"));
    EXPECT_TRUE(eval_fails(doc, "op('')"));
    EXPECT_TRUE(eval_fails(doc, "op(' div ')"));
    EXPECT_TRUE(eval_fails(doc, "op('/')"));
    /* logical, string concat, otherwise, sequence construction */
    EXPECT_EQ(eval_string(doc, "string(op('and')(true(), false()))"),
              "false");
    EXPECT_EQ(eval_string(doc, "string(op('or')(true(), false()))"),
              "true");
    EXPECT_EQ(eval_string(doc, "string(op('||')('a', 'b'))"), "ab");
    EXPECT_EQ(eval_string(doc, "string(op('otherwise')((), 7))"), "7");
    EXPECT_EQ(eval_string(doc, "string(op('otherwise')(4, 7))"), "4");
    EXPECT_EQ(eval_string(doc, "string(count(op(',')(1, 2)))"), "2");
    /* node identity */
    EXPECT_EQ(eval_string(doc, "string(op('is')(//a[1], //a[1]))"), "true");
    EXPECT_EQ(eval_string(doc, "string(op('is')(//a[1], //a[2]))"), "false");
    EXPECT_EQ(eval_string(doc,
        "string(op('is-not')(//a[1], //a[2]))"), "true");
    /* higher-order callback: take-while(1 to 29, op('eq')) */
    EXPECT_EQ(eval_string(doc, "string(count(take-while(1 to 29, op('eq'))))"),
              "29");
    /* keyword argument name `operator` */
    EXPECT_EQ(eval_string(doc, "string(op(operator := '+')(1, 2))"), "3");
    /* wrong arity at dynamic call -> XPTY0004 */
    EXPECT_TRUE(eval_fails(doc, "op('+')(1)"));
    EXPECT_TRUE(eval_fails(doc, "op('+')(1, 2, 3)"));
    leptris_document_free(doc);
}

/* ---------- XQuery `declare default collation` prolog ---------- */

static std::string xq_string(LeptrisDocument doc, const std::string& q) {
    LeptrisXQuery xq = leptris_xquery_parse(q.c_str(), q.size());
    if (!xq) return "(parse-fail)";
    LeptrisXPathResult r = leptris_xquery_eval(xq, doc, nullptr);
    std::string out = join_result(r);
    if (r) leptris_xpath_result_free(r);
    leptris_xquery_free(xq);
    return out;
}

TEST(XPath40DefaultCollation, PrologDrivesFnoFunctions) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    const std::string ic =
        "http://www.w3.org/2005/xpath-functions/collation/"
        "html-ascii-case-insensitive";
    const std::string decl = "declare default collation '" + ic + "'; ";
    /* subsequence default compare honours the static default collation */
    EXPECT_EQ(xq_string(doc, decl +
        "contains-subsequence(('A','B','C','D'), ('b','c'))"), "true");
    EXPECT_EQ(xq_string(doc, decl +
        "starts-with-subsequence(('A','B'), ('a','b'))"), "true");
    EXPECT_EQ(xq_string(doc, decl +
        "ends-with-subsequence(('A','B'), ('a','b'))"), "true");
    /* without the prolog the comparison is codepoint */
    EXPECT_EQ(xq_string(doc,
        "contains-subsequence(('A','B','C','D'), ('b','c'))"), "false");
    /* highest/lowest with an empty collation argument use the default */
    EXPECT_EQ(xq_string(doc, decl + "highest(('a','B','b'))"), "B b");
    EXPECT_EQ(xq_string(doc, decl + "lowest(('a','B','b'))"), "a");
    EXPECT_EQ(xq_string(doc, "highest(('a','B','b'))"), "b");
    /* an explicit collation argument still wins */
    EXPECT_EQ(xq_string(doc, decl +
        "highest(('a','B','b'), "
        "'http://www.w3.org/2005/xpath-functions/collation/codepoint')"),
        "b");
    /* all-equal / all-different use the default too */
    EXPECT_EQ(xq_string(doc, decl + "all-equal(('abc','ABC'))"), "true");
    EXPECT_EQ(xq_string(doc, "all-equal(('abc','ABC'))"), "false");
    /* the prolog leaves default codepoint queries unchanged */
    EXPECT_EQ(xq_string(doc, "contains-subsequence(('A','B'), ('A','B'))"),
              "true");
    leptris_document_free(doc);
}

/* ---------- fn:scan (F&O 4.0) ---------- */

TEST(XPath40Functions, Scan) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    /* empty input: one array holding the zero */
    EXPECT_EQ(eval_string(doc, "count(scan((), 0, op('+')))"), "1");
    EXPECT_EQ(eval_string(doc, "string(scan((), 0, op('+'))[1]?*)"), "0");
    /* one array per item plus the initial one */
    EXPECT_EQ(eval_string(doc, "count(scan(1 to 5, 0, op('+')))"), "6");
    EXPECT_EQ(eval_string(doc, "string-join(tail(scan(1 to 5, 0, op('+'))) ! ?* ! string(), ',')"),
              "1,3,6,10,15");
    EXPECT_EQ(eval_string(doc, "string(foot(scan(1 to 5, 0, op('+')))?*)"),
              "15");
    /* two-parameter action gets (acc, item) */
    EXPECT_EQ(eval_string(doc, "string-join(scan(1 to 3, (), fn($acc, $item) { $item, $acc })[4]?* ! string(), ',')"),
              "3,2,1");
    /* three-parameter action also gets the 1-based position */
    EXPECT_EQ(eval_string(doc, "string-join(scan(('a','b','c'), (), fn($acc, $item, $pos) { $acc, $pos })[3]?* ! string(), ',')"),
              "1,2");
    /* string accumulator */
    EXPECT_EQ(eval_string(doc, "string-join(tail(scan(('usr','local','bin'), '', fn($path, $step) { $path || '/' || $step })) ! ?* ! string(), ',')"),
              "/usr,/usr/local,/usr/local/bin");
    /* the result is a sequence of arrays */
    EXPECT_EQ(eval_string(doc, "scan(1 to 3, 0, op('+')) instance of array(*)+"),
              "true");
    /* an action of the wrong arity is a type error */
    EXPECT_TRUE(eval_fails(doc, "scan(1 to 5, 0, fn($a, $b, $c, $d) { $a })"));
    /* scan-011: the action's declared parameter type is advisory, so
     * the string zero reaches `+` and yields NaN (documented exclusion) */
    EXPECT_EQ(eval_string(doc, "string(foot(scan(1 to 5, 'a', fn($acc as xs:integer, $item) { $acc + $item }))?*)"),
              "NaN");
    leptris_document_free(doc);
}

/* ---------- fn:pad-string (F&O 4.0) ---------- */

TEST(XPath40Functions, PadString) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_string(doc, "pad-string('abc', 5)"), "abc  ");
    EXPECT_EQ(eval_string(doc, "pad-string('abc', 5, ())"), "abc  ");
    EXPECT_EQ(eval_string(doc, "pad-string('abc', 5, {'side':'end'})"), "abc  ");
    EXPECT_EQ(eval_string(doc, "pad-string('abc', 5, {'side':'start'})"), "  abc");
    EXPECT_EQ(eval_string(doc, "pad-string('abc', 5, {'side':'both'})"), " abc ");
    /* side 'both': the odd extra codepoint goes to the end */
    EXPECT_EQ(eval_string(doc, "pad-string('abc', 6, {'side':'both'})"), " abc  ");
    EXPECT_EQ(eval_string(doc, "pad-string('abc', 9, {'side':'both','padding':'12'})"),
              "121abc121");
    EXPECT_EQ(eval_string(doc, "pad-string('abc', 10, {'padding':'-='})"),
              "abc-=-=-=-");
    EXPECT_EQ(eval_string(doc, "pad-string('abc', 8, {'side':'start','padding':'<>'})"),
              "<><><abc");
    /* no-op when the value is already long enough (or the length <= 0) */
    EXPECT_EQ(eval_string(doc, "pad-string('abcdef', 3)"), "abcdef");
    EXPECT_EQ(eval_string(doc, "pad-string('abc', 0)"), "abc");
    EXPECT_EQ(eval_string(doc, "pad-string('abc', -5)"), "abc");
    /* atomized value: () -> "", number / boolean / node string values */
    EXPECT_EQ(eval_string(doc, "pad-string((), 4, {'padding':'ab'})"), "abab");
    EXPECT_EQ(eval_string(doc, "pad-string(42, 6, {'padding':'0','side':'start'})"),
              "000042");
    EXPECT_EQ(eval_string(doc, "pad-string(xs:double(1.5), 6, {'padding':'0'})"),
              "1.5000");
    EXPECT_EQ(eval_string(doc, "pad-string(true(), 6, {'padding':'.'})"),
              "true..");
    EXPECT_EQ(eval_string(doc, "pad-string(//a[1], 8, {'padding':'.'})"),
              "alpha...");
    /* padding counts codepoints, not bytes */
    EXPECT_EQ(eval_string(doc, "string-join(string-to-codepoints(pad-string('ab', 4, {'padding':char(128512)})) ! string(), ',')"),
              "97,98,128512,128512");
    EXPECT_EQ(eval_string(doc, "string-join(string-to-codepoints(pad-string(char(128512), 3, {'padding':'.'})) ! string(), ',')"),
              "128512,46,46");
    /* empty padding FORG0001; unknown side XPTY0004 */
    EXPECT_TRUE(eval_fails(doc, "pad-string('abc', 6, {'padding':''})"));
    EXPECT_TRUE(eval_fails(doc, "pad-string('abc', 6, {'side':'middle'})"));
    leptris_document_free(doc);
}

/* ---------- fn:index-of-substring (F&O 4.0) ---------- */

TEST(XPath40Functions, IndexOfSubstring) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_string(doc, "string-join(index-of-substring('banana','an') ! string(), ',')"),
              "2,4");
    EXPECT_EQ(eval_string(doc, "string-join(index-of-substring('banana','a') ! string(), ',')"),
              "2,4,6");
    EXPECT_EQ(eval_string(doc, "string-join(index-of-substring('banana','ana') ! string(), ',')"),
              "2,4");
    /* overlapping occurrences count */
    EXPECT_EQ(eval_string(doc, "string-join(index-of-substring('aaaa','aa') ! string(), ',')"),
              "1,2,3");
    EXPECT_EQ(eval_string(doc, "count(index-of-substring('banana','x'))"), "0");
    EXPECT_EQ(eval_string(doc, "count(index-of-substring('banana','bananas'))"), "0");
    EXPECT_EQ(eval_string(doc, "count(index-of-substring('', 'a'))"), "0");
    EXPECT_EQ(eval_string(doc, "count(index-of-substring((), 'a'))"), "0");
    /* the empty substring matches at every position 1..len+1 */
    EXPECT_EQ(eval_string(doc, "string-join(index-of-substring('abc','') ! string(), ',')"),
              "1,2,3,4");
    EXPECT_EQ(eval_string(doc, "string-join(index-of-substring('', '') ! string(), ',')"),
              "1");
    EXPECT_EQ(eval_string(doc, "string-join(index-of-substring((), ()) ! string(), ',')"),
              "1");
    /* positions are codepoints (astral character and combining mark) */
    EXPECT_EQ(eval_string(doc, "string-join(index-of-substring(char(0x1F600) || 'a' || char(0x1F600) || 'a', 'a') ! string(), ',')"),
              "2,4");
    EXPECT_EQ(eval_string(doc, "string-join(index-of-substring('a' || char(0x301) || 'a', 'a') ! string(), ',')"),
              "1,3");
    /* case-sensitive; xs:untypedAtomic accepted; numeric input rejected */
    EXPECT_EQ(eval_string(doc, "count(index-of-substring('ABC','b'))"), "0");
    EXPECT_EQ(eval_string(doc, "string-join(index-of-substring(xs:untypedAtomic('abcab'),'b') ! string(), ',')"),
              "2,5");
    EXPECT_EQ(eval_string(doc, "index-of-substring('abc','c') instance of xs:integer+"),
              "true");
    EXPECT_EQ(eval_string(doc, "string(foot(index-of-substring('a.b.c','.')))"),
              "4");
    EXPECT_TRUE(eval_fails(doc, "index-of-substring(12321, '2')"));
    leptris_document_free(doc);
}

/* ---------- XPath 4.0 ?* wildcard lookup and unary lookup ---------- */

TEST(XPath40Lookup, WildcardAndUnary) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    /* ?* on arrays yields the members in order */
    EXPECT_EQ(eval_string(doc, "string-join(array{10,20,30}?* ! string(), ',')"),
              "10,20,30");
    /* ?* on maps yields the values */
    EXPECT_EQ(eval_string(doc, "string-join(map{'a':1,'b':2}?* ! string(), ',')"),
              "1,2");
    /* unary lookup over the context item (simple-map RHS) */
    EXPECT_EQ(eval_string(doc, "string-join((array{1,2}, array{3,4}) ! ?* ! string(), ',')"),
              "1,2,3,4");
    EXPECT_EQ(eval_string(doc, "string(map{'k':'v'} ! ?k)"), "v");
    /* ?* over a sequence of arrays joins all members */
    EXPECT_EQ(eval_string(doc, "string-join(([1,2],[3]) ! ?* ! string(), ',')"),
              "1,2,3");
    /* empty array: no members */
    EXPECT_EQ(eval_string(doc, "empty([]?*)"), "true");
    /* ?* on a non-map/array item yields the empty sequence */
    EXPECT_EQ(eval_string(doc, "empty((1,2,3) ! ?*)"), "true");
    leptris_document_free(doc);
}

/* ---------- map(*) / array(*) instance-of ---------- */

TEST(XPath40Functions, ArrayMapInstanceOf) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_string(doc, "array{1} instance of array(*)"), "true");
    EXPECT_EQ(eval_string(doc, "map{'a':1} instance of map(*)"), "true");
    EXPECT_EQ(eval_string(doc, "map{'a':1} instance of array(*)"), "false");
    EXPECT_EQ(eval_string(doc, "array{1} instance of map(*)"), "false");
    EXPECT_EQ(eval_string(doc, "scan(1 to 3, 0, op('+')) instance of array(*)+"),
              "true");
    EXPECT_EQ(eval_string(doc, "(1,2) instance of array(*)"), "false");
    leptris_document_free(doc);
}

/* ---------- focus functions through the callback channel ---------- */

TEST(XPath40Functions, FocusFunctionThroughCallback) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    /* a focus function passed to a higher-order function receives the
     * item as its context value (xpath_call_function_item FN path) */
    EXPECT_EQ(eval_string(doc, "string-join(take-while(1 to 5, fn{ . lt 3 }) ! string(), ',')"),
              "1,2");
    EXPECT_EQ(eval_string(doc, "string-join(for-each((1,2,3), fn{ . * 2 }) ! string(), ',')"),
              "2,4,6");
    EXPECT_EQ(eval_string(doc, "string-join(for-each(//a, fn{ string(.) }) ! string(), ',')"),
              "alpha,gamma");
    /* arrays as callback arguments stay arrays (item, not members) */
    EXPECT_EQ(eval_string(doc, "string-join(for-each(([1,2],[3]), fn($a){ array:size($a) }) ! string(), ',')"),
              "2,1");
    leptris_document_free(doc);
}

/* ---------- XPath 4.0 name tests: EQName Q{uri}local and *:local ---------- */

TEST(XPath40NameTests, EqNameAndStarLocalSteps) {
    LeptrisDocument doc = parse(
        "<root xmlns='urn:x' xmlns:z='urn:y'>"
        "<a/><z:item/><item/>"
        "</root>");
    ASSERT_NE(doc, nullptr);
    /* Q{uri}local matches the element's namespace URI literally,
     * whatever prefix the document spells it with. */
    EXPECT_EQ(eval_string(doc, "count(/Q{urn:x}root/Q{urn:x}a)"), "1");
    EXPECT_EQ(eval_string(doc, "count(/Q{urn:x}root/Q{urn:y}item)"), "1");
    /* Q{}local is the no-namespace test: <item/> here is in urn:x. */
    EXPECT_EQ(eval_string(doc, "count(/Q{urn:x}root/Q{}item)"), "0");
    EXPECT_EQ(eval_string(doc, "count(/Q{}root)"), "0");
    EXPECT_EQ(eval_string(doc, "name(/Q{urn:x}root/Q{urn:y}item)"), "z:item");
    /* *:local is the any-namespace wildcard for one local name. */
    EXPECT_EQ(eval_string(doc, "count(/Q{urn:x}root/*:item)"), "2");
    EXPECT_EQ(eval_string(doc, "count(//*:item)"), "2");
    EXPECT_EQ(eval_string(doc, "count(/*:root)"), "1");
    EXPECT_EQ(eval_string(doc, "count(//*:item[@id])"), "0");
    EXPECT_EQ(eval_string(doc, "count(/Q{urn:x}root/*:a)"), "1");
    /* descendant steps from a variable-bound document node */
    EXPECT_EQ(xq_string(doc,
        "let $d := . return count($d//Q{urn:y}item)"), "1");
    EXPECT_EQ(xq_string(doc,
        "let $d := . return count($d//*:item)"), "2");
    EXPECT_EQ(xq_string(doc,
        "count(/Q{urn:x}root/Q{urn:y}item)"), "1");
    leptris_document_free(doc);
}

TEST(XPath40NameTests, EqNameAndStarLocalAttributes) {
    LeptrisDocument doc = parse(
        "<r xmlns:n='urn:n' n:attr='v' attr2='w' n:other='o'/>");
    ASSERT_NE(doc, nullptr);
    /* attribute EQName tests compare the literal URI + local name */
    EXPECT_EQ(eval_string(doc, "count(/Q{}r/@Q{urn:n}attr)"), "1");
    EXPECT_EQ(eval_string(doc, "count(/Q{}r/@Q{urn:n}attr2)"), "0");
    EXPECT_EQ(eval_string(doc, "count(/Q{}r/@Q{}attr2)"), "1");
    EXPECT_EQ(eval_string(doc, "string(/Q{}r/@Q{urn:n}attr)"), "v");
    /* @*:local matches the local name in any namespace */
    EXPECT_EQ(eval_string(doc, "count(/Q{}r/@*:attr)"), "1");
    EXPECT_EQ(eval_string(doc, "count(/Q{}r/@*:other)"), "1");
    EXPECT_EQ(eval_string(doc, "string(/Q{}r/@*:other)"), "o");
    EXPECT_EQ(eval_string(doc, "count(/Q{}r/@*:missing)"), "0");
    leptris_document_free(doc);
}

/* ---------- empty computed array constructor `array { }` ---------- */

TEST(XPath40Functions, EmptyComputedArray) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    /* `array { }` with no content expressions is the empty array, not
     * an evaluation error. */
    EXPECT_EQ(eval_string(doc, "array:size(array{})"), "0");
    EXPECT_EQ(eval_string(doc, "array:size(array { })"), "0");
    EXPECT_EQ(eval_string(doc, "count(array{}?*)"), "0");
    EXPECT_EQ(eval_string(doc, "exists(array{})"), "true");
    EXPECT_EQ(eval_string(doc, "string-join(array{}?* ! string(), ',')"), "");
    EXPECT_EQ(xq_string(doc, "array:size(array{})"), "0");
    EXPECT_EQ(xq_string(doc, "let $a := array{} return array:size($a)"), "0");
    EXPECT_EQ(xq_string(doc,
        "let $a := array{} return count(($a?*, 1))"), "1");
    leptris_document_free(doc);
}

/* ---------- fn:sort and the default collation prolog ---------- */

TEST(XPath40DefaultCollation, SortHonoursDefaultCollation) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    const std::string ic =
        "http://www.w3.org/2005/xpath-functions/collation/"
        "html-ascii-case-insensitive";
    const std::string decl = "declare default collation '" + ic + "'; ";
    /* codepoint order: B < a < b */
    EXPECT_EQ(xq_string(doc,
        "string-join(sort(('a','B','b')) ! string(), ',')"), "B,a,b");
    /* case-insensitive default: a < B? no — ascii-ci folds case, so
     * 'a' vs 'B' compares a<b (a stays before B) and B == b (stable) */
    EXPECT_EQ(xq_string(doc, decl +
        "string-join(sort(('a','B','b')) ! string(), ',')"), "a,B,b");
    /* explicit collation argument still overrides the default */
    EXPECT_EQ(xq_string(doc, decl +
        "string-join(sort(('a','B','b'), (), "
        "'http://www.w3.org/2005/xpath-functions/collation/codepoint')"
        " ! string(), ',')"), "B,a,b");
    /* key function: keys compare under the default collation too */
    EXPECT_EQ(xq_string(doc, decl +
        "string-join(sort(('a','B','b'), string#1) ! string(), ',')"),
        "a,B,b");
    leptris_document_free(doc);
}

/* ---------- slice 11 engine fixes ---------- */

TEST(XPath40EngineFixes, RootAndDataOverFlworBoundNode) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    /* A FLWOR tuple rebind used to mark the bound variable's nodeset
     * as synthetic-text-owned, so fn:root() rejected `root($x)` and
     * data() refused real element nodes (trans-closure-003/004). */
    EXPECT_EQ(xq_string(doc, "let $x := /root/a return count(root($x))"),
              "1");
    EXPECT_EQ(xq_string(doc,
        "string-join(for $x in /root/a return string(count(root($x))), ',')"),
        "1,1");
    EXPECT_EQ(xq_string(doc,
        "string-join(for $x in /root/a return string(data($x)), ',')"),
        "alpha,gamma");
    EXPECT_EQ(eval_string(doc, "string(data(/root/a[1]))"), "alpha");
    EXPECT_EQ(eval_string(doc, "count(data(/root/*))"), "3");
    leptris_document_free(doc);
}

TEST(XPath40EngineFixes, ParenthesizedAndDynamicCallPathSteps) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    /* XPath 2.0+ StepExpr ::= PostfixExpr: `//(a|b)[pred]` and a
     * dynamic call `$fn(.)` as path steps keep node identity through
     * the per-item map (trans-closure-004, trans-closure-003a). */
    EXPECT_EQ(eval_string(doc, "count(/root/(a|b))"), "3");
    EXPECT_EQ(eval_string(doc, "count(/root//(a|b))"), "3");
    EXPECT_EQ(eval_string(doc, "string-join(/root/(a|b) ! string(), ',')"),
              "alpha,beta,gamma");
    EXPECT_EQ(eval_string(doc,
        "string-join(/root//(a|b)[@id='3'] ! string(), ',')"), "gamma");
    EXPECT_EQ(eval_string(doc,
        "let $step := function($n){ $n/self::a } "
        "return count(/root/a/$step(.))"), "2");
    EXPECT_EQ(eval_string(doc,
        "let $step := function($n){ $n/parent::root/b } "
        "return count(/root/a/$step(.))"), "2");
    leptris_document_free(doc);
}

TEST(XPath40EngineFixes, AnnotatedDeclaredFunctionAndClarkQNameLookup) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    /* `declare %private function …` annotations are skipped, and the
     * Clark-form xs:QName ('{fn-uri}abs') resolves in
     * fn:function-lookup (MappingArrow-114). */
    EXPECT_EQ(xq_string(doc,
        "declare %private function local:sq($n as xs:integer) "
        "as xs:integer { $n * $n }; local:sq(7)"), "49");
    EXPECT_EQ(xq_string(doc,
        "(function-lookup(xs:QName('fn:abs'), 1))(-3)"), "3");
    EXPECT_EQ(xq_string(doc,
        "string-join(((-3, 3) =!> "
        "(function-lookup(xs:QName('fn:abs'), 1))()) ! string(), ',')"),
        "3,3");
    leptris_document_free(doc);
}

/* ---------- sequence-valued map entries (#2612 slice 13) ---------- */

TEST(XPath40Maps, SequenceValuedEntries) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    /* multi-item value: map:get returns the items as a sequence */
    EXPECT_EQ(eval_items(doc, "map:get(map { 'k': (1, 2, 3) }, 'k')"),
              "1 2 3");
    EXPECT_EQ(eval_string(doc,
        "count(map:get(map { 'k': (1, 2, 3) }, 'k'))"), "3");
    /* empty-sequence value is distinct from the empty string */
    EXPECT_EQ(eval_string(doc, "count(map:get(map { 'k': () }, 'k'))"),
              "0");
    EXPECT_EQ(eval_string(doc, "empty(map:get(map { 'k': () }, 'k'))"),
              "true");
    EXPECT_EQ(eval_string(doc,
        "map:get(map { 'k': '' }, 'k') eq ''"), "true");
    /* single item unchanged */
    EXPECT_EQ(eval_string(doc, "string(map:get(map { 'k': 'v' }, 'k'))"),
              "v");
    EXPECT_EQ(eval_string(doc, "map:size(map { 'k': (1, 2) })"), "1");
    /* lookup operator returns the sequence */
    EXPECT_EQ(eval_items(doc, "(map { 'k': ('a', 'b') })?k"), "a b");
    EXPECT_EQ(eval_string(doc, "count((map { 'k': () })?k)"), "0");
    /* round-trips through map:put / map:entry */
    EXPECT_EQ(eval_items(doc,
        "map:get(map:put(map {}, 'k', (10, 20)), 'k')"), "10 20");
    EXPECT_EQ(eval_items(doc,
        "map:get(map:entry('k', ('x', 'y')), 'k')"), "x y");
    EXPECT_EQ(eval_string(doc, "map:contains(map:entry('k', ()), 'k')"),
              "true");
    EXPECT_EQ(eval_string(doc,
        "map:contains(map:entry('k', ()), 'other')"), "false");
    EXPECT_EQ(eval_string(doc, "map:contains(map { 'k': '' }, 'k')"),
              "true");
    /* deep-equal compares sequence entries canonically */
    EXPECT_EQ(eval_string(doc,
        "deep-equal(map { 'k': (1, 2) }, map { 'k': (1, 2) })"), "true");
    EXPECT_EQ(eval_string(doc,
        "deep-equal(map { 'k': (1, 2) }, map { 'k': (1) })"), "false");
    EXPECT_EQ(eval_string(doc,
        "deep-equal(map { 'k': () }, map { 'k': '' })"), "false");
    /* nested map with sequence-valued entry survives escaping */
    EXPECT_EQ(eval_items(doc,
        "map:get(map:get(map { 'm': map { 'k': ('a', 'b') } }, 'm'), "
        "'k')"), "a b");
    leptris_document_free(doc);
}

/* ---------- map-constructor carrier NUL termination ---------- */

TEST(XPath40Maps, CarrierTerminatedAtEntryBoundaries) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    /* 4-byte header + \x02 + 50-char key + \x01 + 8-char value = 64
     * bytes: the first entry fills the grown carrier exactly.  The
     * duplicate-key scan for the next entry walks the previous
     * entry's value until a NUL; without a terminator at each entry
     * boundary it read uninitialized heap / past the allocation
     * (ASAN heap-buffer-overflow; GCC PGO read a stray \x02 and raised
     * a false XQDY0137). */
    const std::string key50(50, 'k');
    const std::string map_expr = "map { '" + key50 + "': '12345678', "
                                 "'a': 2, 'b': 3 }";
    EXPECT_EQ(eval_string(doc, ("map:size(" + map_expr + ")").c_str()),
              "3");
    EXPECT_EQ(eval_string(doc,
        ("string(map:get(" + map_expr + ", 'a'))").c_str()), "2");
    /* A carrier-filling first entry still participates in duplicate
     * key detection for the following entry. */
    EXPECT_TRUE(eval_fails(doc,
        "map:size(map { 'a': '12345678', 'a': 2 })"));
    EXPECT_TRUE(eval_fails(doc,
        ("map:size(map { '" + key50 + "': '12345678', '" + key50 +
         "': 2 })").c_str()));
    leptris_document_free(doc);
}

/* ---------- slice 14: atomic-filter focus, XQuery general
 * comparisons, PI/comment node constructors, XPath 4.0 *-or-self
 * axes ---------- */

TEST(XPath40EngineFixes, FilterFocusOnSingleAtomicItem) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    /* A filter over a single atomic item binds `.` to the atom
     * (synthetic atomic carrier): `1[. = 1]`, `'a'[. = 'a']`. */
    EXPECT_EQ(eval_items(doc, "1[. = 1]"), "1");
    EXPECT_EQ(eval_items(doc, "1[. = 2]"), "");
    EXPECT_EQ(eval_string(doc, "'a'[. = 'a']"), "a");
    EXPECT_EQ(eval_string(doc, "'a'[. = 'b']"), "");
    EXPECT_EQ(eval_items(doc, "(1)[. + 1 = 2]"), "1");
    EXPECT_EQ(eval_string(doc, "'ab'[string-length(.) = 2]"), "ab");
    EXPECT_EQ(xq_string(doc, "insert-separator(1[. = 1], '-')"), "1");
    leptris_document_free(doc);
}

TEST(XPath40EngineFixes, XqueryGeneralComparisonNodeVsString) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    /* XQuery general comparison: a node's untypedAtomic value against
     * an xs:string compares as strings (codepoint), not numerically. */
    EXPECT_EQ(xq_string(doc,
        "string-join(('a','b')[. < 'c'], ' ')"), "a b");
    EXPECT_EQ(xq_string(doc,
        "string-join(('b','a')[. > 'a'], ' ')"), "b");
    EXPECT_EQ(xq_string(doc, "parse-xml('<a>a</a>')/a < 'c'"), "true");
    EXPECT_EQ(xq_string(doc, "parse-xml('<a>a</a>')/a < '0'"), "false");
    /* typed numeric sequence items still compare numerically */
    EXPECT_EQ(xq_string(doc,
        "string-join((1,2)[. > 1] ! string(), ' ')"), "2");
    EXPECT_EQ(xq_string(doc, "1[. = <_>1</_>]"), "1");
    leptris_document_free(doc);
}

TEST(XPath40EngineFixes, ProcessingInstructionAndCommentCtorsAreNodes) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    /* The computed PI/comment constructors yield real nodes: string
     * value = PI data / comment content; characters() sees the data. */
    EXPECT_EQ(xq_string(doc, "string(<?_ UP?>)"), "UP");
    EXPECT_EQ(xq_string(doc,
        "string-join(characters(<?_ UP?>) ! string(), '')"), "UP");
    EXPECT_EQ(xq_string(doc, "string-join(characters(<?_ ABC?>), ',')"),
              "A,B,C");
    EXPECT_EQ(xq_string(doc, "string(comment { 'hello' })"), "hello");
    EXPECT_EQ(xq_string(doc,
        "let $p := processing-instruction target { 'data' } "
        "return count($p/self::processing-instruction())"), "1");
    EXPECT_EQ(xq_string(doc,
        "deep-equal(<?a b?>, <?a b?>) and not(deep-equal(<?a b?>, <?a c?>))"),
        "true");
    leptris_document_free(doc);
}

TEST(XPath40EngineFixes, OrSelfAxesXPath40) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    /* XPath 4.0 axes: the step result is in document order; the
     * reverse axes (preceding-or-self, preceding-sibling-or-self)
     * assign predicate proximity positions in reverse document
     * order. kXml's root children are a, b, a. */
    EXPECT_EQ(eval_string(doc,
        "string-join(/root/*[3]/preceding-sibling-or-self::* ! local-name(), ' ')"),
        "a b a");
    EXPECT_EQ(eval_string(doc,
        "string-join(/root/*[3]/preceding-sibling-or-self::*[1]/@id, ' ')"),
        "3");
    EXPECT_EQ(eval_string(doc,
        "string-join(/root/*[3]/preceding-or-self::* ! local-name(), ' ')"),
        "a b a");
    EXPECT_EQ(eval_string(doc,
        "string-join(/root/*[2]/following-sibling-or-self::* ! local-name(), ' ')"),
        "b a");
    EXPECT_EQ(eval_string(doc,
        "string-join(/root/*[2]/following-or-self::* ! local-name(), ' ')"),
        "b a");
    EXPECT_EQ(eval_string(doc,
        "count(/root/a[1]/preceding-sibling-or-self::none)"), "0");
    EXPECT_EQ(eval_string(doc,
        "string-join(/root/b/following-or-self::* ! local-name(), ' ')"),
        "b a");
    leptris_document_free(doc);
}

/* ---------- XPath 4.0 evaluation mode (LEPTRIS_XQUERY_XPATH40) ---------- */

static std::string xq40_string(LeptrisDocument doc, const std::string& q) {
    LeptrisXQuery xq = leptris_xquery_parse(q.c_str(), q.size());
    if (!xq) return "(parse-fail)";
    LeptrisXPathResult r = leptris_xquery_eval_params_ex(
        xq, doc, nullptr, nullptr, nullptr, 0,
        (unsigned)LEPTRIS_XQUERY_XPATH40);
    std::string out = join_result(r);
    if (r) leptris_xpath_result_free(r);
    leptris_xquery_free(xq);
    return out;
}

TEST(XPath40EngineFixes, XPath40NumericComparisonMode) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    /* XPath 4.0 value comparisons are transitive: a double/float
     * operand converts to a decimal without loss of precision, so
     * 3.1 = 3.1e0 is false (3.1e0 exact is 3.1000000000000000888...). */
    EXPECT_EQ(xq40_string(doc, "string(3.1 = 3.1e0)"), "false");
    EXPECT_EQ(xq40_string(doc, "string(0.5 = 5e-1)"), "true");
    EXPECT_EQ(xq40_string(doc, "string(1 = 1e0)"), "true");
    EXPECT_EQ(xq40_string(doc,
        "string-join(index-where((1.1, 2.1, 3.1, 4.1, 1.1e0, 2.1e0, 3.1e0, "
        "4.1e0), fn{. = 3.1e0}) ! string(.), ' ')"), "7");
    /* binding through variables keeps the exact model */
    EXPECT_EQ(xq40_string(doc, "let $a := 3.1 return string($a = 3.1e0)"),
              "false");
    EXPECT_EQ(xq40_string(doc, "let $a := 3.1, $b := 3.1e0 "
                               "return string($a = $b)"), "false");
    /* legacy (no flag): the XQuery 3.1 promotion rules are unchanged */
    EXPECT_EQ(xq_string(doc, "3.1 = 3.1e0"), "true");
    EXPECT_EQ(xq_string(doc,
        "string-join(index-where((1.1, 2.1, 3.1, 4.1, 1.1e0, 2.1e0, 3.1e0, "
        "4.1e0), fn{. = 3.1e0}) ! string(.), ' ')"), "3 7");
    leptris_document_free(doc);
}

TEST(XPath40EngineFixes, ElementCtorFlattensArraysAndKeepsDocumentResults) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    /* XQuery 4.0 §4.7.3: arrays in an enclosed expression flatten
     * (adjacent atomic items join with a single space). */
    EXPECT_EQ(xq40_string(doc, "string(<g>{[1,2,3]}</g>)"), "1 2 3");
    EXPECT_EQ(xq40_string(doc,
        "let $g := <g>{ for $x in partition((1,2,3,5), "
        "fn($p,$n){$n != foot($p)+1}) return <p>{$x}</p> }</g> "
        "return string-join($g/* ! string(.), ',')"), "1 2 3,5");
    /* FLWOR returns and inline-function carriers keep element and
     * document node identity */
    EXPECT_EQ(xq40_string(doc,
        "let $d := document{<a><b/></a>} return count($d/*)"), "1");
    EXPECT_EQ(xq40_string(doc,
        "let $f := function($x){document{$x}} "
        "return count($f(<a><b/></a>)/a/b)"), "1");
    leptris_document_free(doc);
}

/* ---------- XPath 4.0 P3 item types: enum / record / choice ---------- */

TEST(XPath40Types, EnumItemType) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(xq40_string(doc,
        "string(\"c\" instance of enum(\"a\", \"b\", \"c\", \"d\"))"), "true");
    EXPECT_EQ(xq40_string(doc,
        "string(\"g\" instance of enum(\"a\", \"b\", \"c\", \"d\"))"), "false");
    EXPECT_EQ(xq40_string(doc,
        "string(\"a\" instance of enum(\"a\"))"), "true");
    EXPECT_EQ(xq40_string(doc,
        "string(\"c\" castable as enum(\"a\", \"b\", \"c\", \"d\"))"), "true");
    EXPECT_EQ(xq40_string(doc,
        "string(\"g\" castable as enum(\"a\", \"b\", \"c\", \"d\"))"), "false");
    EXPECT_EQ(xq40_string(doc,
        "\"a\" cast as enum(\"a\", \"b\", \"c\", \"d\")"), "a");
    EXPECT_EQ(xq40_string(doc,
        "string(\"a\" castable as enum())"), "(parse-fail)");
    EXPECT_EQ(xq40_string(doc,
        "string(\"z\" instance of (enum(\"a\") | enum(\"z\")))"), "true");
    EXPECT_EQ(xq40_string(doc,
        "string(\"z\" castable as (enum(\"a\") | enum(\"z\")))"), "true");
    /* atomization: a node's string value participates */
    EXPECT_EQ(xq40_string(doc,
        "string(parse-xml('<_>d</_>') cast as enum(\"a\", \"b\", \"c\", \"d\"))"),
        "d");
    leptris_document_free(doc);
}

TEST(XPath40Types, RecordItemType) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(xq40_string(doc,
        "string(map{\"x\":3, \"y\":4} instance of record(x, y))"), "true");
    EXPECT_EQ(xq40_string(doc,
        "string(map{\"x\":3, \"y\":4} instance of record(x, y, z))"), "false");
    EXPECT_EQ(xq40_string(doc,
        "string(map{\"x\":3} instance of record(x as xs:integer))"), "true");
    EXPECT_EQ(xq40_string(doc,
        "string(map{\"x\":\"three\"} instance of record(x as xs:integer))"), "false");
    EXPECT_EQ(xq40_string(doc,
        "string(map{\"name\":\"xyz\"} instance of "
        "record(name as xs:string, value as item()?))"), "true");
    EXPECT_EQ(xq40_string(doc,
        "string(map{\"name\":\"xyz\", \"value\":()} instance of "
        "record(name as xs:string, value as item()?))"), "true");
    EXPECT_EQ(xq40_string(doc,
        "string(map{\"name\":1, \"value\":(), \"extra\":3} instance of "
        "record(name as xs:string, value as item()?))"), "false");
    EXPECT_EQ(xq40_string(doc,
        "string(map{} instance of record())"), "true");
    EXPECT_EQ(xq40_string(doc,
        "string(map{\"a\":1} instance of record())"), "false");
    EXPECT_EQ(xq40_string(doc,
        "string(map{\"name\":1, \"value\":(), \"extra\":3} instance of "
        "record(name as xs:numeric, value as item()?, *))"), "(parse-fail)");
    leptris_document_free(doc);
}

TEST(XPath40Types, ChoiceItemType) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(xq40_string(doc,
        "string(2 instance of (xs:integer | xs:double | xs:string))"), "true");
    EXPECT_EQ(xq40_string(doc,
        "string(current-date() instance of (xs:hexBinary | xs:base64Binary))"),
        "false");
    EXPECT_EQ(xq40_string(doc,
        "string(\"2016-10-07\" castable as (xs:dateTime | xs:date | xs:time))"),
        "true");
    EXPECT_EQ(xq40_string(doc,
        "string(\"2016-10-07:123\" castable as (xs:dateTime | xs:date | xs:time))"),
        "false");
    EXPECT_EQ(xq40_string(doc,
        "string(2 instance of (enum(\"a\",\"b\") | xs:integer))"), "true");
    EXPECT_EQ(xq40_string(doc,
        "string(2 instance of (enum(\"a\",\"b\") | (xs:date | xs:integer)))"),
        "true");
    EXPECT_EQ(xq40_string(doc,
        "string(\"alpha\" castable as (xs:dateTime | enum(\"a\",\"b\",\"c\") | "
        "enum(\"alpha\", \"beta\", \"gamma\")))"), "true");
    EXPECT_EQ(xq40_string(doc,
        "string(\"delta\" castable as (xs:dateTime | enum(\"a\",\"b\",\"c\") | "
        "enum(\"alpha\", \"beta\", \"gamma\")))"), "false");
    leptris_document_free(doc);
}

/* XPath 4.0 FLWOR member / key / value bindings (#2612 slice 17). */
TEST(XPath40ForClauses, MemberKeyValueBindings) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(xq40_string(doc,
        "string-join(for member $m in [1,2,3] return string($m), ',')"),
        "1,2,3");
    EXPECT_EQ(xq40_string(doc,
        "string-join(for member $x at $p in [[10,20],[30]] "
        "return string($p), ',')"), "1,2");
    EXPECT_EQ(xq40_string(doc,
        "string-join(for member $x at $p in [[10,20],[30]] "
        "for member $y at $q in $x return string($q), ',')"), "1,2,1");
    EXPECT_EQ(xq40_string(doc,
        "string-join(for member $a in [[1,2],[3]] for member $b in $a "
        "return string($b), ',')"), "1,2,3");
    EXPECT_EQ(xq40_string(doc,
        "string-join(for key $k in map {'a':1,'b':2} return string($k), ',')"),
        "a,b");
    EXPECT_EQ(xq40_string(doc,
        "string-join(for value $v in map {'a':1,'b':2} return string($v), ',')"),
        "1,2");
    EXPECT_EQ(xq40_string(doc,
        "string-join(for key $k value $v in map {1:'x',2:'y'} "
        "return string($k) || string($v), ',')"), "1x,2y");
    EXPECT_EQ(xq40_string(doc,
        "string-join(for key $k value $v at $p in map {'a':'A','b':'B'} "
        "return string($p), ',')"), "1,2");
    EXPECT_EQ(xq40_string(doc,
        "string-join(for $x allowing empty in () return string(count($x)), ',')"),
        "0");
    leptris_document_free(doc);
}

/* XPath 4.0 fn:element-to-map / fn:element-to-map-plan (#2612 slice 18). */
TEST(XPath40ElementToMap, LayoutsAndTypeInference) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(xq40_string(doc,
        "deep-equal(element-to-map(parse-xml('<a/>')/a), {'a':''})"), "true");
    EXPECT_EQ(xq40_string(doc,
        "deep-equal(element-to-map("
        "parse-xml('<a xmlns=\"http://a.com/\"/>')/*), "
        "{'Q{http://a.com/}a':''})"), "true");
    EXPECT_EQ(xq40_string(doc,
        "deep-equal(element-to-map(parse-xml('<a id=\"x\">babel</a>')/a), "
        "{'a':{'@id':'x','#content':'babel'}})"), "true");
    EXPECT_EQ(xq40_string(doc,
        "deep-equal(element-to-map(parse-xml('<a x=\"1\">t<b/></a>')/a), "
        "{'a':[{'@x':1},'t',{'b':''}]})"), "true");
    EXPECT_EQ(xq40_string(doc,
        "deep-equal(element-to-map(parse-xml('<a><b/><b/><c/></a>')/a), "
        "{'a':[{'b':''},{'b':''},{'c':''}]})"), "true");
    EXPECT_EQ(xq40_string(doc,
        "deep-equal(element-to-map(parse-xml('<a><b>1</b><c>02</c></a>')/a), "
        "{'a':{'b':1,'c':'02'}})"), "true");
    EXPECT_EQ(xq40_string(doc,
        "deep-equal(element-to-map(parse-xml('<r><b/><b>x</b></r>')/r), "
        "{'r':['','x']})"), "true");
    /* document node input; empty sequence → empty sequence */
    EXPECT_EQ(xq40_string(doc,
        "deep-equal(element-to-map(parse-xml('<a/>')), {'a':''})"), "true");
    EXPECT_EQ(xq40_string(doc, "empty(element-to-map(()))"), "true");
    /* whitespace-only content is never cast */
    EXPECT_EQ(xq40_string(doc,
        "deep-equal(element-to-map(parse-xml('<a> </a>')/a, "
        "{'plan':{'a':{'layout':'simple','type':'integer'}}}), {'a':' '})"),
        "true");
    EXPECT_EQ(xq40_string(doc,
        "deep-equal(element-to-map(parse-xml('<a/>')/a, "
        "{'plan':{'a':{'layout':'simple','type':'integer'}}}), {'a':''})"),
        "true");
    leptris_document_free(doc);
}

TEST(XPath40ElementToMap, PlansAndOptions) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(xq40_string(doc,
        "deep-equal(element-to-map(parse-xml('<p>lorem</p>')/*, "
        "{'plan':{'p':{'layout':'xml'}}}), {'p':'<p>lorem</p>'})"), "true");
    /* explicit layout failure → '*' fallback; unlisted elements take '*' */
    EXPECT_EQ(xq40_string(doc,
        "deep-equal(element-to-map(parse-xml('<a id=\"3\"><b/></a>')/a, "
        "{'plan':{'a':{'layout':'empty'},'*':{'layout':'record'},"
        "'@id':{'type':'integer'}}}), {'a':{'@id':3,'b':{}}})"), "true");
    EXPECT_EQ(xq40_string(doc,
        "deep-equal(element-to-map(parse-xml('<a><b/><b/></a>')/a, "
        "{'plan':{'a':{'layout':'list','child':'b'}}}), {'a':['','']})"),
        "true");
    EXPECT_EQ(xq40_string(doc,
        "deep-equal(element-to-map(parse-xml('<a><b>x</b></a>')/a, "
        "{'plan':{'a':{'layout':'record'},'b':{'layout':'deep-skip'}}}), "
        "{'a':{}})"), "true");    /* deep-skip b leaves {'a': {}} */
    /* cast failure: FOJS0010 unless liberal */
    EXPECT_EQ(xq40_string(doc,
        "deep-equal(element-to-map(parse-xml('<a>x</a>')/a, "
        "{'plan':{'a':{'layout':'simple','type':'integer'}},"
        "'liberal':true()}), {'a':'x'})"), "true");
    EXPECT_EQ(xq40_string(doc,
        "deep-equal(element-to-map(parse-xml('<a b=\"10\"/>')/a, "
        "{'plan':{'@b':{'type':'integer'}}}), {'a':{'@b':10}})"), "true");
    /* options: escape-names, attribute-marker, content-key, name-format */
    EXPECT_EQ(xq40_string(doc,
        "deep-equal(element-to-map("
        "parse-xml('<first_x0020_name>Jane</first_x0020_name>')/*, "
        "{'escape-names':true()}), {'first name':'Jane'})"), "true");
    EXPECT_EQ(xq40_string(doc,
        "deep-equal(element-to-map("
        "parse-xml('<a xmlns=\"http://a.com/\" b=\"BBB\"/>')/*, "
        "{'attribute-marker':'%%'}), "
        "{'Q{http://a.com/}a':{'%%b':'BBB'}})"), "true");
    EXPECT_EQ(xq40_string(doc,
        "deep-equal(element-to-map(parse-xml('<a id=\"zz\">babel</a>')/a, "
        "{'content-key':'%content'}), {'a':{'@id':'zz','%content':'babel'}})"),
        "true");
    EXPECT_EQ(xq40_string(doc,
        "deep-equal(element-to-map(parse-xml('<a id=\"zz\">babel</a>')/a, "
        "{'content-key':'@id'}), {'a':{'@id':'zz','#@id':'babel'}})"), "true");
    EXPECT_EQ(xq40_string(doc,
        "deep-equal(element-to-map(parse-xml('<p:a xmlns:p=\"http://u\"/>')/*, "
        "{'name-format':'local'}), {'a':''})"), "true");
    EXPECT_EQ(xq40_string(doc,
        "deep-equal(element-to-map(parse-xml('<p:a xmlns:p=\"http://u\"/>')/*, "
        "{'name-format':'lexical'}), {'p:a':''})"), "true");
    /* plan generated from the corpus */
    EXPECT_EQ(xq40_string(doc,
        "let $in := parse-xml('<a><b>3</b><b>4</b></a>') "
        "return deep-equal(element-to-map($in/a, "
        "{'plan':element-to-map-plan($in)}), {'a':[3,4]})"), "true");
    /* plan defects are XPTY0004 → no result (FOJS0010 for the cast) */
    EXPECT_EQ(xq40_string(doc,
        "string(element-to-map(parse-xml('<a>x</a>')/a, "
        "{'plan':{'a':{'layout':'dramatic'}}}))"), "(null)");
    EXPECT_EQ(xq40_string(doc,
        "string(element-to-map(parse-xml('<a>x</a>')/a, "
        "{'plan':{'a':{'layout':'record','type':'string'}}}))"), "(null)");
    EXPECT_EQ(xq40_string(doc,
        "string(element-to-map(parse-xml('<a>x</a>')/a, "
        "{'plan':{'a':{'layout':'simple','type':'integer'}}}))"), "(null)");
    leptris_document_free(doc);
}

/* Slice 19: byte-stuffed nested aggregate carriers, fold accumulators
 * keeping array/map items, XPath 4.0 lookup over sequences, numeric-
 * sequence predicates and map:merge options. */
TEST(XPath40Carriers, Slice19Fixes) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    /* four-deep nested map values round-trip */
    EXPECT_EQ(xq40_string(doc,
        "let $m := map{'a': map{'b': map{'c': map{'d': 1}}}} "
        "return string($m?a?b?c?d)"), "1");
    EXPECT_EQ(xq40_string(doc,
        "deep-equal(map{'a': map{'b': map{'c': map{'d': 1}}}}, "
        "map{'a': map{'b': map{'c': map{'d': 1}}}})"), "true");
    /* fold-left accumulator keeps array/map carriers as items */
    EXPECT_EQ(xq40_string(doc,
        "string-join(for $a in fold-left((1,2), (), "
        "function($p, $n) { ($p, [$n]) }) "
        "return string-join($a?*, ','), '|')"), "1|2");
    /* lookup over a non-singleton sequence maps over each item */
    EXPECT_EQ(xq40_string(doc,
        "string-join(((map{'k':1}, map{'k':2})?k) ! string(.), ',')"),
        "1,2");
    /* XPath 4.0 §4.2.2: xs:numeric+ predicate selects positions */
    EXPECT_EQ(xq40_string(doc,
        "string-join(((1,2,3,4,5)[2 to 4]) ! string(.), ',')"), "2,3,4");
    /* map:merge options form */
    EXPECT_EQ(xq40_string(doc,
        "deep-equal(map:merge((map{'a':1}, map{'a':2}), "
        "{'duplicates':'combine'}), map{'a':(1,2)})"), "true");
    EXPECT_EQ(xq40_string(doc,
        "deep-equal(map:merge((map{'a':1}, map{'a':2})), map{'a':1})"),
        "true");
    EXPECT_EQ(xq40_string(doc,
        "deep-equal(map:merge((map{'a':1}, map{'a':2}), "
        "{'duplicates':'use-last'}), map{'a':2})"), "true");
    EXPECT_EQ(xq40_string(doc,
        "string(map:merge((map{'a':1}, map{'a':2}), "
        "{'duplicates':'reject'}))"), "(null)");
    EXPECT_EQ(xq40_string(doc,
        "string(map:merge((map{'a':1}), {'duplicates':'bogus'}))"),
        "(null)");
    leptris_document_free(doc);
}

/* Slice 20: parent axis of the root element yields the document node;
 * mixed owned/borrowed synthetic sequence members keep their values
 * (`(., 9)` in a simple map or FLWOR return); arithmetic on arrays/
 * maps raises XPTY0004; FLWOR `as node()` rejects an atomic binding. */
TEST(XPath40FlworAndSeq, Slice20Fixes) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    /* ".." on the root element is parent::node() — the DOCUMENT node:
     * one parent, whose child axis is the root again; the element
     * wildcard parent::* does not match it. */
    EXPECT_EQ(xq40_string(doc,
        "let $d := parse-xml('<a><b><c/></b></a>') return ("
        "count($d/*/..) = 1 and "
        "count(($d/*/..)/*) = 1 and "
        "count($d/*/parent::*) = 0 and "
        "count($d/*/parent::node()) = 1 and "
        "count($d/*/.. ! (. instance of node())) = 1)"), "true");
    /* the document node's string value concatenates descendant text */
    EXPECT_EQ(xq40_string(doc,
        "let $d := parse-xml('<a><b>x</b>y</a>') return string($d/*/..)"),
        "xy");
    /* mixed owned + borrowed synthetic members: the `.` items (numbers
     * in the simple-map input) survive next to the synthesized scalar */
    EXPECT_EQ(xq40_string(doc,
        "string-join(((1,2,3) ! (., 9)) ! string(.) ! (if (. = 9) then 'n' "
        "else .), ',')"), "1,n,2,n,3,n");
    EXPECT_EQ(xq40_string(doc, "count((1,2,3) ! (., 9))"), "6");
    EXPECT_EQ(xq40_string(doc,
        "string-join((((generate(0, fn{.+2}) ! (., .+1)) => subsequence(1, 9)) "
        "! string(.)), ',')"), "0,1,2,3,4,5,6,7,8");
    /* FLWOR return: a kept document node does not drop its atomic
     * siblings (`. , 9` -> a document node + "9" per tuple) */
    EXPECT_EQ(xq40_string(doc,
        "count((for $x in (1,2,3) return (., 9)))"), "6");
    EXPECT_EQ(xq40_string(doc,
        "count((for $x in (1,2,3) return (., 9))[. = 9])"), "3");
    EXPECT_EQ(xq40_string(doc,
        "string-join((for $x in (1,2,3) return (., 9)) ! "
        "(if (. = 9) then 'n' else 'd'), ',')"), "d,n,d,n,d,n");
    /* arithmetic on arrays/maps is a type error, not NaN */
    EXPECT_EQ(xq40_string(doc, "string([1,2,3] + 1)"), "(null)");
    EXPECT_EQ(xq40_string(doc, "string(map{'a':1} * 2)"), "(null)");
    /* FLWOR `as node()` rejects an atomic binding (the map key/value
     * carriers are atomics — map values hold markup, not nodes) */
    EXPECT_EQ(xq40_string(doc,
        "for key $k as node() in map{1:'a', 2:'b'} return $k"), "(null)");
    EXPECT_EQ(xq40_string(doc,
        "for value $v as node() in map{'a':1,'b':2} return $v"), "(null)");
    EXPECT_EQ(xq40_string(doc,
        "for value $v as node() in map{'a': <e/>, 'b': <f/>} "
        "return local-name($v)"), "(null)");
    leptris_document_free(doc);
}

/* Slice 21: F&O 4.0 string-search functions fn:substring-before-last /
 * fn:substring-after-last (collation-aware: explicit 3rd URI, the
 * default collation, html-ascii-case-insensitive, unicode-case-
 * insensitive and UCA via fn:collation($options)), plus the F&O 4.0
 * higher-order loop family fn:drop-while / fn:while-do / fn:do-until
 * and fn:void. */
TEST(XPath40Functions, SubstringBeforeAfterLast) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_string(doc, "substring-before-last('a/b/c', '/')"), "a/b");
    EXPECT_EQ(eval_string(doc, "substring-before-last('tattoo', 't')"), "tat");
    EXPECT_EQ(eval_string(doc, "substring-before-last('aaa', 'aa')"), "a");
    EXPECT_EQ(eval_string(doc, "substring-before-last('abcabc', 'abc')"),
              "abc");
    EXPECT_EQ(eval_string(doc, "substring-before-last('abc', 'x')"), "");
    EXPECT_EQ(eval_string(doc, "substring-before-last('abc', '')"), "abc");
    EXPECT_EQ(eval_string(doc, "substring-before-last('abc', ())"), "abc");
    EXPECT_EQ(eval_string(doc, "substring-before-last((), ())"), "");
    EXPECT_EQ(eval_string(doc, "substring-before-last('abc/', '/')"), "abc");
    EXPECT_EQ(eval_string(doc, "substring-before-last('.abc', '.')"), "");
    EXPECT_EQ(eval_string(doc, "substring-after-last('a/b/c', '/')"), "c");
    EXPECT_EQ(eval_string(doc, "substring-after-last('archive.tar.gz', '.')"),
              "gz");
    EXPECT_EQ(eval_string(doc, "substring-after-last('aaa', 'aa')"), "");
    EXPECT_EQ(eval_string(doc, "substring-after-last('abcabcd', 'abc')"), "d");
    EXPECT_EQ(eval_string(doc, "substring-after-last('abc', '')"), "");
    EXPECT_EQ(eval_string(doc, "substring-after-last('abc', ())"), "");
    EXPECT_EQ(eval_string(doc, "substring-after-last('abc/', '/')"), "");
    EXPECT_EQ(eval_string(doc, "substring-after-last('/abc', '/')"), "abc");
    /* strict xs:string? arguments: numeric atomics are XPTY0004 */
    EXPECT_TRUE(eval_fails(doc, "substring-before-last(12321, '2')"));
    EXPECT_TRUE(eval_fails(doc, "substring-after-last(12321, '2')"));
    /* explicit 3-arg collation URIs */
    EXPECT_EQ(eval_string(doc,
        "substring-before-last('A-b-B-c', 'b', 'http://www.w3.org/2005/"
        "xpath-functions/collation/html-ascii-case-insensitive')"), "A-b-");
    EXPECT_EQ(eval_string(doc,
        "substring-before-last('A-b-B-c', 'b', "
        "'http://www.w3.org/2005/xpath-functions/collation/codepoint')"),
        "A-");
    EXPECT_EQ(eval_string(doc,
        "substring-before-last('aXbxc', 'X', 'http://www.w3.org/2005/"
        "xpath-functions/collation/unicode-case-insensitive')"), "aXb");
    EXPECT_EQ(eval_string(doc,
        "substring-after-last('A-b-B-c', 'b', 'http://www.w3.org/2005/"
        "xpath-functions/collation/html-ascii-case-insensitive')"), "-c");
    EXPECT_EQ(eval_string(doc,
        "substring-after-last('A-b-B-c', 'b', "
        "'http://www.w3.org/2005/xpath-functions/collation/codepoint')"),
        "-B-c");
    EXPECT_EQ(eval_string(doc,
        "substring-after-last('aXbxc', 'X', 'http://www.w3.org/2005/"
        "xpath-functions/collation/unicode-case-insensitive')"), "c");
    EXPECT_TRUE(eval_fails(doc,
        "substring-before-last('abc', 'b', 'http://www.example.com/unknown')"));
    EXPECT_TRUE(eval_fails(doc,
        "substring-after-last('abc', 'b', 'http://www.example.com/unknown')"));
    /* UCA alternate=blanked (explicit URI and fn:collation(map)) */
    EXPECT_EQ(eval_string(doc,
        "substring-before-last('a-a-a-ab', 'aa', 'http://www.w3.org/2013/"
        "collation/UCA?lang=en;alternate=blanked')"), "a-a-");
    EXPECT_EQ(eval_string(doc,
        "substring-after-last('a-a-a-ab', 'aa', 'http://www.w3.org/2013/"
        "collation/UCA?lang=en;alternate=blanked')"), "b");
    EXPECT_EQ(eval_string(doc,
        "substring-before-last('P-bQ-bR-bS-bT-b', '-b', "
        "collation({'lang':'en', 'alternate':'blanked'}))"),
        "P-bQ-bR-bS-bT-");
    EXPECT_EQ(eval_string(doc,
        "substring-after-last('P-bQ-bR-bS-bT-b-Z', '-b-', "
        "collation({'lang':'en', 'alternate':'blanked'}))"), "-Z");
    EXPECT_EQ(eval_string(doc,
        "contains(collation({'lang':'en', 'alternate':'blanked'}), "
        "'alternate=blanked')"), "true");
    /* the default collation declared in an XQuery prolog applies to the
     * 2-argument forms */
    EXPECT_EQ(xq40_string(doc,
        "declare default collation 'http://www.w3.org/2005/xpath-functions/"
        "collation/html-ascii-case-insensitive'; "
        "substring-before-last('A-b-B-c', 'b')"), "A-b-");
    EXPECT_EQ(xq40_string(doc,
        "declare default collation 'http://www.w3.org/2005/xpath-functions/"
        "collation/html-ascii-case-insensitive'; "
        "substring-after-last('A-b-B-c', 'b')"), "-c");
    leptris_document_free(doc);
}

TEST(XPath40Functions, DropWhileWhileDoDoUntilVoid) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    /* drop-while drops the longest prefix whose predicate is true */
    EXPECT_EQ(eval_items(doc, "drop-while((1, 5, 2, 6), fn{ . lt 4 })"),
              "5 2 6");
    EXPECT_EQ(eval_items(doc, "drop-while((1, 2, 3), fn{ . gt 100 })"),
              "1 2 3");
    EXPECT_EQ(eval_items(doc, "drop-while((), true#0)"), "");
    EXPECT_EQ(eval_items(doc, "drop-while((1, 2, 3), fn{ () })"), "1 2 3");
    EXPECT_EQ(eval_items(doc,
        "drop-while((10, 11, 12, 13, 14), fn($num, $pos) { $pos lt 3 })"),
        "12 13 14");
    EXPECT_TRUE(eval_fails(doc, "drop-while((1, 2), fn{ . })"));
    EXPECT_TRUE(eval_fails(doc, "drop-while((1, 2), fn($a, $b, $c){true()})"));
    EXPECT_TRUE(eval_fails(doc, "drop-while((1, 2), ())"));
    /* while-do: predicate(value, position) until false/empty */
    EXPECT_EQ(eval_items(doc,
        "while-do(1, fn($x) { $x lt 4 }, fn($x) { $x + 1 })"), "4");
    EXPECT_EQ(eval_items(doc,
        "while-do(1, not#1, function($_) { error() })"), "1");
    EXPECT_EQ(eval_items(doc,
        "while-do((1, 2), fn($x, $p) { $p lt 2 }, identity#1)"), "1 2");
    EXPECT_EQ(eval_items(doc,
        "while-do(1, fn($_, $p) { $p le 5 }, op('*'))"), "120");
    EXPECT_EQ(eval_items(doc,
        "while-do(1, fn($x) { if ($x lt 4) then true() else () }, "
        "fn($x) { $x + 1 })"), "4");
    EXPECT_EQ(eval_items(doc,
        "while-do(1, fn($x) { () }, fn($x) { error() })"), "1");
    EXPECT_TRUE(eval_fails(doc, "while-do(1, fn{ . }, identity#1)"));
    EXPECT_TRUE(eval_fails(doc,
        "while-do(1, fn($a, $b, $c) { true() }, identity#1)"));
    /* do-until: action first, then predicate(value, position) until true */
    EXPECT_EQ(eval_items(doc,
        "do-until(1, fn($x) { $x + 1 }, fn($x) { $x ge 10 })"), "10");
    EXPECT_EQ(eval_items(doc, "do-until(1, identity#1, exists#1)"), "1");
    EXPECT_EQ(eval_items(doc, "do-until((), string#1, exists#1)"), "");
    EXPECT_EQ(eval_items(doc,
        "do-until(1, op('*'), fn($_, $p) { $p ge 5 })"), "120");
    EXPECT_EQ(eval_items(doc,
        "do-until(1, fn($x) { $x, $x }, fn($x) { count($x) ge 3 })"),
        "1 1 1 1");
    EXPECT_EQ(eval_items(doc,
        "do-until(1, fn($x) { $x + 1 }, "
        "fn($x) { if ($x ge 4) then true() else () })"), "4");
    EXPECT_TRUE(eval_fails(doc,
        "do-until(1, identity#1, fn{ . })"));
    /* void returns the empty sequence for 0 or 1 arguments */
    EXPECT_EQ(eval_items(doc, "void('Hi there!')"), "");
    EXPECT_EQ(eval_items(doc, "void()"), "");
    EXPECT_EQ(eval_string(doc, "string(empty(void()))"), "true");
    EXPECT_EQ(eval_string(doc, "string(empty(void(1 to 3)))"), "true");
    leptris_document_free(doc);
}

/* XQuery evaluation helper: the JSON serialize tests need XQuery-only
 * syntax (let, node constructors, maps) through the shared parser. */
std::string eval_xq40(LeptrisDocument doc, const char* q) {
    LeptrisXQuery xq = leptris_xquery_parse(q, std::strlen(q));
    if (!xq) return "(parse-null)";
    LeptrisXPathResult r = leptris_xquery_eval(xq, doc, nullptr);
    leptris_xquery_free(xq);
    if (!r) return "(error)";
    char* s = leptris_xpath_result_string(r);
    std::string out = s ? s : "";
    leptris_free_string(s);
    leptris_xpath_result_free(r);
    return out;
}

/* Same as eval_xq40, joining a multi-item result sequence with single
 * spaces (join_result). */
std::string eval_xq40_items(LeptrisDocument doc, const char* q) {
    LeptrisXQuery xq = leptris_xquery_parse(q, std::strlen(q));
    if (!xq) return "(parse-null)";
    LeptrisXPathResult r = leptris_xquery_eval(xq, doc, nullptr);
    leptris_xquery_free(xq);
    if (!r) return "(error)";
    std::string out = join_result(r);
    leptris_xpath_result_free(r);
    return out;
}

/* fn:serialize with method "json" (qt4tests fn/serialize.xml
 * serialize-json-*): the JSON output method must not cast a real DOM
 * node to XPathTextNode* (write/read of a garbage `content` pointer
 * segfaulted on serialize(comment{...}, map{"method":"json"})), and
 * maps/arrays/empty sequences/nodes serialize per F&O 3.1 §14.3.3. */
TEST(XPath40Functions, SerializeJsonNodesAndAggregates) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    /* the crash: a real comment node as the JSON serialization item */
    EXPECT_EQ(eval_xq40(doc,
        "serialize(comment { ' hi ' }, map { 'method': 'json' })"),
        "\"<!-- hi -->\"");
    EXPECT_EQ(eval_xq40(doc,
        "serialize(comment { ' hello world ' }, "
        "map { 'method': 'json', 'json-node-output-method': 'xml' })"),
        "\"<!-- hello world -->\"");
    EXPECT_EQ(eval_xq40(doc,
        "serialize(processing-instruction a { 'b' }, "
        "map { 'method': 'json' })"),
        "\"<?a b?>\"");
    EXPECT_EQ(eval_xq40(doc,
        "serialize(element { 'a' } { 'b' }, map { 'method': 'json' })"),
        "\"<a>b<\\/a>\"");
    /* a comment node reached through a path (pointer carrier) */
    EXPECT_EQ(eval_xq40(doc,
        "let $e := <doc><!-- hello world --></doc> "
        "return serialize($e/comment(), map { 'method': 'json' })"),
        "\"<!-- hello world -->\"");
    /* aggregates: empty sequence -> null; maps and arrays recurse */
    EXPECT_EQ(eval_xq40(doc, "serialize((), map { 'method': 'json' })"),
              "null");
    EXPECT_EQ(eval_xq40(doc,
        "serialize(map { 'a': 1, 'b': true(), 'c': 'x' }, "
        "map { 'method': 'json' })"),
        "{\"a\":1,\"b\":true,\"c\":\"x\"}");
    EXPECT_EQ(eval_xq40(doc,
        "serialize([1, 2, [3, 4, 5], 6], map { 'method': 'json' })"),
        "[1,2,[3,4,5],6]");
    EXPECT_EQ(eval_xq40(doc, "serialize([], map { 'method': 'json' })"),
              "[]");
    /* solidus is escaped in JSON strings */
    EXPECT_EQ(eval_xq40(doc, "serialize('a/b', map { 'method': 'json' })"),
              "\"a\\/b\"");
    /* a sequence of more than one item is SERE0023 */
    EXPECT_EQ(eval_xq40(doc, "serialize(1 to 3, map { 'method': 'json' })"),
              "(error)");
    leptris_document_free(doc);
}

/* XQuery prolog `declare ordering ordered|unordered;` (XQ10+; qt4tests
 * fn/reverse.xml K2-SeqReverseFunc-6): accepted as an order-preserving
 * no-op; any other ordering value is rejected when the prolog parses. */
TEST(XPath40Prolog, DeclareOrdering) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_xq40(doc, "declare ordering unordered; "
        "string-join(reverse((1, 2)) ! string(), ',')"), "2,1");
    EXPECT_EQ(eval_xq40(doc, "declare ordering ordered; "
        "string-join(reverse((1, 2)) ! string(), ',')"), "2,1");
    EXPECT_EQ(eval_xq40(doc, "declare ordering bogus; 1"), "(parse-null)");
    leptris_document_free(doc);
}

/* XPath 4.0 method call `E =?> name(args)` (qt4tests prod/MethodCall):
 * each map item of E looks up `name` and invokes the function item
 * with the receiver map as implicit first argument; `×` is the
 * multiplication alias for `*`; postfix calls / lookups / predicates
 * bind to the result; function-item entries survive the map encoding. */
TEST(XPath40MethodCall, InvocationChainingAndPostfix) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    /* basic focus-function method with the `×` multiply alias */
    EXPECT_EQ(eval_xq40(doc,
        "let $r := {'length': 3, 'width': 2, "
        "'area': fn{ ?length × ?width }} return $r =?> area()"), "6");
    /* chained method calls through a named function reference */
    EXPECT_EQ(eval_xq40(doc,
        "let $p := {'add': map:put#3}, "
        "$m := $p =?> add('x', 3) =?> add('y', 4) => map:remove('add') "
        "return string($m?x) || ',' || string($m?y)"), "3,4");
    /* a sequence of maps maps over every item */
    EXPECT_EQ(eval_xq40(doc,
        "let $rs := ({'a': 3, 'f': fn{ ?a × ?a }}, "
        "{'a': 4, 'f': fn{ ?a × ?a }}) "
        "return string-join(($rs =?> f()) ! string(.), ',')"), "9,16");
    /* a sequence of function values in one entry */
    EXPECT_EQ(eval_xq40(doc,
        "let $r := {'a': 3, 'f': (fn{ ?a }, fn{ ?a × 2 })} "
        "return string-join(($r =?> f()) ! string(.), ',')"), "3,6");
    /* recursion through method calls on a map protocol */
    EXPECT_EQ(eval_xq40(doc,
        "let $p := {"
        "'odd': fn($m, $n) { $m =?> even($n - 1) }, "
        "'even': fn($m, $n) { $n = 0 or $m =?> odd($n - 1) }} "
        "return string($p =?> odd(3))"), "true");
    /* the argument expression sees the caller's context item */
    EXPECT_EQ(eval_xq40(doc,
        "let $r := {'h': 3, 'w': 4, 'area': fn($m) { $m?h × $m?w }, "
        "'resize': fn($m, $f) { "
        "$m => map:put('h', $m?h × $f) => map:put('w', $m?w × $f) }} "
        "return string-join((((1 to 2) ! $r =?> resize(.)) =?> area()) "
        "! string(.), ',')"), "12,48");
    /* keys constructed as xs:untypedAtomic / xs:anyURI match */
    EXPECT_EQ(eval_xq40(doc,
        "{ xs:untypedAtomic('f'): fn($m) { 1 } } =?> f()"), "1");
    EXPECT_EQ(eval_xq40(doc,
        "{ xs:anyURI('f'): fn($m) { 2 } } =?> f()"), "2");
    /* postfix call, lookup and predicate on the method result */
    EXPECT_EQ(eval_xq40(doc,
        "{ 'f': fn($m) { [10, 20] } } =?> f()(2)"), "20");
    EXPECT_EQ(eval_xq40(doc,
        "{ 'f': fn($m) { [10, 20] } } =?> f()?2"), "20");
    EXPECT_EQ(eval_xq40(doc,
        "{ 'f': fn($m) { (10, 20) } } =?> f()[2]"), "20");
    leptris_document_free(doc);
}

TEST(XPath40MethodCall, EmptyErrorsAndParseErrors) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    /* absent entry and empty receiver yield the empty sequence */
    EXPECT_EQ(eval_xq40(doc, "empty({'a': 1} =?> missing())"), "true");
    EXPECT_EQ(eval_xq40(doc, "empty(() =?> area())"), "true");
    /* non-map receiver item, non-function entry, arity mismatch */
    EXPECT_EQ(eval_xq40(doc, "[1, 2] =?> area()"), "(error)");
    EXPECT_EQ(eval_xq40(doc, "{'length': 3} =?> length()"), "(error)");
    EXPECT_EQ(eval_xq40(doc,
        "{'area': fn:contains#2} =?> area()"), "(error)");
    EXPECT_EQ(eval_xq40(doc,
        "({'f': fn($m) { 1 }}, 1) =?> f()"), "(error)");
    /* the method name must be a plain NCName (XPST0003) */
    EXPECT_EQ(eval_xq40(doc,
        "{ 'f': fn($m) { 1 } } =?> *()"), "(parse-null)");
    EXPECT_EQ(eval_xq40(doc,
        "{ 'f': fn($m) { 1 } } =?> 'f'()"), "(parse-null)");
    EXPECT_EQ(eval_xq40(doc,
        "{ 'f': fn($m) { 1 } } =?> fn:f()"), "(parse-null)");
    EXPECT_EQ(eval_xq40(doc,
        "let $f := 'f' return { 'f': fn($m) { 1 } } =?> $f()"),
        "(parse-null)");
    EXPECT_EQ(eval_xq40(doc,
        "{ 'f': fn($m, $x) { $x } } =?> f(?)"), "(parse-null)");
    leptris_document_free(doc);
}

/* Map entries holding function items round-trip: the map encoding
 * escapes closure carriers (they embed \x02/\x01 separators) so
 * map:size counts one entry and lookups return a callable item. */
TEST(XPath40MethodCall, FunctionValuesInMaps) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_xq40(doc,
        "let $m := {'f': fn($x) { $x + 1 }} return map:size($m)"), "1");
    EXPECT_EQ(eval_xq40(doc,
        "let $m := {'a': 1, 'f': fn($x) { $x + 1 }} "
        "return map:size($m)"), "2");
    EXPECT_EQ(eval_xq40(doc,
        "let $m := {'f': fn($x) { $x + 1 }} return $m?f(2)"), "3");
    EXPECT_EQ(eval_xq40(doc,
        "let $m := {'f': fn:contains#2} return function-name($m?f)"),
        "fn:contains");
    EXPECT_EQ(eval_xq40(doc, "string(4 × 5)"), "20");
    leptris_document_free(doc);
}

/* XQuery 3.0 FLWOR `count $v` clause (qt4tests prod/CountClause):
 * binds the 1-based position of the tuple in the stream produced by
 * the preceding clauses; nested loops number continuously, a `where`
 * clause renumbers the surviving tuples, `count` after `order by`
 * numbers the sorted stream, and each FLWOR execution restarts at 1. */
TEST(XPath40FlworClauses, CountClause) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    /* basic numbering */
    EXPECT_EQ(eval_xq40_items(doc,
        "for $x in 1 to 4 count $j "
        "return string($x) || ':' || string($j)"),
        "1:1 2:2 3:3 4:4");
    /* nested loops share one running counter per count clause */
    EXPECT_EQ(eval_xq40_items(doc,
        "for $x in 1 to 2 count $ix for $y in 1 to 2 count $iy "
        "return string($ix) || '/' || string($iy)"),
        "1/1 1/2 2/3 2/4");
    /* allowing empty contributes one tuple to the running count */
    EXPECT_EQ(eval_xq40_items(doc,
        "for $x in 1 to 3 count $ix "
        "for $y allowing empty in (2 to $x) count $iy "
        "return string($ix) || '/' || string($iy)"),
        "1/1 2/2 3/3 3/4");
    /* where filters in position: later clauses see surviving tuples */
    EXPECT_EQ(eval_xq40_items(doc,
        "for $x in 1 to 6 count $i where $i mod 2 = 0 "
        "return string($x)"), "2 4 6");
    EXPECT_EQ(eval_xq40_items(doc,
        "for $x in 1 to 6 count $i where $i mod 2 = 0 count $j "
        "return string($x) || ':' || string($j)"), "2:1 4:2 6:3");
    /* rebinding an existing variable name */
    EXPECT_EQ(eval_xq40_items(doc,
        "for $x in 10 to 12 let $i := $x count $i "
        "return string($i)"), "1 2 3");
    /* count after order by numbers the sorted stream */
    EXPECT_EQ(eval_xq40_items(doc,
        "for $x in (3, 1, 2) order by $x count $i "
        "return string($x) || ':' || string($i)"), "1:1 2:2 3:3");
    /* a nested FLWOR restarts numbering on every execution */
    EXPECT_EQ(eval_xq40_items(doc,
        "for $x in 1 to 2 return "
        "for $y in 1 to 2 count $i return string($i)"), "1 2 1 2");
    /* grammar: one variable name, dollar sign and name mandatory */
    EXPECT_EQ(eval_xq40(doc,
        "for $x in 1 to 2 count $i, $j return $i"), "(parse-null)");
    EXPECT_EQ(eval_xq40(doc,
        "for $x in 1 to 2 count i return $i"), "(parse-null)");
    EXPECT_EQ(eval_xq40(doc,
        "for $x in 1 to 2 count return $i"), "(parse-null)");
    leptris_document_free(doc);
}

/* XPath/XQuery 4.0 FLWOR `trace ExprSingle` clause (qt4tests
 * prod/TraceClause): the message is evaluated per tuple for its
 * effect; the result is unchanged; trace may not start a FLWOR and
 * its operand is a single ExprSingle (no top-level comma). */
TEST(XPath40FlworClauses, TraceClause) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_xq40(doc,
        "let $x := 3 trace 'x = ' || $x return $x + 1"), "4");
    EXPECT_EQ(eval_xq40(doc,
        "declare function local:f($n) { for $i in 1 to $n "
        "trace `processing {$i} of {$n}` return $i * $i }; "
        "string-join(local:f(4) ! string(.), ' ')"), "1 4 9 16");
    EXPECT_EQ(eval_xq40(doc,
        "let $x := 3, $y := 4 trace 'x = ' || $x trace 'y = ' || $y "
        "return $x + $y"), "7");
    EXPECT_EQ(eval_xq40_items(doc,
        "for $i in 1 to 20 where $i mod 5 = 0 "
        "trace `$i = {$i}` return $i + 1"), "6 11 16 21");
    /* trace is not allowed as the initial clause */
    EXPECT_EQ(eval_xq40(doc, "trace 'message' return 42"),
        "(parse-null)");
    /* the trace operand is one ExprSingle */
    EXPECT_EQ(eval_xq40(doc,
        "let $x := 3, $y := 4 trace 'x = ', $x return $x + $y"),
        "(parse-null)");
    /* count(...) function calls stay expression text */
    EXPECT_EQ(eval_xq40_items(doc,
        "for $x in 1 to 2 return string(count(($x, $x)))"), "2 2");
    leptris_document_free(doc);
}

/* F&O 4.0 fn:parts-of-dateTime (§9.6.17, qt4tests
 * fn/parts-of-dateTime.xml): decompose a Gregorian value into the
 * 7-field fn:dateTime-record (absent components are the empty
 * sequence; the record matches `instance of fn:dateTime-record`). */
TEST(XPath40DateTimeRecord, PartsOfDateTime) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_xq40_items(doc,
        "let $r := parts-of-dateTime(xs:dateTime('1999-05-31T13:20:00-05:00')) "
        "return string-join(($r?year, $r?month, $r?day, $r?hours, "
        "$r?minutes, $r?seconds, $r?timezone), ' ')"), "1999 5 31 13 20 0 -PT5H");
    EXPECT_EQ(eval_xq40(doc,
        "map:size(parts-of-dateTime(xs:dateTime('2000-06-12T13:20:00Z')))"),
        "7");
    EXPECT_EQ(eval_xq40(doc,
        "string(parts-of-dateTime(xs:dateTime('2000-06-12T13:20:00Z'))"
        "?timezone)"), "PT0S");
    /* a missing component is the empty sequence */
    EXPECT_EQ(eval_xq40(doc,
        "string(empty(parts-of-dateTime(xs:date('2026-02-21'))?timezone))"),
        "true");
    EXPECT_EQ(eval_xq40(doc,
        "string(empty(parts-of-dateTime(xs:time('13:30:04.2678'))?year))"),
        "true");
    EXPECT_EQ(eval_xq40(doc,
        "string(parts-of-dateTime(xs:time('13:30:04.2678'))?seconds)"),
        "4.2678");
    /* calendar fragments */
    EXPECT_EQ(eval_xq40(doc,
        "string(parts-of-dateTime(xs:gYearMonth('2007-05Z'))?timezone)"),
        "PT0S");
    EXPECT_EQ(eval_xq40(doc,
        "string(parts-of-dateTime(xs:gMonth('--10'))?month)"), "10");
    EXPECT_EQ(eval_xq40(doc,
        "string(parts-of-dateTime(xs:gDay('---08'))?day)"), "8");
    /* 24:00 midnight folds to 00:00:00 (dateTime rolls the date) */
    EXPECT_EQ(eval_xq40_items(doc,
        "let $r := parts-of-dateTime(xs:dateTime('1999-12-31T24:00:00')) "
        "return string-join(($r?year, $r?month, $r?day, $r?hours), ' ')"),
        "2000 1 1 0");
    EXPECT_EQ(eval_xq40(doc,
        "string(parts-of-dateTime(xs:time('24:00:00'))?hours)"), "0");
    /* the result's label matches the named record type */
    EXPECT_EQ(eval_xq40(doc,
        "string(parts-of-dateTime(xs:date('2026-09-13')) "
        "instance of fn:dateTime-record)"), "true");
    // typed components survive map lookup
    EXPECT_EQ(eval_xq40(doc,
        "string(parts-of-dateTime(xs:dateTime('1999-05-31T13:20:00-05:00'))"
        "?timezone instance of xs:dayTimeDuration)"), "true");
    // edge inputs
    EXPECT_EQ(eval_xq40(doc, "string(empty(parts-of-dateTime(())))"),
              "true");
    EXPECT_EQ(eval_xq40(doc, "parts-of-dateTime('today')"), "(error)");
    EXPECT_EQ(eval_xq40(doc,
        "parts-of-dateTime(xs:dayTimeDuration('-PT5H'))"), "(error)");
    EXPECT_EQ(eval_xq40(doc, "parts-of-dateTime()"), "(error)");
    EXPECT_EQ(eval_xq40(doc,
        "parts-of-dateTime(xs:date('1941-10-08'), xs:time('13:30:04'))"),
        "(error)");
    leptris_document_free(doc);
}

/* F&O 4.0 fn:build-dateTime (§9.4.2, qt4tests fn/build-dateTime.xml):
 * compose the components into the Gregorian datatype selected by the
 * non-empty field set; coercion rules distinguish doubles (not
 * coercible to xs:integer) from decimals (relabel when integral). */
TEST(XPath40DateTimeRecord, BuildDateTime) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    /* all seven components + timezone -> xs:dateTimeStamp lexical */
    EXPECT_EQ(eval_xq40(doc,
        "build-dateTime({'year':1999, 'month':5, 'day':31, 'hours':13, "
        "'minutes':20, 'seconds':0, "
        "'timezone':xs:dayTimeDuration('-PT5H')})"),
        "1999-05-31T13:20:00-05:00");
    /* no timezone -> xs:dateTime */
    EXPECT_EQ(eval_xq40(doc,
        "build-dateTime({'year':2000, 'month':6, 'day':12, 'hours':13, "
        "'minutes':20, 'seconds':0})"),
        "2000-06-12T13:20:00");
    /* the other seven output datatypes */
    EXPECT_EQ(eval_xq40(doc,
        "build-dateTime({'year':2026, 'month':2, 'day':21, "
        "'timezone':xs:dayTimeDuration('-PT5H')})"),
        "2026-02-21-05:00");
    EXPECT_EQ(eval_xq40(doc,
        "build-dateTime({'year':2007, "
        "'timezone':xs:dayTimeDuration('-PT2H')})"), "2007-02:00");
    EXPECT_EQ(eval_xq40(doc,
        "build-dateTime({'year':2007, 'month':5, "
        "'timezone':xs:dayTimeDuration('PT12H')})"), "2007-05+12:00");
    EXPECT_EQ(eval_xq40(doc,
        "build-dateTime({'month':10, "
        "'timezone':xs:dayTimeDuration('-PT5H30M')})"), "--10-05:30");
    EXPECT_EQ(eval_xq40(doc,
        "build-dateTime({'month':10, 'day':8, "
        "'timezone':xs:dayTimeDuration('PT5H30M')})"), "--10-08+05:30");
    EXPECT_EQ(eval_xq40(doc,
        "build-dateTime({'day':8, "
        "'timezone':xs:dayTimeDuration('PT9H')})"), "---08+09:00");
    EXPECT_EQ(eval_xq40(doc,
        "build-dateTime({'hours':13, 'minutes':30, 'seconds':4.2678})"),
        "13:30:04.2678");
    /* negative and zero years (proleptic Gregorian) */
    EXPECT_EQ(eval_xq40(doc,
        "build-dateTime({'year':-1, 'month':7, 'day':1})"), "-0001-07-01");
    EXPECT_EQ(eval_xq40(doc,
        "build-dateTime({'year':0, 'month':7, 'day':1})"), "0000-07-01");
    EXPECT_EQ(eval_xq40(doc,
        "build-dateTime({'year':10000, 'month':1, 'day':1, 'hours':0, "
        "'minutes':0, 'seconds':0})"), "10000-01-01T00:00:00");
    /* zero timezone canonicalises to Z */
    EXPECT_EQ(eval_xq40(doc,
        "build-dateTime({'year':0, 'month':1, 'day':1, "
        "'timezone':xs:duration('PT0S')})"), "0000-01-01Z");
    /* fraction formatting: decisecond, centisecond, millisecond */
    EXPECT_EQ(eval_xq40(doc,
        "build-dateTime({'hours':1, 'minutes':59, 'seconds':1.2})"),
        "01:59:01.2");
    EXPECT_EQ(eval_xq40(doc,
        "build-dateTime({'hours':1, 'minutes':59, 'seconds':1.09})"),
        "01:59:01.09");
    EXPECT_EQ(eval_xq40(doc,
        "build-dateTime({'hours':1, 'minutes':59, 'seconds':1.005})"),
        "01:59:01.005");
    /* negative zero double seconds coerces to decimal 0 */
    EXPECT_EQ(eval_xq40(doc,
        "build-dateTime({'hours':23, 'minutes':0.0, 'seconds':-0.0e0})"),
        "23:00:00");
    /* coercion: xs:decimal integral relabels to xs:integer; a double
     * is not coercible to xs:integer; a duration relabels to
     * xs:dayTimeDuration when it has no months */
    EXPECT_EQ(eval_xq40(doc, "build-dateTime({'day':31.0})"), "---31");
    EXPECT_EQ(eval_xq40(doc, "build-dateTime({'day':3.1e1})"), "(error)");
    EXPECT_EQ(eval_xq40(doc,
        "build-dateTime({'hours':8.5, 'minutes':0, 'seconds':0})"),
        "(error)");
    EXPECT_EQ(eval_xq40(doc,
        "build-dateTime({'year':1999, 'month':5, 'day':31, 'hours':13, "
        "'minutes':20, 'seconds':0, 'timezone':xs:duration('-PT5H')})"),
        "1999-05-31T13:20:00-05:00");
    /* empty sequence argument -> empty result; non-record -> error */
    EXPECT_EQ(eval_xq40(doc, "string(empty(build-dateTime(())))"), "true");
    EXPECT_EQ(eval_xq40(doc, "build-dateTime('today')"), "(error)");
    EXPECT_EQ(eval_xq40(doc, "build-dateTime()"), "(error)");
    EXPECT_EQ(eval_xq40(doc,
        "build-dateTime({'year':2007}, {'year':2007})"), "(error)");
    /* error taxonomy: field set FODT0005, component range FORG0001,
     * timezone range FODT0003, coercion XPTY0004 */
    EXPECT_EQ(eval_xq40(doc,
        "build-dateTime({'year':1970, 'day':1})"), "(error)");   /* FODT0005 */
    EXPECT_EQ(eval_xq40(doc,
        "build-dateTime({'year':1970, 'month':1, 'day':1, 'hours':(), "
        "'minutes':0, 'seconds':()})"), "(error)");               /* FODT0005 */
    EXPECT_EQ(eval_xq40(doc,
        "build-dateTime({'year':1, 'month':13, 'day':1})"), "(error)"); /* FORG0001 */
    EXPECT_EQ(eval_xq40(doc,
        "build-dateTime({'year':1913, 'month':2, 'day':29})"), "(error)");
    EXPECT_EQ(eval_xq40(doc,
        "build-dateTime({'hours':24, 'minutes':0, 'seconds':0})"),
        "(error)");
    EXPECT_EQ(eval_xq40(doc,
        "build-dateTime({'seconds':60})"), "(error)");
    EXPECT_EQ(eval_xq40(doc,
        "build-dateTime({'year':1999, 'month':5, 'day':31, 'hours':13, "
        "'minutes':20, 'seconds':0, "
        "'timezone':xs:duration('-P1DT5H')})"), "(error)");       /* FODT0003 */
    EXPECT_EQ(eval_xq40(doc,
        "build-dateTime({'year':(), 'month':(), 'day':(), 'hours':(), "
        "'minutes':(), 'seconds':(), 'timezone':xs:dayTimeDuration('PT6H')})"),
        "(error)");                                               /* FODT0005 */
    /* exact decimal lexical beyond the double carrier survives */
    EXPECT_EQ(xq40_string(doc,
        "substring(string(build-dateTime({'hours':23, 'minutes':59, "
        "'seconds':59.999999999999999999999})), 1, 12)"),
        "23:59:59.999");
    leptris_document_free(doc);
}

/* F&O 4.0 fn:atomic-equal (§2.2.1) and the parts/build round trip. */
TEST(XPath40DateTimeRecord, AtomicEqualRoundTrip) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_xq40(doc,
        "xs:dateTime('1999-05-31T13:30:04.2678') "
        "=> parts-of-dateTime() => build-dateTime() "
        "=> atomic-equal(xs:dateTime('1999-05-31T13:30:04.2678'))"),
        "true");
    EXPECT_EQ(eval_xq40(doc,
        "current-dateTime() => parts-of-dateTime() => build-dateTime() "
        "=> atomic-equal(current-dateTime())"), "true");
    EXPECT_EQ(eval_xq40(doc,
        "current-dateTime() => parts-of-dateTime() "
        "=> map:remove('timezone') => build-dateTime() "
        "=> atomic-equal(current-dateTime() "
        "=> adjust-dateTime-to-timezone(()))"), "true");
    EXPECT_EQ(eval_xq40(doc,
        "atomic-equal(xs:dateTime('1999-05-31T13:20:00-05:00'), "
        "xs:dateTime('1999-05-31T18:20:00Z'))"), "true");
    EXPECT_EQ(eval_xq40(doc,
        "atomic-equal(xs:dateTime('1999-05-31T13:20:00-05:00'), "
        "xs:dateTime('1999-05-31T13:20:00Z'))"), "false");
    EXPECT_EQ(eval_xq40(doc, "atomic-equal((), ())"), "true");
    leptris_document_free(doc);
}

/* XPath 4.0 `A but with B` record put (§4.15.4, qt4tests
 * prod/ButWithExpr.xml): record-typed LHS, map RHS, RHS-wins merge
 * with field coercion, precedence over otherwise / under treat as and
 * instance of. */
TEST(XPath40ButWith, RecordPut) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_xq40(doc,
        "(parts-of-dateTime(xs:date('2026-09-13')) "
        "but with {'year': 2027}) => build-dateTime()"), "2027-09-13");
    EXPECT_EQ(eval_xq40(doc,
        "(parts-of-dateTime(xs:date('2026-09-13')) "
        "but with {'year': 2027} but with {'month': 10}) "
        "=> build-dateTime()"), "2027-10-13");
    EXPECT_EQ(eval_xq40(doc,
        "(parts-of-dateTime(xs:date('2026-09-13')) "
        "but with {'year': 2027, 'month': 10}) => build-dateTime()"),
        "2027-10-13");
    EXPECT_EQ(eval_xq40(doc,
        "(parts-of-dateTime(xs:date('2026-09-13')) but with {}) "
        "=> build-dateTime()"), "2026-09-13");
    /* repeat wins */
    EXPECT_EQ(eval_xq40(doc,
        "(parts-of-dateTime(xs:date('2026-09-13')) "
        "but with {'year': 2027} but with {'year': 2028}) "
        "=> build-dateTime()"), "2028-09-13");
    /* value coercion: duration -> dayTimeDuration; node -> atomic */
    EXPECT_EQ(eval_xq40(doc,
        "string((parts-of-dateTime(xs:date('2026-09-13')) "
        "but with {'timezone': xs:duration('PT1H')})?timezone "
        "instance of xs:dayTimeDuration)"), "true");
    EXPECT_EQ(eval_xq40(doc,
        "string((let $tz := parse-xml('<a>PT1H</a>') return "
        "(parts-of-dateTime(xs:date('2026-09-13')) "
        "but with {'timezone': $tz}))?timezone "
        "instance of xs:dayTimeDuration)"), "true");
    /* key coercion */
    EXPECT_EQ(eval_xq40(doc,
        "let $key := parse-xml('<a>month</a>') return "
        "(parts-of-dateTime(xs:date('2026-09-13')) "
        "but with {$key: 10}) => build-dateTime()"), "2026-10-13");
    /* clearing a field */
    EXPECT_EQ(eval_xq40(doc,
        "(parts-of-dateTime(xs:dateTime('2026-09-13T10:00:00+01:00')) "
        "but with {'timezone': ()}) => build-dateTime()"),
        "2026-09-13T10:00:00");
    /* result keeps the record label */
    EXPECT_EQ(eval_xq40(doc,
        "string((parts-of-dateTime(xs:date('2026-09-13')) "
        "but with {'year': 2027}) instance of fn:dateTime-record)"),
        "true");
    /* precedence */
    EXPECT_EQ(eval_xq40(doc,
        "42 otherwise parts-of-dateTime(xs:date('2026-09-13')) "
        "but with {'year': 2027}"), "42");
    EXPECT_EQ(eval_xq40(doc,
        "(parts-of-dateTime(xs:date('2026-09-13')) treat as "
        "fn:dateTime-record but with {'year': 2027} treat as "
        "map(xs:string, xs:integer))?year"), "2027");
    EXPECT_EQ(eval_xq40(doc,
        "(parts-of-dateTime(xs:date('2026-09-13')) "
        "but with {'year': 2027} => map:put('month', 10)) "
        "=> build-dateTime()"), "2027-10-13");
    /* grammar: instance-of binds to the RHS of but with */
    EXPECT_EQ(eval_xq40(doc,
        "parts-of-dateTime(xs:date('2026-09-13')) "
        "but with {'year': 2027} instance of map(*)"), "(error)");
    EXPECT_EQ(eval_xq40(doc,
        "parts-of-dateTime(xs:date('2026-09-13')) "
        "instance of record(*) but with {'year': 2027}"), "(error)");
    EXPECT_EQ(eval_xq40(doc,
        "parts-of-dateTime(xs:date('2026-09-13')) "
        "but with {'year': 2027}?year"), "(error)");
    /* errors */
    EXPECT_EQ(eval_xq40(doc,
        "(parts-of-dateTime(xs:date('2026-09-13')) "
        "but with {'century': 19}) => build-dateTime()"), "(error)");
    EXPECT_EQ(eval_xq40(doc,
        "(parts-of-dateTime(xs:date('2026-09-13')) "
        "but with {22: 19}) => build-dateTime()"), "(error)");
    EXPECT_EQ(eval_xq40(doc,
        "(parts-of-dateTime(xs:date('2026-09-13')) "
        "but with {'year': 'nineteen-eighty-four'}) => build-dateTime()"),
        "(error)");
    EXPECT_EQ(eval_xq40(doc,
        "(parts-of-dateTime(xs:date('2026-09-13')) "
        "but with [1982, 1983]) => build-dateTime()"), "(error)");
    EXPECT_EQ(eval_xq40(doc,
        "(parts-of-dateTime(xs:date('2026-09-13')) "
        "but with ({'year': 1984}, {'month': 10})) => build-dateTime()"),
        "(error)");
    EXPECT_EQ(eval_xq40(doc,
        "(parts-of-dateTime(xs:date('2026-09-13')) but with ()) "
        "=> build-dateTime()"), "(error)");
    EXPECT_EQ(eval_xq40(doc, "{'a': 2, 'b': 3} but with {'a': 1}"),
              "(error)");
    EXPECT_EQ(eval_xq40(doc,
        "parts-of-dateTime(xs:date('2026-09-13'))[800] "
        "but with {'year': 1066}"), "(error)");
    leptris_document_free(doc);
}

/* F&O 4.0 CSV family (#2612 slice 26): fn:parse-csv, fn:csv-to-xml,
 * fn:csv-doc. */
TEST(XPath40Csv, ParseCsvAndGet) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_xq40(doc,
        "fn:parse-csv('one,two')?get(1,2)"), "two");
    EXPECT_EQ(eval_xq40(doc,
        "fn:parse-csv('one,two' || char(10) || 'three,four')?get(2,1)"),
        "three");
    /* out-of-range row / column / negative index yields "" */
    EXPECT_EQ(eval_xq40(doc,
        "fn:parse-csv('one,two')?get(3,1)"), "");
    EXPECT_EQ(eval_xq40(doc,
        "fn:parse-csv('one,two')?get(1,-1)"), "");
    /* header:true removes the first row and builds column-index */
    EXPECT_EQ(eval_xq40(doc,
        "fn:parse-csv('left,right' || char(10) || 'one,two', "
        "map{'header':true()})?get(1,'right')"), "two");
    EXPECT_EQ(eval_xq40(doc,
        "count(fn:parse-csv('left,right' || char(10) || 'one,two', "
        "map{'header':true()})?rows)"), "1");
    EXPECT_EQ(eval_xq40(doc,
        "fn:parse-csv('one,two' || char(10) || 'three,four', "
        "map{'header':true()})?get(1,'middle')"), "(error)");
    /* explicit header sequence is not trimmed */
    EXPECT_EQ(eval_xq40(doc,
        "fn:parse-csv('one,two', map{'header':(' first', 'second ')})"
        "?get(1,' first')"), "one");
    /* select-columns ordering and out-of-range empty field */
    EXPECT_EQ(eval_xq40(doc,
        "fn:parse-csv('1,2,3,4', map{'select-columns':(4,3,-1)})"
        "?get(1,1)"), "4");
    EXPECT_EQ(eval_xq40(doc,
        "fn:parse-csv('1,2,3,4', map{'select-columns':(4,3,-1)})"
        "?get(1,3)"), "");
    /* trim-whitespace: unquoted fields trimmed, quoted fields kept */
    EXPECT_EQ(eval_xq40(doc,
        "fn:parse-csv(' one,two ,\" three\",\"four \"', "
        "map{'trim-whitespace':true()})?get(1,1)"), "one");
    EXPECT_EQ(eval_xq40(doc,
        "fn:parse-csv(' one,two ,\" three\",\"four \"', "
        "map{'trim-whitespace':true()})?get(1,3)"), " three");
    /* comment lines skipped */
    EXPECT_EQ(eval_xq40(doc,
        "count(fn:parse-csv('#c' || char(10) || 'one,two', "
        "map{'comment-marker':'#'})?rows)"), "1");
    /* errors: unclosed quote, multi-char separator, unknown option */
    EXPECT_EQ(eval_xq40(doc,
        "fn:parse-csv('one,\"two')"), "(error)");
    EXPECT_EQ(eval_xq40(doc,
        "fn:parse-csv('one,two', map{'separator':'::'})"), "(error)");
    EXPECT_EQ(eval_xq40(doc,
        "fn:parse-csv('one,two', map{'row-delimiter':'|'})"), "(error)");
    EXPECT_EQ(eval_xq40(doc,
        "fn:parse-csv(())"), "");
    EXPECT_EQ(eval_xq40(doc,
        "count(fn:parse-csv('')?rows)"), "0");
    leptris_document_free(doc);
}

TEST(XPath40Csv, CsvToXmlAndDoc) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_xq40(doc,
        "name(fn:csv-to-xml('one,two')/*)"), "csv");
    EXPECT_EQ(eval_xq40(doc,
        "namespace-uri(fn:csv-to-xml('one,two')/*)"),
        "http://www.w3.org/2005/xpath-functions");
    EXPECT_EQ(eval_xq40(doc,
        "string(fn:csv-to-xml('one,two')/*/*:rows/*:row/*:field[2])"),
        "two");
    EXPECT_EQ(eval_xq40(doc,
        "string(fn:csv-to-xml('a,b' || char(10) || '1,2', "
        "map{'header':true()})/*/*:rows/*:row/*:field[@column='b'][1])"),
        "2");
    /* parentless document node */
    EXPECT_EQ(eval_xq40(doc,
        "count(fn:csv-to-xml('one')/..)"), "0");
    EXPECT_EQ(eval_xq40(doc,
        "string(fn:csv-to-xml('one') instance of "
        "document-node(element(Q{http://www.w3.org/2005/xpath-functions}csv)))"),
        "true");
    EXPECT_EQ(eval_xq40(doc,
        "string(fn:csv-to-xml('one') instance of "
        "document-node(element(Q{http://www.w3.org/2005/xpath-functions}row)))"),
        "false");
    EXPECT_EQ(eval_xq40(doc,
        "string(fn:csv-to-xml('one') instance of document-node())"), "true");
    /* invalid options propagate */
    EXPECT_EQ(eval_xq40(doc,
        "fn:csv-to-xml('one', map{'separator':'||'})"), "(error)");
    EXPECT_EQ(eval_xq40(doc,
        "fn:csv-doc('definitely-no-such-file-2612.csv')"), "(error)");
    leptris_document_free(doc);
}

TEST(XPath40Csv, ArrayJoinSubarrayRemoveAndNodeTests) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(eval_xq40(doc,
        "string-join(array:join(([1,2],[3]))?*, ',')"), "1,2,3");
    EXPECT_EQ(eval_xq40(doc,
        "string-join(array:subarray([10,20,30,40], 2, 2)?*, ',')"),
        "20,30");
    EXPECT_EQ(eval_xq40(doc,
        "string-join(array:remove([1,2,3,4], (1,3))?*, ',')"), "2,4");
    EXPECT_EQ(eval_xq40(doc,
        "string(parse-xml('<a/>') instance of document-node())"), "true");
    EXPECT_EQ(eval_xq40(doc,
        "string(parse-xml('<a/>') instance of node())"), "true");
    EXPECT_EQ(eval_xq40(doc,
        "string(parse-xml('<a/>') instance of "
        "document-node(element(a)))"), "true");
    /* unary lookup as a function-call argument (parse-csv's
     * `empty(?columns)`) parses and evaluates against the context */
    EXPECT_EQ(eval_xq40(doc,
        "let $m := map{'columns':()} return $m -> (empty(?columns))"),
        "true");
    EXPECT_EQ(eval_xq40(doc,
        "let $m := map{'a':1} return $m -> (?a = 1)"), "true");
    leptris_document_free(doc);
}

/* ---------- constructed / parsed document-node lifetime ---------- */

TEST(XPath40ResultLifetime, ConstructedAndParsedDocumentsOutliveEval) {
    LeptrisDocument doc = parse(kXml);
    ASSERT_NE(doc, nullptr);
    /* document{...}, parse-xml() and parse-xml-fragment() return nodes
     * that belong to a freshly parsed document.  Those documents must
     * outlive the public evaluation (anchored on the source document),
     * not be freed with the transient evaluation context before the
     * result is published: ASAN reported heap-use-after-free in
     * xpath_result_publish / result accessors otherwise. */
    auto returns_document_node = [&](const char* q) {
        LeptrisXQuery xq = leptris_xquery_parse(q, std::strlen(q));
        ASSERT_NE(xq, nullptr) << q;
        LeptrisXPathResult r = leptris_xquery_eval(xq, doc, nullptr);
        ASSERT_NE(r, nullptr) << q;
        EXPECT_EQ(leptris_xpath_result_type(r), LEPTRIS_XPATH_NODESET) << q;
        EXPECT_EQ(leptris_xpath_result_count(r), 1u) << q;
        leptris_xpath_result_free(r);
        leptris_xquery_free(xq);
    };
    returns_document_node("document { <r><a>x</a></r> }");
    returns_document_node("parse-xml('<a>x</a>')");
    returns_document_node("parse-xml-fragment('<a>x</a><b>y</b>')");
    /* Element nodes reached from those documents stay readable too. */
    EXPECT_EQ(eval_xq40_items(doc, "document { <r><a>x</a></r> }/r/a"),
              "x");
    EXPECT_EQ(eval_xq40_items(doc, "parse-xml('<a>x</a>')/a"), "x");
    leptris_document_free(doc);
}

}  // namespace
