/* test/xslt/test_xslt_varsemantics.cpp — XSLT 1.0 variable/param
 * semantics (§11.1 / §11.4 / §11.6 / §7.7) reported from real
 * Metanorma stylesheets:
 *
 *   1. xsl:number inside xsl:variable content must write its
 *      formatted number into the variable's result-tree fragment
 *      (value-of / AVT of the variable yields the number).
 *   2. Content-valued xsl:param defaults (template-local, global) and
 *      xsl:with-param content bind the content's string value without
 *      leaking the content into the result tree at the call site.
 *   3. Global variables/params resolve forward references (lazy,
 *      dependency-driven evaluation): a global select, content body
 *      or called template may read a global declared later; circular
 *      definitions fail with a diagnostic naming the variable.
 *   4. Absolute paths evaluated with an exsl:node-set(RTF) /
 *      copy-of fragment DOCUMENT node as context resolve against the
 *      fragment's own document root, not the transform source tree.
 *   5. A nested RTF variable inside an RTF variable whose content
 *      calls a named template emitting several sibling nodes must
 *      terminate and keep the correct sibling order (§11.1 capture). */
#include <gtest/gtest.h>
extern "C" {
#include "leptris.h"
#include <leptris/error.h>
}
#include <cstring>
#include <string>

namespace {

const char* KXSL = "xmlns:xsl='http://www.w3.org/1999/XSL/Transform'";

std::string strip_decl(const std::string& s) {
    const char* decl = "<?xml version=\"1.0\"?>";
    if (s.compare(0, strlen(decl), decl) == 0) {
        size_t rest = strlen(decl);
        if (rest < s.size() && s[rest] == '\n') rest++;
        return s.substr(rest);
    }
    return s;
}

std::string run(const char* sheet_body, const char* xml) {
    std::string sheet = std::string("<xsl:stylesheet ") + KXSL +
                        " version='1.0'>" + sheet_body +
                        "</xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    if (!x) return "(compile-failed)";
    LeptrisDocument d = leptris_parse_string(xml, strlen(xml), nullptr);
    if (!d) { leptris_xslt_free(x); return "(parse-failed)"; }
    char* out = leptris_xslt_apply_string(x, d);
    std::string r = out ? strip_decl(out) : "(null)";
    leptris_free_string(out);
    leptris_document_free(d);
    leptris_xslt_free(x);
    return r;
}

std::string run_sheet(const char* full_sheet, const char* xml) {
    LeptrisXslt x = leptris_xslt_parse(full_sheet, strlen(full_sheet));
    if (!x) return "(compile-failed)";
    LeptrisDocument d = leptris_parse_string(xml, strlen(xml), nullptr);
    if (!d) { leptris_xslt_free(x); return "(parse-failed)"; }
    char* out = leptris_xslt_apply_string(x, d);
    std::string r = out ? strip_decl(out) : "(null)";
    leptris_free_string(out);
    leptris_document_free(d);
    leptris_xslt_free(x);
    return r;
}

std::string run_params(const char* sheet_body, const char* xml,
                       const char* const* pairs, size_t count) {
    std::string sheet = std::string("<xsl:stylesheet ") + KXSL +
                        " version='1.0'>" + sheet_body +
                        "</xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    if (!x) return "(compile-failed)";
    LeptrisDocument d = leptris_parse_string(xml, strlen(xml), nullptr);
    if (!d) { leptris_xslt_free(x); return "(parse-failed)"; }
    char* out = leptris_xslt_apply_string_params(x, d, pairs, count);
    std::string r = out ? strip_decl(out) : "(null)";
    leptris_free_string(out);
    leptris_document_free(d);
    leptris_xslt_free(x);
    return r;
}

struct RunResult {
    std::string out;
    bool failed;
    std::string err;
};

RunResult run_ex(const char* sheet_body, const char* xml) {
    RunResult r;
    r.failed = true;
    std::string sheet = std::string("<xsl:stylesheet ") + KXSL +
                        " version='1.0'>" + sheet_body +
                        "</xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    if (!x) {
        r.err = "(compile-failed)";
        return r;
    }
    LeptrisDocument d = leptris_parse_string(xml, strlen(xml), nullptr);
    if (!d) {
        leptris_xslt_free(x);
        r.err = "(parse-failed)";
        return r;
    }
    char* out = leptris_xslt_apply_string(x, d);
    if (out) {
        r.failed = false;
        r.out = strip_decl(out);
    } else {
        const char* e = leptris_last_error();
        r.err = e ? e : "";
    }
    leptris_free_string(out);
    leptris_document_free(d);
    leptris_xslt_free(x);
    return r;
}

}  // namespace

/* =====================================================================
 * 1. xsl:number inside xsl:variable content (§7.7 / §11.1)
 * ===================================================================== */

TEST(XsltVarSemantics, NumberInsideVariableAny) {
    EXPECT_EQ(run(
        "<xsl:template match='/'>"
        "<out><xsl:for-each select='//doc'>"
        "<xsl:variable name='num'>"
        "<xsl:number level='any' count='doc'/>"
        "</xsl:variable>"
        "<n><xsl:value-of select='$num'/></n>"
        "</xsl:for-each></out>"
        "</xsl:template>",
        "<r><doc/><x/><doc/></r>"),
        "<out><n>1</n><n>2</n></out>");
}

TEST(XsltVarSemantics, NumberInsideVariableInNamedTemplate) {
    /* The Metanorma shape: a named template declares $num from an
     * xsl:number content body and uses it in a value-of. */
    EXPECT_EQ(run(
        "<xsl:template match='/'><out>"
        "<xsl:apply-templates select='//doc'/></out></xsl:template>"
        "<xsl:template match='doc'>"
        "<xsl:variable name='num'>"
        "<xsl:number level='any' count='doc'/>"
        "</xsl:variable>"
        "<n><xsl:value-of select='$num'/></n>"
        "</xsl:template>",
        "<r><doc/><doc/></r>"),
        "<out><n>1</n><n>2</n></out>");
}

TEST(XsltVarSemantics, NumberInsideVariableUsedInAvt) {
    /* The real Metanorma usage: <x num="{$num}"/> where $num is a
     * variable whose content is xsl:number. */
    EXPECT_EQ(run(
        "<xsl:template match='/'>"
        "<out><xsl:for-each select='//doc'>"
        "<xsl:variable name='num'>"
        "<xsl:number level='any' count='doc'/>"
        "</xsl:variable>"
        "<x num='{$num}'/>"
        "</xsl:for-each></out>"
        "</xsl:template>",
        "<r><doc/><doc/></r>"),
        "<out><x num=\"1\"/><x num=\"2\"/></out>");
}

TEST(XsltVarSemantics, NumberInsideVariableUsedInExpression) {
    /* The RTF string value participates in expressions (number()). */
    EXPECT_EQ(run(
        "<xsl:template match='/'>"
        "<out><xsl:for-each select='//doc'>"
        "<xsl:variable name='num'>"
        "<xsl:number level='any' count='doc'/>"
        "</xsl:variable>"
        "<n><xsl:value-of select='$num + 10'/></n>"
        "</xsl:for-each></out>"
        "</xsl:template>",
        "<r><doc/><doc/></r>"),
        "<out><n>11</n><n>12</n></out>");
}

TEST(XsltVarSemantics, NumberInsideVariableMultipleLevel) {
    EXPECT_EQ(run(
        "<xsl:template match='/'>"
        "<out><xsl:for-each select='//doc'>"
        "<xsl:variable name='n'>"
        "<xsl:number level='multiple' count='doc'/>"
        "</xsl:variable>"
        "<d><xsl:value-of select='$n'/></d>"
        "</xsl:for-each></out>"
        "</xsl:template>",
        "<r><doc><doc/></doc><doc/></r>"),
        "<out><d>1</d><d>1.1</d><d>2</d></out>");
}

TEST(XsltVarSemantics, NumberInsideVariableSingleLevel) {
    EXPECT_EQ(run(
        "<xsl:template match='/'>"
        "<out><xsl:for-each select='//doc'>"
        "<xsl:variable name='n'>"
        "<xsl:number level='single' count='doc'/>"
        "</xsl:variable>"
        "<d><xsl:value-of select='$n'/></d>"
        "</xsl:for-each></out>"
        "</xsl:template>",
        "<r><doc><doc/></doc><doc/></r>"),
        "<out><d>1</d><d>1</d><d>2</d></out>");
}

TEST(XsltVarSemantics, NumberInsideVariableMatchesDirectNumber) {
    /* Direct xsl:number and the variable-wrapped form agree. */
    const char* xml = "<r><doc/><x/><doc/><doc/></r>";
    std::string direct = run(
        "<xsl:template match='/'>"
        "<out><xsl:for-each select='//doc'>"
        "<n><xsl:number level='any' count='doc'/></n>"
        "</xsl:for-each></out>"
        "</xsl:template>", xml);
    std::string wrapped = run(
        "<xsl:template match='/'>"
        "<out><xsl:for-each select='//doc'>"
        "<xsl:variable name='num'>"
        "<xsl:number level='any' count='doc'/>"
        "</xsl:variable>"
        "<n><xsl:value-of select='$num'/></n>"
        "</xsl:for-each></out>"
        "</xsl:template>", xml);
    EXPECT_EQ(wrapped, direct);
    EXPECT_EQ(wrapped, "<out><n>1</n><n>2</n><n>3</n></out>");
}

TEST(XsltVarSemantics, NumberInsideVariableWithFormat) {
    EXPECT_EQ(run(
        "<xsl:template match='/'>"
        "<out><xsl:for-each select='//doc'>"
        "<xsl:variable name='num'>"
        "<xsl:number level='any' count='doc' format='a'/>"
        "</xsl:variable>"
        "<n><xsl:value-of select='$num'/></n>"
        "</xsl:for-each></out>"
        "</xsl:template>",
        "<r><doc/><doc/></r>"),
        "<out><n>a</n><n>b</n></out>");
}

TEST(XsltVarSemantics, NumberInsideVariableOfGlobal) {
    /* A global variable is evaluated with the DOCUMENT node as context
     * (XSLT §11.4). level="any" count="doc" on the document node has
     * zero matching nodes at or before it — libxslt emits "0", never
     * nothing (the old engine suppressed count 0 and printed empty). */
    EXPECT_EQ(run(
        "<xsl:variable name='num'><xsl:number level='any' count='doc'/></xsl:variable>"
        "<xsl:template match='/'>"
        "<out><xsl:for-each select='//doc'>"
        "<n><xsl:value-of select='$num'/></n>"
        "</xsl:for-each></out></xsl:template>",
        "<r><doc/><doc/></r>"),
        "<out><n>0</n><n>0</n></out>");
}

TEST(XsltVarSemantics, NumberAnyOnDocumentNodeZero) {
    /* Direct xsl:number on the document node matches the variable
     * form and the libxslt oracle: explicit count → "0"; default
     * count → "1"; "/" → "1"; format is ignored for zero. */
    EXPECT_EQ(run(
        "<xsl:template match='/'><out>"
        "<a><xsl:number level='any' count='doc'/></a>"
        "<b><xsl:number level='any'/></b>"
        "<c><xsl:number level='any' count='/'/></c>"
        "<d><xsl:number level='any' count='doc' format='a'/></d>"
        "</out></xsl:template>",
        "<r><doc/><doc/></r>"),
        "<out><a>0</a><b>1</b><c>1</c><d>0</d></out>");
}

TEST(XsltVarSemantics, NumberAnyNonMatchingContext) {
    /* level="any" counts matching nodes at or before the context; the
     * context itself counts only when it matches count. A context
     * before any match is 0 (libxslt oracle). */
    EXPECT_EQ(run(
        "<xsl:template match='/'><out>"
        "<xsl:for-each select='/r/x'>"
        "<a><xsl:number level='any' count='doc'/></a>"
        "<b><xsl:number level='any' count='nomatch'/></b>"
        "</xsl:for-each>"
        "</out></xsl:template>",
        "<r><doc/><x/><doc/></r>"),
        "<out><a>1</a><b>0</b></out>");
    EXPECT_EQ(run(
        "<xsl:template match='/'><out>"
        "<xsl:for-each select='/r/x'>"
        "<a><xsl:number level='any' count='doc'/></a>"
        "</xsl:for-each>"
        "</out></xsl:template>",
        "<r><x/><doc/></r>"),
        "<out><a>0</a></out>");
}

TEST(XsltVarSemantics, NumberValueZeroFormatsAsZero) {
    /* value="0" emits "0" regardless of the format token (libxslt). */
    EXPECT_EQ(run(
        "<xsl:template match='/'><out>"
        "<a><xsl:number value='0' format='a'/></a>"
        "<b><xsl:number value='0' format='i'/></b>"
        "<c><xsl:number value='0' format='1'/></c>"
        "</out></xsl:template>",
        "<r/>"),
        "<out><a>0</a><b>0</b><c>0</c></out>");
}

TEST(XsltVarSemantics, NumberInsideNestedGlobalCapture) {
    /* The Metanorma $contents_ shape: a local $num (xsl:number
     * content) inside a for-each inside a GLOBAL variable's content,
     * consumed by an attribute value template and value-of. */
    EXPECT_EQ(run(
        "<xsl:variable name='contents_'>"
        "<xsl:for-each select='//doc'>"
        "<xsl:variable name='num'>"
        "<xsl:number level='any' count='doc'/>"
        "</xsl:variable>"
        "<x num='{$num}'><xsl:value-of select='$num'/></x>"
        "</xsl:for-each>"
        "</xsl:variable>"
        "<xsl:template match='/'><out>"
        "<xsl:copy-of select='$contents_'/>"
        "</out></xsl:template>",
        "<r><doc/><doc/></r>"),
        "<out><x num=\"1\">1</x><x num=\"2\">2</x></out>");
}

TEST(XsltVarSemantics, NumberInsideRtfNodesetCountsFragment) {
    /* The Metanorma $contents/mnx:doc pattern: xsl:number applied to
     * nodes of an RTF nodeset walks the FRAGMENT tree, not the source
     * document (the target's owning document decides the walk). */
    EXPECT_EQ(run_sheet(
        "<xsl:stylesheet " "xmlns:xsl='http://www.w3.org/1999/XSL/Transform'"
        " xmlns:exsl='http://exslt.org/common'"
        " exclude-result-prefixes='exsl' version='1.0'>"
        "<xsl:template match='/'><out>"
        "<xsl:variable name='frag'><r><doc/><doc/></r></xsl:variable>"
        "<xsl:for-each select='exsl:node-set($frag)/r/doc'>"
        "<n><xsl:number level='any' count='doc'/></n>"
        "</xsl:for-each></out></xsl:template>"
        "</xsl:stylesheet>",
        "<src/>"),
        "<out><n>1</n><n>2</n></out>");
}

/* =====================================================================
 * Text-only variable content bodies + select-valued variables
 * ===================================================================== */

TEST(XsltVarSemantics, TextOnlyVariableBodyValueOf) {
    EXPECT_EQ(run(
        "<xsl:template match='/'><out>"
        "<xsl:variable name='v'>hello world</xsl:variable>"
        "<xsl:value-of select='$v'/>"
        "</out></xsl:template>",
        "<r/>"),
        "<out>hello world</out>");
}

TEST(XsltVarSemantics, TextOnlyVariableBodyFromValueOf) {
    EXPECT_EQ(run(
        "<xsl:template match='/'><out>"
        "<xsl:variable name='v'><xsl:value-of select='/r/@a'/></xsl:variable>"
        "<xsl:value-of select='$v'/>"
        "</out></xsl:template>",
        "<r a='xyz'/>"),
        "<out>xyz</out>");
}

TEST(XsltVarSemantics, TextOnlyVariableBodyInExpression) {
    EXPECT_EQ(run(
        "<xsl:template match='/'><out>"
        "<xsl:variable name='v'>mid</xsl:variable>"
        "<xsl:value-of select='concat(\"[\", $v, \"]\")'/>"
        "<xsl:value-of select='string-length($v)'/>"
        "</out></xsl:template>",
        "<r/>"),
        "<out>[mid]3</out>");
}

TEST(XsltVarSemantics, SelectValuedVariablesUnchanged) {
    EXPECT_EQ(run(
        "<xsl:template match='/'><out>"
        "<xsl:variable name='n' select='2'/>"
        "<xsl:variable name='s' select=\"'abc'\"/>"
        "<xsl:variable name='b' select='$n = 2'/>"
        "<xsl:variable name='nodes' select='//i'/>"
        "<xsl:value-of select='$s'/>-<xsl:value-of select='$n + 1'/>-"
        "<xsl:value-of select='$b'/>-<xsl:value-of select='count($nodes)'/>"
        "</out></xsl:template>",
        "<r><i/><i/></r>"),
        "<out>abc-3-true-2</out>");
}

TEST(XsltVarSemantics, TextOnlyGlobalVariableBodyValueOf) {
    EXPECT_EQ(run(
        "<xsl:variable name='v'>global text</xsl:variable>"
        "<xsl:template match='/'><out>"
        "<xsl:value-of select='$v'/>"
        "</out></xsl:template>",
        "<r/>"),
        "<out>global text</out>");
}

TEST(XsltVarSemantics, ElementVariableContentValueOfAndCopyOf) {
    EXPECT_EQ(run(
        "<xsl:template match='/'><out>"
        "<xsl:variable name='v'><b>hi</b></xsl:variable>"
        "<xsl:value-of select='$v'/>|<xsl:copy-of select='$v'/>"
        "</out></xsl:template>",
        "<r/>"),
        "<out>hi|<b>hi</b></out>");
}

/* =====================================================================
 * 2. Content-valued xsl:param defaults / xsl:with-param content
 *    (§11.6): bind the fragment string value, emit nothing.
 * ===================================================================== */

TEST(XsltVarSemantics, TemplateParamContentDefaultNoLeak) {
    EXPECT_EQ(run(
        "<xsl:template match='/'><out>"
        "<xsl:call-template name='t'/>"
        "</out></xsl:template>"
        "<xsl:template name='t'>"
        "<xsl:param name='a'>left</xsl:param>"
        "<r><xsl:value-of select='$a'/></r>"
        "</xsl:template>",
        "<root/>"),
        "<out><r>left</r></out>");
}

TEST(XsltVarSemantics, TemplateParamContentDefaultInExpression) {
    EXPECT_EQ(run(
        "<xsl:template match='/'><out>"
        "<xsl:call-template name='t'/>"
        "</out></xsl:template>"
        "<xsl:template name='t'>"
        "<xsl:param name='a'>42</xsl:param>"
        "<r><xsl:value-of select='$a + 1'/></r>"
        "</xsl:template>",
        "<root/>"),
        "<out><r>43</r></out>");
}

TEST(XsltVarSemantics, TemplateParamContentDefaultWithMarkup) {
    EXPECT_EQ(run(
        "<xsl:template match='/'><out>"
        "<xsl:call-template name='t'/>"
        "</out></xsl:template>"
        "<xsl:template name='t'>"
        "<xsl:param name='a'><b>bold</b></xsl:param>"
        "<r><xsl:value-of select='$a'/></r>"
        "</xsl:template>",
        "<root/>"),
        "<out><r>bold</r></out>");
}

TEST(XsltVarSemantics, TemplateParamContentDefaultPerInvocation) {
    /* The default content is evaluated once per invocation. */
    EXPECT_EQ(run(
        "<xsl:template match='/'><out>"
        "<xsl:call-template name='t'/>"
        "<xsl:call-template name='t'/>"
        "</out></xsl:template>"
        "<xsl:template name='t'>"
        "<xsl:param name='a'>d</xsl:param>"
        "<r><xsl:value-of select='$a'/></r>"
        "</xsl:template>",
        "<root/>"),
        "<out><r>d</r><r>d</r></out>");
}

TEST(XsltVarSemantics, TemplateParamContentDefaultInsideElement) {
    /* Literal result element in flight at the call site: the default
     * content must not splice into it. */
    EXPECT_EQ(run(
        "<xsl:template match='/'><out><box>"
        "<xsl:call-template name='t'/>"
        "</box></out></xsl:template>"
        "<xsl:template name='t'>"
        "<xsl:param name='a'>boxed</xsl:param>"
        "<r><xsl:value-of select='$a'/></r>"
        "</xsl:template>",
        "<root/>"),
        "<out><box><r>boxed</r></box></out>");
}

TEST(XsltVarSemantics, WithParamContentCallTemplateNoLeak) {
    EXPECT_EQ(run(
        "<xsl:template match='/'><out>"
        "<xsl:call-template name='t'>"
        "<xsl:with-param name='a'>right</xsl:with-param>"
        "</xsl:call-template>"
        "</out></xsl:template>"
        "<xsl:template name='t'>"
        "<xsl:param name='a'>left</xsl:param>"
        "<r><xsl:value-of select='$a'/></r>"
        "</xsl:template>",
        "<root/>"),
        "<out><r>right</r></out>");
}

TEST(XsltVarSemantics, WithParamContentApplyTemplatesNoLeak) {
    EXPECT_EQ(run(
        "<xsl:template match='/'><out>"
        "<xsl:apply-templates select='//i'>"
        "<xsl:with-param name='a'>w</xsl:with-param>"
        "</xsl:apply-templates>"
        "</out></xsl:template>"
        "<xsl:template match='i'>"
        "<xsl:param name='a'>d</xsl:param>"
        "<r><xsl:value-of select='$a'/></r>"
        "</xsl:template>",
        "<root><i/><i/></root>"),
        "<out><r>w</r><r>w</r></out>");
}

TEST(XsltVarSemantics, WithParamContentSelectsOverDefault) {
    EXPECT_EQ(run(
        "<xsl:template match='/'><out>"
        "<xsl:call-template name='t'/>"
        "<xsl:call-template name='t'>"
        "<xsl:with-param name='a'>over</xsl:with-param>"
        "</xsl:call-template>"
        "</out></xsl:template>"
        "<xsl:template name='t'>"
        "<xsl:param name='a'>dflt</xsl:param>"
        "<r><xsl:value-of select='$a'/></r>"
        "</xsl:template>",
        "<root/>"),
        "<out><r>dflt</r><r>over</r></out>");
}

TEST(XsltVarSemantics, WithParamContentWithMarkup) {
    EXPECT_EQ(run(
        "<xsl:template match='/'><out>"
        "<xsl:call-template name='t'>"
        "<xsl:with-param name='a'><i>m</i></xsl:with-param>"
        "</xsl:call-template>"
        "</out></xsl:template>"
        "<xsl:template name='t'>"
        "<xsl:param name='a'>d</xsl:param>"
        "<r><xsl:value-of select='$a'/></r>"
        "</xsl:template>",
        "<root/>"),
        "<out><r>m</r></out>");
}

TEST(XsltVarSemantics, GlobalParamContentDefault) {
    EXPECT_EQ(run(
        "<xsl:param name='g'>global-default</xsl:param>"
        "<xsl:template match='/'><out>"
        "<xsl:value-of select='$g'/>"
        "</out></xsl:template>",
        "<root/>"),
        "<out>global-default</out>");
}

TEST(XsltVarSemantics, GlobalParamContentDefaultInSelectGlobal) {
    EXPECT_EQ(run(
        "<xsl:param name='base'>b</xsl:param>"
        "<xsl:variable name='v' select=\"concat($base, '2')\"/>"
        "<xsl:template match='/'><out>"
        "<xsl:value-of select='$v'/>"
        "</out></xsl:template>",
        "<root/>"),
        "<out>b2</out>");
}

TEST(XsltVarSemantics, GlobalParamCallerOverrideContentDefault) {
    const char* pairs[] = {"p", "'override'"};
    EXPECT_EQ(run_params(
        "<xsl:param name='p'>default</xsl:param>"
        "<xsl:template match='/'><out>"
        "<xsl:value-of select='$p'/>"
        "</out></xsl:template>",
        "<root/>", pairs, 1),
        "<out>override</out>");
}

TEST(XsltVarSemantics, SelectValuedParamDefaultsUnchanged) {
    EXPECT_EQ(run(
        "<xsl:template match='/'><out>"
        "<xsl:call-template name='t'/>"
        "<xsl:call-template name='t'>"
        "<xsl:with-param name='a' select=\"'over'\"/>"
        "</xsl:call-template>"
        "</out></xsl:template>"
        "<xsl:template name='t'>"
        "<xsl:param name='a' select=\"'dflt'\"/>"
        "<r><xsl:value-of select='$a'/></r>"
        "</xsl:template>",
        "<root/>"),
        "<out><r>dflt</r><r>over</r></out>");
}

/* =====================================================================
 * 3. Global variables/params: dependency-driven evaluation (§11.4)
 * ===================================================================== */

TEST(XsltVarSemantics, GlobalForwardReferenceSelect) {
    EXPECT_EQ(run(
        "<xsl:variable name='a' select='$b + 1'/>"
        "<xsl:variable name='b' select='41'/>"
        "<xsl:template match='/'><out>"
        "<xsl:value-of select='$a'/>"
        "</out></xsl:template>",
        "<r/>"),
        "<out>42</out>");
}

TEST(XsltVarSemantics, GlobalForwardReferenceChain) {
    EXPECT_EQ(run(
        "<xsl:variable name='a' select=\"concat($b, 'z')\"/>"
        "<xsl:variable name='b' select=\"concat('y', $c)\"/>"
        "<xsl:variable name='c' select=\"'x'\"/>"
        "<xsl:template match='/'><out>"
        "<xsl:value-of select='$a'/>|<xsl:value-of select='$b'/>|"
        "<xsl:value-of select='$c'/>"
        "</out></xsl:template>",
        "<r/>"),
        "<out>yxz|yx|x</out>");
}

TEST(XsltVarSemantics, GlobalContentBodyForwardReference) {
    EXPECT_EQ(run(
        "<xsl:variable name='a'><xsl:value-of select='$b'/></xsl:variable>"
        "<xsl:variable name='b' select=\"'later'\"/>"
        "<xsl:template match='/'><out>"
        "<xsl:value-of select='$a'/>"
        "</out></xsl:template>",
        "<r/>"),
        "<out>later</out>");
}

TEST(XsltVarSemantics, GlobalForwardReferenceWithXslIf) {
    /* The Metanorma $contents_ shape: an xsl:if inside a global
     * content body tests a global declared later. */
    EXPECT_EQ(run(
        "<xsl:variable name='contents_'>"
        "<xsl:if test='$isGenerateTableIF = \"true\"'>TABLE</xsl:if>"
        "</xsl:variable>"
        "<xsl:variable name='isGenerateTableIF' select=\"'true'\"/>"
        "<xsl:template match='/'><out>"
        "<xsl:value-of select='$contents_'/>"
        "</out></xsl:template>",
        "<r/>"),
        "<out>TABLE</out>");
}

TEST(XsltVarSemantics, GlobalCallsTemplateReadingLaterGlobal) {
    EXPECT_EQ(run(
        "<xsl:variable name='g1'>"
        "<xsl:call-template name='helper'/>"
        "</xsl:variable>"
        "<xsl:variable name='g2' select=\"'late'\"/>"
        "<xsl:template name='helper'>"
        "<xsl:value-of select='$g2'/>"
        "</xsl:template>"
        "<xsl:template match='/'><out>"
        "<xsl:value-of select='$g1'/>"
        "</out></xsl:template>",
        "<r/>"),
        "<out>late</out>");
}

TEST(XsltVarSemantics, GlobalApplyTemplatesReadingLaterGlobal) {
    EXPECT_EQ(run(
        "<xsl:variable name='g1'>"
        "<xsl:apply-templates select='/r/i'/>"
        "</xsl:variable>"
        "<xsl:variable name='suffix' select=\"'!'\"/>"
        "<xsl:template match='i'>"
        "<xsl:value-of select='concat(., $suffix)'/>"
        "</xsl:template>"
        "<xsl:template match='/'><out>"
        "<xsl:value-of select='$g1'/>"
        "</out></xsl:template>",
        "<r><i>a</i><i>b</i></r>"),
        "<out>a!b!</out>");
}

TEST(XsltVarSemantics, GlobalTemplateSeesAllGlobalsConsistently) {
    EXPECT_EQ(run(
        "<xsl:variable name='first' select=\"'A'\"/>"
        "<xsl:variable name='combo'>"
        "<xsl:call-template name='show'/>"
        "</xsl:variable>"
        "<xsl:variable name='second' select=\"'B'\"/>"
        "<xsl:template name='show'>"
        "<xsl:value-of select='concat($first, $second)'/>"
        "</xsl:template>"
        "<xsl:template match='/'><out>"
        "<xsl:value-of select='$combo'/>|"
        "<xsl:call-template name='show'/>"
        "</out></xsl:template>",
        "<r/>"),
        "<out>AB|AB</out>");
}

TEST(XsltVarSemantics, GlobalForwardReferenceAcrossParam) {
    EXPECT_EQ(run(
        "<xsl:variable name='a' select=\"concat($p, '-a')\"/>"
        "<xsl:param name='p'>P</xsl:param>"
        "<xsl:template match='/'><out>"
        "<xsl:value-of select='$a'/>"
        "</out></xsl:template>",
        "<r/>"),
        "<out>P-a</out>");
}

TEST(XsltVarSemantics, UnusedGlobalForwardReferenceIsHarmless) {
    EXPECT_EQ(run(
        "<xsl:variable name='unused' select='$later2'/>"
        "<xsl:variable name='later2' select=\"'u'\"/>"
        "<xsl:template match='/'><out>ok</out></xsl:template>",
        "<r/>"),
        "<out>ok</out>");
}

TEST(XsltVarSemantics, GlobalCycleDetected) {
    RunResult r = run_ex(
        "<xsl:variable name='cyc_a' select='$cyc_b'/>"
        "<xsl:variable name='cyc_b' select='$cyc_a'/>"
        "<xsl:template match='/'><out>"
        "<xsl:value-of select='$cyc_a'/>"
        "</out></xsl:template>",
        "<r/>");
    EXPECT_TRUE(r.failed) << "out=" << r.out;
    EXPECT_NE(r.err.find("cyc_a"), std::string::npos) << r.err;
}

TEST(XsltVarSemantics, GlobalSelfCycleDetected) {
    RunResult r = run_ex(
        "<xsl:variable name='self_cyc' select='$self_cyc'/>"
        "<xsl:template match='/'><out>"
        "<xsl:value-of select='$self_cyc'/>"
        "</out></xsl:template>",
        "<r/>");
    EXPECT_TRUE(r.failed) << "out=" << r.out;
    EXPECT_NE(r.err.find("self_cyc"), std::string::npos) << r.err;
}

TEST(XsltVarSemantics, GlobalCycleThroughTemplateDetected) {
    RunResult r = run_ex(
        "<xsl:variable name='g_a'><xsl:call-template name='h'/></xsl:variable>"
        "<xsl:variable name='g_b' select='$g_a'/>"
        "<xsl:template name='h'>"
        "<xsl:value-of select='$g_b'/>"
        "</xsl:template>"
        "<xsl:template match='/'><out>"
        "<xsl:value-of select='$g_a'/>"
        "</out></xsl:template>",
        "<r/>");
    EXPECT_TRUE(r.failed) << "out=" << r.out;
    EXPECT_TRUE(r.err.find("g_a") != std::string::npos ||
                r.err.find("g_b") != std::string::npos) << r.err;
}

TEST(XsltVarSemantics, GlobalLocalShadowDoesNotTriggerCycle) {
    /* A template-local variable shadowing a global name resolves to
     * the local, never back to the global. */
    EXPECT_EQ(run(
        "<xsl:variable name='x' select=\"'global'\"/>"
        "<xsl:template match='/'><out>"
        "<xsl:for-each select='/r'>"
        "<xsl:variable name='x' select=\"'local'\"/>"
        "<n><xsl:value-of select='$x'/></n>"
        "</xsl:for-each>"
        "<g><xsl:value-of select='$x'/></g>"
        "</out></xsl:template>",
        "<r/>"),
        "<out><n>local</n><g>global</g></out>");
}

/* =====================================================================
 * 4. Absolute paths from an exsl:node-set(RTF) document-node context
 *    resolve against the FRAGMENT's own document root, not the
 *    transform source tree.
 * ===================================================================== */

TEST(XsltVarSemantics, AbsolutePathInsideRtfDocumentNodeContext) {
    /* t15.xsl / t5.xml repro: inside exsl:node-set($cur) the context
     * is the fragment's document node. /mn:root/mn:b, wildcard-child
     * paths and count(//mn:b) must see the fragment (UPDATED);
     * innerRel stays empty (child axis from the document node has no
     * mn:b child) and the nested-root path stays empty (no mn:root
     * child under mn:root). */
    const char* sheet =
        "<?xml version=\"1.0\"?>"
        "<xsl:stylesheet version=\"1.0\""
        " xmlns:xsl=\"http://www.w3.org/1999/XSL/Transform\""
        " xmlns:mn=\"https://www.metanorma.org/ns/standoc\""
        " xmlns:exsl=\"http://exslt.org/common\">"
        "<xsl:output method=\"xml\"/>"
        "<xsl:template match=\"/\">"
        "<xsl:variable name=\"s1\">"
        "<xsl:apply-templates mode=\"m\"/>"
        "</xsl:variable>"
        "<out><xsl:for-each select=\"exsl:node-set($s1)//mn:root\">"
        "<rel><xsl:value-of select=\"mn:b\"/></rel>"
        "<xsl:variable name=\"cur\"><xsl:copy-of select=\".\"/></xsl:variable>"
        "<xsl:for-each select=\"exsl:node-set($cur)\">"
        "<innerRel><xsl:value-of select=\"mn:b\"/></innerRel>"
        "<innerAbs><xsl:value-of select=\"/mn:root/mn:b\"/></innerAbs>"
        "<innerAbs2><xsl:value-of select=\"/*/mn:b\"/></innerAbs2>"
        "<innerAbs3><xsl:value-of select=\"/*/mn:root/mn:b\"/></innerAbs3>"
        "<xsl:call-template name=\"sub\"/>"
        "</xsl:for-each></xsl:for-each></out></xsl:template>"
        "<xsl:template name=\"sub\">"
        "<sub><xsl:value-of select=\"/*/mn:b\"/></sub>"
        "<sub2><xsl:value-of select=\"/mn:root/mn:b\"/></sub2>"
        "<sub3><xsl:value-of select=\"count(//mn:b)\"/></sub3>"
        "</xsl:template>"
        "<xsl:template match=\"@*|node()\" mode=\"m\">"
        "<xsl:copy><xsl:apply-templates select=\"@*|node()\" mode=\"m\"/>"
        "</xsl:copy></xsl:template>"
        "<xsl:template match=\"mn:definition\" mode=\"m\"/>"
        "<xsl:template match=\"mn:preferred\" mode=\"m\"/>"
        "<xsl:template match=\"mn:b\" mode=\"m\">"
        "<xsl:copy>UPDATED</xsl:copy></xsl:template>"
        "</xsl:stylesheet>";
    std::string got = run_sheet(
        sheet,
        "<mn:root xmlns:mn=\"https://www.metanorma.org/ns/standoc\">"
        "<mn:definition>x</mn:definition><mn:b>z</mn:b></mn:root>");
    /* Exact libxslt-oracle output (xsltproc /tmp/t15.xsl /tmp/t5.xml). */
    EXPECT_EQ(got,
        "<out xmlns:mn=\"https://www.metanorma.org/ns/standoc\""
        " xmlns:exsl=\"http://exslt.org/common\">"
        "<rel>UPDATED</rel><innerRel/>"
        "<innerAbs>UPDATED</innerAbs><innerAbs2>UPDATED</innerAbs2>"
        "<innerAbs3/><sub>UPDATED</sub><sub2>UPDATED</sub2>"
        "<sub3>1</sub3></out>");
}

TEST(XsltVarSemantics, AbsolutePathFromRtfDocumentNodeBareSlash) {
    /* Bare `/` from the RTF document node is the fragment's document
     * node: /mn:root/mn:b selects the fragment's root child. */
    std::string got = run_sheet(
        "<xsl:stylesheet xmlns:xsl='http://www.w3.org/1999/XSL/Transform'"
        " xmlns:mn='urn:test:mn' xmlns:exsl='http://exslt.org/common'"
        " exclude-result-prefixes='mn exsl' version='1.0'>"
        "<xsl:template match='/'>"
        "<xsl:variable name='v'><mn:root><mn:b>frag</mn:b></mn:root>"
        "</xsl:variable>"
        "<xsl:for-each select='exsl:node-set($v)'>"
        "<r><xsl:value-of select='/mn:root/mn:b'/></r>"
        "<w><xsl:value-of select='/*/mn:b'/></w>"
        "<c><xsl:value-of select='count(//mn:b)'/></c>"
        "<d><xsl:value-of select='name(/*)'/></d>"
        "</xsl:for-each></xsl:template></xsl:stylesheet>",
        "<mn:root xmlns:mn='urn:test:mn'><mn:b>src</mn:b></mn:root>");
    EXPECT_NE(got.find("<r>frag</r>"), std::string::npos) << got;
    EXPECT_NE(got.find("<w>frag</w>"), std::string::npos) << got;
    EXPECT_NE(got.find("<c>1</c>"), std::string::npos) << got;
    EXPECT_NE(got.find("<d>mn:root</d>"), std::string::npos) << got;
}

TEST(XsltVarSemantics, AbsolutePathFromRtfElementContext) {
    /* A fragment-root element reached through exsl:node-set($v)/mn:root
     * also resolves absolute paths in the fragment document. */
    std::string got = run_sheet(
        "<xsl:stylesheet xmlns:xsl='http://www.w3.org/1999/XSL/Transform'"
        " xmlns:mn='urn:test:mn' xmlns:exsl='http://exslt.org/common'"
        " exclude-result-prefixes='mn exsl' version='1.0'>"
        "<xsl:template match='/'>"
        "<xsl:variable name='v'><mn:root><mn:b>frag</mn:b></mn:root>"
        "</xsl:variable>"
        "<out><xsl:for-each select='exsl:node-set($v)/mn:root'>"
        "<n><xsl:value-of select='/mn:root/mn:b'/></n>"
        "<m><xsl:value-of select='/*/mn:b'/></m>"
        "<k><xsl:value-of select='count(//mn:b)'/></k>"
        "</xsl:for-each></out></xsl:template></xsl:stylesheet>",
        "<mn:root xmlns:mn='urn:test:mn'><mn:b>src</mn:b></mn:root>");
    EXPECT_NE(got.find("<n>frag</n>"), std::string::npos) << got;
    EXPECT_NE(got.find("<m>frag</m>"), std::string::npos) << got;
    EXPECT_NE(got.find("<k>1</k>"), std::string::npos) << got;
}

/* =====================================================================
 * 5. Nested RTF variable whose content calls a named template emitting
 *    multiple sibling nodes (Metanorma $table/$colwidths pattern).
 *    Regression: the inner capture's sibling tail leaked into the outer
 *    fragment append chain and looped forever. Oracle-verified against
 *    xsltproc (libxslt) on /tmp/r1.xsl, /tmp/r2.xsl.
 * ===================================================================== */
TEST(XsltVarSemantics, NestedRtfVariableTemplateMultiSiblingTerm) {
    std::string got = run_sheet(
        "<xsl:stylesheet xmlns:xsl='http://www.w3.org/1999/XSL/Transform'"
        " version='1.0'>"
        "<xsl:output method='xml'/>"
        "<xsl:template match='/'>"
        "<out><xsl:variable name='outer'><A/>"
        "<xsl:variable name='c'><xsl:call-template name='f'/></xsl:variable>"
        "<B/><xsl:copy-of select='$c'/><C/></xsl:variable>"
        "<xsl:copy-of select='$outer'/></out></xsl:template>"
        "<xsl:template name='f'><p>x</p><column width='1'/></xsl:template>"
        "</xsl:stylesheet>",
        "<x/>");
    EXPECT_EQ(got, "<out><A/><B/><p>x</p><column width=\"1\"/><C/></out>");
}

TEST(XsltVarSemantics, NestedRtfVariableTemplateTwoSiblings) {
    std::string got = run_sheet(
        "<xsl:stylesheet xmlns:xsl='http://www.w3.org/1999/XSL/Transform'"
        " version='1.0'>"
        "<xsl:output method='xml'/>"
        "<xsl:template match='/'>"
        "<out><xsl:variable name='outer'><A/>"
        "<xsl:variable name='c'><xsl:call-template name='f'/></xsl:variable>"
        "<B/><xsl:copy-of select='$c'/><C/></xsl:variable>"
        "<xsl:copy-of select='$outer'/></out></xsl:template>"
        "<xsl:template name='f'><p>x</p><q/></xsl:template>"
        "</xsl:stylesheet>",
        "<x/>");
    EXPECT_EQ(got, "<out><A/><B/><p>x</p><q/><C/></out>");
}
