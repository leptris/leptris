/* XSLT 3.0 streaming-mode work (#2684): xsl:mode declarations (named
 * + unnamed), accumulator sequence-constructor bodies and per-mode
 * accumulators, and the grounded-expression static checker
 * (XTSE3430). */
#include <gtest/gtest.h>
#include <cstring>
#include <string>

extern "C" {
#include "leptris.h"
#include "leptris/error.h"
}

namespace {

const char* KXSL = "xmlns:xsl='http://www.w3.org/1999/XSL/Transform'";

std::string sheet30(const std::string& body) {
    return std::string("<xsl:stylesheet ") + KXSL +
           " version='3.0'>" + body + "</xsl:stylesheet>";
}

LeptrisXslt compile(const std::string& sheet) {
    return leptris_xslt_parse(sheet.c_str(), sheet.size());
}

/* Strip the XML declaration the apply_string face adds. */
std::string body(const std::string& s) {
    const char* decl = "<?xml version=\"1.0\"?>";
    if (s.compare(0, strlen(decl), decl) == 0) {
        size_t rest = strlen(decl);
        if (rest < s.size() && s[rest] == '\n') rest++;
        return s.substr(rest);
    }
    return s;
}

std::string run(const std::string& sheet, const char* xml) {
    LeptrisXslt x = compile(sheet);
    if (!x) return "(compile-failed)";
    LeptrisDocument d = leptris_parse_string(xml, strlen(xml), nullptr);
    if (!d) { leptris_xslt_free(x); return "(parse-failed)"; }
    char* out = leptris_xslt_apply_string(x, d);
    std::string r = out ? out : "(null)";
    leptris_free_string(out);
    leptris_document_free(d);
    leptris_xslt_free(x);
    return r;
}

std::string run30(const std::string& sheet_body, const char* xml) {
    return run(sheet30(sheet_body), xml);
}

/* Compile expecting failure; returns leptris_last_error() (or ""). */
std::string compile_err(const std::string& sheet) {
    LeptrisXslt x = compile(sheet);
    if (x) { leptris_xslt_free(x); return "(compiled)"; }
    const char* e = leptris_last_error();
    return e ? std::string(e) : std::string();
}

/* Apply expecting a dynamic error (NULL result). */
bool apply_fails(const std::string& sheet, const char* xml) {
    LeptrisXslt x = compile(sheet);
    if (!x) return false;
    LeptrisDocument d = leptris_parse_string(xml, strlen(xml), nullptr);
    if (!d) { leptris_xslt_free(x); return false; }
    char* out = leptris_xslt_apply_string(x, d);
    bool failed = (out == nullptr);
    if (out) leptris_free_string(out);
    leptris_document_free(d);
    leptris_xslt_free(x);
    return failed;
}

}  // namespace

/* ---- S0: xsl:mode declarations (named + unnamed) ------------------ */

TEST(XsltModeDecl, NamedModeOnNoMatchDeepCopy) {
    EXPECT_EQ(body(run30(
        "<xsl:mode name='m' on-no-match='deep-copy'/>"
        "<xsl:template match='/'>"
        "<out><xsl:apply-templates mode='m' select='r'/></out>"
        "</xsl:template>",
        "<r><a><b/></a></r>")),
        "<out><r><a><b/></a></r></out>");
}

TEST(XsltModeDecl, NamedModeOnNoMatchDeepSkip) {
    EXPECT_EQ(body(run30(
        "<xsl:mode name='m' on-no-match='deep-skip'/>"
        "<xsl:template match='/'>"
        "<out><xsl:apply-templates mode='m' select='r'/></out>"
        "</xsl:template>",
        "<r><a><b/></a></r>")),
        "<out/>");
}

TEST(XsltModeDecl, NamedModeOnNoMatchShallowCopy) {
    EXPECT_EQ(body(run30(
        "<xsl:mode name='m' on-no-match='shallow-copy'/>"
        "<xsl:template match='b' mode='m'><b>X</b></xsl:template>"
        "<xsl:template match='/'>"
        "<out><xsl:apply-templates mode='m' select='r'/></out>"
        "</xsl:template>",
        "<r><a><b/></a></r>")),
        "<out><r><a><b>X</b></a></r></out>");
}

TEST(XsltModeDecl, NamedModeOnNoMatchFail) {
    EXPECT_TRUE(apply_fails(sheet30(
        "<xsl:mode name='m' on-no-match='fail'/>"
        "<xsl:template match='/'>"
        "<out><xsl:apply-templates mode='m' select='r'/></out>"
        "</xsl:template>"),
        "<r><a/></r>"));
}

TEST(XsltModeDecl, NamedModeTemplateApplies) {
    /* A named mode template only fires in that mode. */
    EXPECT_EQ(body(run30(
        "<xsl:mode name='m'/>"
        "<xsl:template match='a' mode='m'><A/></xsl:template>"
        "<xsl:template match='a'><B/></xsl:template>"
        "<xsl:template match='/'>"
        "<out><xsl:apply-templates select='r/a'/>"
        "<xsl:apply-templates mode='m' select='r/a'/></out>"
        "</xsl:template>",
        "<r><a/></r>")),
        "<out><B/><A/></out>");
}

TEST(XsltModeDecl, UnnamedOnNoMatchFailStillErrors) {
    EXPECT_TRUE(apply_fails(sheet30(
        "<xsl:mode on-no-match='fail'/>"
        "<xsl:template match='/'>"
        "<out><xsl:apply-templates select='r/a'/></out>"
        "</xsl:template>"),
        "<r><a/></r>"));
}

TEST(XsltModeDecl, ConflictingDuplicateModeFails) {
    /* §6.6.1 / XTSE0545: two xsl:mode for the same mode with
     * conflicting attribute values at the same import precedence. */
    std::string e = compile_err(sheet30(
        "<xsl:mode on-no-match='fail'/>"
        "<xsl:mode on-no-match='deep-copy'/>"
        "<xsl:template match='/'><out/></xsl:template>"));
    EXPECT_NE(e, "(compiled)");
}

TEST(XsltModeDecl, CompatibleDuplicateModeMerges) {
    EXPECT_EQ(body(run30(
        "<xsl:mode name='m' on-no-match='deep-skip'/>"
        "<xsl:mode name='m' streamable='no'/>"
        "<xsl:template match='/'>"
        "<out><xsl:apply-templates mode='m' select='r'/></out>"
        "</xsl:template>",
        "<r><a/></r>")),
        "<out/>");
}

TEST(XsltModeDecl, InvalidModeAttributeValueFails) {
    EXPECT_NE(compile_err(sheet30(
        "<xsl:mode streamable='maybe'/>"
        "<xsl:template match='/'><out/></xsl:template>")), "(compiled)");
    EXPECT_NE(compile_err(sheet30(
        "<xsl:mode on-no-match='bogus'/>"
        "<xsl:template match='/'><out/></xsl:template>")), "(compiled)");
    EXPECT_NE(compile_err(sheet30(
        "<xsl:mode on-multiple-match='bogus'/>"
        "<xsl:template match='/'><out/></xsl:template>")), "(compiled)");
    EXPECT_NE(compile_err(sheet30(
        "<xsl:mode typed='maybe'/>"
        "<xsl:template match='/'><out/></xsl:template>")), "(compiled)");
    EXPECT_NE(compile_err(sheet30(
        "<xsl:mode visibility='secret'/>"
        "<xsl:template match='/'><out/></xsl:template>")), "(compiled)");
}

TEST(XsltModeDecl, ModeAttributesAccepted) {
    /* streamable/typed/validation/visibility/warning flags parse and
     * do not disturb a plain transformation. */
    EXPECT_EQ(body(run30(
        "<xsl:mode name='m' streamable='yes' typed='lax' validation='strict'"
        " on-multiple-match='use-last' warning-on-no-match='no'"
        " warning-on-multiple-match='yes' visibility='public'/>"
        "<xsl:template match='a' mode='m'><A/></xsl:template>"
        "<xsl:template match='/'>"
        "<out><xsl:apply-templates mode='m' select='r/a'/></out>"
        "</xsl:template>",
        "<r><a/></r>")),
        "<out><A/></out>");
}

TEST(XsltModeDecl, OnMultipleMatchFailAmbiguous) {
    /* Two templates tying on import precedence + priority: use-last
     * wins by default; on-multiple-match='fail' raises XTDE0540. */
    EXPECT_EQ(body(run30(
        "<xsl:mode name='m' on-multiple-match='use-last'/>"
        "<xsl:template match='a' mode='m'><x/></xsl:template>"
        "<xsl:template match='a' mode='m'><y/></xsl:template>"
        "<xsl:template match='/'>"
        "<out><xsl:apply-templates mode='m' select='r/a'/></out>"
        "</xsl:template>",
        "<r><a/></r>")),
        "<out><y/></out>");
    EXPECT_TRUE(apply_fails(sheet30(
        "<xsl:mode name='m' on-multiple-match='fail'/>"
        "<xsl:template match='a' mode='m'><x/></xsl:template>"
        "<xsl:template match='a' mode='m'><y/></xsl:template>"
        "<xsl:template match='/'>"
        "<out><xsl:apply-templates mode='m' select='r/a'/></out>"
        "</xsl:template>"),
        "<r><a/></r>"));
}

/* ---- S1: accumulator sequence-constructor bodies, per-mode use ---- */

TEST(XsltStreamAccumulator, ContentConstructorRuleAndInitial) {
    /* initial-value and rule values as sequence constructors (no
     * @initial-value / @select attributes). */
    EXPECT_EQ(body(run30(
        "<xsl:mode use-accumulators='total'/>"
        "<xsl:accumulator name='total'>"
        "<xsl:sequence select='0'/>"
        "<xsl:accumulator-rule match='item' phase='end'>"
        "<xsl:sequence select='$value + @n'/>"
        "</xsl:accumulator-rule>"
        "</xsl:accumulator>"
        "<xsl:template match='/'>"
        "<out><xsl:apply-templates select='r/item'/></out>"
        "</xsl:template>"
        "<xsl:template match='item'>"
        "<v><xsl:value-of select=\"accumulator-after('total') - "
        "accumulator-before('total')\"/></v>"
        "</xsl:template>",
        "<r><item n='1'/><item n='2'/></r>")),
        "<out><v>1</v><v>2</v></out>");
}

TEST(XsltStreamAccumulator, ContentConstructorMixedSelect) {
    /* Attribute @initial-value with a constructor-bodied rule, and a
     * @select rule body with phase='start'. */
    EXPECT_EQ(body(run30(
        "<xsl:mode use-accumulators='c'/>"
        "<xsl:accumulator name='c' initial-value='0'>"
        "<xsl:accumulator-rule match='i'>"
        "<xsl:value-of select='$value + 1'/>"
        "</xsl:accumulator-rule>"
        "</xsl:accumulator>"
        "<xsl:template match='/'>"
        "<out><xsl:for-each select='r/i'>"
        "<v><xsl:value-of select=\"accumulator-before('c')\"/>"
        "<xsl:text>:</xsl:text>"
        "<xsl:value-of select=\"accumulator-after('c')\"/></v>"
        "</xsl:for-each></out>"
        "</xsl:template>",
        "<r><i/><i/></r>")),
        "<out><v>1:1</v><v>2:2</v></out>");
}

TEST(XsltStreamAccumulator, SelectAndBodyIsStaticError) {
    std::string e = compile_err(sheet30(
        "<xsl:mode use-accumulators='c'/>"
        "<xsl:accumulator name='c' initial-value='0'>"
        "<xsl:accumulator-rule match='i' select='$value + 1'>"
        "<xsl:sequence select='$value + 2'/>"
        "</xsl:accumulator-rule>"
        "</xsl:accumulator>"
        "<xsl:template match='/'><out/></xsl:template>"));
    EXPECT_NE(e, "(compiled)");
}

TEST(XsltStreamAccumulator, NamedModeUseAccumulators) {
    /* A named mode's use-accumulators makes the accumulator
     * applicable inside that mode's template rules. */
    EXPECT_EQ(body(run30(
        "<xsl:mode name='m' use-accumulators='sum'/>"
        "<xsl:accumulator name='sum' initial-value='0'>"
        "<xsl:accumulator-rule match='item' select='$value + @n'/>"
        "</xsl:accumulator>"
        "<xsl:template match='item' mode='m'>"
        "<v><xsl:value-of select=\"accumulator-after('sum')\"/></v>"
        "</xsl:template>"
        "<xsl:template match='/'>"
        "<out><xsl:apply-templates mode='m' select='r/item'/></out>"
        "</xsl:template>",
        "<r><item n='1'/><item n='2'/></r>")),
        "<out><v>1</v><v>3</v></out>");
}

TEST(XsltStreamAccumulator, NamedModeWithoutUseAccumulatorsIsXtde3362) {
    /* In a named mode whose declaration does not list the
     * accumulator, accumulator-after() raises XTDE3362. */
    EXPECT_TRUE(apply_fails(sheet30(
        "<xsl:mode name='m'/>"
        "<xsl:mode use-accumulators='c'/>"
        "<xsl:accumulator name='c' initial-value='0'>"
        "<xsl:accumulator-rule match='item' select='$value + 1'/>"
        "</xsl:accumulator>"
        "<xsl:template match='item' mode='m'>"
        "<v><xsl:value-of select=\"accumulator-after('c')\"/></v>"
        "</xsl:template>"
        "<xsl:template match='/'>"
        "<out><xsl:apply-templates mode='m' select='r/item'/></out>"
        "</xsl:template>"),
        "<r><item/></r>"));
}

/* ---- S2: grounded-expression static check (XTSE3430) -------------- */

TEST(XsltStreamCheck, GroundedTemplateAccepted) {
    std::string s = sheet30(
        "<xsl:mode streamable='yes'/>"
        "<xsl:template match='item'>"
        "<row id='{@id}'><xsl:value-of select='name'/></row>"
        "</xsl:template>"
        "<xsl:template match='/'>"
        "<out><xsl:apply-templates select='r/item'/></out>"
        "</xsl:template>");
    LeptrisXslt x = compile(s);
    ASSERT_NE(x, nullptr);
    char err[256] = "x";
    EXPECT_EQ(leptris_xslt_check_streamable(x, err, sizeof(err)), LEPTRIS_OK);
    leptris_xslt_free(x);
    EXPECT_EQ(body(run(s, "<r><item id='a'><name>x</name></item></r>")),
              "<out><row id=\"a\">x</row></out>");
}

TEST(XsltStreamCheck, RejectsDescendantOrSelf) {
    std::string e = compile_err(sheet30(
        "<xsl:mode streamable='yes'/>"
        "<xsl:template match='/'>"
        "<out><xsl:value-of select='//x'/></out>"
        "</xsl:template>"));
    EXPECT_NE(e, "(compiled)");
    EXPECT_NE(e.find("XTSE3430"), std::string::npos) << e;
    EXPECT_NE(e.find("'//'"), std::string::npos) << e;
}

TEST(XsltStreamCheck, RejectsParentAndAncestorAxes) {
    std::string e = compile_err(sheet30(
        "<xsl:mode streamable='yes'/>"
        "<xsl:template match='item'><out><xsl:value-of select='..'/></out>"
        "</xsl:template>"));
    EXPECT_NE(e.find("XTSE3430"), std::string::npos) << e;
    EXPECT_NE(e.find("'..'"), std::string::npos) << e;
    e = compile_err(sheet30(
        "<xsl:mode streamable='yes'/>"
        "<xsl:template match='item'><out><xsl:value-of select='ancestor::a'/>"
        "</out></xsl:template>"));
    EXPECT_NE(e.find("XTSE3430"), std::string::npos) << e;
    EXPECT_NE(e.find("ancestor::"), std::string::npos) << e;
}

TEST(XsltStreamCheck, RejectsPositionAndLast) {
    std::string e = compile_err(sheet30(
        "<xsl:mode streamable='yes'/>"
        "<xsl:template match='item'><out>"
        "<xsl:value-of select='position()'/></out></xsl:template>"));
    EXPECT_NE(e.find("XTSE3430"), std::string::npos) << e;
    EXPECT_NE(e.find("position()"), std::string::npos) << e;
    e = compile_err(sheet30(
        "<xsl:mode streamable='yes'/>"
        "<xsl:template match='item'><out>"
        "<xsl:value-of select='last()'/></out></xsl:template>"));
    EXPECT_NE(e.find("last()"), std::string::npos) << e;
}

TEST(XsltStreamCheck, RejectsAbsolutePathAndKey) {
    std::string e = compile_err(sheet30(
        "<xsl:mode streamable='yes'/>"
        "<xsl:template match='item'><out>"
        "<xsl:value-of select='/a/b'/></out></xsl:template>"));
    EXPECT_NE(e.find("XTSE3430"), std::string::npos) << e;
    EXPECT_NE(e.find("absolute path"), std::string::npos) << e;
    e = compile_err(sheet30(
        "<xsl:mode streamable='yes'/>"
        "<xsl:template match='item'><out>"
        "<xsl:value-of select=\"key('k', @id)\"/></out></xsl:template>"));
    EXPECT_NE(e.find("XTSE3430"), std::string::npos) << e;
    EXPECT_NE(e.find("key()"), std::string::npos) << e;
}

TEST(XsltStreamCheck, RejectsUnknownFunction) {
    std::string e = compile_err(sheet30(
        "<xsl:mode streamable='yes'/>"
        "<xsl:template match='item'><out>"
        "<xsl:value-of select='frobnicate(.)'/></out></xsl:template>"));
    EXPECT_NE(e.find("XTSE3430"), std::string::npos) << e;
    EXPECT_NE(e.find("frobnicate()"), std::string::npos) << e;
}

TEST(XsltStreamCheck, RejectsNonStreamableInstruction) {
    std::string e = compile_err(sheet30(
        "<xsl:mode streamable='yes'/>"
        "<xsl:template match='item'>"
        "<xsl:element name='x'><xsl:text>y</xsl:text></xsl:element>"
        "</xsl:template>"));
    EXPECT_NE(e.find("XTSE3430"), std::string::npos) << e;
    EXPECT_NE(e.find("xsl:element"), std::string::npos) << e;
}

TEST(XsltStreamCheck, RejectsBadAvtOnLiteralResultElement) {
    std::string e = compile_err(sheet30(
        "<xsl:mode streamable='yes'/>"
        "<xsl:template match='item'>"
        "<row title='{//x}'/>"
        "</xsl:template>"));
    EXPECT_NE(e.find("XTSE3430"), std::string::npos) << e;
    EXPECT_NE(e.find("'//'"), std::string::npos) << e;
}

TEST(XsltStreamCheck, NamedStreamableModeOnly) {
    /* Only templates in the streamable mode are checked; the unnamed
     * mode's //x template is untouched. */
    std::string s = sheet30(
        "<xsl:mode name='s' streamable='yes'/>"
        "<xsl:template match='item' mode='s'>"
        "<v><xsl:value-of select='@id'/></v>"
        "</xsl:template>"
        "<xsl:template match='/'>"
        "<out><xsl:value-of select='//item'/></out>"
        "</xsl:template>");
    LeptrisXslt x = compile(s);
    ASSERT_NE(x, nullptr);
    char err[256] = "";
    EXPECT_EQ(leptris_xslt_check_streamable(x, err, sizeof(err)), LEPTRIS_OK);
    leptris_xslt_free(x);
}

TEST(XsltStreamCheck, NonStreamableSheetIsUntouched) {
    std::string s = sheet30(
        "<xsl:template match='/'>"
        "<out><xsl:value-of select='//item'/></out>"
        "</xsl:template>");
    LeptrisXslt x = compile(s);
    ASSERT_NE(x, nullptr);
    char err[256] = "";
    EXPECT_EQ(leptris_xslt_check_streamable(x, err, sizeof(err)), LEPTRIS_OK);
    leptris_xslt_free(x);
    EXPECT_EQ(body(run(s, "<r><item>a</item><item>b</item></r>")),
              "<out>a b</out>");
}

TEST(XsltStreamCheck, NullHandleAndCheckHelper) {
    char err[64] = "unchanged";
    EXPECT_EQ(leptris_xslt_check_streamable(nullptr, err, sizeof(err)),
              LEPTRIS_ERROR_NULL_ARG);
    EXPECT_EQ(err[0], '\0');
}
