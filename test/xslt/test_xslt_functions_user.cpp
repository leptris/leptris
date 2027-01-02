/* test/xslt/test_xslt_functions_user.cpp — XSLT 2.0 xsl:function
 * stylesheet-defined functions (leptris#2703).
 *
 * Each spec compiles a stylesheet declaring xsl:function and calls it
 * from XSLT select / predicate / AVT / xsl:value-of contexts:
 * arity + namespace resolution, overloads, recursion, sequences and
 * atomic returns, parameter defaults, host-extension calls from inside
 * a function, static error codes (XTSE0760, XTSE0769, XTSE0770,
 * XTSE0281) and runtime errors (XPTY0004 wrong arity, XPDY0002 absent
 * focus, XTTE0780 return type, XPDY0130 recursion fence). */
#include <gtest/gtest.h>
extern "C" {
#include "leptris.h"
#include <leptris/error.h>
}
#include <cstdio>
#include <cstring>
#include <string>

namespace {

const char* KXSL = "xmlns:xsl='http://www.w3.org/1999/XSL/Transform'";
const char* MY = "urn:leptris:test:fn";
const char* EXT = "urn:leptris:test:ext";

std::string strip_decl(const std::string& s) {
    const char* decl = "<?xml version=\"1.0\"?>";
    if (s.compare(0, strlen(decl), decl) == 0) {
        size_t rest = strlen(decl);
        if (rest < s.size() && s[rest] == '\n') rest++;
        return s.substr(rest);
    }
    return s;
}

LeptrisDocument parse_xml(const char* xml) {
    LeptrisStatus st = LEPTRIS_OK;
    return leptris_parse_string(xml, std::strlen(xml), &st);
}

std::string apply_str(LeptrisXslt x, const char* xml) {
    LeptrisDocument d = parse_xml(xml);
    if (!d) return "(parse-failed)";
    char* out = leptris_xslt_apply_string(x, d);
    std::string r = out ? strip_decl(out) : "(null)";
    leptris_free_string(out);
    leptris_document_free(d);
    return r;
}

std::string last_err() {
    const char* e = leptris_last_error();
    return e ? e : "";
}

/* Compile a full stylesheet; returns NULL on a static error. */
LeptrisXslt compile_sheet(const std::string& sheet) {
    return leptris_xslt_parse(sheet.c_str(), sheet.size());
}

/* Standard 2.0 sheet: xmlns:my (and an aliased prefix "alt" bound to
 * the same namespace URI), the declarations `decls` + one template
 * with body `tmpl`. */
LeptrisXslt sheet_with(const std::string& decls,
                       const std::string& tmpl) {
    std::string s = std::string("<xsl:stylesheet ") + KXSL + " version='2.0'" +
                    " xmlns:my='" + MY + "'" +
                    " xmlns:alt='" + MY + "'" +
                    " xmlns:ext='" + EXT + "'" +
                    " exclude-result-prefixes='my alt ext'>" +
                    decls +
                    "<xsl:template match='/'><out>" + tmpl +
                    "</out></xsl:template></xsl:stylesheet>";
    return compile_sheet(s);
}

int cb_double(LeptrisXsltFnCall call, void* ud) {
    (void)ud;
    double n = 0;
    if (!leptris_xslt_fn_arg_number(call, 0, &n)) return 1;
    leptris_xslt_fn_return_number(call, n * 2.0);
    return 0;
}

void expect_compile_error(const std::string& sheet, const char* code) {
    LeptrisXslt x = compile_sheet(sheet);
    EXPECT_EQ(x, nullptr) << "expected static error " << code;
    if (x) { leptris_xslt_free(x); return; }
    EXPECT_NE(last_err().find(code), std::string::npos) << last_err();
}

void expect_apply_error(LeptrisXslt x, const char* xml, const char* code) {
    ASSERT_NE(x, nullptr);
    LeptrisDocument d = parse_xml(xml);
    ASSERT_NE(d, nullptr);
    char* out = leptris_xslt_apply_string(x, d);
    EXPECT_EQ(out, nullptr) << "expected runtime error " << code;
    leptris_free_string(out);
    EXPECT_NE(last_err().find(code), std::string::npos) << last_err();
    leptris_document_free(d);
}

/* ---- Basic call, namespace-aware resolution ---- */

TEST(XsltUserFunctions, BasicCallInValueOf) {
    LeptrisXslt x = sheet_with(
        "<xsl:function name='my:double'><xsl:param name='n'/>"
        "<xsl:sequence select='$n * 2'/></xsl:function>",
        "<xsl:value-of select='my:double(21)'/>");
    ASSERT_NE(x, nullptr) << last_err();
    EXPECT_EQ(apply_str(x, "<r/>"), "<out>42</out>");
    leptris_xslt_free(x);
}

TEST(XsltUserFunctions, CallByDifferentPrefixSameNamespace) {
    /* Declared as my:triple; called as alt:triple through a different
     * prefix bound to the same namespace URI. */
    LeptrisXslt x = sheet_with(
        "<xsl:function name='my:triple'><xsl:param name='n'/>"
        "<xsl:sequence select='$n * 3'/></xsl:function>",
        "<xsl:value-of select='alt:triple(4)'/>");
    ASSERT_NE(x, nullptr) << last_err();
    EXPECT_EQ(apply_str(x, "<r/>"), "<out>12</out>");
    leptris_xslt_free(x);
}

TEST(XsltUserFunctions, SameNameOverloadedByArity) {
    LeptrisXslt x = sheet_with(
        "<xsl:function name='my:add'><xsl:param name='a'/>"
        "<xsl:sequence select='$a + 1'/></xsl:function>"
        "<xsl:function name='my:add'><xsl:param name='a'/>"
        "<xsl:param name='b'/>"
        "<xsl:sequence select='$a + $b'/></xsl:function>",
        "<xsl:value-of select='my:add(10)'/>|"
        "<xsl:value-of select='my:add(10, 5)'/>");
    ASSERT_NE(x, nullptr) << last_err();
    EXPECT_EQ(apply_str(x, "<r/>"), "<out>11|15</out>");
    leptris_xslt_free(x);
}

/* ---- Recursion ---- */

TEST(XsltUserFunctions, RecursionFactorialAndFib) {
    LeptrisXslt x = sheet_with(
        "<xsl:function name='my:fact'><xsl:param name='n'/>"
        "<xsl:sequence select=\"if ($n le 1) then 1"
        " else $n * my:fact($n - 1)\"/></xsl:function>"
        "<xsl:function name='my:fib'><xsl:param name='n'/>"
        "<xsl:choose>"
        "<xsl:when test='$n lt 2'><xsl:sequence select='$n'/></xsl:when>"
        "<xsl:otherwise><xsl:sequence"
        " select='my:fib($n - 1) + my:fib($n - 2)'/></xsl:otherwise>"
        "</xsl:choose></xsl:function>",
        "<xsl:value-of select='my:fact(5)'/>|<xsl:value-of"
        " select='my:fib(10)'/>");
    ASSERT_NE(x, nullptr) << last_err();
    EXPECT_EQ(apply_str(x, "<r/>"), "<out>120|55</out>");
    leptris_xslt_free(x);
}

/* ---- Sequences / atomic returns ---- */

TEST(XsltUserFunctions, SequenceReturnAndCount) {
    LeptrisXslt x = sheet_with(
        "<xsl:function name='my:seq'><xsl:param name='n'/>"
        "<xsl:sequence select='($n, $n + 1, $n + 2)'/></xsl:function>",
        "<xsl:value-of select='my:seq(5)'/>|<xsl:value-of"
        " select='count(my:seq(5))'/>|<xsl:value-of"
        " select='my:seq(5)[2]'/>");
    ASSERT_NE(x, nullptr) << last_err();
    /* Three-item sequence value-of (space-joined), item count, and a
     * predicate over the returned sequence. */
    EXPECT_EQ(apply_str(x, "<r/>"), "<out>5 6 7|3|6</out>");
    leptris_xslt_free(x);
}

TEST(XsltUserFunctions, AtomicTypedReturnUsedInArithmetic) {
    LeptrisXslt x = sheet_with(
        "<xsl:function name='my:inc'><xsl:param name='n'/>"
        "<xsl:sequence select='$n + 1'/></xsl:function>",
        "<xsl:value-of select='my:inc(4) * 10'/>|"
        "<xsl:value-of select=\"my:inc('a')\"/>");
    ASSERT_NE(x, nullptr) << last_err();
    EXPECT_EQ(apply_str(x, "<r/>"), "<out>50|NaN</out>");
    leptris_xslt_free(x);
}

/* ---- Parameter defaults ---- */

TEST(XsltUserFunctions, ParamDefaultsAndPartialArity) {
    LeptrisXslt x = sheet_with(
        "<xsl:function name='my:greet'><xsl:param name='name'/>"
        "<xsl:param name='greeting' select=\"'Hello'\"/>"
        "<xsl:sequence select=\"concat($greeting, ' ', $name)\"/>"
        "</xsl:function>",
        "<xsl:value-of select=\"my:greet('Ada')\"/>|<xsl:value-of"
        " select=\"my:greet('Ada', 'Hi')\"/>");
    ASSERT_NE(x, nullptr) << last_err();
    EXPECT_EQ(apply_str(x, "<r/>"), "<out>Hello Ada|Hi Ada</out>");
    leptris_xslt_free(x);
}

/* ---- Body forms: variables + choose + value-of ---- */

TEST(XsltUserFunctions, LocalVariableAndChooseBody) {
    LeptrisXslt x = sheet_with(
        "<xsl:function name='my:classify'><xsl:param name='n'/>"
        "<xsl:variable name='m' select='$n * 2'/>"
        "<xsl:choose>"
        "<xsl:when test='$m gt 10'><xsl:value-of select=\"'big'\"/>"
        "</xsl:when>"
        "<xsl:otherwise><xsl:value-of select=\"'small'\"/></xsl:otherwise>"
        "</xsl:choose></xsl:function>",
        "<xsl:value-of select='my:classify(6)'/>|<xsl:value-of"
        " select='my:classify(2)'/>");
    ASSERT_NE(x, nullptr) << last_err();
    EXPECT_EQ(apply_str(x, "<r/>"), "<out>big|small</out>");
    leptris_xslt_free(x);
}

/* ---- Call contexts: predicate, AVT, for-each ---- */

TEST(XsltUserFunctions, CallFromPredicateAvtAndForEach) {
    std::string s = std::string("<xsl:stylesheet ") + KXSL +
        " version='2.0' xmlns:my='" + MY + "'"
        " exclude-result-prefixes='my'>"
        "<xsl:function name='my:keep'><xsl:param name='v'/>"
        "<xsl:sequence select='$v mod 2 = 0'/></xsl:function>"
        "<xsl:function name='my:tag'><xsl:param name='v'/>"
        "<xsl:sequence select=\"concat('k', $v)\"/></xsl:function>"
        "<xsl:template match='/'>"
        "<out><xsl:for-each select='//item[my:keep(@n)]'>"
        "<xsl:value-of select='my:tag(@n)'/>"
        "</xsl:for-each>"
        "<e a=\"{my:tag(7)}\"/></out></xsl:template>"
        "</xsl:stylesheet>";
    LeptrisXslt x = compile_sheet(s);
    ASSERT_NE(x, nullptr) << last_err();
    EXPECT_EQ(apply_str(x,
                        "<r><item n='1'/><item n='2'/><item n='3'/>"
                        "<item n='4'/></r>"),
              "<out>k2k4<e a=\"k7\"/></out>");
    leptris_xslt_free(x);
}

/* ---- Host extension function called from inside an xsl:function ---- */

TEST(XsltUserFunctions, HostExtensionFromInsideFunction) {
    LeptrisXslt x = sheet_with(
        "<xsl:function name='my:hosted'><xsl:param name='n'/>"
        "<xsl:sequence select='ext:twice($n)'/></xsl:function>",
        "<xsl:value-of select='my:hosted(21)'/>");
    ASSERT_NE(x, nullptr) << last_err();
    ASSERT_EQ(leptris_xslt_register_function(x, EXT, "twice", 1, 1,
                                             cb_double, nullptr),
              LEPTRIS_OK);
    EXPECT_EQ(apply_str(x, "<r/>"), "<out>42</out>");
    leptris_xslt_free(x);
}

/* ---- function-available / override ---- */

TEST(XsltUserFunctions, FunctionAvailableAndOverride) {
    LeptrisXslt x = sheet_with(
        "<xsl:function name='my:double'><xsl:param name='n'/>"
        "<xsl:sequence select='$n * 2'/></xsl:function>",
        "<xsl:value-of select=\"function-available('my:double')\"/>|"
        "<xsl:value-of select=\"function-available('my:absent')\"/>");
    ASSERT_NE(x, nullptr) << last_err();
    EXPECT_EQ(apply_str(x, "<r/>"), "<out>true|false</out>");
    leptris_xslt_free(x);

    /* override="yes" replaces a same-precedence declaration. */
    LeptrisXslt y = sheet_with(
        "<xsl:function name='my:f'><xsl:param name='n'/>"
        "<xsl:sequence select='$n + 1'/></xsl:function>"
        "<xsl:function name='my:f' override='yes'>"
        "<xsl:param name='n'/>"
        "<xsl:sequence select='$n + 100'/></xsl:function>",
        "<xsl:value-of select='my:f(1)'/>");
    ASSERT_NE(y, nullptr) << last_err();
    EXPECT_EQ(apply_str(y, "<r/>"), "<out>101</out>");
    leptris_xslt_free(y);
}

/* ---- Static errors ---- */

TEST(XsltUserFunctions, StaticErrorDuplicateSignatureXTSE0760) {
    std::string s = std::string("<xsl:stylesheet ") + KXSL +
        " version='2.0' xmlns:my='" + MY + "'>"
        "<xsl:function name='my:f'><xsl:param name='a'/>"
        "<xsl:sequence select='$a'/></xsl:function>"
        "<xsl:function name='my:f'><xsl:param name='b'/>"
        "<xsl:sequence select='$b'/></xsl:function>"
        "<xsl:template match='/'><out/></xsl:template>"
        "</xsl:stylesheet>";
    expect_compile_error(s, "XTSE0760");
}

TEST(XsltUserFunctions, StaticErrorReservedNamespaceXTSE0770) {
    /* xsl: prefix resolves to the XSLT namespace — reserved. */
    std::string s = std::string("<xsl:stylesheet ") + KXSL +
        " version='2.0' xmlns:fn='http://www.w3.org/2005/xpath-functions'"
        " xmlns:xs='http://www.w3.org/2001/XMLSchema'>"
        "<xsl:function name='xsl:f'><xsl:param name='a'/>"
        "<xsl:sequence select='$a'/></xsl:function>"
        "<xsl:template match='/'><out/></xsl:template>"
        "</xsl:stylesheet>";
    expect_compile_error(s, "XTSE0770");

    std::string s2 = std::string("<xsl:stylesheet ") + KXSL +
        " version='2.0' xmlns:fn='http://www.w3.org/2005/xpath-functions'>"
        "<xsl:function name='fn:f'><xsl:param name='a'/>"
        "<xsl:sequence select='$a'/></xsl:function>"
        "<xsl:template match='/'><out/></xsl:template>"
        "</xsl:stylesheet>";
    expect_compile_error(s2, "XTSE0770");

    /* Unprefixed function names are not allowed either. */
    std::string s3 = std::string("<xsl:stylesheet ") + KXSL +
        " version='2.0'>"
        "<xsl:function name='f'><xsl:param name='a'/>"
        "<xsl:sequence select='$a'/></xsl:function>"
        "<xsl:template match='/'><out/></xsl:template>"
        "</xsl:stylesheet>";
    expect_compile_error(s3, "XTSE0770");
}

TEST(XsltUserFunctions, StaticErrorDuplicateParamXTSE0769) {
    std::string s = std::string("<xsl:stylesheet ") + KXSL +
        " version='2.0' xmlns:my='" + MY + "'>"
        "<xsl:function name='my:f'><xsl:param name='x'/>"
        "<xsl:param name='x'/>"
        "<xsl:sequence select='$x'/></xsl:function>"
        "<xsl:template match='/'><out/></xsl:template>"
        "</xsl:stylesheet>";
    expect_compile_error(s, "XTSE0769");
}

TEST(XsltUserFunctions, StaticErrorUnboundPrefixXTSE0281) {
    std::string s = std::string("<xsl:stylesheet ") + KXSL +
        " version='2.0'>"
        "<xsl:function name='nope:f'><xsl:param name='a'/>"
        "<xsl:sequence select='$a'/></xsl:function>"
        "<xsl:template match='/'><out/></xsl:template>"
        "</xsl:stylesheet>";
    expect_compile_error(s, "XTSE0281");
}

/* ---- Runtime errors ---- */

TEST(XsltUserFunctions, WrongArityXPTY0004) {
    LeptrisXslt x = sheet_with(
        "<xsl:function name='my:one'><xsl:param name='a'/>"
        "<xsl:sequence select='$a'/></xsl:function>",
        "<xsl:value-of select='my:one(1, 2)'/>");
    ASSERT_NE(x, nullptr) << last_err();
    expect_apply_error(x, "<r/>", "XPTY0004");
    /* Too few arguments (the parameter has no default) is also a
     * type error. */
    leptris_xslt_free(x);
    LeptrisXslt y = sheet_with(
        "<xsl:function name='my:one'><xsl:param name='a'/>"
        "<xsl:sequence select='$a'/></xsl:function>",
        "<xsl:value-of select='my:one()'/>");
    ASSERT_NE(y, nullptr) << last_err();
    expect_apply_error(y, "<r/>", "XPTY0004");
    leptris_xslt_free(y);
}

TEST(XsltUserFunctions, AbsentFocusXPDY0002) {
    /* position() inside the function body: the focus is absent. */
    LeptrisXslt x = sheet_with(
        "<xsl:function name='my:pos'><xsl:sequence"
        " select='position()'/></xsl:function>",
        "<xsl:value-of select='my:pos()'/>");
    ASSERT_NE(x, nullptr) << last_err();
    expect_apply_error(x, "<r/>", "XPDY0002");
    leptris_xslt_free(x);

    /* A relative path in the body likewise has no context item. */
    LeptrisXslt y = sheet_with(
        "<xsl:function name='my:path'><xsl:sequence"
        " select='a/b'/></xsl:function>",
        "<xsl:value-of select='my:path()'/>");
    ASSERT_NE(y, nullptr) << last_err();
    expect_apply_error(y, "<r/>", "XPDY0002");
    leptris_xslt_free(y);

    /* A bare step (the context item itself) is absent too. */
    LeptrisXslt z = sheet_with(
        "<xsl:function name='my:dot'><xsl:sequence"
        " select='string(.)'/></xsl:function>",
        "<xsl:value-of select='my:dot()'/>");
    ASSERT_NE(z, nullptr) << last_err();
    expect_apply_error(z, "<r/>", "XPDY0002");
    leptris_xslt_free(z);
}

TEST(XsltUserFunctions, ReturnTypeXTTE0780) {
    LeptrisXslt x = sheet_with(
        "<xsl:function name='my:bad' as='xs:string'>"
        "<xsl:sequence select='42'/></xsl:function>",
        "<xsl:value-of select='my:bad()'/>");
    ASSERT_NE(x, nullptr) << last_err();
    expect_apply_error(x, "<r/>", "XTTE0780");
    leptris_xslt_free(x);

    /* A matching declared return type passes. */
    LeptrisXslt ok = sheet_with(
        "<xsl:function name='my:ok' as='xs:integer'>"
        "<xsl:param name='n'/>"
        "<xsl:sequence select='$n * 2'/></xsl:function>",
        "<xsl:value-of select='my:ok(21)'/>");
    ASSERT_NE(ok, nullptr) << last_err();
    EXPECT_EQ(apply_str(ok, "<r/>"), "<out>42</out>");
    leptris_xslt_free(ok);
}

TEST(XsltUserFunctions, ParamTypeXPTY0004) {
    LeptrisXslt x = sheet_with(
        "<xsl:function name='my:typed'><xsl:param name='n' as='xs:integer'/>"
        "<xsl:sequence select='$n + 1'/></xsl:function>",
        "<xsl:value-of select='my:typed(41)'/>");
    ASSERT_NE(x, nullptr) << last_err();
    EXPECT_EQ(apply_str(x, "<r/>"), "<out>42</out>");
    leptris_xslt_free(x);

    LeptrisXslt bad = sheet_with(
        "<xsl:function name='my:typed'><xsl:param name='n' as='xs:integer'/>"
        "<xsl:sequence select='$n + 1'/></xsl:function>",
        "<xsl:value-of select=\"my:typed('nope')\"/>");
    ASSERT_NE(bad, nullptr) << last_err();
    expect_apply_error(bad, "<r/>", "XPTY0004");
    leptris_xslt_free(bad);
}

TEST(XsltUserFunctions, RecursionFenceXPDY0130) {
    LeptrisXslt x = sheet_with(
        "<xsl:function name='my:loop'><xsl:param name='n'/>"
        "<xsl:sequence select='my:loop($n + 1)'/></xsl:function>",
        "<xsl:value-of select='my:loop(1)'/>");
    ASSERT_NE(x, nullptr) << last_err();
    expect_apply_error(x, "<r/>", "XPDY0130");
    leptris_xslt_free(x);
}

/* §10.3: a function body may bind a content-valued local variable
 * (an RTF fragment) and return nodes from it — via xsl:sequence
 * (value-only body) or as a node-constructing result. Those fragment
 * documents escape the call, so the engine must pin them to exec
 * lifetime instead of freeing them when the function frame pops. */
TEST(XsltUserFunctions, ReturnNodesFromLocalRtfVariables) {
    LeptrisXslt x = sheet_with(
        "<xsl:function name='my:make'><xsl:param name='n'/>"
        "<xsl:variable name='r'>"
        "<item n='{$n}'><xsl:value-of select='$n'/></item>"
        "</xsl:variable>"
        "<xsl:sequence select='$r/item'/></xsl:function>"
        "<xsl:function name='my:lit'><xsl:param name='n'/>"
        "<lit><xsl:value-of select='$n'/></lit></xsl:function>",
        "<xsl:for-each select='/r/i'>"
        "<xsl:copy-of select='my:make(.)'/>"
        "<xsl:copy-of select='my:lit(.)'/>"
        "</xsl:for-each>");
    ASSERT_NE(x, nullptr) << last_err();
    EXPECT_EQ(apply_str(x, "<r><i>1</i><i>2</i></r>"),
              "<out><item n=\"1\">1</item><lit>1</lit>"
              "<item n=\"2\">2</item><lit>2</lit></out>");
    leptris_xslt_free(x);

    /* Repeated calls: every returned node must stay valid until the
     * result is copied, independent of frame-reuse timing. */
    std::string xml = "<r>";
    for (int i = 0; i < 50; i++) {
        char buf[32];
        snprintf(buf, sizeof(buf), "<i>%d</i>", i);
        xml += buf;
    }
    xml += "</r>";
    LeptrisXslt y = sheet_with(
        "<xsl:function name='my:make'><xsl:param name='n'/>"
        "<xsl:variable name='r'>"
        "<item n='{$n}'><xsl:value-of select='$n'/></item>"
        "</xsl:variable>"
        "<xsl:sequence select='$r/item'/></xsl:function>",
        "<xsl:for-each select='/r/i'>"
        "<xsl:copy-of select='my:make(.)'/>"
        "</xsl:for-each>");
    ASSERT_NE(y, nullptr) << last_err();
    std::string out = apply_str(y, xml.c_str());
    EXPECT_NE(out.find("<item n=\"0\">0</item>"), std::string::npos);
    EXPECT_NE(out.find("<item n=\"49\">49</item>"), std::string::npos);
    size_t count = 0, pos = 0;
    while ((pos = out.find("<item ", pos)) != std::string::npos) {
        count++;
        pos += 6;
    }
    EXPECT_EQ(count, size_t(50));
    leptris_xslt_free(y);
}

/* ---- Metanorma-style stylesheet: xsl:function + for-each-group ---- */

TEST(XsltUserFunctions, MetanormaStyleFunctionsWithForEachGroup) {
    std::string s = std::string("<xsl:stylesheet ") + KXSL +
        " version='2.0' xmlns:my='" + MY + "'"
        " exclude-result-prefixes='my'>"
        "<xsl:function name='my:label'><xsl:param name='n'/>"
        "<xsl:choose>"
        "<xsl:when test=\"$n eq 'A'\"><xsl:sequence select=\"'Annex'\"/>"
        "</xsl:when>"
        "<xsl:otherwise><xsl:sequence select=\"concat('Section ', $n)\"/>"
        "</xsl:otherwise>"
        "</xsl:choose></xsl:function>"
        "<xsl:template match='/doc'>"
        "<out>"
        "<xsl:for-each-group select='item' group-by='@type'>"
        "<group type='{current-grouping-key()}'>"
        "<xsl:value-of select='my:label(current-grouping-key())'/>"
        "<xsl:text>:</xsl:text>"
        "<xsl:value-of select='count(current-group())'/>"
        "<xsl:for-each select='current-group()'>"
        "<xsl:value-of select='@id'/>"
        "<xsl:if test='position() != last()'><xsl:text>,</xsl:text></xsl:if>"
        "</xsl:for-each>"
        "</group>"
        "</xsl:for-each-group>"
        "</out></xsl:template></xsl:stylesheet>";
    LeptrisXslt x = compile_sheet(s);
    ASSERT_NE(x, nullptr) << last_err();
    EXPECT_EQ(apply_str(x,
                        "<doc><item type='A' id='a1'/><item type='B' id='b1'/>"
                        "<item type='A' id='a2'/></doc>"),
              "<out><group type=\"A\">Annex:2a1,a2</group>"
              "<group type=\"B\">Section B:1b1</group></out>");
    leptris_xslt_free(x);
}

}  // namespace
