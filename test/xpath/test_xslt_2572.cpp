// test/xpath/test_xslt_2572.cpp — #2572 XSLT/XPath fast-path and
// comparison-semantics specs: apply-templates select='*' direct child
// enumeration, AVT "{@attr}" direct lookup, scalar-function comparison
// lowering, registry name index invalidation, and compile-handle reuse
// of the process-wide AST cache.
#include <gtest/gtest.h>
#include "leptris.h"
#include <cstdlib>
#include <cstring>
#include <string>

namespace {

LeptrisDocument Parse(const char* xml) {
    LeptrisStatus st = LEPTRIS_OK;
    return leptris_parse_string(xml, std::strlen(xml), &st);
}

std::string Apply(const char* xml, const char* xsl) {
    LeptrisDocument d = Parse(xml);
    if (!d) return "<parse-failed>";
    LeptrisXslt x = leptris_xslt_parse(xsl, std::strlen(xsl));
    if (!x) { leptris_document_free(d); return "<compile-failed>"; }
    char* out = leptris_xslt_apply_string(x, d);
    std::string r = out ? out : "<null>";
    if (out) leptris_free_string(out);
    if (r.compare(0, 5, "<?xml") == 0) {
        size_t nl = r.find('\n');
        if (nl != std::string::npos) r.erase(0, nl + 1);
    }
    leptris_xslt_free(x);
    leptris_document_free(d);
    return r;
}

bool XPathBool(const char* xml, const char* expr) {
    LeptrisDocument d = Parse(xml);
    if (!d) return false;
    LeptrisElement root = leptris_document_root(d);
    LeptrisXPathResult r = leptris_xpath_eval(d, root, expr);
    int b = r ? leptris_xpath_result_boolean(r) : 0;
    if (r) leptris_xpath_result_free(r);
    leptris_document_free(d);
    return b != 0;
}

const char* kXslHead =
    "<xsl:stylesheet xmlns:xsl='http://www.w3.org/1999/XSL/Transform' "
    "version='1.0'>";
const char* kXslTail = "</xsl:stylesheet>";

std::string Sheet(const char* body) {
    return std::string(kXslHead) + body + kXslTail;
}

char* const_a_fn(const char* const*, int, void*) { return strdup("A"); }
char* const_b_fn(const char* const*, int, void*) { return strdup("B"); }

}  // namespace

/* ---- comparison semantics: scalar-function operands lower to the
 * VM path (ast_may_produce_nodeset), whose scalar comparison mirrors
 * the interpreter's §3.4 rules. ---- */

TEST(XPathScalarFunctionComparison, PositionAndCountComparisonsLower) {
    const char* xml = "<r><a/><b/><c/></r>";
    EXPECT_FALSE(XPathBool(xml, "position() < 0"));
    EXPECT_FALSE(XPathBool(xml, "position() <= 0"));
    EXPECT_TRUE(XPathBool(xml, "position() > 0"));
    EXPECT_TRUE(XPathBool(xml, "position() = 1"));
    EXPECT_TRUE(XPathBool(xml, "count(/r/*) = 3"));
    EXPECT_TRUE(XPathBool(xml, "count(/r/*) < 4"));
    EXPECT_TRUE(XPathBool(xml, "string-length('abc') = 3"));
    EXPECT_TRUE(XPathBool(xml, "last() = 1"));
}

TEST(XPathScalarFunctionComparison, NumericFunctionsNaNAndStringRules) {
    const char* xml = "<r/>";
    /* NaN compares unequal to itself, numerically (not as text). */
    EXPECT_FALSE(XPathBool(xml, "number('x') = number('y')"));
    EXPECT_TRUE(XPathBool(xml, "number('x') != number('y')"));
    EXPECT_FALSE(XPathBool(xml, "number('x') < 1"));
    /* XPath 1.0: two string operands compare as strings. */
    EXPECT_FALSE(XPathBool(xml, "'1' = '01'"));
    EXPECT_TRUE(XPathBool(xml, "'1' != '01'"));
    EXPECT_TRUE(XPathBool(xml, "'a' = 'a'"));
    /* Mixed string/number compares numerically. */
    EXPECT_TRUE(XPathBool(xml, "'1' = 1"));
    EXPECT_TRUE(XPathBool(xml, "'01' = 1"));
    EXPECT_FALSE(XPathBool(xml, "'10' < '9'"));
    EXPECT_TRUE(XPathBool(xml, "string-length('') = 0"));
}

TEST(XPathScalarFunctionComparison, PredicateWithPositionComparison) {
    LeptrisDocument d = Parse("<r><a/><b/><c/></r>");
    ASSERT_NE(d, nullptr);
    LeptrisElement root = leptris_document_root(d);
    LeptrisXPathResult r = leptris_xpath_eval(d, root, "//a[position() > 0]");
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(leptris_xpath_result_count(r), (size_t)1);
    leptris_xpath_result_free(r);
    r = leptris_xpath_eval(d, root, "//a[position() < 0]");
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(leptris_xpath_result_count(r), (size_t)0);
    leptris_xpath_result_free(r);
    leptris_document_free(d);
}

/* ---- xsl:apply-templates select='*': direct child-element
 * enumeration (no XPath eval), ignoring text/comment siblings while
 * keeping position()/last() over the element children. ---- */

TEST(Xslt2572, ApplyTemplatesStarIgnoresNonElementChildren) {
    std::string xsl = Sheet(
        "<xsl:template match='/doc'><out>"
        "<xsl:apply-templates select='*'/></out></xsl:template>"
        "<xsl:template match='a'><A><xsl:value-of select='@x'/></A>"
        "</xsl:template>"
        "<xsl:template match='b'>B<xsl:value-of select='.'/></xsl:template>");
    std::string out = Apply(
        "<doc>text<!--c--><a x=\"1\">t</a>mid<b>B2</b><c/></doc>",
        xsl.c_str());
    EXPECT_EQ(out, "<out><A>1</A>BB2</out>");
}

TEST(Xslt2572, ApplyTemplatesStarPositionAndLast) {
    std::string xsl = Sheet(
        "<xsl:template match='/doc'><out>"
        "<xsl:apply-templates select='*'/></out></xsl:template>"
        "<xsl:template match='e'><p><xsl:value-of select='position()'/>"
        "/<xsl:value-of select='last()'/></p></xsl:template>");
    std::string out = Apply(
        "<doc>t<e/>c<e/><!--x--><e/></doc>", xsl.c_str());
    EXPECT_EQ(out, "<out><p>1/3</p><p>2/3</p><p>3/3</p></out>");
}

TEST(Xslt2572, ApplyTemplatesStarWithModeAndParams) {
    std::string xsl = Sheet(
        "<xsl:template match='/doc'><out>"
        "<xsl:apply-templates select='*' mode='m'>"
        "<xsl:with-param name='p' select=\"'P'\"/>"
        "</xsl:apply-templates></out></xsl:template>"
        "<xsl:template match='e' mode='m'>"
        "<xsl:param name='p'/><q><xsl:value-of select='$p'/></q>"
        "</xsl:template>");
    std::string out = Apply("<doc><e/><e/></doc>", xsl.c_str());
    EXPECT_EQ(out, "<out><q>P</q><q>P</q></out>");
}

TEST(Xslt2572, ApplyTemplatesStarUnmatchedFallsToBuiltin) {
    std::string xsl = Sheet(
        "<xsl:template match='/doc'><out>"
        "<xsl:apply-templates select='*'/></out></xsl:template>"
        "<xsl:template match='a'><A/></xsl:template>"
        "<xsl:template match='box'><box>"
        "<xsl:apply-templates select='*'/></box></xsl:template>");
    std::string out = Apply(
        "<doc><a/><box><a/></box></doc>", xsl.c_str());
    EXPECT_EQ(out, "<out><A/><box><A/></box></out>");
}

/* ---- AVT "{@attr}": direct attribute lookup; entities decoded,
 * missing attribute yields the empty string, and other AVT shapes
 * keep the generic path. ---- */

TEST(Xslt2572, AvtSingleAttributeFastPath) {
    std::string xsl = Sheet(
        "<xsl:template match='/doc'><out>"
        "<xsl:apply-templates select='*'/></out></xsl:template>"
        "<xsl:template match='item'><row id=\"{@id}\" name=\"{@name}\"/>"
        "</xsl:template>");
    std::string out = Apply(
        "<doc><item id=\"7\" name=\"n1\"/><item id=\"8\"/></doc>",
        xsl.c_str());
    EXPECT_EQ(out, "<out><row id=\"7\" name=\"n1\"/><row id=\"8\" name=\"\"/></out>");
}

TEST(Xslt2572, AvtSingleAttributeDecodesEntities) {
    std::string xsl = Sheet(
        "<xsl:template match='/doc'><out><xsl:apply-templates "
        "select='*'/></out></xsl:template>"
        "<xsl:template match='item'><row id=\"{@id}\"/></xsl:template>");
    std::string out = Apply("<doc><item id=\"a&amp;b\"/></doc>", xsl.c_str());
    EXPECT_EQ(out, "<out><row id=\"a&amp;b\"/></out>");
}

TEST(Xslt2572, AvtOtherShapesKeepGenericPath) {
    std::string xsl = Sheet(
        "<xsl:template match='/doc'><out><xsl:apply-templates "
        "select='*'/></out></xsl:template>"
        "<xsl:template match='item'><row a=\"x{@id}y\" b=\"{{@id}}\"/>"
        "</xsl:template>");
    std::string out = Apply("<doc><item id=\"9\"/></doc>", xsl.c_str());
    EXPECT_EQ(out, "<out><row a=\"x9y\" b=\"{@id}\"/></out>");
}

/* ---- xsl:if test with scalar-function comparison takes the VM
 * lowering and evaluates correctly in context position. ---- */

TEST(Xslt2572, IfTestPositionComparison) {
    std::string xsl = Sheet(
        "<xsl:template match='/'><out><xsl:for-each select='//e'>"
        "<xsl:if test='position() &lt; 0'><no/></xsl:if>"
        "<xsl:if test='position() &gt; 0'><yes/></xsl:if>"
        "</xsl:for-each></out></xsl:template>");
    std::string out = Apply("<doc><e/><e/></doc>", xsl.c_str());
    EXPECT_EQ(out, "<out><yes/><yes/></out>");
}

/* ---- function registry name index: a later registration of the
 * same name must invalidate the index and win. ---- */

TEST(Xslt2572, CustomFunctionReRegistrationInvalidatesIndex) {
    LeptrisDocument d = Parse("<r/>");
    ASSERT_NE(d, nullptr);
    ASSERT_EQ(leptris_xpath_register_function(d, "pick", const_a_fn, nullptr),
              LEPTRIS_OK);
    LeptrisElement root = leptris_document_root(d);
    LeptrisXPathResult r = leptris_xpath_eval(d, root, "pick()");
    ASSERT_NE(r, nullptr);
    char* s = leptris_xpath_result_string(r);
    ASSERT_NE(s, nullptr);
    EXPECT_STREQ(s, "A");
    leptris_free_string(s);
    leptris_xpath_result_free(r);
    /* Re-register (same doc -> cached registry mutated): lookup must
     * see the new handler, not the indexed old one. */
    ASSERT_EQ(leptris_xpath_register_function(d, "pick", const_b_fn, nullptr),
              LEPTRIS_OK);
    r = leptris_xpath_eval(d, root, "pick()");
    ASSERT_NE(r, nullptr);
    s = leptris_xpath_result_string(r);
    ASSERT_NE(s, nullptr);
    EXPECT_STREQ(s, "B");
    leptris_free_string(s);
    leptris_xpath_result_free(r);
    leptris_document_free(d);
}

/* ---- compile handles over the process-wide AST cache: two
 * independent compiles of the same expression stay valid after the
 * first is freed. ---- */

TEST(Xslt2572, TwoCompilesOfSameExpressionAreIndependent) {
    LeptrisDocument d = Parse("<r><a>1</a><a>2</a><a>3</a></r>");
    ASSERT_NE(d, nullptr);
    LeptrisElement root = leptris_document_root(d);
    LeptrisXPathCompiled c1 = leptris_xpath_compile("count(/r/a)");
    LeptrisXPathCompiled c2 = leptris_xpath_compile("count(/r/a)");
    ASSERT_NE(c1, nullptr);
    ASSERT_NE(c2, nullptr);
    leptris_xpath_compiled_free(c1);
    LeptrisXPathResult r = leptris_xpath_compiled_eval(c2, d, root);
    ASSERT_NE(r, nullptr);
    char* s = leptris_xpath_result_string(r);
    ASSERT_NE(s, nullptr);
    EXPECT_STREQ(s, "3");
    leptris_free_string(s);
    leptris_xpath_result_free(r);
    leptris_xpath_compiled_free(c2);
    leptris_document_free(d);
}
