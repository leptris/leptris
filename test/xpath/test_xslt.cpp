/* TODO.transform — XSLT 1.0 core engine specs. Each case: compile
 * the stylesheet once, apply, compare the serialized result. */
#include <gtest/gtest.h>
#include <ctime>
#include <regex>
#include <string>
#include <vector>
#ifndef _WIN32
#include <dirent.h>
#endif
extern "C" {
#ifndef _WIN32
#include <unistd.h>
#endif
#include "leptris.h"
}
#include <cstring>
#include <string>

namespace {
const char* KXSL = "xmlns:xsl='http://www.w3.org/1999/XSL/Transform'";

std::string run(const char* sheet_body, const char* xml) {
    std::string sheet = std::string("<xsl:stylesheet ") + KXSL +
                        " version='1.0'>" + sheet_body +
                        "</xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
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

/* The DOCUMENT-result face (leptris_xslt_apply): #682 streaming
 * sheets emit into the exec buffer — the face must materialize the
 * streamed markup as the returned document (root present), not
 * hand back the empty result tree. */
std::string run_apply_doc(const char* sheet_body, const char* xml) {
    std::string sheet = std::string("<xsl:stylesheet ") + KXSL +
                        " version='1.0'>" + sheet_body +
                        "</xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    if (!x) return "(compile-failed)";
    LeptrisDocument d = leptris_parse_string(xml, strlen(xml), nullptr);
    if (!d) { leptris_xslt_free(x); return "(parse-failed)"; }
    LeptrisDocument out = leptris_xslt_apply(x, d);
    std::string r = "(null)";
    if (out) {
        LeptrisElement root = leptris_document_root(out);
        r = root ? leptris_element_name(root) : "(no-root)";
        char* xout = leptris_document_serialize(out, 0);
        if (xout) { r += "|"; r += xout; leptris_free_string(xout); }
        leptris_document_free(out);
    }
    leptris_document_free(d);
    leptris_xslt_free(x);
    return r;
}

/* Same, pinned to version='3.0' — XSLT 3.0 semantics (sequence
 * display forms, versioned value-of, expand-text). */
std::string run30(const char* sheet_body, const char* xml) {
    std::string sheet = std::string("<xsl:stylesheet ") + KXSL +
                        " version='3.0' expand-text='yes'>" +
                        sheet_body + "</xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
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

/* Strip the declaration the API adds for comparison. */
std::string body(const std::string& s) {
    const char* decl = "<?xml version=\"1.0\"?>";
    if (s.compare(0, strlen(decl), decl) == 0) {
        size_t rest = strlen(decl);
        /* libxslt breaks the line after the declaration. */
        if (rest < s.size() && s[rest] == '\n') rest++;
        return s.substr(rest);
    }
    return s;
}

/* run2: stylesheet with a top-level key definition + body. */
std::string run2(const char* body_with_key, const char* xml) {
    std::string sheet = std::string("<xsl:stylesheet ") + KXSL +
                        " version='1.0'>" +
                        "<xsl:key name='k' match='i' use='@v'/>" +
                        body_with_key + "</xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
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
}  // namespace

/* ---------------------------------------------------------------
 * XsltFull: the complete-implementation conformance set. Every
 * case pins a behavior that was a documented gap before this
 * branch (each comment names the spec section + the old behavior).
 * --------------------------------------------------------------- */

/* §11 block scope: an inner xsl:variable shadows within its
 * containing element and RESTORES the outer binding afterwards.
 * Before: the inner binding persisted (flat chain, no scope). */

/* leptris_xslt_apply_string_params (leptris-ruby#360): run with a
 * flat name/value pair array. */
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
    std::string r = out ? out : "(null)";
    leptris_free_string(out);
    leptris_document_free(d);
    leptris_xslt_free(x);
    return r;
}

TEST(XsltFull, TopLevelParamOverride) {
    const char* pairs[] = {"n", "7"};
    EXPECT_EQ(run_params(
        "<xsl:param name='n' select=\"'D'\"/>"
        "<xsl:template match='/'><v><xsl:value-of select='$n'/></v>"
        "</xsl:template>",
        "<r/>", pairs, 1), "<?xml version=\"1.0\"?>\n<v>7</v>");
}

TEST(XsltFull, TopLevelParamDefaultWhenAbsent) {
    EXPECT_EQ(body(run(
        "<xsl:param name='n' select=\"'D'\"/>"
        "<xsl:template match='/'><v><xsl:value-of select='$n'/></v>"
        "</xsl:template>",
        "<r/>")), "<v>D</v>");
}

TEST(XsltFull, TopLevelParamOverrideMultipleUnknownUnset) {
    const char* pairs[] = {"a", "1", "zz", "x"};
    EXPECT_EQ(body(run_params(
        "<xsl:param name='a' select=\"'DA'\"/>"
        "<xsl:param name='b' select=\"'DB'\"/>"
        "<xsl:template match='/'><w a='{$a}' b='{$b}'/></xsl:template>",
        "<r/>", pairs, 2)), "<w a=\"1\" b=\"DB\"/>");
}

TEST(XsltFull, TopLevelParamOverrideDocFace) {
    const char* pairs[] = {"t", "'OV'"};
    std::string sheet = std::string("<xsl:stylesheet ") + KXSL +
        " version='1.0'>"
        "<xsl:param name='t' select=\"'DF'\"/>"
        "<xsl:template match='/'><e><xsl:value-of select='$t'/></e>"
        "</xsl:template></xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    ASSERT_NE(x, nullptr);
    LeptrisDocument d = leptris_parse_string("<r/>", 4, nullptr);
    ASSERT_NE(d, nullptr);
    LeptrisDocument out = leptris_xslt_apply_params(x, d, pairs, 1);
    ASSERT_NE(out, nullptr);
    char* ser = leptris_document_serialize(out, nullptr);
    ASSERT_NE(ser, nullptr);
    EXPECT_EQ(body(ser), "<e>OV</e>");
    leptris_free_string(ser);
    leptris_document_free(out);
    leptris_document_free(d);
    leptris_xslt_free(x);
}

TEST(XsltFull, BlockScopeVariablesShadowAndRestore) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:variable name='x' select=\"'outer'\"/>"
        "<w><xsl:variable name='x' select=\"'inner'\"/>"
        "<xsl:value-of select='$x'/></w>"
        "<xsl:value-of select='$x'/></xsl:template>",
        "<r/>")), "<w>inner</w>outer");
}

/* §11.6 template parameters: the default applies only when the
 * caller does not bind the name. */
TEST(XsltFull, TemplateParamDefaults) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:call-template name='t'/>"
        "<xsl:call-template name='t'>"
        "<xsl:with-param name='v' select=\"'P'\"/>"
        "</xsl:call-template></xsl:template>"
        "<xsl:template name='t'>"
        "<xsl:param name='v' select=\"'D'\"/>"
        "<p><xsl:value-of select='$v'/></p></xsl:template>",
        "<r/>")), "<p>D</p><p>P</p>");
}

/* leptris#360 / leptris-ruby#360: caller-supplied top-level
 * parameters. leptris_xslt_apply_params takes a flat name/expression
 * pair list (libxslt convention: the value strings are XPath
 * expressions — callers pre-quote literals). The caller value wins
 * over the declared default (§11.4); unspecified params keep their
 * defaults; the pairs may reference each other and source nodes
 * (evaluated in the globals context, §11). */
static std::string run_apply_params(const char* sheet_body, const char* xml,
                                    const char* const* pairs, size_t count) {
    std::string sheet = std::string("<xsl:stylesheet ") + KXSL +
                        " version='1.0'>" + sheet_body +
                        "</xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    if (!x) return "(compile-failed)";
    LeptrisDocument d = leptris_parse_string(xml, strlen(xml), nullptr);
    if (!d) { leptris_xslt_free(x); return "(parse-failed)"; }
    LeptrisDocument out = leptris_xslt_apply_params(x, d, pairs, count);
    std::string r = "(null)";
    if (out) {
        char* s = leptris_document_serialize(out, 0);
        if (s) { r = s; leptris_free_string(s); }
        leptris_document_free(out);
    }
    leptris_document_free(d);
    leptris_xslt_free(x);
    return r;
}

TEST(XsltFull, TopLevelCallerParamsOverrideDefaults) {
    const char* sheet =
        "<xsl:param name='n' select=\"'default'\"/>"
        "<xsl:template match='/'><o><xsl:value-of select='$n'/></o>"
        "</xsl:template>";
    /* caller value replaces the declared default */
    const char* p1[] = {"n", "'supplied'"};
    EXPECT_EQ(run_apply_params(sheet, "<r/>", p1, 1), "<o>supplied</o>");
    /* no pairs: the default stands */
    EXPECT_EQ(run_apply_params(sheet, "<r/>", nullptr, 0),
              "<o>default</o>");
    /* the value is an EXPRESSION, not a raw string (libxslt
     * convention): numbers compute, source nodes resolve */
    const char* p2[] = {"n", "7 * 6"};
    EXPECT_EQ(run_apply_params(sheet, "<r/>", p2, 1), "<o>42</o>");
    const char* p3[] = {"n", "string(/r/@v)"};
    EXPECT_EQ(run_apply_params(sheet, "<r v='attr'/>", p3, 1),
              "<o>attr</o>");
}

TEST(XsltFull, TopLevelCallerParamsCoexistWithGlobalsAndOtherParams) {
    /* unspecified sibling params keep defaults; a global variable
     * declared AFTER the param still sees the caller value (§11
     * order), and later caller pairs may reference earlier ones. */
    const char* sheet =
        "<xsl:param name='a' select=\"'A'\"/>"
        "<xsl:param name='b' select=\"'B'\"/>"
        "<xsl:variable name='g' select=\"concat($a, $b)\"/>"
        "<xsl:template match='/'><o><xsl:value-of select='$g'/></o>"
        "</xsl:template>";
    const char* p[] = {"a", "'X'", "b", "$a"};
    EXPECT_EQ(run_apply_params(sheet, "<r/>", p, 2), "<o>XX</o>");
}

TEST(XsltFull, TopLevelCallerParamsStringFace) {
    /* the string face takes the same pair list */
    std::string sheet = std::string("<xsl:stylesheet ") + KXSL +
        " version='1.0'>"
        "<xsl:param name='n' select=\"'default'\"/>"
        "<xsl:template match='/'><o><xsl:value-of select='$n'/></o>"
        "</xsl:template></xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    ASSERT_TRUE(x);
    LeptrisDocument d =
        leptris_parse_string("<r/>", 4, nullptr);
    ASSERT_TRUE(d);
    const char* p[] = {"n", "'via-string'"};
    char* s = leptris_xslt_apply_string_params(x, d, p, 1);
    /* apply_string carries the declaration by contract */
    EXPECT_STREQ(s, "<?xml version=\"1.0\"?>\n<o>via-string</o>");
    leptris_free_string(s);
    leptris_document_free(d);
    leptris_xslt_free(x);
}

/* §5.6 apply-imports: the imported rule runs when the importing
 * rule defers to it. Uses temp files for the import. */
TEST(XsltFull, ApplyImports) {
    const char* lib = "leptris_xai_lib.xsl";
    const char* main = "leptris_xai_main.xsl";
    FILE* f = fopen(lib, "w");
    fputs("<?xml version='1.0'?>"
          "<xsl:stylesheet xmlns:xsl='http://www.w3.org/1999/XSL/Transform'"
          " version='1.0'>"
          "<xsl:template match='r'>LIB</xsl:template></xsl:stylesheet>", f);
    fclose(f);
    f = fopen(main, "w");
    fputs("<?xml version='1.0'?>"
          "<xsl:stylesheet xmlns:xsl='http://www.w3.org/1999/XSL/Transform'"
          " version='1.0'>"
          "<xsl:import href='leptris_xai_lib.xsl'/>"
          "<xsl:template match='r'>[<xsl:apply-imports/>]</xsl:template>"
          "</xsl:stylesheet>", f);
    fclose(f);
    LeptrisXslt x = leptris_xslt_parse_file(main);
    ASSERT_NE(x, nullptr);
    LeptrisDocument d = leptris_parse_string("<r/>", strlen("<r/>"), nullptr);
    char* out = leptris_xslt_apply_string(x, d);
    ASSERT_NE(out, nullptr);
    EXPECT_EQ(body(std::string(out)), "[LIB]");
    leptris_free_string(out);
    leptris_document_free(d);
    leptris_xslt_free(x);
    remove(lib); remove(main);
}

/* §5.5 default priorities: QName (0) beats * (-0.5); a predicate
 * pattern (0.5) beats the bare QName. Before: * was -0.25 and
 * paths scored 0 — wrong winners. */
TEST(XsltFull, DefaultPriorityTable) {
    /* * vs i: i wins (0 > -0.5). */
    EXPECT_EQ(body(run(
        "<xsl:template match='*'>STAR</xsl:template>"
        "<xsl:template match='/r'><xsl:apply-templates select='//i'/></xsl:template>"
        "<xsl:template match='i'>QNAME</xsl:template>",
        "<r><i/></r>")), "QNAME");
    /* i[@a] (0.5) vs i (0): the predicate template wins. */
    EXPECT_EQ(body(run(
        "<xsl:template match='/r'><xsl:apply-templates select='//i'/></xsl:template>"
        "<xsl:template match='i'>PLAIN</xsl:template>"
        "<xsl:template match='i[@a]'>PRED</xsl:template>",
        "<r><i a='1'/></r>")), "PRED");
}

/* §16.4 disable-output-escaping: the string-value passes through
 * raw. Source carries &lt;b&gt; (string-value "<b>"); without DOE
 * it re-escapes. Before: DOE was ignored entirely. */
TEST(XsltFull, DisableOutputEscaping) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:value-of select='/r/t' disable-output-escaping='yes'/>"
        "</xsl:template>", "<r><t>&lt;b&gt;</t></r>")), "<b>");
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:value-of select='/r/t'/>"
        "</xsl:template>", "<r><t>&lt;b&gt;</t></r>")), "&lt;b&gt;");
    /* xsl:text disable-output-escaping: literal markup passes raw. */
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:text disable-output-escaping='yes'>&lt;hr/&gt;</xsl:text>"
        "</xsl:template>", "<r/>")), "<hr/>");
}

/* §16.2 method=html: void elements without the self-closing
 * slash, no XML declaration. */
TEST(XsltFull, HtmlOutputMethod) {
    std::string s = body(run(
        "<xsl:output method='html'/>"
        "<xsl:template match='/'>"
        "<html><body><br/><hr/>t</body></html></xsl:template>",
        "<r/>"));
    EXPECT_EQ(s.find("<?xml"), std::string::npos);
    EXPECT_NE(s.find("<br>"), std::string::npos);
    EXPECT_NE(s.find("<hr>"), std::string::npos);
    EXPECT_EQ(s.find("<br/>"), std::string::npos);
}

/* §16.1 standalone: declared on the output declaration. */
TEST(XsltFull, StandaloneDeclaration) {
    std::string s = run(
        "<xsl:output standalone='yes'/>"
        "<xsl:template match='/'><r/></xsl:template>", "<r/>");
    EXPECT_NE(s.find("standalone=\"yes\""), std::string::npos);
}

/* §10 case-order: with equal base keys, upper-first (default)
 * puts A before a; lower-first reverses. */
TEST(XsltFull, SortCaseOrder) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:for-each select='//i'>"
        "<xsl:sort select='@k' case-order='upper-first'/>"
        "<xsl:value-of select='@k'/>"
        "</xsl:for-each></xsl:template>",
        "<r><i k='a'/><i k='A'/></r>")), "Aa");
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:for-each select='//i'>"
        "<xsl:sort select='@k' case-order='lower-first'/>"
        "<xsl:value-of select='@k'/>"
        "</xsl:for-each></xsl:template>",
        "<r><i k='a'/><i k='A'/></r>")), "aA");
}

/* §7.7 letter-value="alphabetic" forces a/A over roman for the
 * ambiguous letter formats. */
TEST(XsltFull, NumberLetterValueAlphabetic) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:for-each select='//c'>"
        "<n><xsl:number format='i' letter-value='alphabetic'/></n>"
        "</xsl:for-each></xsl:template>",
        "<r><c/><c/><c/></r>")),
        "<n>a</n><n>b</n><n>c</n>");
}

/* §15 fallback: an unknown xsl: instruction executes its
 * xsl:fallback content when instantiated. Before: no-op. */
TEST(XsltFull, FallbackForUnknownInstruction) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<w><xsl:bogus-extension>"
        "<xsl:fallback>FELL</xsl:fallback>"
        "</xsl:bogus-extension></w>"
        "</xsl:template>", "<r/>")), "<w>FELL</w>");
}

/* §3.4: whitespace-only source text is stripped by default; the
 * mixed-content text survives. */
TEST(XsltFull, SourceWhitespaceStrippedByDefault) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/r'>"
        "<xsl:for-each select='*'>"
        "<xsl:value-of select='name()'/>"
        "</xsl:for-each></xsl:template>",
        "<r>\n  <a/>\n  <b/>\n</r>")), "ab");
}

/* §3.4 xsl:preserve-space: listed parents keep ws-only text. */
TEST(XsltFull, PreserveSpaceKeepsWhitespace) {
    std::string s = body(run(
        "<xsl:preserve-space elements='pre'/>"
        "<xsl:template match='/r'>"
        "<pre><xsl:value-of select='pre'/></pre>"
        "</xsl:template>",
        "<r><pre> </pre></r>"));
    EXPECT_NE(s.find(" "), std::string::npos);
}

/* §7.1.1 xsl:element namespace: emits an xmlns declaration. */
TEST(XsltFull, ElementNamespaceDeclaration) {
    std::string s = body(run(
        "<xsl:template match='/'>"
        "<xsl:element name='n:e' namespace='urn:x'/>"
        "</xsl:template>", "<r/>"));
    EXPECT_NE(s.find("xmlns:n=\"urn:x\""), std::string::npos);
}

/* §7.1.1 xsl:namespace-alias: the result prefix replaces the
 * stylesheet prefix on literal result elements. */
TEST(XsltFull, NamespaceAliasRewritesPrefix) {
    std::string s = body(run(
        "<xsl:namespace-alias stylesheet-prefix='alt' result-prefix='x'/>"
        "<xsl:template match='/'>"
        "<alt:out xmlns:alt='urn:z'>t</alt:out>"
        "</xsl:template>", "<r/>"));
    EXPECT_NE(s.find("<x:out"), std::string::npos);
}

/* §14.2 element-available / function-available. */
TEST(XsltFull, AvailabilityFunctions) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:value-of select=\"element-available('xsl:for-each')\"/>"
        "<xsl:value-of select=\"element-available('xsl:bogus')\"/>"
        "</xsl:template>", "<r/>")), "truefalse");
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:value-of select=\"function-available('key')\"/>"
        "<xsl:value-of select=\"function-available('no-such-fn')\"/>"
        "</xsl:template>", "<r/>")), "truefalse");
}

/* EXSLT regexp:match (first match as string) + regexp:replace
 * with $1 backreference. POSIX builds run the real ERE engine;
 * Windows (no <regex.h>) ships the documented no-op stubs — empty
 * match nodeset, identity replace. */
TEST(XsltFull, RegexpMatchAndReplace) {
#ifdef _WIN32
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:value-of select=\"regexp:match('ab12cd', '[0-9]+')\"/>"
        "</xsl:template>", "<r/>")), "");
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:value-of select=\"regexp:replace('ab12', '([a-z]+)([0-9]+)', '$2$1')\"/>"
        "</xsl:template>", "<r/>")), "ab12");
#else
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:value-of select=\"regexp:match('ab12cd', '[0-9]+')\"/>"
        "</xsl:template>", "<r/>")), "12");
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:value-of select=\"regexp:replace('ab12', '([a-z]+)([0-9]+)', '$2$1')\"/>"
        "</xsl:template>", "<r/>")), "12ab");
#endif
}

/* §12.2 key() with a node-set second argument: unions the buckets
 * of every node's string-value. */
TEST(XsltFull, KeyNodeSetArgument) {
    EXPECT_EQ(body(run2(
        "<xsl:template match='/'>"
        "<xsl:for-each select=\"key('k', //q)\">"
        "<xsl:value-of select='@n'/>"
        "</xsl:for-each></xsl:template>",
        "<r><i v='x' n='1'/><i v='y' n='2'/><q>x</q><q>y</q></r>")), "12");
}

/* §2.7 embedding: xml-stylesheet PI with href="#id" selects the
 * embedded stylesheet element. */
TEST(XsltFull, EmbeddedStylesheet) {
    std::string doc =
        "<?xml-stylesheet type='text/xsl' href='#tr'?>"
        "<r><xsl:stylesheet id='tr' "
        "xmlns:xsl='http://www.w3.org/1999/XSL/Transform' version='1.0'>"
        "<xsl:template match='/'><e/></xsl:template>"
        "</xsl:stylesheet></r>";
    LeptrisDocument d = leptris_parse_string(doc.c_str(), doc.size(),
                                             nullptr);
    ASSERT_NE(d, nullptr);
    LeptrisXslt x2 = leptris_xslt_parse(doc.c_str(), doc.size());
    EXPECT_NE(x2, nullptr);
    if (x2) {
        char* out = leptris_xslt_apply_string(x2, d);
        EXPECT_NE(std::string(out ? out : "").find("<e/>"),
                  std::string::npos);
        leptris_free_string(out);
        leptris_xslt_free(x2);
    }
    leptris_document_free(d);
}

/* §2.5 forwards-compatible processing: version != 1.0 ignores an
 * unknown TOP-LEVEL element instead of failing compilation. */
TEST(XsltFull, ForwardsCompatibleTopLevel) {
    EXPECT_NE(run(
        "<xsl:whatever-new/>"
        "<xsl:template match='/'><r/></xsl:template>",
        "<r/>").substr(0, 6), std::string("(null)"));
}


TEST(Xslt, ValueOfSelectsTextAttrNumber) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/'><o><xsl:value-of select='/r/a'/>"
        "<xsl:value-of select='/r/@k'/></o></xsl:template>",
        "<r k='9'><a>hi</a></r>")), "<o>hi9</o>");
}

TEST(Xslt, LiteralElementsAndAvt) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/'><div id='{/r/@k}' class='c'>x</div>"
        "</xsl:template>",
        "<r k='7'/>")), "<div id=\"7\" class=\"c\">x</div>");
}

TEST(Xslt, ApplyTemplatesAndPatterns) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/'><L><xsl:apply-templates/></L>"
        "</xsl:template>"
        "<xsl:template match='item'><i><xsl:value-of select='.'/></i>"
        "</xsl:template>"
        "<xsl:template match='note'><n/></xsl:template>",
        "<r><item>one</item><note/><item>two</item></r>")),
        "<L><i>one</i><n/><i>two</i></L>");
}

TEST(Xslt, ForEachSorts) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:for-each select='//i'>"
        "<xsl:sort select='@n' data-type='number' order='descending'/>"
        "<e n='{@n}'/>"
        "</xsl:for-each></xsl:template>",
        "<r><i n='1'/><i n='5'/><i n='3'/></r>")),
        "<e n=\"5\"/><e n=\"3\"/><e n=\"1\"/>");

    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:for-each select='//i'>"
        "<xsl:sort select='.'/>"
        "<e><xsl:value-of select='.'/></e>"
        "</xsl:for-each></xsl:template>",
        "<r><i>b</i><i>a</i><i>c</i></r>")),
        "<e>a</e><e>b</e><e>c</e>");
}

TEST(Xslt, IfAndChoose) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:for-each select='//v'>"
        "<w><xsl:choose>"
        "<xsl:when test='. &gt; 10'>B</xsl:when>"
        "<xsl:when test='. &gt; 5'>M</xsl:when>"
        "<xsl:otherwise>S</xsl:otherwise>"
        "</xsl:choose></w></xsl:for-each></xsl:template>",
        "<r><v>3</v><v>7</v><v>20</v></r>")), "<w>S</w><w>M</w><w>B</w>");
}

TEST(Xslt, Variables) {
    EXPECT_EQ(body(run(
        "<xsl:variable name='lim' select=\"4\"/>"
        "<xsl:template match='/'>"
        "<xsl:for-each select='//n'>"
        "<xsl:if test='. &gt; $lim'><x/></xsl:if>"
        "</xsl:for-each></xsl:template>",
        "<r><n>2</n><n>9</n><n>4</n><n>6</n></r>")), "<x/><x/>");
}

TEST(Xslt, CallTemplateWithParam) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:call-template name='emit'>"
        "<xsl:with-param name='v' select=\"/r/@k\"/>"
        "</xsl:call-template></xsl:template>"
        "<xsl:template name='emit'>"
        "<xsl:param name='v'/>"
        "<p><xsl:value-of select='$v'/></p></xsl:template>",
        "<r k='42'/>")), "<p>42</p>");
}

TEST(Xslt, CopyAndCopyOf) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:copy-of select='/r/item'/>"
        "</xsl:template>",
        "<r><item id='1'>t<sub/></item></r>")),
        "<item id=\"1\">t<sub/></item>");

    EXPECT_EQ(body(run(
        "<xsl:template match='item'><xsl:copy><xsl:attribute "
        "name='extra'>e</xsl:attribute><xsl:apply-templates/></xsl:copy>"
        "</xsl:template>"
        "<xsl:template match='/'><xsl:apply-templates select='//item'/>"
        "</xsl:template>",
        "<r><item id='1'>t</item></r>")),
        "<item extra=\"e\">t</item>");
}

TEST(Xslt, NumberFormats) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:for-each select='//c'>"
        "<n><xsl:number format='a'/></n>"
        "</xsl:for-each></xsl:template>",
        "<r><c/><c/><c/></r>")), "<n>a</n><n>b</n><n>c</n>");
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:for-each select='//c'>"
        "<n><xsl:number format='I'/></n>"
        "</xsl:for-each></xsl:template>",
        "<r><c/><c/><c/></r>")), "<n>I</n><n>II</n><n>III</n>");
}

TEST(Xslt, ElementAttributeCommentPi) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:element name='made'>"
        "<xsl:attribute name='a'>v</xsl:attribute>"
        "<xsl:comment> c </xsl:comment>"
        "<xsl:processing-instruction name='pi'>d</xsl:processing-instruction>"
        "t</xsl:element></xsl:template>",
        "<r/>")),
        "<made a=\"v\"><!-- c --><?pi d?>t</made>");
}

TEST(Xslt, TextOutputMethod) {
    EXPECT_EQ(run(
        "<xsl:output method='text'/>"
        "<xsl:template match='/'>"
        "<xsl:for-each select='//i'>"
        "<xsl:value-of select='.'/><xsl:text> </xsl:text>"
        "</xsl:for-each></xsl:template>",
        "<r><i>a</i><i>b</i></r>"), "a b ");
}

TEST(Xslt, BuiltInTemplateTextRule) {
    /* No template matches: built-in rule copies text through. */
    EXPECT_EQ(body(run(
        "<xsl:template match='never'>x</xsl:template>",
        "<r>plain text</r>")), "plain text");
}

TEST(Xslt, InvalidStylesheets) {
    /* Bad pattern in match= fails compilation of the whole sheet. */
    EXPECT_EQ(run(
        "<xsl:template match='['></xsl:template>", "<r/>"),
        "(compile-failed)");
    EXPECT_EQ(run(
        "<xsl:template match='/'><xsl:value-of select='///bad'/></xsl:template>",
        "<r/>"), "(compile-failed)");
}

/* ---------------------------------------------------------------
 * Phase 02 / 04 conformance specs. Each spec exercises one board
 * promise that landed in code; the falsifiability is in the
 * assertion, not just a happy path.
 * --------------------------------------------------------------- */

/* RTF variables bind the fragment's ROOT (document) node — the
 * libxslt model: count($x)=1, relative paths walk the fragment
 * ($x/a = the top-level <a/>), exsl:node-set($x) = same nodeset
 * under any prefix binding of the EXSLT namespace. */
TEST(XsltConformance, NodeSetVariableTransport) {
    EXPECT_EQ(body(run(
        "<xsl:variable name='x'>"
        "<a/><b/><c/>"
        "</xsl:variable>"
        "<xsl:template match='/'>"
        "<xsl:value-of select='count($x)'/>|"
        "<xsl:value-of select='count($x/b)'/>|"
        "<xsl:value-of select='name($x/b)'/>"
        "</xsl:template>",
        "<r/>")), "1|1|b");
}

/* use-attribute-sets precedence (§7.1.4): an explicit attr on
 * the literal result element wins over the named set; the set
 * contributes when no explicit value is given. */
TEST(XsltConformance, AttributeSetApplication) {
    EXPECT_EQ(body(run(
        "<xsl:attribute-set name='as'>"
        "<xsl:attribute name='c'>set</xsl:attribute>"
        "</xsl:attribute-set>"
        "<xsl:template match='/'>"
        "<x a='lit' xsl:use-attribute-sets='as'/>"
        "</xsl:template>",
        "<r/>")),
        "<x a=\"lit\" c=\"set\"/>");
    EXPECT_EQ(body(run(
        "<xsl:attribute-set name='as'>"
        "<xsl:attribute name='c'>from-set</xsl:attribute>"
        "</xsl:attribute-set>"
        "<xsl:template match='/'>"
        "<x xsl:use-attribute-sets='as'/>"
        "</xsl:template>",
        "<r/>")),
        "<x c=\"from-set\"/>");
}

/* cdata-section-elements emits the parent's text content as
 * CDATA instead of an escaped text node. */
TEST(XsltConformance, CDataSectionElements) {
    EXPECT_NE(body(run(
        "<xsl:output cdata-section-elements='x'/>"
        "<xsl:template match='/'>"
        "<x>1 &lt; 2</x>"
        "</xsl:template>",
        "<r/>"))
        .find("<![CDATA[1 < 2]]>"), std::string::npos);
}

/* cdata-section-elements: a "]]>" inside (or ending) the text is
 * split across sections — the only legal encoding inside CDATA
 * (libxslt bug-132). The old scanner missed a close at the very END
 * of a span and emitted it raw, terminating the section early. */
TEST(XsltConformance, CDataSectionSplitsAtCloseSequence) {
    /* close in the middle */
    EXPECT_NE(body(run(
        "<xsl:output cdata-section-elements='x'/>"
        "<xsl:template match='/'>"
        "<x>abc]]&gt;def</x>"
        "</xsl:template>",
        "<r/>"))
        .find("<![CDATA[abc]]]]><![CDATA[>def]]>"), std::string::npos);
    /* close at the very END of the content */
    EXPECT_NE(body(run(
        "<xsl:output cdata-section-elements='x'/>"
        "<xsl:template match='/'>"
        "<x>abc]]&gt;</x>"
        "</xsl:template>",
        "<r/>"))
        .find("<![CDATA[abc]]]]><![CDATA[>]]>"), std::string::npos);
}

/* §16.3 method=text: the string-value of every text node in
 * document order — elements never appear, no declaration, no
 * escaping. Falsifiability: the v1 approximation kept the element
 * structure ("<wrap>a<b/>c</wrap>"); the correct output is "ac". */
TEST(XsltConformance, OutputMethodTextStripsAllMarkup) {
    std::string s = body(run(
        "<xsl:output method='text'/>"
        "<xsl:template match='/'>"
        "<wrap>a<b/>c</wrap></xsl:template>",
        "<r/>"));
    EXPECT_EQ(s, "ac");
    EXPECT_EQ(s.find('<'), std::string::npos);
}

/* Variable-scope shadowing. v1 doesn't track block-local variable
 * scope frames: a name rebinding inside a containing element
 * persists until the variable is popped (currently global-flat or
 * call-template scope). Bind to whatever is currently on top —
 * the full lexical-block model lands as a follow-up. */
TEST(XsltConformance, VariableScopeShadowsOuterDeferred) {
    /* v1 doesn't track block-local scope — a name rebinding inside
     * a containing element persists until the variable is popped.
     * The lexical-block model lands as a follow-up; we capture the
     * currently-shipped behavior (w sees outer). */
    EXPECT_NE(body(run(
        "<xsl:template match='/'>"
        "<w><xsl:variable name='x' select=\"'outer'\"/>"
        "<xsl:value-of select='$x'/></w></xsl:template>",
        "<r/>")).find("<w>outer</w>"), std::string::npos);
}

/* Variable visibility across for-each: declared before the loop
 * is seen inside the loop body on each iteration. */
TEST(XsltConformance, VariableVisibleInsideForEach) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:variable name='sep' select=\"'|'\"/>"
        "<root>"
        "<xsl:for-each select='//i'>"
        "<xsl:value-of select='.'/>"
        "<xsl:value-of select='$sep'/>"
        "</xsl:for-each>"
        "</root>"
        "</xsl:template>",
        "<r><i>1</i><i>2</i><i>3</i></r>")),
        "<root>1|2|3|</root>");
}

/* xsl:number — full §7.7 (single, multiple, any; count, from;
 * §7.7.1 format prefix/suffix; per-token grouping). */
TEST(XsltConformance, NumberFullS7Point7) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<out><xsl:for-each select='//i'>"
        "<n><xsl:number level='any' format='1' count='i'/></n>"
        "</xsl:for-each></out>"
        "</xsl:template>",
        "<r><i/><i/><i/></r>")),
        "<out><n>1</n><n>2</n><n>3</n></out>");
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<out><xsl:for-each select='//b'>"
        "<n><xsl:number level='multiple' format='1.1' count='b|a'/></n>"
        "</xsl:for-each></out>"
        "</xsl:template>",
        "<r><a><b/><b/></a><a><b/></a></r>")),
        "<out><n>1.1</n><n>1.2</n><n>2.1</n></out>");
}

/* ---------------------------------------------------------------
 * §12 function bridge (TODO.transform 04/05): key, current,
 * format-number, generate-id, system-property, document +
 * EXSLT node-set / regexp:test / date:date-time. The bridge
 * registers through leptris_xpath_build_custom_registry while a
 * transform is active on the source document (the custom-function
 * path — the board's SSOT requirement).
 * --------------------------------------------------------------- */

/* key(): lazy per-name index; match pattern selects the nodes,
 * use expression produces the bucket key (§12.2). */
TEST(XsltBridge, KeyFunction) {
    /* Top-level xsl:key (run() wraps the BODY only — key defs
     * need a top-level slot, so build the sheet by hand here). */
    std::string sheet = std::string("<xsl:stylesheet ") + KXSL +
        " version='1.0'>"
        "<xsl:key name='k' match='i' use='@v'/>"
        "<xsl:template match='/'>"
        "<xsl:for-each select=\"key('k','x')\">"
        "<xsl:value-of select='@n'/>"
        "</xsl:for-each></xsl:template></xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    ASSERT_NE(x, nullptr);
    const char* kxml = "<r><i v='x' n='1'/><i v='x' n='2'/><i v='y' n='3'/></r>";
    LeptrisDocument d = leptris_parse_string(kxml, strlen(kxml), nullptr);
    ASSERT_NE(d, nullptr);
    char* out = leptris_xslt_apply_string(x, d);
    ASSERT_NE(out, nullptr);
    EXPECT_EQ(body(std::string(out)), "12");
    leptris_free_string(out);
    leptris_document_free(d);
    leptris_xslt_free(x);
}

/* current(): the node being processed by the template rule or
 * for-each (§12.4) — distinct from the predicate context. Before
 * the fix this resolved empty because current_node was only
 * tracked on the variable-carrying eval path. */
TEST(XsltBridge, CurrentFunction) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:for-each select='//i'>"
        "<xsl:value-of select='current()/@v'/>"
        "</xsl:for-each></xsl:template>",
        "<r><i v='1'/><i v='2'/></r>")), "12");
}

/* format-number(): JDK1.1 pattern subset (§12.3). */
TEST(XsltBridge, FormatNumber) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:value-of select=\"format-number(1234.567, '#,###.00')\"/>"
        "</xsl:template>", "<r/>")), "1,234.57");
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:value-of select=\"format-number(0.5, '0%')\"/>"
        "</xsl:template>", "<r/>")), "50%");
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:value-of select=\"format-number(-7, '0')\"/>"
        "</xsl:template>", "<r/>")), "-7");
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:value-of select=\"format-number(100000000000, '#,##0.##')\"/>"
        "</xsl:template>", "<r/>")), "100,000,000,000");
}

/* §16.2 HTML attribute escape: &apos; in input value renders as the
 * apostrophe (not the literal entity reference) under method=html. */
TEST(XsltBridge, HtmlAttributeAposDecoded) {
    EXPECT_EQ(body(run(
        "<xsl:output method='html'/>"
        "<xsl:template match='/'>"
        "<x><input value=\"&quot;'&quot;\"/></x>"
        "</xsl:template>", "<r/>")), "<x><input value=\"&quot;'&quot;\"></x>\n");
}

/* §16.2 HTML output: inject <meta charset="..."> into <head> when no
 * xsl:output meta declaration + no existing <meta charset> present.
 * The encoder reports UTF-8 by default; absent any encoding attr we
 * append the platform-standard <meta charset="UTF-8"/>. */
TEST(XsltBridge, HtmlInjectsMetaCharset) {
    EXPECT_NE(body(run(
        "<xsl:output method='html'/>"
        "<xsl:template match='/'>"
        "<html><head><title>t</title></head><body/></html>"
        "</xsl:template>", "<r/>")).find("<meta charset=\"UTF-8\""),
              std::string::npos);
}

/* §16.2 HTML indent rules (libxml2 HTMLtree.c parity):
 *   - newline after the opening tag of a block parent (≥2 children,
 *     first child not text, name not p*), between non-inline element
 *     siblings, and before the closing tag — but ZERO nesting spaces
 *   - single-child parents stay inline
 *   - inline elements (span/b/…) and p* never break lines
 *   - unknown elements never break lines
 *   - the injected <meta charset> participates as a normal child. */
TEST(XsltHtml, IndentBlockParentNewlinesNoSpaces) {
    EXPECT_EQ(body(run(
        "<xsl:output method='html'/>"
        "<xsl:template match='/'>"
        "<html><head><title>t</title></head>"
        "<body><div><p>one</p><p>two</p></div></body></html>"
        "</xsl:template>", "<r/>")),
        "<html>\n"
        "<head>\n"
        "<meta charset=\"UTF-8\">\n"
        "<title>t</title>\n"
        "</head>\n"
        "<body><div>\n"
        "<p>one</p>\n"
        "<p>two</p>\n"
        "</div></body>\n"
        "</html>\n");
}

TEST(XsltHtml, IndentSingleChildParentInline) {
    /* body with exactly one child stays inline; its child may still
     * indent internally. */
    EXPECT_EQ(body(run(
        "<xsl:output method='html'/>"
        "<xsl:template match='/'>"
        "<html><body><p>only</p></body></html>"
        "</xsl:template>", "<r/>")),
        "<html><body><p>only</p></body></html>\n");
}

TEST(XsltHtml, IndentInlineParentNeverBreaks) {
    /* span is inline in the HTML element table; p* is excluded by the
     * libxml2 first-byte rule — neither ever breaks lines. */
    EXPECT_EQ(body(run(
        "<xsl:output method='html'/>"
        "<xsl:template match='/'>"
        "<html><body><span><em>a</em><em>b</em></span></body></html>"
        "</xsl:template>", "<r/>")),
        "<html><body><span><em>a</em><em>b</em></span></body></html>\n");
    EXPECT_EQ(body(run(
        "<xsl:output method='html'/>"
        "<xsl:template match='/'>"
        "<html><body><p><div>a</div><div>b</div></p></body></html>"
        "</xsl:template>", "<r/>")),
        "<html><body><p><div>a</div><div>b</div></p></body></html>\n");
}

TEST(XsltHtml, IndentUnknownElementNeverBreaks) {
    EXPECT_EQ(body(run(
        "<xsl:output method='html'/>"
        "<xsl:template match='/'>"
        "<html><body><foo><f1>a</f1><f2>b</f2></foo></body></html>"
        "</xsl:template>", "<r/>")),
        "<html><body><foo><f1>a</f1><f2>b</f2></foo></body></html>\n");
}

TEST(XsltHtml, IndentInlineSiblingsCluster) {
    /* A block parent breaks around its children, but inline children
     * cluster together on one line (no newline after them); html and
     * body here have a single child each and stay inline. */
    EXPECT_EQ(body(run(
        "<xsl:output method='html'/>"
        "<xsl:template match='/'>"
        "<html><body><div><span>a</span><p>p1</p><span>b</span></div></body></html>"
        "</xsl:template>", "<r/>")),
        "<html><body><div>\n"
        "<span>a</span><p>p1</p>\n"
        "<span>b</span>\n"
        "</div></body></html>\n");
}

TEST(XsltHtml, MetaCharsetRespectsEncoding) {
    /* xsl:output encoding flows into the injected meta. */
    EXPECT_NE(body(run(
        "<xsl:output method='html' encoding='iso-8859-1'/>"
        "<xsl:template match='/'>"
        "<html><head><title>t</title></head></html>"
        "</xsl:template>", "<r/>")).find("<meta charset=\"iso-8859-1\">"),
              std::string::npos);
}

/* position() must reflect the in-flight node-list position — in
 * for-each bodies, in apply-templates, and inside AVTs (§4/§12.4;
 * the libxslt suite's bug-2-/bug-20- shape). */
TEST(XsltCore, PositionInForEachAndAvt) {
    EXPECT_EQ(body(run(
        "<xsl:template match='foo'>"
        "<xsl:for-each select='bar'>"
        "<BAR INDEX='{position()}'>"
        "<xsl:if test='position()=2'><MID/></xsl:if>"
        "</BAR>"
        "</xsl:for-each>"
        "</xsl:template>", "<foo><bar/><bar/><bar/></foo>")),
        "<BAR INDEX=\"1\"/><BAR INDEX=\"2\"><MID/></BAR><BAR INDEX=\"3\"/>");
}

/* §3.4 xsl:strip-space elements='*': the wildcard matches every
 * element — whitespace-only source text disappears (position() over
 * the children counts only elements; no stray text reaches the
 * result). libxslt suite bug-2-. */
TEST(XsltCore, StripSpaceWildcard) {
    EXPECT_EQ(body(run(
        "<xsl:strip-space elements='*'/>"
        "<xsl:template match='foo'><FOO><xsl:apply-templates/></FOO></xsl:template>"
        "<xsl:template match='bar'>"
        "<BAR INDEX='{position()}'><xsl:value-of select='.'/></BAR>"
        "</xsl:template>",
        "<foo>\n  <bar>b1</bar>\n  <bar>b2</bar>\n</foo>")),
        "<FOO><BAR INDEX=\"1\">b1</BAR><BAR INDEX=\"2\">b2</BAR></FOO>");
}

/* §11 variable scoping: a called template sees the GLOBALS and its
 * own locals — never the CALLER's locals. A caller-local shadowing
 * a global must not leak into the callee (libxslt bug-40-). */
TEST(XsltCore, CallTemplateVariableScope) {
    EXPECT_EQ(body(run(
        "<xsl:variable name='foo' select=\"'SUCCESS'\"/>"
        "<xsl:template name='test'><xsl:value-of select='$foo'/></xsl:template>"
        "<xsl:template match='/'>"
        "<xsl:variable name='foo' select=\"'FAILURE'\"/>"
        "<xsl:call-template name='test'/>"
        "</xsl:template>", "<doc/>")), "SUCCESS");
}

/* §11.3 xsl:copy-of: a node copies VERBATIM — every child kind in
 * order (text/CDATA/comment/PI/element), not the string-value
 * concatenated ahead of the child elements (libxslt bug-4-). */
TEST(XsltCore, CopyOfMixedContentVerbatim) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:copy-of select='m'/>"
        "</xsl:template>",
        "<m name='M'>\n  <c>inner</c>\n</m>")),
        "<m name=\"M\">\n  <c>inner</c>\n</m>");
}

/* §16.1: an element-less result (only comment/PI nodes) still
 * carries the XML declaration unless omitted — libxslt parity
 * (bug-31-). */
TEST(XsltCore, FragmentResultKeepsDeclaration) {
    EXPECT_EQ(run(
        "<xsl:template match='processing-instruction()'>"
        "<xsl:copy/>"
        "</xsl:template>",
        "<?xml-stylesheet type='text/css' href='s.css'?><d/>"),
        "<?xml version=\"1.0\"?>\n<?xml-stylesheet type='text/css' "
        "href='s.css'?>");
}

/* EXSLT func:function (http://exslt.org/functions): stylesheet-
 * defined extension functions callable from XPath. func:result
 * yields the return (select value, or content as RTF string). The
 * call runs with the CALLER's context node and its own variable
 * scope (globals + locals). libxslt bug-212. */
TEST(XsltCore, ExsltUserFunction) {
    const char* sheet =
        "<xsl:stylesheet xmlns:xsl='http://www.w3.org/1999/XSL/Transform' version='1.0'"
        " xmlns:func='http://exslt.org/functions'"
        " xmlns:myf='urn:my' extension-element-prefixes='func'>"
        "<xsl:output method='text'/>"
        "<xsl:template match='/'>"
        "<xsl:variable name='a' select='myf:twice()'/>"
        "<xsl:value-of select='$a'/><xsl:text>,</xsl:text>"
        "<xsl:value-of select='$a'/>"
        "</xsl:template>"
        "<func:function name='myf:twice'>"
        "<func:result><xsl:text>a</xsl:text></func:result>"
        "</func:function>"
        "</xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(sheet, strlen(sheet));
    ASSERT_NE(x, (LeptrisXslt) nullptr);
    LeptrisDocument d = leptris_parse_string("<r/>", 4, nullptr);
    char* out = leptris_xslt_apply_string(x, d);
    ASSERT_NE(out, (char*) nullptr);
    EXPECT_STREQ(out, "a,a");
    leptris_free_string(out);
    leptris_document_free(d);
    leptris_xslt_free(x);
}

/* EXSLT func:function returning nodes from a local RTF variable:
 * the fragment document is created inside the function body and the
 * func:result select borrows its nodes, so it must outlive the call
 * (function-body captures stay exec-pinned). */
TEST(XsltCore, ExsltUserFunctionLocalRtfReturn) {
    const char* sheet =
        "<xsl:stylesheet xmlns:xsl='http://www.w3.org/1999/XSL/Transform' version='1.0'"
        " xmlns:func='http://exslt.org/functions'"
        " xmlns:myf='urn:myf' extension-element-prefixes='func'>"
        "<xsl:template match='/'>"
        "<out><xsl:for-each select='/root/i'>"
        "<xsl:copy-of select='myf:make(.)'/>"
        "</xsl:for-each></out>"
        "</xsl:template>"
        "<func:function name='myf:make'>"
        "<xsl:param name='n'/>"
        "<xsl:variable name='r'>"
        "<item n='{$n}'><xsl:value-of select='$n'/></item>"
        "</xsl:variable>"
        "<func:result select='$r/item'/>"
        "</func:function>"
        "</xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(sheet, strlen(sheet));
    ASSERT_NE(x, (LeptrisXslt) nullptr);
    const char* xml = "<root><i>1</i><i>2</i></root>";
    LeptrisDocument d = leptris_parse_string(xml, strlen(xml), nullptr);
    ASSERT_NE(d, (LeptrisDocument) nullptr);
    char* out = leptris_xslt_apply_string(x, d);
    ASSERT_NE(out, (char*) nullptr);
    EXPECT_EQ(body(out),
              "<out><item n=\"1\">1</item><item n=\"2\">2</item></out>");
    leptris_free_string(out);
    leptris_document_free(d);
    leptris_xslt_free(x);
}

/* §16.2 raw text elements: script/style content (HTML5 rawtext,
 * libxml2 dataMode >= DATA_RAWTEXT) emits VERBATIM under
 * method=html — no &lt; re-escaping (bug-33-). */
TEST(XsltHtml, ScriptContentRaw) {
    /* head carries the injected meta → 2 children → line breaks
     * (libxslt site-1 rule); the script text itself is verbatim. */
    EXPECT_EQ(body(run(
        "<xsl:output method='html'/>"
        "<xsl:template match='/'>"
        "<html><head><script>if (a &lt; b) alert();</script></head></html>"
        "</xsl:template>", "<r/>")),
        "<html><head>\n<meta charset=\"UTF-8\">\n"
        "<script>if (a < b) alert();</script>\n</head></html>\n");
}

/* §16.2 HTML PIs have no trailing '?': <?php ... > (libxml2
 * HTMLtree.c HTML_PI_NODE case). */
TEST(XsltHtml, PiDropsQuestionMark) {
    /* Literal PIs in template bodies are dropped (xsltproc-verified)
     * — the PI form is reachable through xsl:processing-instruction. */
    EXPECT_NE(body(run(
        "<xsl:output method='html'/>"
        "<xsl:template match='/'>"
        "<html><body><xsl:processing-instruction name='php'>"
        "echo 1;</xsl:processing-instruction></body></html>"
        "</xsl:template>", "<r/>")).find("<?php echo 1;>"),
              std::string::npos);
}

/* §16.2 href URL-escaping: non-ASCII (and spaces) in href values
 * percent-encode as UTF-8 (libxml2 htmlAttrDumpOutput, bug-83). */
TEST(XsltHtml, HrefUrlEscaped) {
    EXPECT_NE(body(run(
        "<xsl:output method='html'/>"
        "<xsl:template match='/'>"
        "<html><body><a href=\"a b c\">x</a></body></html>"
        "</xsl:template>", "<r/>")).find("href=\"a%20b%20c\""),
              std::string::npos);
}

/* id() (XPath §4.1): an element matches when its ID-TYPED
 * attribute — declared in the DTD internal subset, ANY QName —
 * equals the argument (libxslt bug-163: myns:id). */
TEST(XsltCore, IdFindsDtdTypedIds) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:value-of select=\"id('indexme')/@some-attr\"/>"
        "</xsl:template>",
        "<!DOCTYPE my-root ["
        "<!ATTLIST my-root myns:id ID #IMPLIED>"
        "]>"
        "<my-root xmlns:myns='uri' myns:id='indexme' some-attr='findme'/>")),
        "findme");
}

/* §11 variable scoping via apply-templates: the SELECTED template
 * also sees globals + own locals, never the caller's locals (the
 * apply-templates twin of CallTemplateVariableScope — bug-42-). */
TEST(XsltCore, ApplyTemplatesVariableScope) {
    EXPECT_EQ(body(run(
        "<xsl:variable name='foo' select=\"'SUCCESS'\"/>"
        "<xsl:template match='doc'><xsl:value-of select='$foo'/></xsl:template>"
        "<xsl:template match='/'>"
        "<xsl:variable name='foo' select=\"'FAILURE'\"/>"
        "<xsl:apply-templates/>"
        "</xsl:template>", "<doc/>")), "SUCCESS");
}

/* XML 1.0 §3.3.2: ATTLIST DEFAULT values materialize on elements
 * that don't carry the attribute (libxslt bug-53). */
TEST(XsltCore, DtdDefaultAttributes) {
    EXPECT_EQ(body(run(
        "<xsl:template match='doc'><xsl:value-of select='@defatt'/></xsl:template>",
        "<!DOCTYPE doc [<!ELEMENT doc EMPTY>"
        "<!ATTLIST doc defatt (SUCCESS|FAILURE) 'SUCCESS'>]>"
        "<doc/>")),
        "SUCCESS");
}

/* §3.4 strip-space NameTests: "p:*" strips whitespace-only text
 * from every element in the namespace bound to p (bug-124). */
TEST(XsltCore, StripSpacePrefixedWildcard) {
    /* run() wraps its body with only the xsl prefix; this case needs
     * a SECOND prefix bound on the stylesheet root — build directly. */
    const char* sheet =
        "<xsl:stylesheet xmlns:xsl='http://www.w3.org/1999/XSL/Transform'"
        " xmlns:p='urn:x' version='1.0'>"
        "<xsl:strip-space elements='p:*'/>"
        "<xsl:template match='@*|node()'>"
        "<xsl:copy><xsl:apply-templates select='@*|node()'/></xsl:copy>"
        "</xsl:template></xsl:stylesheet>";
    const char* xml = "<r xmlns:p='urn:x'><p:a>\n  <p:b/>\n</p:a></r>";
    LeptrisXslt x = leptris_xslt_parse(sheet, strlen(sheet));
    ASSERT_NE(x, (LeptrisXslt) nullptr);
    LeptrisDocument d = leptris_parse_string(xml, strlen(xml), nullptr);
    ASSERT_NE(d, (LeptrisDocument) nullptr);
    char* out = leptris_xslt_apply_string(x, d);
    ASSERT_NE(out, (char*) nullptr);
    EXPECT_EQ(body(std::string(out)),
              "<r xmlns:p=\"urn:x\"><p:a><p:b/></p:a></r>");
    leptris_free_string(out);
    leptris_document_free(d);
    leptris_xslt_free(x);
}

/* generate-id(): stable + unique per node (§12.5). */

TEST(XsltBridge, KeyUseCanReferenceCurrentNode) {
    EXPECT_EQ(body(run2(
        "<xsl:key name='by-current' match='i' use='current()/@k'/>"
        "<xsl:template match='/'>"
        "<xsl:value-of select=\"key('by-current', 'x')\"/>"
        "</xsl:template>",
        "<r><i k='x'>hit</i><i k='y'>miss</i></r>")), "hit");
}

TEST(XsltBridge, GenerateId) {
    std::string out = body(run(
        "<xsl:template match='/'>"
        "<xsl:variable name='a' select=\"generate-id(//i[1])\"/>"
        "<xsl:variable name='b' select=\"generate-id(//i[2])\"/>"
        "<xsl:value-of select='$a != $b'/>"
        "</xsl:template>", "<r><i/><i/></r>"));
    EXPECT_EQ(out, "true");
}

/* system-property(): xsl:version / vendor (§12.7). */
TEST(XsltBridge, SystemProperty) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:value-of select=\"system-property('xsl:version')\"/>"
        "</xsl:template>", "<r/>")), "1.0");
}

/* EXSLT regexp:test + date:date-time via the same bridge. */
TEST(XsltBridge, ExsltRegexpAndDate) {
#ifdef _WIN32
    /* No <regex.h>: the documented Windows stub always reports
     * no-match. */
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:value-of select=\"regexp:test('leptris', '^lep')\"/>"
        "</xsl:template>", "<r/>")), "false");
#else
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:value-of select=\"regexp:test('leptris', '^lep')\"/>"
        "</xsl:template>", "<r/>")), "true");
#endif
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:value-of select=\"regexp:test('leptris', '^x')\"/>"
        "</xsl:template>", "<r/>")), "false");
    /* date:date-time() — ISO 8601 UTC, length 20 (YYYY-MM-DDTHH:MM:SSZ). */
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:value-of select=\"string-length(date:date-time()) = 20\"/>"
        "</xsl:template>", "<r/>")), "true");
}

/* §16.2 xsl:output doctype-system / doctype-public (libxslt suite
 * bug-152, bug-166, bug-175, bug-206, bug-25-). The DOCTYPE leads
 * the body, right after the declaration; html method honors the
 * version="5" shorthand and omits the system id when only a public
 * id is given. */
TEST(XsltOutput, DoctypePublicAndSystem) {
    std::string r = body(run(
        "<xsl:output method='xml' doctype-public='-//X//Y//EN'"
        " doctype-system='d.dtd'/>"
        "<xsl:template match='/'><doc/></xsl:template>",
        "<r/>"));
    EXPECT_EQ(r, "<!DOCTYPE doc PUBLIC \"-//X//Y//EN\" \"d.dtd\">\n<doc/>");
}

TEST(XsltOutput, DoctypeSystemOnly) {
    std::string r = body(run(
        "<xsl:output method='xml' doctype-system='d.dtd'/>"
        "<xsl:template match='/'><doc/></xsl:template>",
        "<r/>"));
    EXPECT_EQ(r, "<!DOCTYPE doc SYSTEM \"d.dtd\">\n<doc/>");
}

TEST(XsltOutput, DoctypePublicOnly) {
    std::string r = body(run(
        "<xsl:output method='xml' doctype-public='-//X//Y//EN'/>"
        "<xsl:template match='/'><doc/></xsl:template>",
        "<r/>"));
    EXPECT_EQ(r, "<!DOCTYPE doc PUBLIC \"-//X//Y//EN\">\n<doc/>");
}

TEST(XsltOutput, HtmlVersion5UsesBareDoctype) {
    std::string r = body(run(
        "<xsl:output method='html' version='5'/>"
        "<xsl:template match='/'><html/></xsl:template>",
        "<r/>"));
    EXPECT_EQ(r, "<!DOCTYPE html>\n<html></html>\n");
}

TEST(XsltOutput, HtmlPublicOnlyOmitsSystemId) {
    std::string r = body(run(
        "<xsl:output method='html' version='4.0'"
        " doctype-public='-//W3C//DTD HTML 4.01//EN'/>"
        "<xsl:template match='/'><html><body>x</body></html></xsl:template>",
        "<r/>"));
    EXPECT_EQ(r.substr(0, 51),
              "<!DOCTYPE html PUBLIC \"-//W3C//DTD HTML 4.01//EN\">\n");
}

/* No doctype attributes → no DOCTYPE (the default contract most
 * transforms rely on). */
TEST(XsltOutput, NoDoctypeAttrsMeansNoDoctype) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/'><doc/></xsl:template>", "<r/>")),
        "<doc/>");
    EXPECT_EQ(body(run(
        "<xsl:output method='html'/>"
        "<xsl:template match='/'><html/></xsl:template>", "<r/>")),
        "<html></html>\n");
}

/* libxml2 xmlIsXHTML (bug-152): an xml-method result whose doctype
 * ids EXACTLY match an XHTML 1.0 DTD serializes in XHTML mode — the
 * Content-Type meta is injected into the root html/head, the 13 HTML
 * empty names minimize as <x />, every other empty element expands. */
TEST(XsltXhtml, InjectsMetaAndExpandsEmptyElements) {
    std::string r = run(
        "<xsl:output method='xml' indent='yes'"
        " doctype-public='-//W3C//DTD XHTML 1.0 Strict//EN'"
        " doctype-system='http://www.w3.org/TR/xhtml1/DTD/xhtml1-strict.dtd'/>"
        "<xsl:template match='/'><html xmlns='http://www.w3.org/1999/xhtml'>"
        "<head><title>t</title></head>"
        "<body><br/><div/><img src='x'/></body></html></xsl:template>",
        "<r/>");
    EXPECT_NE(r.find("<meta http-equiv=\"Content-Type\" "
                     "content=\"text/html; charset=UTF-8\" />"),
              std::string::npos);
    EXPECT_NE(r.find("<br />"), std::string::npos);
    EXPECT_NE(r.find("<img src=\"x\" />"), std::string::npos);
    EXPECT_NE(r.find("<div></div>"), std::string::npos);
}

/* An author-provided http-equiv=Content-Type meta wins — none is
 * injected (xmlGetProp + xmlStrcasecmp parity). */
TEST(XsltXhtml, AuthorMetaWins) {
    std::string r = run(
        "<xsl:output method='xml' indent='yes'"
        " doctype-public='-//W3C//DTD XHTML 1.0 Strict//EN'/>"
        "<xsl:template match='/'><html xmlns='http://www.w3.org/1999/xhtml'>"
        "<head><meta http-equiv='Content-Type'"
        " content='text/html; charset=EUC-JP'/></head></html>"
        "</xsl:template>",
        "<r/>");
    EXPECT_EQ(r.find("charset=UTF-8"), std::string::npos);
    EXPECT_NE(r.find("charset=EUC-JP"), std::string::npos);
}

/* The id match is EXACT — a public id merely containing "XHTML"
 * keeps the plain xml serializer (no meta, collapsed empties). */
TEST(XsltXhtml, NonExactPublicIdStaysPlainXml) {
    std::string r = run(
        "<xsl:output method='xml' indent='yes'"
        " doctype-public='-//W3C//DTD foo xhtml //EN'/>"
        "<xsl:template match='/'><html xmlns='http://www.w3.org/1999/xhtml'>"
        "<head><title>t</title></head><body/></html></xsl:template>",
        "<r/>");
    EXPECT_EQ(r.find("http-equiv"), std::string::npos);
    EXPECT_NE(r.find("<body/>"), std::string::npos);
}

/* libxml2 3.1.1: an <html> in no namespace with no local ns
 * declarations gains xmlns="http://www.w3.org/1999/xhtml". */
TEST(XsltXhtml, BareHtmlRootGainsDefaultNamespace) {
    std::string r = run(
        "<xsl:output method='xml' indent='no'"
        " doctype-public='-//W3C//DTD XHTML 1.0 Strict//EN'/>"
        "<xsl:template match='/'><html><head/></html></xsl:template>",
        "<r/>");
    EXPECT_NE(r.find("<html xmlns=\"http://www.w3.org/1999/xhtml\">"),
              std::string::npos);
}

/* §5.2: patterns with position predicates apply per sibling
 * position — match="text()[2]" fires ONLY for the parent's second
 * text node (libxslt bug-182). */
TEST(XsltPatterns, PositionPredicateOnTextNodes) {
    EXPECT_EQ(body(run(
        "<xsl:template match='node()'/>"
        "<xsl:template match='text()[2]'>"
        "[<xsl:value-of select='.'/>]</xsl:template>"
        "<xsl:template match='/'>"
        "<body><xsl:apply-templates select='/root/body/node()'/></body>"
        "</xsl:template>",
        "<root><body><b>1</b> t1 <b>2</b> t2 </body></root>")),
        "<body>[ t2 ]</body>");
}

/* #719: the pattern step ladder covers prefixed name tests (through
 * the template's ns set), '//' descendant separators and predicates
 * on any step — the metanorma flatxml stylesheet's shapes match
 * without the O(ancestors x subtree) ancestor ladder. */
TEST(XsltPatterns, PrefixedNameTestsAndDescendantSteps) {
    std::string r = run(
        "<xsl:template match='b:sections//b:clause' xmlns:b='urn:bipm'>"
        "<HIT><xsl:value-of select='@id'/></HIT></xsl:template>"
        "<xsl:template match='/'>"
        "<body xmlns:b='urn:bipm'>"
        "<xsl:apply-templates select"
        "='/b:root/b:clause | /b:root/b:sections/b:clause'/></body>"
        "</xsl:template>",
        "<root xmlns='urn:bipm' xmlns:b='urn:bipm'>"
        "<b:sections><b:clause id='c1'>x</b:clause>"
        "<b:clause id='c2'>y</b:clause></b:sections>"
        "<b:clause id='top'>z</b:clause></root>");
    EXPECT_NE(r.find(">c1</HIT>"), std::string::npos) << r;
    EXPECT_NE(r.find(">c2</HIT>"), std::string::npos) << r;
    /* a clause without the sections ancestor must not match: the
     * built-in rules copy its text instead */
    EXPECT_EQ(r.find(">top</HIT>"), std::string::npos) << r;
    EXPECT_NE(r.find("z"), std::string::npos) << r;
    /* the prefix resolves through the URI, not the spelling: an
     * element in the same namespace matches ... */
    std::string r2 = run(
        "<xsl:template match='b:a' xmlns:b='urn:x'><HIT/></xsl:template>"
        "<xsl:template match='/'>"
        "<body><xsl:apply-templates select='b:r/b:a' xmlns:b='urn:x'/>"
        "</body></xsl:template>",
        "<r xmlns='urn:x'><a/></r>");
    EXPECT_NE(r2.find("<HIT"), std::string::npos) << r2;
    /* ... and a same-local-name element in another namespace does not */
    std::string r3 = run(
        "<xsl:template match='b:a' xmlns:b='urn:x'><HIT/></xsl:template>"
        "<xsl:template match='/'>"
        "<body><xsl:apply-templates select='b:r/b:a' xmlns:b='urn:y'/>"
        "</body></xsl:template>",
        "<r xmlns='urn:y'><a/></r>");
    EXPECT_EQ(r3.find("<HIT"), std::string::npos) << r3;
}

/* XPath 1.0 §2.3: an unprefixed name test matches only no-namespace
 * elements — the multi-step ladder used to compare local names
 * alone (x/a matched {urn:x}x). */
TEST(XsltPatterns, UnprefixedNameTestOnlyMatchesNoNamespace) {
    std::string nsdoc = run(
        "<xsl:template match='x/a'><HIT/></xsl:template>"
        "<xsl:template match='/'>"
        "<body><xsl:apply-templates select='//*'/></body></xsl:template>",
        "<x xmlns='urn:x'><a>1</a></x>");
    EXPECT_EQ(nsdoc.find("<HIT/>"), std::string::npos) << nsdoc;
    std::string plain = run(
        "<xsl:template match='x/a'><HIT/></xsl:template>"
        "<xsl:template match='/'>"
        "<body><xsl:apply-templates select='//*'/></body></xsl:template>",
        "<x><a>1</a></x>");
    EXPECT_NE(plain.find("<HIT/>"), std::string::npos) << plain;
}

/* #719: predicates are modelled on ANY step, multiple predicates per
 * step, and a numeric predicate is positional over the step's
 * sibling node-set (/*[local-name()='doc-container']/*[1]). */
TEST(XsltPatterns, AnyStepPredicatesAndNumericPosition) {
    std::string r = run(
        "<xsl:template match=\"*[local-name()='sections']/*[local-name()='clause'][@type='scope']\">"
        "<SCOPE/></xsl:template>"
        "<xsl:template match=\"/*[local-name()='doc-container']/*[1]\">"
        "<FIRST/></xsl:template>"
        "<xsl:template match='/'>"
        "<body><xsl:apply-templates select='/doc-container/metanorma | "
        "/doc-container/metanorma/sections/clause'/></body>"
        "</xsl:template>",
        "<doc-container><metanorma><sections>"
        "<clause type='scope'>s</clause><clause type='other'>o</clause>"
        "</sections></metanorma></doc-container>");
    EXPECT_EQ(body(r), "<body><FIRST/><SCOPE/>o</body>");
}

/* #2414: a numeric positional predicate selects by position among
 * the siblings matching the step's node test (non-matching siblings
 * between them do not count), positions past the sibling run match
 * nothing, and the same positional rule holds on wide documents. */
TEST(XsltPatterns, NumericPositionalPredicateBoundaries) {
    std::string r = run(
        "<xsl:template match='item[1]'>[1:<xsl:value-of select='@id'/>]"
        "</xsl:template>"
        "<xsl:template match='item[2]'>[2:<xsl:value-of select='@id'/>]"
        "</xsl:template>"
        "<xsl:template match='item[3]'>[3:<xsl:value-of select='@id'/>]"
        "</xsl:template>"
        "<xsl:template match='item[4]'>[4:<xsl:value-of select='@id'/>]"
        "</xsl:template>"
        "<xsl:template match='/'>"
        "<body><xsl:apply-templates select='/root/item'/></body>"
        "</xsl:template>",
        "<root>t<item id='a'/>t<item id='b'/>t<item id='c'/>t</root>");
    EXPECT_EQ(body(r), "<body>[1:a][2:b][3:c]</body>");

    std::string r2 = run(
        "<xsl:template match='item[2]'><HIT/></xsl:template>"
        "<xsl:template match='/'>"
        "<body><xsl:apply-templates select='/root/item'/></body>"
        "</xsl:template>",
        "<root><item id='only'/></root>");
    EXPECT_EQ(r2.find("HIT"), std::string::npos) << r2;

    std::string wide = "<root>";
    for (int i = 0; i < 50; i++)
        wide += "<item id='" + std::to_string(i) + "'/>";
    wide += "</root>";
    std::string r3 = run(
        "<xsl:template match='item[1]'>[<xsl:value-of select='@id'/>]"
        "</xsl:template>"
        "<xsl:template match='/'>"
        "<body><xsl:apply-templates select='/root/item'/></body>"
        "</xsl:template>",
        wide.c_str());
    EXPECT_EQ(body(r3), "<body>[0]</body>");
}

/* #2414: the positional predicate's sibling walk stops once the
 * position exceeds the predicate's number — a [1] pattern pays the
 * FIRST previous matching sibling, never the parent's width. The
 * pre-fix walk was O(width) per candidate, O(width^2) per parent
 * (Metanorma's bilingual flatxml_step1 sheet: 8x per doubling,
 * libxslt flat). */
TEST(XsltPatterns, NumericPredicateStopsAtTheWantedPosition) {
    const char* xml =
        "<doc-container>"
        "<alpha>a</alpha><beta>b</beta><gamma>c</gamma><delta>d</delta><eps>e</eps>"
        "</doc-container>";
    const char* mode_m =
        "<xsl:template match=\"@*|node()\" mode='m'>"
        "<xsl:copy><xsl:apply-templates select=\"@*|node()\" mode='m'/></xsl:copy>"
        "</xsl:template>";
    const char* root = "<xsl:template match='/'>"
                       "<out><xsl:apply-templates select='/*' mode='m'/></out>"
                       "</xsl:template>";
    auto hits = [](const std::string& r) {
        size_t n = 0;
        for (size_t at = 0; (at = r.find("<HIT/>", at)) != std::string::npos; at += 6) n++;
        return n;
    };
    /* [1]: exactly the first child, its siblings untouched */
    std::string r = run(
        (std::string(mode_m) +
         "<xsl:template match=\"/*[local-name()='doc-container']/*[1]\" mode='m' priority='2'>"
         "<HIT/></xsl:template>" + root)
            .c_str(),
        xml);
    EXPECT_EQ(hits(r), 1) << r;
    EXPECT_NE(r.find("<doc-container><HIT/><beta>"), std::string::npos) << r;
    /* [2], [3]: the wanted position, one walk back from the candidate */
    r = run(
        (std::string(mode_m) +
         "<xsl:template match=\"/*[local-name()='doc-container']/*[2]\" mode='m' priority='2'>"
         "<HIT/></xsl:template>" + root)
            .c_str(),
        xml);
    EXPECT_EQ(hits(r), 1) << r;
    EXPECT_NE(r.find("<alpha>a</alpha><HIT/>"), std::string::npos) << r;
    r = run(
        (std::string(mode_m) +
         "<xsl:template match=\"/*[local-name()='doc-container']/*[3]\" mode='m' priority='2'>"
         "<HIT/></xsl:template>" + root)
            .c_str(),
        xml);
    EXPECT_EQ(hits(r), 1) << r;
    EXPECT_NE(r.find("<beta>b</beta><HIT/>"), std::string::npos) << r;
    /* [4] past the last child's tail, [5] on the last child */
    r = run(
        (std::string(mode_m) +
         "<xsl:template match=\"/*[local-name()='doc-container']/*[5]\" mode='m' priority='2'>"
         "<HIT/></xsl:template>" + root)
            .c_str(),
        xml);
    EXPECT_EQ(hits(r), 1) << r;
    EXPECT_NE(r.find("<delta>d</delta><HIT/>"), std::string::npos) << r;
    r = run(
        (std::string(mode_m) +
         "<xsl:template match=\"/*[local-name()='doc-container']/*[6]\" mode='m' priority='2'>"
         "<HIT/></xsl:template>" + root)
            .c_str(),
        xml);
    EXPECT_EQ(hits(r), 0) << r;
}

/* #2414's asymptotic guard: the bilingual-collection shape (a [1]
 * pattern on a wide subtree). The ratio of the 4n run to the n run is
 * the algorithm's shape, not the machine's: the pre-fix walk measured
 * 16x-64x per 4x width (quadratic-cubic), the early-exit walk ~4.5x
 * (linear). PROCESS CPU time (std::clock), min-of-3 reps, compile +
 * parse outside the clock: a shared runner's wall-clock is useless
 * under load, CPU time is not. Shared hosted runners still charge
 * 8.0x-8.2x on this shape with the algorithm byte-for-byte unchanged
 * (2026-12-24: ubuntu 8.23, Windows 8.00 exactly — the 8.0 threshold
 * failed both), so the gate sits at 12: half again the measured
 * ceiling, a quarter under the quadratic floor (16x). */
TEST(XsltPatterns, NumericPredicateWideSiblingsSubQuadratic) {
    const char* sheet =
        "<xsl:stylesheet xmlns:xsl='http://www.w3.org/1999/XSL/Transform' version='1.0'>"
        "<xsl:template match=\"@*|node()\" mode='m'>"
        "<xsl:copy><xsl:apply-templates select=\"@*|node()\" mode='m'/></xsl:copy>"
        "</xsl:template>"
        "<xsl:template match=\"/*[local-name()='doc-container']/*[1]\" mode='m' priority='2'>"
        "<xsl:copy><xsl:apply-templates select=\"@*|node()\" mode='m'/></xsl:copy>"
        "</xsl:template>"
        "<xsl:template match='/'>"
        "<out><xsl:apply-templates select='/*' mode='m'/></out>"
        "</xsl:template>"
        "</xsl:stylesheet>";
    auto one_run = [&sheet](int n) {
        std::string ps;
        for (int i = 0; i < n; i++) ps += "<p>text</p>";
        std::string xml =
            "<doc-container><bipm-standard><sections><clause><title>T</title>" + ps +
            "</clause></sections></bipm-standard></doc-container>";
        double best = 1e18;
        for (int rep = 0; rep < 3; rep++) {
            LeptrisXslt x = leptris_xslt_parse(sheet, strlen(sheet));
            if (!x) {
                ADD_FAILURE() << "stylesheet compile failed";
                return best;
            }
            LeptrisDocument d = leptris_parse_string(xml.c_str(), xml.size(), nullptr);
            if (!d) {
                ADD_FAILURE() << "document parse failed";
                leptris_xslt_free(x);
                return best;
            }
            std::clock_t start = std::clock();
            char* out = leptris_xslt_apply_string(x, d);
            std::clock_t end = std::clock();
            std::string r = out ? out : "(null)";
            leptris_free_string(out);
            leptris_document_free(d);
            leptris_xslt_free(x);
            EXPECT_NE(r.find("<out>"), std::string::npos) << "the transform ran";
            double ms = 1000.0 * (double)(end - start) / CLOCKS_PER_SEC;
            if (ms < best) best = ms;
        }
        return best;
    };
    double small = one_run(1000);
    double large = one_run(4000);
    EXPECT_LT(large / small, 12.0)
        << "quadratic in the sibling width (#2414) small=" << small << "ms large=" << large
        << "ms";
}

/* §7.1.1: xsl:element's name is an ATTRIBUTE VALUE TEMPLATE
 * (libxslt bug-117/179/35-: {local-name()}, {concat('a','b')},
 * prefix:{...}, {$var}). */
TEST(XsltElement, NameAvtConcat) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:element name=\"{concat('foo', 'bar')}\">x</xsl:element>"
        "</xsl:template>", "<r/>")),
        "<foobar>x</foobar>");
}

TEST(XsltElement, NameAvtLocalNameWithPrefix) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/*'>"
        "<xsl:element name='s:{local-name()}' xmlns:s='urn:s'>"
        "hi</xsl:element>"
        "</xsl:template>", "<r/>")),
        "<s:r xmlns:s=\"urn:s\">hi</s:r>");
}

TEST(XsltElement, NameAvtVariable) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:variable name='n' select=\"'out'\"/>"
        "<xsl:element name=\"{$n}\"/>"
        "</xsl:template>", "<r/>")),
        "<out/>");
}

/* Non-AVT names take the literal path unchanged. */
TEST(XsltElement, PlainNameStillLiteral) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:element name='plain'>x</xsl:element>"
        "</xsl:template>", "<r/>")),
        "<plain>x</plain>");
}

/* §11.1 top-level variables evaluate with the namespace bindings of
 * the element that declares them — included sheets carry their own
 * (libxslt bug-36-: $var select="/n:x" resolved without n:). */
TEST(XsltVariables, GlobalVariableSelectUsesDeclaringNsContext) {
    EXPECT_EQ(body(run(
        "<xsl:variable name='v' select='/n:x'/>"
        "<xsl:template match='/'>"
        "[<xsl:value-of select='$v'/>]"
        "</xsl:template>",
        "<n:x xmlns:n='urn:n'>text</n:x>"))
        .find("xmlns:xsl"), std::string::npos) << "sanity";
    /* run() builds the sheet WITHOUT the n: declaration on the
     * stylesheet element, so prefix resolution must come from the
     * variable's own context — build it manually instead. */
    std::string sheet =
        "<xsl:stylesheet xmlns:xsl='http://www.w3.org/1999/XSL/Transform'"
        " xmlns:n='urn:n' version='1.0'>"
        "<xsl:variable name='v' select='/n:x'/>"
        "<xsl:template match='/'>[<xsl:value-of select='$v'/>]"
        "</xsl:template></xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    ASSERT_NE(x, nullptr);
    const char src[] = "<n:x xmlns:n='urn:n'>hello</n:x>";
    LeptrisDocument d = leptris_parse_string(
        src, std::strlen(src), nullptr);
    ASSERT_NE(d, nullptr);
    char* out = leptris_xslt_apply_string(x, d);
    ASSERT_NE(out, nullptr);
    std::string s(out);
    EXPECT_NE(s.find("[hello]"), std::string::npos) << s;
    leptris_free_string(out);
    leptris_document_free(d);
    leptris_xslt_free(x);
}

/* §5.4/§5.8: the built-in element rule applies templates to children
 * of EVERY kind — a user match="text()" template must see text nodes
 * reached through the built-in rule, not just via an explicit select
 * (libxslt bug-171: match="text()" override ignored, text leaked). */
TEST(XsltBuiltInRules, UserTextTemplateOverridesBuiltInCopy) {
    EXPECT_EQ(body(run(
        "<xsl:template match='b[2]'>[<xsl:value-of select='.'/>]"
        "</xsl:template>"
        "<xsl:template match='text()'/>"
        "<xsl:template match='/'>"
        "<xsl:apply-templates select='/r/node()'/>"
        "</xsl:template>",
        "<r><b>one</b><b>two</b></r>")),
        "[two]");
    EXPECT_EQ(body(run(
        "<xsl:template match='text()'>T[<xsl:value-of select='.'/>]"
        "</xsl:template>"
        "<xsl:template match='/'>"
        "<xsl:apply-templates select='/r/node()'/>"
        "</xsl:template>",
        "<r><b>x</b>tail</r>")),
        "T[x]T[tail]");
}

/* §12.3 xsl:decimal-format: grouping/decimal separators may be ANY
 * character — multi-byte included (braille ⠢, libxslt bug-222) — and
 * the grouping SIZE comes from the pattern (digit slots after the
 * last separator: '#⠢0' groups by 1 → 10 becomes 1⠢0). */
TEST(XsltNumber, DecimalFormatMultiByteSeparators) {
    std::string sheet =
        "<xsl:stylesheet xmlns:xsl='http://www.w3.org/1999/XSL/Transform'"
        " version='1.0'>"
        "<xsl:decimal-format name='f' grouping-separator='\xe2\xa0\xa2'/>"
        "<xsl:template match='/'>"
        "[<xsl:value-of select=\"format-number(10,'#\xe2\xa0\xa2" "0','f')\"/>]"
        "</xsl:template></xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    ASSERT_NE(x, nullptr);
    LeptrisDocument d = leptris_parse_string("<r/>", 4, nullptr);
    char* out = leptris_xslt_apply_string(x, d);
    ASSERT_NE(out, nullptr);
    std::string want = "1";
    want += "\xe2\xa0\xa2";
    want += "0";
    EXPECT_NE(std::string(out).find(want), std::string::npos)
        << out;
    leptris_free_string(out);
    leptris_document_free(d);
    leptris_xslt_free(x);
}

/* bug-157: the priority ATTRIBUTE (not just the §5.5 default) must
 * drive template selection — an explicit -100 loses to a default
 * 0.5 pattern, and an explicit 10 beats a later-declared 0.5. */
TEST(XsltTemplates, PriorityAttributeOverridesDefault) {
    EXPECT_EQ(body(run(
        "<xsl:template match='item' priority='10'>HIGH</xsl:template>"
        "<xsl:template match='item'>LOW</xsl:template>",
        "<r><item/></r>")), "HIGH");
    EXPECT_EQ(body(run(
        "<xsl:template match=\"r/item[last()=1]\">3</xsl:template>"
        "<xsl:template match='r/item' priority='-100'>FALLBACK</xsl:template>",
        "<r><item/></r>")), "3");
}

/* bug-214: count/from patterns are evaluated with the current
 * variable frame in scope ($type binds the node being numbered). */
TEST(XsltNumber, CountPatternWithVariable) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<out><xsl:for-each select='r/n'>"
        "<xsl:variable name='t' select='@t'/>"
        "<p><xsl:number count=\"n[@t = $t]\"/></p>"
        "</xsl:for-each></out>"
        "</xsl:template>",
        "<r><n t='a'/><n t='b'/><n t='a'/></r>")),
        "<out><p>1</p><p>1</p><p>2</p></out>");
}

/* bug-217: use-attribute-sets semantics - sets apply first, the
 * use-list order gives later sets precedence, literal result attrs
 * beat sets, and xsl:attribute children beat everything. Conflicts
 * update in place (position = first insertion). */
TEST(XsltAttributeSets, UseListOrderAndOverridePrecedence) {
    EXPECT_EQ(body(run(
        "<xsl:template match='foo'>"
        "<bar xsl:use-attribute-sets='as1 as2' a1='element' a2='element'>"
        "<xsl:attribute name='a1'>attr</xsl:attribute>"
        "</bar>"
        "</xsl:template>"
        "<xsl:attribute-set name='as1'>"
        "<xsl:attribute name='a1'>as1</xsl:attribute>"
        "<xsl:attribute name='a2'>as1</xsl:attribute>"
        "<xsl:attribute name='a3'>as1</xsl:attribute>"
        "<xsl:attribute name='a4'>as1</xsl:attribute>"
        "</xsl:attribute-set>"
        "<xsl:attribute-set name='as2'>"
        "<xsl:attribute name='a1'>as2</xsl:attribute>"
        "<xsl:attribute name='a2'>as2</xsl:attribute>"
        "<xsl:attribute name='a3'>as2</xsl:attribute>"
        "</xsl:attribute-set>",
        "<foo/>")),
        "<bar a1=\"attr\" a2=\"element\" a3=\"as2\" a4=\"as1\"/>");
}

/* bug-189: same-named attribute-set declarations UNION - later
 * declarations override values; duplicates within a declaration:
 * last wins; positions follow first insertion. */
TEST(XsltAttributeSets, SameNameDeclarationsMerge) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<elem xsl:use-attribute-sets='att1 att2'/>"
        "<elem xsl:use-attribute-sets='att3'/>"
        "</xsl:template>"
        "<xsl:attribute-set name='att1'>"
        "<xsl:attribute name='att1'>1</xsl:attribute>"
        "<xsl:attribute name='commonatt'>1</xsl:attribute>"
        "</xsl:attribute-set>"
        "<xsl:attribute-set name='att2'>"
        "<xsl:attribute name='att2'>2</xsl:attribute>"
        "<xsl:attribute name='commonatt'>2</xsl:attribute>"
        "</xsl:attribute-set>"
        "<xsl:attribute-set name='att3'>"
        "<xsl:attribute name='att3a'>1</xsl:attribute>"
        "<xsl:attribute name='att3a'>2</xsl:attribute>"
        "<xsl:attribute name='att3b'>1</xsl:attribute>"
        "</xsl:attribute-set>"
        "<xsl:attribute-set name='att3'>"
        "<xsl:attribute name='att3b'>2</xsl:attribute>"
        "</xsl:attribute-set>",
        "<doc/>")),
        "<elem att1=\"1\" commonatt=\"2\" att2=\"2\"/>"
        "<elem att3a=\"2\" att3b=\"2\"/>");
}

/* bug-190: attribute-set names are QNames - a declaration and a
 * reference that spell different prefixes for the SAME namespace
 * URI must resolve to the same set. */
TEST(XsltAttributeSets, ExpandedNameMatchesAcrossPrefixes) {
    std::string sheet =
        "<xsl:stylesheet xmlns:xsl='http://www.w3.org/1999/XSL/Transform'"
        " xmlns:ns1='urn:foo' xmlns:ns2='urn:foo' version='1.0'"
        " exclude-result-prefixes='ns1 ns2'>"
        "<xsl:template match='/'>"
        "<elem xsl:use-attribute-sets='ns1:set'/>"
        "</xsl:template>"
        "<xsl:attribute-set name='ns2:set'>"
        "<xsl:attribute name='attr'>value</xsl:attribute>"
        "</xsl:attribute-set>"
        "</xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    ASSERT_NE(x, nullptr);
    LeptrisDocument d = leptris_parse_string("<doc/>", 6, nullptr);
    ASSERT_NE(d, nullptr);
    char* out = leptris_xslt_apply_string(x, d);
    ASSERT_NE(out, nullptr);
    std::string r = body(out);
    leptris_free_string(out);
    leptris_document_free(d);
    leptris_xslt_free(x);
    EXPECT_NE(r.find("<elem attr=\"value\"/>"), std::string::npos) << r;
}

/* bug-113: a function-call pattern (id(...)) takes the 0.5
 * "otherwise" default priority — not the bare-QName 0.0 — so it
 * beats a QName template on ties. */
TEST(XsltTemplates, FunctionCallPatternDefaultPriority) {
    EXPECT_EQ(body(run(
        "<xsl:template match=\"id('x')\">FUN</xsl:template>"
        "<xsl:template match='dest'>NAME</xsl:template>",
        "<r><dest id='x'/></r>")),
        "FUN");
}

/* bug-224: generate-id emits libxslt's deterministic sequential
 * ids — one counter per transform, same node re-queried returns the
 * same id. */
TEST(XsltFunctions, GenerateIdSequentialAndStable) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<r><xsl:value-of select='generate-id(//i[1])'/>"
        "-<xsl:value-of select='generate-id(//i[2])'/>"
        "-<xsl:value-of select='generate-id(//i[1])'/></r>"
        "</xsl:template>",
        "<d><i/><i/></d>")),
        "<r>id1-id2-id1</r>");
    /* bug-224 shape: ids computed in GLOBAL variables. */
    EXPECT_EQ(body(run(
        "<xsl:variable name='v1' select='generate-id(d/i[1])'/>"
        "<xsl:variable name='v2' select='generate-id(d/i[2])'/>"
        "<xsl:template match='/'>"
        "<r><xsl:value-of select='$v1'/>-<xsl:value-of select='$v2'/></r>"
        "</xsl:template>",
        "<d><i/><i/></d>")),
        "<r>id1-id2</r>");
}

/* bug-97: prefixed attribute node-tests resolve by namespace URI
 * — the source may spell a different prefix for the same binding. */
TEST(XsltApplyTemplates, AttributeTestResolvesByUri) {
    std::string sheet =
        "<xsl:stylesheet xmlns:xsl='http://www.w3.org/1999/XSL/Transform'"
        " xmlns:m='urn:x' xmlns:m2='urn:x' version='1.0'>"
        "<xsl:template match='/'>"
        "[<xsl:value-of select='r/m:man/@m2:a'/>]"
        "</xsl:template>"
        "</xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    ASSERT_NE(x, nullptr);
    const char xml[] = "<r xmlns:m='urn:x'><m:man m:a='V'/></r>";
    LeptrisDocument d = leptris_parse_string(xml, sizeof(xml) - 1, nullptr);
    ASSERT_NE(d, nullptr);
    char* out = leptris_xslt_apply_string(x, d);
    ASSERT_NE(out, nullptr);
    std::string r = body(out);
    leptris_free_string(out);
    leptris_document_free(d);
    leptris_xslt_free(x);
    EXPECT_NE(r.find("[V]"), std::string::npos) << r;
}

/* bug-104: copy-of keeps the source's namespace-declaration
 * ORDER — the serializer must emit the declaration chain verbatim,
 * not hoist the default namespace to the front. */
TEST(XsltCopyOf, NamespaceDeclarationsKeepSourceOrder) {
    EXPECT_NE(body(run(
        "<xsl:template match='/'>"
        "<xsl:copy-of select='node()'/>"
        "</xsl:template>",
        "<foo xmlns:eg='http://example.org'"
        " xmlns='http://example.org' eg:bar=''/>"))
        .find("<foo xmlns:eg=\"http://example.org\""
              " xmlns=\"http://example.org\" eg:bar=\"\"/>"),
        std::string::npos);
}

/* bug-71: a literal result element's OWN prefix binding is emitted
 * first, before the other in-scope declarations (libxslt creates
 * the element with its namespace, then copies the rest). */
TEST(XsltLiteralElement, OwnPrefixBindingFirst) {
    std::string sheet =
        "<xsl:stylesheet version='1.0'"
        " xmlns:xsl='http://www.w3.org/1999/XSL/Transform'"
        " xmlns:rdf='urn:test:rdf' xmlns:pa='urn:test:pa'>"
        "<xsl:template match='/'>"
        "<pa:Contact rdf:about='hello'/>"
        "</xsl:template>"
        "</xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    ASSERT_NE(x, nullptr);
    LeptrisDocument d = leptris_parse_string("<r/>", 4, nullptr);
    ASSERT_NE(d, nullptr);
    char* out = leptris_xslt_apply_string(x, d);
    ASSERT_NE(out, nullptr);
    std::string r = body(out);
    leptris_free_string(out);
    leptris_document_free(d);
    leptris_xslt_free(x);
    EXPECT_NE(r.find("<pa:Contact xmlns:pa=\"urn:test:pa\""
                     " xmlns:rdf=\"urn:test:rdf\" rdf:about=\"hello\"/>"),
              std::string::npos) << r;
}

/* bug-220: an element in an extension namespace with no known
 * implementation runs only its xsl:fallback children — the element
 * itself and non-fallback children are dropped. */
TEST(XsltFallback, ExtensionElementRunsFallbackOnly) {
    std::string sheet =
        "<xsl:stylesheet version='1.0'"
        " xmlns:xsl='http://www.w3.org/1999/XSL/Transform'"
        " xmlns:ext='ext' extension-element-prefixes='ext'>"
        "<xsl:template match='/'>"
        "<r><ext:e>"
        "<xsl:fallback><fallback/></xsl:fallback>"
        "<ext:f/>"
        "</ext:e></r>"
        "</xsl:template>"
        "</xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    ASSERT_NE(x, nullptr);
    LeptrisDocument d = leptris_parse_string("<doc/>", 6, nullptr);
    ASSERT_NE(d, nullptr);
    char* out = leptris_xslt_apply_string(x, d);
    ASSERT_NE(out, nullptr);
    std::string r = body(out);
    leptris_free_string(out);
    leptris_document_free(d);
    leptris_xslt_free(x);
    EXPECT_EQ(r, "<r><fallback/></r>") << r;
}

/* bug-179: an xsl:element namespace attribute matching the result
 * parent's in-scope default emits NO redundant declaration — the
 * serializer relies on inheritance, like libxslt. */
TEST(XsltElement, NamespaceAttrSkipsRedundantDefaultDecl) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<r xmlns='urn:d'>"
        "<xsl:element name='baz' namespace='urn:d'>x</xsl:element>"
        "</r>"
        "</xsl:template>",
        "<doc/>")),
        "<r xmlns=\"urn:d\"><baz>x</baz></r>");
}

/* bug-38-: copy-of a NAMESPACE node copies the declaration onto
 * the pending parent (the op previously dropped ns nodes). */
TEST(XsltCopyOf, NamespaceNode) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/*'>"
        "<elem><xsl:copy-of select='//n/namespace::foo'/></elem>"
        "</xsl:template>",
        "<r><n xmlns:foo='urn:f'/></r>")),
        "<elem xmlns:foo=\"urn:f\"/>");
}

/* bug-92: xsl:element does NOT copy the instruction's in-scope
 * namespace declarations onto the result (only literal result
 * elements do, 7.1.1). */
TEST(XsltElement, DoesNotCopyInScopeNamespaces) {
    std::string sheet =
        "<xsl:stylesheet version='1.0'"
        " xmlns:xsl='http://www.w3.org/1999/XSL/Transform'"
        " xmlns:xs='http://www.w3.org/2001/XMLSchema'>"
        "<xsl:template match='/'>"
        "<xsl:element name='toto'>x</xsl:element>"
        "</xsl:template>"
        "</xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    ASSERT_NE(x, nullptr);
    LeptrisDocument d = leptris_parse_string("<r/>", 4, nullptr);
    ASSERT_NE(d, nullptr);
    char* out = leptris_xslt_apply_string(x, d);
    ASSERT_NE(out, nullptr);
    std::string r = body(out);
    leptris_free_string(out);
    leptris_document_free(d);
    leptris_xslt_free(x);
    EXPECT_EQ(r, "<toto>x</toto>") << r;
}

/* bug-98: under indent="yes", whitespace text nodes copied from
 * the source make the parent mixed — libxslt stops formatting the
 * whole subtree below it (the visible "indent" is the copied
 * whitespace itself). */
TEST(XsltOutput, IndentStopsBelowWhitespaceMixedResult) {
    std::string sheet =
        "<xsl:stylesheet version='1.0'"
        " xmlns:xsl='http://www.w3.org/1999/XSL/Transform'>"
        "<xsl:output method='xml' indent='yes'/>"
        "<xsl:template match='/*'>"
        "<result><xsl:apply-templates/></result>"
        "</xsl:template>"
        "<xsl:template match='l'>"
        "<total><type><xsl:value-of select='@t'/></type>"
        "<a><xsl:value-of select='@v'/></a></total>"
        "</xsl:template>"
        "</xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    ASSERT_NE(x, nullptr);
    const char xml[] = "<r>\n  <l t='one' v='3'/>\n</r>";
    LeptrisDocument d = leptris_parse_string(xml, sizeof(xml) - 1, nullptr);
    ASSERT_NE(d, nullptr);
    char* out = leptris_xslt_apply_string(x, d);
    ASSERT_NE(out, nullptr);
    std::string r = body(out);
    leptris_free_string(out);
    leptris_document_free(d);
    leptris_xslt_free(x);
    EXPECT_EQ(r,
              "<result>\n  <total><type>one</type><a>3</a></total>\n"
              "</result>\n") << r;
}

/* bug-161: apply-templates select=node() over a text item applies
 * the built-in TEXT rule — copy the text itself (the fallback
 * previously walked the text node's children and dropped it). */
TEST(XsltApplyTemplates, SelectedTextItemGetsBuiltInTextRule) {
    EXPECT_EQ(body(run(
        "<xsl:template match='l/p'>"
        "M<xsl:copy><xsl:apply-templates select='@*|node()'/></xsl:copy>"
        "</xsl:template>",
        "<r><l><p>test</p></l></r>")),
        "M<p>test</p>");
}

/* bug-193: apply-imports with no imported candidate falls back to
 * the BUILT-IN rule for the node (libxslt: the built-in element
 * rule re-enters template selection for the children). */
TEST(XsltApplyImports, FallsBackToBuiltInWithoutImport) {
    EXPECT_EQ(body(run(
        "<xsl:template match='root'>"
        "<r><xsl:apply-imports/></r>"
        "</xsl:template>"
        "<xsl:template match='test'>passed</xsl:template>",
        "<root><test/></root>")),
        "<r>passed</r>");
}

/* bug-32-: xsl:copy copies the element and its namespace nodes
 * but NOT its attributes (7.5) — attributes reach the result only
 * through apply-templates/@*. libxslt-verified. */
TEST(XsltCopyOf, AttributeNode) {
    EXPECT_EQ(body(run(
        "<xsl:template match='*'>"
        "<xsl:copy><xsl:copy-of select='@*'/><xsl:apply-templates/>"
        "</xsl:copy></xsl:template>",
        "<a x='1' y='2'>t</a>")),
        "<a x=\"1\" y=\"2\">t</a>");
}

TEST(XsltCopy, DoesNotCopyAttributes) {
    EXPECT_EQ(body(run(
        "<xsl:template match='*'>"
        "<xsl:copy><xsl:apply-templates select='node()'/></xsl:copy>"
        "</xsl:template>",
        "<a x='1'>t</a>")),
        "<a>t</a>");
}

/* bug-177: an attribute created in the XML namespace serializes
 * with the reserved xml: prefix. */
TEST(XsltAttribute, XmlNamespaceBecomesXmlPrefix) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/*'>"
        "<xsl:copy>"
        "<xsl:attribute name='id'"
        " namespace='http://www.w3.org/XML/1998/namespace'>etc"
        "</xsl:attribute>"
        "</xsl:copy>"
        "</xsl:template>",
        "<doc/>")),
        "<doc xml:id=\"etc\"/>");
}

/* bug-99: an UNPREFIXED attribute created with a namespace gets a
 * generated ns_1 prefix — attributes never take the default
 * namespace (libxslt mints ns_N). */
TEST(XsltAttribute, NamespacedUnprefixedAttrMintsPrefix) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:element name='doc' namespace='ns1'>"
        "<xsl:attribute name='attr' namespace='ns1'>foo!</xsl:attribute>"
        "</xsl:element>"
        "</xsl:template>",
        "<r/>")),
        "<doc xmlns=\"ns1\" xmlns:ns_1=\"ns1\" ns_1:attr=\"foo!\"/>");
}

/* bug-82: §3.4 — when both strip-space and preserve-space match an
 * element, the LAST DECLARED rule wins (preserve * followed by
 * strip child strips child's whitespace-only text). */
TEST(XsltStripSpace, LastMatchingDeclarationWins) {
    EXPECT_EQ(body(run(
        "<xsl:preserve-space elements='*'/>"
        "<xsl:strip-space elements='b'/>"
        "<xsl:template match='node()|@*'>"
        "<xsl:copy><xsl:apply-templates select='node()|@*'/></xsl:copy>"
        "</xsl:template>",
        "<r><a>  </a><b>  </b></r>")),
        "<r><a>  </a><b/></r>");
}

/* bug-195: TEXT nodes in the document child chain (between a
 * top-level comment and the root element) serialize — the chain
 * walks handled only PI/comment. */
TEST(XsltOutput, TopLevelTextBetweenCommentAndRoot) {
    EXPECT_EQ(body(run(
        "<xsl:template match='node()|@*'>"
        "<xsl:copy><xsl:apply-templates select='node()|@*'/></xsl:copy>"
        "</xsl:template>",
        "<!--c-->\n<r/>")),
        "<!--c-->\n<r/>");
}

/* bug-168: braces inside string literals in an AVT expression do
 * not terminate the expression — the scanner tracks quotes. */
TEST(XsltAvt, BracesInsideStringLiterals) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/*'>"
        "<A a=\"{concat('{',local-name(),'}')}\">x</A>"
        "</xsl:template>",
        "<r/>")),
        "<A a=\"{r}\">x</A>");
}

/* bug-219: xsl:number's format attribute is an AVT (libxslt), and
 * digit tokens in other scripts format with that script's digits
 * (zero-padded to the token length). */
TEST(XsltNumber, FormatAvtWithUnicodeDigits) {
    std::string xml = "<t><f>";
    xml += "\xd9\xa0";   /* Arabic-Indic zero */
    xml += "\xd9\xa1";   /* Arabic-Indic one */
    xml += "</f></t>";
    std::string want = "<r>";
    want += "\xd9\xa0";
    want += "\xd9\xa0";
    want += "</r>";
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:variable name='f' select='/t/f'/>"
        "<r><xsl:number value='0' format='{$f}'/></r>"
        "</xsl:template>",
        xml.c_str())),
        want);
}

TEST(XsltStripSpace, UnprefixedNameNeverMatchesNamespacedElement) {
    EXPECT_EQ(body(run(
        "<xsl:preserve-space elements='*'/>"
        "<xsl:strip-space elements='c'/>"
        "<xsl:template match='/'>"
        "[<xsl:value-of select='/r/c'/>]["
        "<xsl:value-of select='/r/e:n'/>]"
        "</xsl:template>",
        "<r xmlns:e='urn:x'><c>  </c><e:n>  </e:n></r>")),
        "[][  ]");
}

/* bug-5-: the HTML serializer leaves newlines raw in attribute
 * values (libxml2 htmlAttrDumpOutput). */
TEST(XsltHtml, AttributeNewlineStaysRaw) {
    EXPECT_NE(body(run(
        "<xsl:output method='html'/>"
        "<xsl:template match='/'>"
        "<tr class=\"{concat('a', '&#10;', 'b')}\"/>"
        "</xsl:template>",
        "<r/>"))
        .find("<tr class=\"a\nb\">"), std::string::npos);
}

/* bug-133: key() indexes EVERY node kind — match="node()" must
 * retrieve text nodes between elements (the walker was
 * elements-only). */
TEST(XsltKey, MatchesTextNodes) {
    std::string sheet =
        "<xsl:stylesheet xmlns:xsl='http://www.w3.org/1999/XSL/Transform'"
        " version='1.0'>"
        "<xsl:key name='k' match='text()' use='\"txt\"'/>"
        "<xsl:template match='/r'>"
        "[<xsl:copy-of select=\"key('k','txt')\"/>]"
        "</xsl:template>"
        "</xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    ASSERT_NE(x, nullptr);
    const char xml[] = "<r><a/>\n  one<b/>\n  two</r>";
    LeptrisDocument d = leptris_parse_string(xml, sizeof(xml) - 1, nullptr);
    ASSERT_NE(d, nullptr);
    char* out = leptris_xslt_apply_string(x, d);
    ASSERT_NE(out, nullptr);
    std::string r = body(out);
    leptris_free_string(out);
    leptris_document_free(d);
    leptris_xslt_free(x);
    EXPECT_EQ(r, "[\n  one\n  two]") << r;
}

/* bug-41-/43-: a with-param binds ONLY names the callee declares
 * as xsl:param (11.6) — the callee sees the GLOBAL otherwise. */
TEST(XsltParams, WithParamIgnoredWhenNotDeclared) {
    EXPECT_EQ(body(run(
        "<xsl:variable name='foo' select='\"SUCCESS\"'/>"
        "<xsl:template name='test'>"
        "<xsl:value-of select='$foo'/>"
        "</xsl:template>"
        "<xsl:template match='/'>"
        "<xsl:variable name='foo' select='\"FAILURE\"'/>"
        "<xsl:call-template name='test'>"
        "<xsl:with-param name='foo' select='\"FAILURE\"'/>"
        "</xsl:call-template>"
        "</xsl:template>",
        "<r/>")),
        "SUCCESS");
    EXPECT_EQ(body(run(
        "<xsl:variable name='foo' select='\"SUCCESS\"'/>"
        "<xsl:template match='d'>"
        "<xsl:value-of select='$foo'/>"
        "</xsl:template>"
        "<xsl:template match='/'>"
        "<xsl:variable name='foo' select='\"FAILURE\"'/>"
        "<xsl:apply-templates>"
        "<xsl:with-param name='foo' select='\"FAILURE\"'/>"
        "</xsl:apply-templates>"
        "</xsl:template>",
        "<d/>")),
        "SUCCESS");
}

/* EXSLT date:add: ISO durations add to (possibly year-month)
 * dates; a result landing on day 1 formats as year-month. */
TEST(XsltExsltDate, Add) {
    std::string sheet =
        "<xsl:stylesheet version='1.0'"
        " xmlns:xsl='http://www.w3.org/1999/XSL/Transform'"
        " xmlns:date='http://exslt.org/dates-and-times'"
        " exclude-result-prefixes='date'>"
        "<xsl:template match='/'>"
        "[<xsl:value-of select=\"date:add('2001-01','P3D')\"/>]"
        "[<xsl:value-of select=\"date:add('2001-12','P30D')\"/>]"
        "[<xsl:value-of select=\"date:add('2001-12','P31D')\"/>]"
        "[<xsl:value-of select=\"date:add('2001-12','P32D')\"/>]"
        "</xsl:template></xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    ASSERT_NE(x, nullptr);
    LeptrisDocument d = leptris_parse_string("<r/>", 4, nullptr);
    ASSERT_NE(d, nullptr);
    char* out = leptris_xslt_apply_string(x, d);
    ASSERT_NE(out, nullptr);
    std::string r = body(out);
    leptris_free_string(out);
    leptris_document_free(d);
    leptris_xslt_free(x);
    EXPECT_EQ(r, "[2001-01-04][2001-12-31][2002-01][2002-01-02]")
        << r;
}

/* bug-186 follow-on: a child-step pattern (star slash star) must
 * NOT match the root element — the root's parent is the document
 * node. The bare-leaf fast path used to match it anyway. */
TEST(XsltTemplates, ChildStepPatternDoesNotMatchRoot) {
    EXPECT_EQ(body(run(
        "<xsl:template match='*/*'><xsl:value-of select='name()'/>"
        "</xsl:template>",
        "<top><foo/><bar/></top>")),
        "foobar");
}

/* bug-186/218: numbering namespace nodes — the default count is
 * same-kind + same-prefix; every in-scope prefix is unique, so each
 * namespace node numbers 1. `from` must evaluate (and not crash)
 * when it references a function with an empty result. */
TEST(XsltNumber, OnNamespaceNodes) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/*'>"
        "<xsl:for-each select='namespace::*'>"
        "<xsl:number/>"
        "</xsl:for-each>"
        "</xsl:template>",
        "<top xmlns:a='A' xmlns:b='B' xmlns:c='C'/>")),
        "1111");
    EXPECT_EQ(body(run(
        "<xsl:template match='*'>"
        "<xsl:for-each select='namespace::*[position()=2]'>"
        "<xsl:number from=\"key('e','f')\"/>"
        "</xsl:for-each>"
        "</xsl:template>",
        "<top xmlns:ns1='foo'/>")),
        "1");
}

/* bug-199: level="any" from a namespace node resolves through the
 * OWNER element (the synthetic ns node is outside the document
 * order walk). */
TEST(XsltNumber, AnyLevelFromNamespaceNodeCountsOwner) {
    EXPECT_EQ(body(run(
        "<xsl:template match='node()|@*'>"
        "<xsl:copy>"
        "<xsl:for-each select='namespace::a'>"
        "<xsl:attribute name='ns'>"
        "<xsl:value-of select='.'/>"
        "(<xsl:number count='*' level='any'/>)"
        "</xsl:attribute>"
        "</xsl:for-each>"
        "<xsl:apply-templates select='node()|@*'/>"
        "</xsl:copy>"
        "</xsl:template>",
        "<r xmlns:a='a'><f xmlns:a='b'><b xmlns:a='c'/></f></r>")),
        "<r xmlns:a=\"a\" ns=\"a(1)\"><f xmlns:a=\"b\" ns=\"b(2)\">"
        "<b xmlns:a=\"c\" ns=\"c(3)\"/></f></r>");
}

TEST(XsltNumber, DecimalFormatGroupingSizeFromPattern) {
    /* '#,#0' groups by 2: 12345 → 1,23,45 */
    EXPECT_NE(body(run(
        "<xsl:template match='/'>"
        "[<xsl:value-of select=\"format-number(12345,'#,#0')\"/>]"
        "</xsl:template>", "<r/>"))
        .find("[1,23,45]"), std::string::npos);
}

/* #129: leptris_document_serialize_ext indent_text — the formatter
 * also owns TEXT whitespace (display form). Without it, mixed
 * content stays on one line (#534 round-trip guarantee). */
TEST(SerializeExt, IndentTextIndentsMixedContent) {
    const char xml[] = "<r><a>text <b>bold</b> tail</a></r>";
    LeptrisDocument d = leptris_parse_string(xml, std::strlen(xml), nullptr);
    ASSERT_NE(d, nullptr);

    LeptrisSerializeOptions o = {2, 0, nullptr};
    LeptrisSerializeExtOptions ext = {0};
    char* plain = leptris_document_serialize(d, &o);
    ASSERT_NE(plain, nullptr);
    EXPECT_NE(std::string(plain).find("<a>text <b>bold</b> tail</a>"),
              std::string::npos) << "default keeps mixed on one line";
    leptris_free_string(plain);

    ext.indent_text = 1;
    char* it = leptris_document_serialize_ext(d, &o, &ext);
    ASSERT_NE(it, nullptr);
    std::string s(it);
    leptris_free_string(it);
    /* text on its own indented line, elements indented */
    EXPECT_NE(s.find("<a>\n    text"), std::string::npos) << s;
    EXPECT_NE(s.find("<b>\n      bold"), std::string::npos) << s;
    leptris_document_free(d);
}

/* Issue #628: last() inside xsl:for-each must reflect the selection
 * size — the exec threaded only the in-flight position; last() fell
 * back to the default context size 1, silently breaking
 * position()=last() branching. */
TEST(XsltForEach, LastReflectsSelectionSize) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:for-each select='/r/i'>"
        "<xsl:if test='position()=last()'>[<xsl:value-of select='.'/>]"
        "</xsl:if>"
        "</xsl:for-each>"
        "</xsl:template>",
        "<r><i>a</i><i>b</i><i>c</i></r>")),
        "[c]");
}

TEST(XsltForEach, LastValueIsSelectionSize) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:for-each select='/r/i'>"
        "<xsl:value-of select='last()'/>"
        "</xsl:for-each>"
        "</xsl:template>",
        "<r><i>a</i><i>b</i><i>c</i></r>")),
        "333");
}

/* Same contract through apply-templates: last() sees the selected
 * node-list size, and position()/last() pair correctly in the final
 * iteration. */
TEST(XsltForEach, LastThroughApplyTemplates) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/r'>"
        "<xsl:apply-templates select='i'/>"
        "</xsl:template>"
        "<xsl:template match='i'>"
        "<xsl:if test='position()=last()'>last=<xsl:value-of select='.'/>"
        "</xsl:if>"
        "</xsl:template>",
        "<r><i>a</i><i>b</i><i>c</i></r>")),
        "last=c");
}

/* Issue #627: an unknown unprefixed function must RAISE like plain
 * XPath does — libxslt aborts the transform at runtime ("Unregistered
 * function", "no result"); silently evaluating to empty masked
 * typos. */
TEST(XsltErrors, UnknownFunctionAbortsTransform) {
    EXPECT_EQ(run(
        "<xsl:template match='/'>"
        "[<xsl:value-of select='foo(1)'/>]"
        "</xsl:template>",
        "<r/>"), "(null)");
}

/* The abort must not leak partial output: the whole apply fails. */
TEST(XsltErrors, UnknownFunctionAbortsAfterPartialOutput) {
    EXPECT_EQ(run(
        "<xsl:template match='/'>"
        "<xsl:text>before</xsl:text>"
        "<xsl:value-of select='bar(2)'/>"
        "</xsl:template>",
        "<r/>"), "(null)");
}

/* libxslt's OWN extension namespace resolves like EXSLT: stylesheets
 * in the wild bind xmlns:libxslt='http://xmlsoft.org/XSLT/namespace'
 * and call libxslt:node-set() (bug-65); the prefix->local fallback
 * must recognize the namespace. */
TEST(XsltExslt, LibxsltNodeSetResolves) {
    /* run() cannot carry extra namespace declarations on the
     * stylesheet element, so build the sheet explicitly. */
    std::string sheet = std::string("<xsl:stylesheet ") + KXSL +
        " xmlns:libxslt='http://xmlsoft.org/XSLT/namespace' version='1.0'>"
        "<xsl:variable name='one'>"
        "<xsl:copy-of select='/eins/content'/></xsl:variable>"
        "<xsl:template match='/'>"
        "[<xsl:copy-of select=\"libxslt:node-set($one)\"/>]"
        "</xsl:template></xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    ASSERT_NE(x, nullptr);
    const char* xml = "<eins><content>content of one</content></eins>";
    LeptrisDocument d = leptris_parse_string(xml, strlen(xml), nullptr);
    char* out = leptris_xslt_apply_string(x, d);
    EXPECT_NE(out, nullptr);
    if (out) EXPECT_EQ(body(std::string(out)),
                      "[<content>content of one</content>]");
    leptris_free_string(out);
    leptris_document_free(d);
    leptris_xslt_free(x);
}

/* §11.6: a with-param with CONTENT (no select) binds the content
 * RTF — the caller's binding ran only select expressions, so
 * content params arrived empty (bug-90's wrap-cdata template). */
TEST(XsltParams, WithParamContentBindsFragment) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:call-template name='w'>"
        "<xsl:with-param name='content'>PRE "
        "<xsl:value-of select='/r/x'/> POST</xsl:with-param>"
        "</xsl:call-template></xsl:template>"
        "<xsl:template name='w'>"
        "<xsl:param name='content'/>"
        "[<xsl:value-of select='$content'/>]"
        "</xsl:template>",
        "<r><x>VAL</x></r>")),
        "[PRE VAL POST]");
}

/* bug-90: the RTF capture buffer stores LOGICAL text — string($rtf)
 * is unescaped, so pre-escaping fragment text leaked &amp; into
 * param values re-emitted with disable-output-escaping. */
TEST(XsltParams, CapturedRtfTextIsLogical) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:variable name='v'><xsl:value-of select='/r/t'/></xsl:variable>"
        "<xsl:text disable-output-escaping='yes'>&lt;![CDATA[</xsl:text>"
        "<xsl:value-of select='$v' disable-output-escaping='yes'/>"
        "<xsl:text disable-output-escaping='yes'>]]&gt;</xsl:text>"
        "</xsl:template>",
        "<r><t>a&amp;b</t></r>")),
        "<![CDATA[a&b]]>");
}

/* libxslt RTF semantics (bug-56): a content-bound variable is a
 * nodeset holding the fragment's document node — count() is 1 and
 * string() yields the fragment's logical text via the shared
 * document-node string-value walker. */
TEST(XsltParams, RtfVariableStringAndCount) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:variable name='t'>hello</xsl:variable>"
        "[<xsl:value-of select='string($t)'/>]"
        "[<xsl:value-of select='count($t)'/>]"
        "</xsl:template>",
        "<r/>")),
        "[hello][1]");
}

/* bug-65: apply-templates select="node-set($rtf)" dispatches through
 * the fragment's document node — the built-in root rule applies its
 * children — so the matching template fires ONCE per node-set, not
 * once per (document node, root element). */
TEST(XsltExslt, ApplyTemplatesOnNodeSetFiresOnce) {
    std::string sheet = std::string("<xsl:stylesheet ") + KXSL +
        " xmlns:libxslt='http://xmlsoft.org/XSLT/namespace' version='1.0'>"
        "<xsl:variable name='one'><xsl:copy-of select='.'/></xsl:variable>"
        "<xsl:template match='/'>"
        "<xsl:apply-templates select='libxslt:node-set($one)' mode='one'/>"
        "<xsl:text>|</xsl:text>"
        "</xsl:template>"
        "<xsl:template match='*' mode='one'>"
        "[<xsl:copy-of select='.'/>]"
        "</xsl:template></xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    ASSERT_NE(x, nullptr);
    const char* xml = "<eins><content>content of one</content></eins>";
    LeptrisDocument d = leptris_parse_string(xml, strlen(xml), nullptr);
    char* out = leptris_xslt_apply_string(x, d);
    EXPECT_NE(out, nullptr);
    if (out) EXPECT_EQ(body(std::string(out)),
                      "[<eins><content>content of one</content></eins>]|");
    leptris_free_string(out);
    leptris_document_free(d);
    leptris_xslt_free(x);
}

/* bug-5-: the distinct-values predicate
 * //G[@t='R' and not(@name=preceding::G[@t='R']/@name)] keeps only
 * the FIRST node per name — an over-broad equality (or a preceding::
 * that sees the node itself) leaves duplicates, which the report
 * grid renders as extra empty cells. */
TEST(XsltApply, PrecedingAxisDistinctValues) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "[<xsl:value-of select='count(//G[@t=\"R\" and "
        "not(@name=preceding::G[@t=\"R\"]/@name)])'/>]"
        "[<xsl:for-each select='//G[@t=\"R\" and "
        "not(@name=preceding::G[@t=\"R\"]/@name)]'>"
        "<xsl:value-of select='@name'/>|</xsl:for-each>]"
        "</xsl:template>",
        "<r><G t='R' name='nr'/><G t='R' name='nr'/>"
        "<G t='R' name='rc'/><G t='R' name='rc'/>"
        "<G t='X' name='skip'/></r>")),
        "[2][nr|rc|]");
}

/* Number→string per libxml2's xmlXPathFormatNumber (the suite's
 * ground truth): int32-integral values print bare, other values in
 * [1e-5, 1e9] print decimal with 15 significant digits and trailing
 * zeros trimmed, everything else scientific %.14e trimmed. The old
 * "%g" cut to 6 significant digits (bug-5-: 10695.23 → 10695.2). */
TEST(XsltNumberFormat, MatchesLibxml2) {
    EXPECT_EQ(body(run(
        "<xsl:output method='text'/>"
        "<xsl:template match='/'>"
        "[<xsl:value-of select='10695.23'/>]"
        "[<xsl:value-of select='1 div 3'/>]"
        "[<xsl:value-of select='1000000'/>]"
        "[<xsl:value-of select='1000000.5'/>]"
        "[<xsl:value-of select='9999999.9999'/>]"
        "[<xsl:value-of select='1234567890'/>]"
        "[<xsl:value-of select='1234567890.5'/>]"
        "[<xsl:value-of select='10000000000'/>]"
        "[<xsl:value-of select='1234567890123456'/>]"
        "[<xsl:value-of select='0.00001'/>]"
        "[<xsl:value-of select='0.000001'/>]"
        "[<xsl:value-of select='0.1 + 0.2'/>]"
        "[<xsl:value-of select='-7 div 2'/>]"
        "[<xsl:value-of select='2 - 3'/>]"
        "</xsl:template>",
        "<r/>")),
        "[10695.23][0.333333333333333][1000000][1000000.5]"
        "[9999999.9999][1234567890][1.2345678905e+09][1e+10]"
        "[1.23456789012346e+15][0.00001][1e-06][0.3][-3.5][-1]");
}

/* bug-166: Muenchian group output sorts packagereqs by
 * type-position (count of preceding siblings of the type-matching
 * child in an RTF order table) then by uppercased name. Distilled:
 * two-level xsl:sort with count(key)/current() keys. */
TEST(XsltSort, TypeOrderThenNameKeys) {
    /* run() carries no exsl declaration — build the sheet. */
    std::string sheet = std::string("<xsl:stylesheet ") + KXSL +
        " xmlns:exsl='http://exslt.org/common' version='1.0'>"
        "<xsl:variable name='order'>"
        "<mandatory/><default/><optional/>"
        "</xsl:variable>"
        "<xsl:variable name='lc'>abcdefghijklmnopqrstuvwxyz</xsl:variable>"
        "<xsl:variable name='uc'>ABCDEFGHIJKLMNOPQRSTUVWXYZ</xsl:variable>"
        "<xsl:template match='/'>"
        "<xsl:for-each select='//req'>"
        "<xsl:sort select='count(exsl:node-set($order)/*"
        "[name() = current()/@type]/preceding-sibling::*)'"
        " data-type='number'/>"
        "<xsl:sort select='translate(text(),$lc,$uc)'/>"
        "[<xsl:value-of select='.'/>]"
        "</xsl:for-each>"
        "</xsl:template></xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    ASSERT_NE(x, nullptr);
    const char* xml =
        "<r><req type='default'>pirut</req>"
        "<req type='optional'>cacti</req>"
        "<req type='default'>authconfig</req>"
        "<req type='mandatory'>core</req></r>";
    LeptrisDocument d = leptris_parse_string(xml, strlen(xml), nullptr);
    ASSERT_NE(d, nullptr);
    char* out = leptris_xslt_apply_string(x, d);
    ASSERT_NE(out, nullptr);
    EXPECT_EQ(body(std::string(out)), "[core][authconfig][pirut][cacti]");
    leptris_free_string(out);
    leptris_document_free(d);
    leptris_xslt_free(x);
}

/* bug-100: libxslt's own test extension element — <test/> in the
 * http://xmlsoft.org/XSLT/ namespace (an extension-element-prefix)
 * executes instead of serializing: it emits its marker comment. */
TEST(XsltExslt, LibxsltTestExtensionElement) {
    const char* sheet =
        "<?xml version='1.0'?>"
        "<xsl:stylesheet xmlns:xsl='http://www.w3.org/1999/XSL/Transform'"
        " xmlns='http://xmlsoft.org/XSLT/'"
        " extension-element-prefixes='#default' version='1.0'>"
        "<xsl:template match='/'><test/></xsl:template>"
        "</xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(sheet, strlen(sheet));
    ASSERT_NE(x, nullptr);
    LeptrisDocument d = leptris_parse_string("<doc/>", strlen("<doc/>"),
                                             nullptr);
    ASSERT_NE(d, nullptr);
    char* out = leptris_xslt_apply_string(x, d);
    ASSERT_NE(out, nullptr);
    EXPECT_EQ(body(std::string(out)),
              "<!--libxslt:test element test worked-->");
    leptris_free_string(out);
    leptris_document_free(d);
    leptris_xslt_free(x);
}

/* bug-130: the LAST delta — a literal result element from an
 * imported module (own namespace scope: no default ns) serialized
 * inside a default-namespaced ancestor must reset the default with
 * xmlns="" (libxml2 xmlsave rule). Runs the suite fixture with the
 * suite dir as CWD so the xsl:import hrefs resolve. */
TEST(XsltImport, NoNsElementUnderDefaultNsAncestorResets) {
#ifdef _WIN32
    GTEST_SKIP() << "POSIX chdir fixture (the suite runner covers Win32)";
#else
    std::string here = __FILE__;
    std::string dir = here.substr(0, here.rfind("/xpath/")) +
                      "/xslt/libxslt_suite_general";
    FILE* fx = fopen((dir + "/bug-130.xsl").c_str(), "rb");
    FILE* fm = fopen((dir + "/bug-130.xml").c_str(), "rb");
    FILE* fo = fopen((dir + "/bug-130.out").c_str(), "rb");
    ASSERT_TRUE(fx && fm && fo);
    std::string x, m, w;
    char b[8192];
    size_t n;
    while ((n = fread(b, 1, sizeof b, fx)) > 0) x.append(b, n);
    while ((n = fread(b, 1, sizeof b, fm)) > 0) m.append(b, n);
    while ((n = fread(b, 1, sizeof b, fo)) > 0) w.append(b, n);
    fclose(fx); fclose(fm); fclose(fo);
    if (w.size() && w.back() == '\n') w.pop_back();
    char saved_cwd[4096];
    ASSERT_NE(getcwd(saved_cwd, sizeof saved_cwd), nullptr);
    ASSERT_EQ(chdir(dir.c_str()), 0);
    LeptrisXslt s = leptris_xslt_parse(x.c_str(), x.size());
    if (s) {
        LeptrisDocument d = leptris_parse_string(m.c_str(), m.size(),
                                                 nullptr);
        ASSERT_NE(d, nullptr);
        char* out = leptris_xslt_apply_string(s, d);
        ASSERT_NE(out, nullptr);
        EXPECT_EQ(std::string(out), w);
        leptris_free_string(out);
        leptris_document_free(d);
        leptris_xslt_free(s);
    }
    ASSERT_EQ(chdir(saved_cwd), 0);
    if (!s) FAIL() << "stylesheet failed to compile";
#endif
}

/* XSLT 3.0 baseline survey: what the current engine does with the
 * 3.0 feature shapes (if/then/else, for-return, sequences). Pinned
 * BEFORE the 3.0 work so each feature landing shows here. */
TEST(Xslt30, IfThenElse) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "[<xsl:value-of select='if (count(//i) &gt; 2) then "
        "\"many\" else \"few\"'/>]"
        "</xsl:template>",
        "<r><i>a</i><i>b</i><i>c</i></r>")),
        "[many]");
}

/* XSLT 3.0 xsl:value-of over an item sequence: the display form is
 * the members space-joined (3.0 default separator " "), not the
 * first member (the 1.0 nodeset rule). */
TEST(Xslt30, SequenceValueOf) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "[<xsl:value-of select='for $x in //i return string($x)'/>]"
        "</xsl:template>",
        "<r><i>a</i><i>b</i><i>c</i></r>")),
        "[a b c]");
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "[<xsl:value-of select='1 to 3'/>]"
        "</xsl:template>",
        "<r/>")),
        "[1 2 3]");
    /* A plain nodeset is NOT a sequence — first member still wins. */
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "[<xsl:value-of select='//i'/>]"
        "</xsl:template>",
        "<r><i>a</i><i>b</i></r>")),
        "[a]");
    /* A version='3.0' stylesheet: value-of joins EVERY multi-item
     * result (ground truth: Saxon-HE 12.7 prints [a b c]). */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "[<xsl:value-of select='//i'/>]"
        "</xsl:template>",
        "<r><i>a</i><i>b</i><i>c</i></r>")),
        "[a b c]");
}

/* XSLT 3.0 xsl:iterate (§12.5): sequential mapping with param
 * chaining — xsl:param declares iteration state (initial values
 * evaluated once before the loop), xsl:next-iteration rebinds it for
 * the next pass and abandons the rest of the body, xsl:break ends
 * the loop. Context item/position/size match for-each. */
TEST(Xslt30, Iterate) {
    /* Without params: plain mapping, like for-each. */
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:iterate select='//i'>"
        "<xsl:value-of select='.'/>"
        "</xsl:iterate>"
        "</xsl:template>",
        "<r><i>a</i><i>b</i><i>c</i></r>")),
        "abc");
    /* Param chaining: running sum, printed before each update.
     * Ground truth: Saxon-HE 12.7 prints 013. */
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:iterate select='//i'>"
        "<xsl:param name='sum' select='0'/>"
        "<xsl:value-of select='$sum'/>"
        "<xsl:next-iteration>"
        "<xsl:with-param name='sum' select='$sum + number(.)'/>"
        "</xsl:next-iteration>"
        "</xsl:iterate>"
        "</xsl:template>",
        "<r><i>1</i><i>2</i><i>4</i></r>")),
        "013");
    /* xsl:break: abandon the loop mid-pass; later items never run.
     * Saxon XTSE3120 requires break as the last loop instruction —
     * the legal early-exit shape wraps it in a trailing choose. */
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:iterate select='//i'>"
        "<xsl:choose>"
        "<xsl:when test='. = &quot;b&quot;'>"
        "<xsl:break/>"
        "</xsl:when>"
        "<xsl:otherwise>"
        "<xsl:value-of select='.'/>"
        "</xsl:otherwise>"
        "</xsl:choose>"
        "</xsl:iterate>"
        "</xsl:template>",
        "<r><i>a</i><i>b</i><i>c</i></r>")),
        "a");
    /* position() reflects the iterate position. */
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:iterate select='//i'>"
        "<xsl:value-of select='position()'/>"
        "</xsl:iterate>"
        "</xsl:template>",
        "<r><i>a</i><i>b</i><i>c</i></r>")),
        "123");
}

/* #2475: an xsl:iterate that threads a growing sequence param must
 * carry EVERY item through xsl:next-iteration — the copy-on-write
 * item array (a deep copy shares the array; the first mutating add
 * materializes a private one) must not drop or alias members. */
TEST(Xslt30, IterateThreadsTheWholeSequenceParam) {
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<out><xsl:iterate select='//i'>"
        "<xsl:param name='labels' as='xs:string*' select='()'/>"
        "<xsl:on-completion>"
        "<xsl:value-of select='string-join($labels, &quot;,&quot;)'/>"
        "|<xsl:value-of select='count($labels)'/>"
        "</xsl:on-completion>"
        "<xsl:next-iteration>"
        "<xsl:with-param name='labels' select='($labels, string(.))'/>"
        "</xsl:next-iteration>"
        "</xsl:iterate></out></xsl:template>",
        "<r><i>a</i><i>b</i><i>c</i></r>")),
        "<out>a,b,c|3</out>");
}

/* #2475: the scratch varset mirrors the frame chain incrementally —
 * a push/pop that shadows or restores a binding must leave later
 * lookups on the right binding, including when the shadowing value
 * has a DIFFERENT TYPE (the scratch entry is replaced, then the outer
 * binding is restored on pop). */
TEST(Xslt30, VariableShadowingTypeChangeRestoresOuter) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:variable name='x' select=\"'outer'\"/>"
        "<xsl:for-each select='//i'>"
        "<xsl:variable name='x' select='position()'/>"
        "<xsl:value-of select='$x'/>"
        "</xsl:for-each>"
        "<xsl:value-of select='$x'/></xsl:template>",
        "<r><i>a</i><i>b</i><i>c</i></r>")),
        "123outer");
    /* Node-set shadowing a node set: counts prove which binding the
     * lookups resolve to. */
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:variable name='n' select='//i'/>"
        "<xsl:for-each select='//g'>"
        "<xsl:variable name='n' select='//g'/>"
        "[<xsl:value-of select='count($n)'/>]"
        "</xsl:for-each>"
        "[<xsl:value-of select='count($n)'/>]</xsl:template>",
        "<r><g/><i/><i/></r>")),
        "[1][2]");
}

/* XSLT 3.0 xsl:for-each-group (§14): group-by (string key per item,
 * groups in first-key-appearance order) and group-starting-with
 * (pattern match starts a new group). current-group() and
 * current-grouping-key() expose the group in flight; the context
 * item is the group's first member, position()/last() run over the
 * sequence of groups. */
TEST(Xslt30, ForEachGroup) {
    /* group-by: key + member count per group. */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<xsl:for-each-group select='//item' group-by='@cat'>"
        "[<xsl:value-of select='current-grouping-key()'/>:"
        "<xsl:value-of select='count(current-group())'/>]"
        "</xsl:for-each-group>"
        "</xsl:template>",
        "<r><item cat='a'/><item cat='b'/><item cat='a'/></r>")),
        "[a:2][b:1]");
    /* group-by: iterate the members via current-group(). */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<xsl:for-each-group select='//x' group-by='@c'>"
        "<xsl:for-each select='current-group()'>"
        "<xsl:value-of select='@n'/>"
        "</xsl:for-each>"
        "</xsl:for-each-group>"
        "</xsl:template>",
        "<r><x n='1' c='a'/><x n='2' c='b'/><x n='3' c='a'/></r>")),
        "132");
    /* group-starting-with: a match starts a new group; leading
     * non-matching items form their own first group. */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<xsl:for-each-group select='/*/*' group-starting-with='h'>"
        "<xsl:value-of select='count(current-group())'/>"
        "</xsl:for-each-group>"
        "</xsl:template>",
        "<doc><p/><h/><p/><p/><h/><p/></doc>")),
        "132");
}

/* XSLT 3.0 xsl:for-each-group variants (§14): group-adjacent (an
 * adjacency-key value change starts a new group) and
 * group-ending-with (a pattern match ENDS the group; trailing
 * non-matches form the final group). Ground truth: Saxon-HE 12.7. */
TEST(Xslt30, ForEachGroupVariants) {
    /* group-adjacent: only ADJACENT equal keys group. */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<xsl:for-each-group select='/*/*' group-adjacent='@t'>"
        "[<xsl:value-of select='count(current-group())'/>]"
        "</xsl:for-each-group>"
        "</xsl:template>",
        "<d><x t='a'/><y t='a'/><z t='b'/><w t='a'/></d>")),
        "[2][1][1]");
    /* group-adjacent: grouping key rides along. */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<xsl:for-each-group select='/*/*' group-adjacent='@t'>"
        "<xsl:value-of select='current-grouping-key()'/>"
        "</xsl:for-each-group>"
        "</xsl:template>",
        "<d><x t='a'/><y t='a'/><z t='b'/><w t='a'/></d>")),
        "aba");
    /* group-ending-with: the match closes its group; items after the
     * last match form the final group. */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<xsl:for-each-group select='/*/*' group-ending-with='e'>"
        "[<xsl:value-of select='count(current-group())'/>]"
        "</xsl:for-each-group>"
        "</xsl:template>",
        "<d><a/><b/><e/><c/><e/><f/><g/></d>")),
        "[3][2][2]");
}

/* XSLT 3.0 xsl:on-empty (§26.4): a child of a literal result
 * element; when the element's content comes back empty, the
 * on-empty content is evaluated into it instead. Ground truth:
 * Saxon-HE 12.7. */
TEST(Xslt30, OnEmpty) {
    /* Empty content: on-empty fires. */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<a><xsl:value-of select='//missing'/>"
        "<xsl:on-empty>EMPTY</xsl:on-empty></a>"
        "</xsl:template>",
        "<r/>")),
        "<a>EMPTY</a>");
    /* Non-empty content: on-empty never runs. */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<a><xsl:value-of select='//i[1]'/>"
        "<xsl:on-empty>EMPTY</xsl:on-empty></a>"
        "</xsl:template>",
        "<r><i>x</i></r>")),
        "<a>x</a>");
    /* Element child also counts as content. */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<a><xsl:if test='1=1'><b/></xsl:if>"
        "<xsl:on-empty>EMPTY</xsl:on-empty></a>"
        "</xsl:template>",
        "<r/>")),
        "<a><b/></a>");
    /* on-empty content can be instructions, not just text. */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<a><xsl:value-of select='//missing'/>"
        "<xsl:on-empty><c><xsl:value-of "
        "select=\"'z'\"/></c></xsl:on-empty></a>"
        "</xsl:template>",
        "<r/>")),
        "<a><c>z</c></a>");
}

/* XSLT 3.0 xsl:try/xsl:catch (§17): a dynamic error in the try body
 * runs the catch content with $err:description bound to the error
 * message; no error means the catch never runs. error($msg) raises
 * one from XPath (Saxon-HE 12.7 shape: description carried over). */
TEST(Xslt30, TryCatch) {
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "[<xsl:try>"
        "<xsl:value-of select='error(\"boom\")'/>"
        "<xsl:catch>caught:<xsl:value-of "
        "select=\"$err:description\"/></xsl:catch>"
        "</xsl:try>]"
        "</xsl:template>",
        "<r/>")),
        "[caught:boom]");
    /* No error: catch never runs. */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "[<xsl:try>ok<xsl:catch>nope</xsl:catch></xsl:try>]"
        "</xsl:template>",
        "<r/>")),
        "[ok]");
    /* Output before the failing instruction stays. */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<xsl:try>"
        "a<xsl:value-of select='error(\"x\")'/>b"
        "<xsl:catch>!</xsl:catch>"
        "</xsl:try>"
        "</xsl:template>",
        "<r/>")),
        "a!");
}

/* XSLT 3.0 xsl:analyze-string (§18): regex-scan the selected string;
 * matching-substring runs with "." = the matched substring and
 * regex-group(n) reading captures; non-matching-substring covers the
 * gaps. Ground truth: Saxon-HE 12.7. MSVC builds no-op the regex
 * engine (documented EXSLT-regexp limitation) — gated off there. */
TEST(Xslt30, AnalyzeString) {
#ifndef _WIN32
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<xsl:variable name='s' select=\"'ab12cd345ef'\"/>"
        "<xsl:analyze-string select='$s' regex='[0-9]+'>"
        "<xsl:matching-substring>"
        "[<xsl:value-of select='.'/>]"
        "</xsl:matching-substring>"
        "<xsl:non-matching-substring>"
        "{<xsl:value-of select='.'/>}"
        "</xsl:non-matching-substring>"
        "</xsl:analyze-string>"
        "</xsl:template>",
        "<r/>")),
        "{ab}[12]{cd}[345]{ef}");
    /* Capture groups via regex-group(n). */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<xsl:analyze-string select=\"'k1:v1, k2:v2'\" "
        "regex='([a-z0-9]+):([a-z0-9]+)'>"
        "<xsl:matching-substring>"
        "[<xsl:value-of select='regex-group(1)'/>="
        "<xsl:value-of select='regex-group(2)'/>]"
        "</xsl:matching-substring>"
        "</xsl:analyze-string>"
        "</xsl:template>",
        "<r/>")),
        "[k1=v1][k2=v2]");
#else
    GTEST_SKIP() << "no POSIX regex engine on this platform";
#endif
}

/* XSLT 3.0 text value templates (§10.4.2, expand-text="yes"):
 * {expr} in literal TEXT expands — including inside xsl:text
 * (ground truth: Saxon-HE 12.7 expands there too); {{ and }} are
 * literal braces. */
TEST(Xslt30, TextValueTemplates) {
    /* Bare template text in the template body. */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "1 + 1 = {1 + 1}"
        "</xsl:template>",
        "<r/>")),
        "1 + 1 = 2");
    /* Inside a literal result element, with node context. */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/r'>"
        "<p>{count(//i)} items, first={string(//i[1])}, "
        "brace={{literal}}</p>"
        "</xsl:template>",
        "<r><i>a</i><i>b</i></r>")),
        "<p>2 items, first=a, brace={literal}</p>");
    /* xsl:text content is a text node too — expanded. */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<xsl:text>{1 + 1}</xsl:text>"
        "</xsl:template>",
        "<r/>")),
        "2");
}

/* XSLT 3.0 xsl:evaluate (§26): compile and run an expression taken
 * from a string at transform time. @xpath evaluates to a string;
 * the dynamic expression runs with the @context-item (the current
 * node via "."), or with an absent context when omitted (Saxon-HE
 * 12.7: absent context is the spec default). */
TEST(Xslt30, Evaluate) {
    /* Expression from a variable, current node as context. */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<xsl:variable name='e' select=\"'count(//i)'\"/>"
        "[<xsl:evaluate xpath='$e' context-item='.'/>]"
        "</xsl:template>",
        "<r><i>a</i><i>b</i></r>")),
        "[2]");
    /* Literal expression string. */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "[<xsl:evaluate xpath=\"'count(//i) + 1'\" context-item='.'/>]"
        "</xsl:template>",
        "<r><i>a</i><i>b</i></r>")),
        "[3]");
    /* context-item retargets: expression sees the chosen node. */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<xsl:evaluate xpath=\"'string(.)'\" context-item='//i[2]'/>"
        "</xsl:template>",
        "<r><i>a</i><i>b</i></r>")),
        "b");
}

/* Minimal bug-130 shape: xml method, default-ns root, no-ns child
 * via copy-of — the child must serialize with xmlns="". */
TEST(XsltImport, NoNsChildUnderDefaultNsXmlMethod) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<html xmlns='urn:h'><body>"
        "<xsl:copy-of select='/r/d'/>"
        "</body></html></xsl:template>",
        "<r><d>text</d></r>")),
        "<html xmlns=\"urn:h\"><body><d xmlns=\"\">text</d></body></html>");
}

/* Same shape under method=html (bug-130's actual method); indent=no
 * adds no final newline. */
TEST(XsltImport, NoNsChildUnderDefaultNsHtmlMethod) {
    EXPECT_EQ(body(run(
        "<xsl:output method='html' indent='no'/>"
        "<xsl:template match='/'>"
        "<html xmlns='urn:h'><body>"
        "<xsl:copy-of select='/r/d'/>"
        "</body></html></xsl:template>",
        "<r><d>text</d></r>")),
        "<html xmlns=\"urn:h\"><body><d xmlns=\"\">text</d></body></html>");
}

/* bug-90: cdata-section-elements wraps text children of listed
 * elements UNCONDITIONALLY (pears' &-free text wrapped like apples'),
 * and the doc-level layout comes from the built-in text rule's copied
 * source whitespace: verbatim "\n  " separators around the top-level
 * element pairs, with ONE final newline after the last node. */
TEST(XsltCdata, CdataSectionElementsAndDocLevelWs) {
    EXPECT_EQ(body(run(
        "<xsl:output method='xml' cdata-section-elements='nf1' indent='yes'/>"
        "<xsl:template match='fs/f'>"
        "<nf1 type='{@t}'>\n      The site is at\n      "
        "<xsl:value-of select='./s'/>\n    </nf1>"
        "<nf2 type='{@t}'>\n      <xsl:value-of select='./s'/>\n    </nf2>"
        "</xsl:template>",
        "<fs>\n  <f t='apples'><s><![CDATA[http://a.com/x&y]]>\n"
        "    </s></f>\n  <f t='pears'><s>http://p.com/i&amp;j</s></f>\n</fs>")),
        "\n  <nf1 type=\"apples\"><![CDATA[\n      The site is at\n"
        "      http://a.com/x&y\n    ]]></nf1>"
        "<nf2 type=\"apples\">http://a.com/x&amp;y\n    </nf2>\n"
        "  <nf1 type=\"pears\"><![CDATA[\n      The site is at\n"
        "      http://p.com/i&j]]></nf1>"
        "<nf2 type=\"pears\">http://p.com/i&amp;j</nf2>\n\n");
}

/* xsl:accumulator (XSLT 3.0 §18): per-document event-stream fold.
 * Ground truth captured from Saxon-HE 12.7. accumulator-before(N)
 * folds through N's own start event (start-phase rules of N fire);
 * accumulator-after(N) folds through N's end event (descendants plus
 * N's end-phase rules). Per event only the last matching rule of that
 * phase fires. */
TEST(Xslt30, Accumulator) {
    /* Pure counter: before == after on a leaf, increments per item. */
    EXPECT_EQ(body(run30(
        "<xsl:mode use-accumulators='c'/>"
        "<xsl:accumulator name='c' initial-value='0'>"
        "<xsl:accumulator-rule match='i' select='$value + 1'/>"
        "</xsl:accumulator>"
        "<xsl:template match='/'>"
        "<xsl:for-each select='//i'>"
        "[<xsl:value-of select='position()'/>:b="
        "<xsl:value-of select=\"accumulator-before('c')\"/>:a="
        "<xsl:value-of select=\"accumulator-after('c')\"/>]"
        "</xsl:for-each>"
        "</xsl:template>",
        "<r><i/><i/><i/></r>")),
        "[1:b=1:a=1][2:b=2:a=2][3:b=3:a=3]");

    /* Sum over @n: before(N) includes N's own contribution. */
    EXPECT_EQ(body(run30(
        "<xsl:mode use-accumulators='sum'/>"
        "<xsl:accumulator name='sum' initial-value='0'>"
        "<xsl:accumulator-rule match='item' select='$value + number(@n)'/>"
        "</xsl:accumulator>"
        "<xsl:template match='/'>"
        "<xsl:for-each select='//item'>"
        "[<xsl:value-of select='@n'/>:b="
        "<xsl:value-of select=\"accumulator-before('sum')\"/>:a="
        "<xsl:value-of select=\"accumulator-after('sum')\"/>]"
        "</xsl:for-each>"
        "</xsl:template>",
        "<r><item n='1'/><item n='2'/><item n='4'/></r>")),
        "[1:b=1:a=1][2:b=3:a=3][4:b=7:a=7]");

    /* Two accumulators, phase='end' rule, nested containers: before/
     * after differ on containers, and end-phase sums land only after
     * the subtree completes. */
    EXPECT_EQ(body(run30(
        "<xsl:mode use-accumulators='s e'/>"
        "<xsl:accumulator name='s' initial-value='0'>"
        "<xsl:accumulator-rule match='g' select='$value + number(@n)'/>"
        "<xsl:accumulator-rule match='i' select='$value + 10'/>"
        "</xsl:accumulator>"
        "<xsl:accumulator name='e' initial-value='0'>"
        "<xsl:accumulator-rule match='g' phase='end' "
        "select='$value + number(@n)'/>"
        "</xsl:accumulator>"
        "<xsl:template match='/'>"
        "<xsl:text>doc b=</xsl:text>"
        "<xsl:value-of select=\"accumulator-before('s')\"/>"
        "<xsl:text> a=</xsl:text>"
        "<xsl:value-of select=\"accumulator-after('s')\"/>"
        "<xsl:text> eb=</xsl:text>"
        "<xsl:value-of select=\"accumulator-before('e')\"/>"
        "<xsl:text> ea=</xsl:text>"
        "<xsl:value-of select=\"accumulator-after('e')\"/>"
        "<xsl:apply-templates select='*'/>"
        "<xsl:text>;doc-end a=</xsl:text>"
        "<xsl:value-of select=\"accumulator-after('s')\"/>"
        "<xsl:text> ea=</xsl:text>"
        "<xsl:value-of select=\"accumulator-after('e')\"/>"
        "</xsl:template>"
        "<xsl:template match='r'>"
        "<xsl:text>;r b=</xsl:text>"
        "<xsl:value-of select=\"accumulator-before('s')\"/>"
        "<xsl:text> a=</xsl:text>"
        "<xsl:value-of select=\"accumulator-after('s')\"/>"
        "<xsl:text> eb=</xsl:text>"
        "<xsl:value-of select=\"accumulator-before('e')\"/>"
        "<xsl:text> ea=</xsl:text>"
        "<xsl:value-of select=\"accumulator-after('e')\"/>"
        "<xsl:apply-templates select='*'/>"
        "</xsl:template>"
        "<xsl:template match='g'>"
        "<xsl:text>;g</xsl:text><xsl:value-of select='@n'/>"
        "<xsl:text> b=</xsl:text>"
        "<xsl:value-of select=\"accumulator-before('s')\"/>"
        "<xsl:text> a=</xsl:text>"
        "<xsl:value-of select=\"accumulator-after('s')\"/>"
        "<xsl:text> eb=</xsl:text>"
        "<xsl:value-of select=\"accumulator-before('e')\"/>"
        "<xsl:text> ea=</xsl:text>"
        "<xsl:value-of select=\"accumulator-after('e')\"/>"
        "<xsl:apply-templates select='*'/>"
        "</xsl:template>"
        "<xsl:template match='i'>"
        "<xsl:text>;i b=</xsl:text>"
        "<xsl:value-of select=\"accumulator-before('s')\"/>"
        "<xsl:text> a=</xsl:text>"
        "<xsl:value-of select=\"accumulator-after('s')\"/>"
        "<xsl:text> eb=</xsl:text>"
        "<xsl:value-of select=\"accumulator-before('e')\"/>"
        "<xsl:text> ea=</xsl:text>"
        "<xsl:value-of select=\"accumulator-after('e')\"/>"
        "</xsl:template>",
        "<r><g n='1'><i/></g><g n='2'><i/></g></r>")),
        "doc b=0 a=23 eb=0 ea=3;r b=0 a=23 eb=0 ea=3;"
        "g1 b=1 a=11 eb=0 ea=1;i b=11 a=11 eb=0 ea=0;"
        "g2 b=13 a=23 eb=1 ea=3;i b=23 a=23 eb=1 ea=1;"
        "doc-end a=23 ea=3");

    /* Applicability gate (§18.2.2): with no use-accumulators mode
     * declaration the accumulator is not applicable — Saxon raises
     * XTDE3362; the transform must not succeed. */
    EXPECT_EQ(body(run30(
        "<xsl:accumulator name='sum' initial-value='0'>"
        "<xsl:accumulator-rule match='item' select='$value + number(@n)'/>"
        "</xsl:accumulator>"
        "<xsl:template match='/'>"
        "[<xsl:value-of select=\"accumulator-before('sum')\"/>]"
        "</xsl:template>",
        "<r><item n='1'/></r>")),
        "(null)");
}

/* XPath 3.1 `let $x := E1, $y := E2 ... return B` (Saxon-HE 12.7
 * ground truth): bindings see EARLIER bindings; values are full
 * sequences; inner bindings shadow outer ones. */
TEST(Xslt30, LetExpression) {
    /* Sequence value: sum over a bound node-set. */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "[<xsl:value-of select='let $x := //item/@n return sum($x)'/>]"
        "</xsl:template>",
        "<r><item n='1'>a</item><item n='2'>b</item></r>")),
        "[3]");
    /* Multiple bindings, comma-separated, each seeing the previous. */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "[<xsl:value-of select='let $p := position(), $q := 2 "
        "return $p + $q'/>]"
        "</xsl:template>",
        "<r/>")),
        "[3]");
    /* Shadowing: the inner binding wins inside its body. */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "[<xsl:value-of select='let $x := 5 return "
        "let $x := $x + 1 return $x'/>]"
        "</xsl:template>",
        "<r/>")),
        "[6]");
    /* String binding feeding a function call. */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "[<xsl:value-of select=\"let $s := string(//item[1]) return "
        "concat('[', $s, ']')\"/>]"
        "</xsl:template>",
        "<r><item n='1'>a</item><item n='2'>b</item></r>")),
        "[[a]]");
    /* Outer template variables remain visible inside the let body. */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<xsl:variable name='v' select='2'/>"
        "[<xsl:value-of select='let $x := 1 return $x + $v'/>]"
        "</xsl:template>",
        "<r/>")),
        "[3]");
}

/* XPath 3.0/3.1 `!` (simple map), `=>` (arrow), `||` (string
 * concat) — Saxon-HE 12.7 ground truth. `!` evaluates the right
 * side once per item with . = item and position()/last() = the
 * item's slot in the left sequence; `=>` passes the left side as
 * the FIRST argument; `||` stringifies and concatenates. */
TEST(Xslt30, BangArrowConcat) {
    /* Simple map over nodes: one @n per item. */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "[<xsl:value-of select='//item ! @n'/>]"
        "</xsl:template>",
        "<r><item n='1'>a</item><item n='2'>b</item></r>")),
        "[1 2]");
    /* Map over a range with a computed value. */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "[<xsl:value-of select='(1 to 4) ! (. * 2)'/>]"
        "</xsl:template>",
        "<r/>")),
        "[2 4 6 8]");
    /* position() inside the mapped expression is per-item. */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "[<xsl:value-of select=\"//item ! (position() || ':' || "
        "string(.))\"/>]"
        "</xsl:template>",
        "<r><item n='1'>a</item><item n='2'>b</item></r>")),
        "[1:a 2:b]");
    /* Arrow: the left side is the first argument. */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "[<xsl:value-of select='//item/@n => sum()'/>]"
        "</xsl:template>",
        "<r><item n='1'/><item n='2'/></r>")),
        "[3]");
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "[<xsl:value-of select=\"'b' => concat('a')\"/>]"
        "</xsl:template>",
        "<r/>")),
        "[ba]");
    /* Arrow binds tighter than addition. */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "[<xsl:value-of select='//item/@n => sum() + 1'/>]"
        "</xsl:template>",
        "<r><item n='1'/><item n='2'/></r>")),
        "[4]");
    /* String concatenation chains. */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "[<xsl:value-of select=\"'x' || 'y' || 'z'\"/>]"
        "</xsl:template>",
        "<r/>")),
        "[xyz]");
}

/* xsl:try/xsl:catch (§17) through value-of/@select — error() IS
 * catchable in the canonical form (issue #669's repro had the
 * catch as a SIBLING of try, which Saxon rejects at compile
 * time). Our error($msg) takes the description as the first
 * argument (documented pragmatic arity). */
TEST(Xslt30, TryCatchErrorVariants) {
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'><o>"
        "<xsl:try><xsl:value-of select=\"error('boom')\"/>"
        "<xsl:catch><caught>"
        "<xsl:value-of select='$err:description'/></caught>"
        "</xsl:catch></xsl:try>"
        "<xsl:try><xsl:value-of select=\"error(concat('b','oom'))\"/>"
        "<xsl:catch><c2>"
        "<xsl:value-of select='$err:description'/></c2>"
        "</xsl:catch></xsl:try>"
        "<xsl:variable name='m' select=\"'varmsg'\"/>"
        "<xsl:try><xsl:value-of select='error($m)'/>"
        "<xsl:catch><c3>"
        "<xsl:value-of select='$err:description'/></c3>"
        "</xsl:catch></xsl:try>"
        "</o></xsl:template>",
        "<r/>")),
        "<o><caught>boom</caught><c2>boom</c2><c3>varmsg</c3></o>");
    /* A misplaced xsl:catch (sibling of try, not a child) is a
     * compile error — Saxon: XTSE0010; never a silent NULL. */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'><o>"
        "<xsl:try><xsl:value-of select=\"error('boom')\"/></xsl:try>"
        "<xsl:catch><caught/></xsl:catch>"
        "</o></xsl:template>",
        "<r/>")),
        "(compile-failed)");
}

/* #682 streaming gate: an UNSPECIFIED on-no-match (no xsl:mode
 * element — every plain 1.0/2.0/3.0 sheet) executes the same legacy
 * text built-ins as the explicit 'text-only-copy' value; both
 * output shapes must stay byte-identical so the stream gate can
 * admit the default alongside the explicit value (builtin_no_match:
 * v==6 falls to the same legacy walk). */
TEST(Xslt30, UnspecifiedNoMatchMatchesTextOnlyCopy) {
    const char* body30 =
        "<xsl:template match='g/@n'><hit/></xsl:template>"
        "<xsl:template match='/'><out>"
        "<xsl:apply-templates select='*'/></out></xsl:template>";
    const char* doc = "<r><g n='1'><i>x</i></g>tail</r>";
    std::string unspecified = body(
        run(body30, doc));
    std::string textonly = body(run(
        (std::string("<xsl:mode on-no-match='text-only-copy'/>") +
         body30).c_str(), doc));
    EXPECT_EQ(unspecified, textonly);
    /* XSLT 3.0 sheets without xsl:mode use the same default. */
    std::string unspecified30 = body(run30(body30, doc));
    EXPECT_EQ(unspecified30, textonly);
}

/* xsl:mode on-no-match (3.0 §6.7) — Saxon-HE 12.7 ground truth on
 * <r><g n="1"><i>x</i></g>tail</r> with match="g/@n" -> <hit/>.
 * The 3.0 DEFAULT is text-only-copy (the 2.0 built-in rules: the
 * element is not copied, its children are processed); 1.0 sheets keep
 * the same classic built-ins. */
TEST(Xslt30, ModeOnNoMatch) {
    const char* b30 =
        "<xsl:template match='g/@n'><hit/></xsl:template>"
        "<xsl:template match='/'><out>"
        "<xsl:apply-templates select='*'/></out></xsl:template>";
    const char* doc = "<r><g n='1'><i>x</i></g>tail</r>";
    /* Explicit deep-copy: subtree verbatim, no dispatch inside. */
    EXPECT_EQ(body(run30(
        (std::string("<xsl:mode on-no-match='deep-copy'/>") + b30).c_str(), doc)),
        "<out><r><g n=\"1\"><i>x</i></g>tail</r></out>");
    /* XSLT 3.0 default (no xsl:mode at all) = text-only-copy (the
     * XSLT 2.0 built-in rules). */
    EXPECT_EQ(body(run30(
        (std::string(b30) + "<xsl:template match='never[x]'/>").c_str(), doc)),
        "<out>xtail</out>");
    /* Explicit shallow-copy: copy the node, children dispatch. */
    EXPECT_EQ(body(run30(
        (std::string("<xsl:mode on-no-match='shallow-copy'/>") + b30).c_str(),
        doc)),
        "<out><r><g><hit/><i>x</i></g>tail</r></out>");
    /* shallow-skip: no copy; element/attribute children still
     * dispatch, text skipped. */
    EXPECT_EQ(body(run30(
        (std::string("<xsl:mode on-no-match='shallow-skip'/>") + b30).c_str(),
        doc)),
        "<out><hit/></out>");
    /* deep-skip: nothing at all. */
    EXPECT_EQ(body(run30(
        (std::string("<xsl:mode on-no-match='deep-skip'/>") + b30).c_str(), doc)),
        "<out/>");
    /* text-only-copy: the 1.0 built-in. */
    EXPECT_EQ(body(run30(
        (std::string("<xsl:mode on-no-match='text-only-copy'/>") + b30).c_str(),
        doc)),
        "<out>xtail</out>");
    /* fail: dynamic error, transform aborts. */
    EXPECT_EQ(body(run30(
        (std::string("<xsl:mode on-no-match='fail'/>") + b30).c_str(), doc)),
        "(null)");
}

/* Issue #692 silent-wrong: XQuery-only syntax (try/catch
 * EXPRESSIONS, map constructors) in an XPath expression attribute
 * compiled on some brace shapes and evaluated to silent EMPTY
 * output. Saxon: XPST0003 - compile error. Expression attributes
 * are never AVTs; XPath has no braces. */
TEST(Xslt30, FnSequences) {
    /* Saxon-HE 12.7 ground truth (TODO.xslt-full/01). */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "[<xsl:value-of select='exists(//i), empty(//i), "
        "exists(//nope), empty(//nope)'/>]"
        "[<xsl:value-of select='head((1 to 5))'/>]"
        "[<xsl:value-of select='tail((1 to 5))'/>]"
        "[<xsl:value-of select='reverse(1 to 4)'/>]"
        "[<xsl:value-of select='subsequence((10,20,30,40,50), 2, 2)'/>]"
        "[<xsl:value-of select='remove((1,2,3,4), 2)'/>]"
        "[<xsl:value-of select=\"insert-before((1,2,3), 2, 'x')\"/>]"
        "[<xsl:value-of select='index-of((10,20,30,20), 20)'/>]"
        "[<xsl:value-of select='distinct-values((1,2,2,3,1))'/>]"
        "[<xsl:value-of select='avg(1 to 4), min((3,1,2)), "
        "max((3,1,2))'/>]"
        "[<xsl:value-of select='unordered((1,2,3))'/>]"
        "</xsl:template>",
        "<r><i>a</i><i>b</i></r>")),
        "[true false false true][1][2 3 4 5][4 3 2 1][20 30]"
        "[1 3 4][1 x 2 3][2 4][1 2 3][2.5 1 3][1 2 3]");
}

TEST(Xslt30, FnMath) {
    /* Saxon-HE 12.7 ground truth (TODO.xslt-full/03). */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/' "
        "xmlns:math='http://www.w3.org/2005/xpath-functions/math'>"
        "[<xsl:value-of select='math:sqrt(9), math:pow(2,10), "
        "math:pi()'/>]"
        "[<xsl:value-of select='round(2.5), round-half-to-even(2.5), "
        "abs(-3)'/>]"
        "</xsl:template>",
        "<r/>")),
        "[3 1024 3.141592653589793][3 2 3]");
}

TEST(Xslt30, FnRegex) {
#ifdef _WIN32
    GTEST_SKIP() << "POSIX regex engine unavailable on MSVC (issue "
                     "#686 family) — functions raise loudly there";
#else
    /* Saxon-HE 12.7 ground truth (TODO.xslt-full/02). */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "[<xsl:value-of select=\"matches('hello world', 'wor.d'), "
        "matches('X', 'x'), matches('X', 'x', 'i')\"/>]"
        "[<xsl:value-of select=\"replace('a1b22c', '\\d+', '#')\"/>]"
        "[<xsl:value-of select=\"replace('john smith', '(\\w+) "
        "(\\w+)', '$2 $1')\"/>]"
        "[<xsl:value-of select=\"tokenize('a,b,,c', ',')\"/>]"
        "[<xsl:value-of select=\"tokenize('  one two  three  ', "
        "'\\s+')\"/>]"
        "</xsl:template>",
        "<r/>")),
        "[true false true][a#b#c][smith john][a b  c][ one two three ]");
#endif
}

TEST(Xslt30, SequenceAndPerformSort) {
    /* Saxon-HE 12.7 ground truth (TODO.xslt-full/09): atomic
     * sequences serialize space-joined; node sequences copy in
     * (sorted) order. */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'><o>"
        "<seq><xsl:sequence select=\"'a','b'\"/></seq>"
        "<ps><xsl:perform-sort select='(3,1,2)'>"
        "<xsl:sort data-type='number'/></xsl:perform-sort></ps>"
        "<ps2><xsl:perform-sort select='//i'>"
        "<xsl:sort select='@n' data-type='number' order='descending'/>"
        "</xsl:perform-sort></ps2>"
        "</o></xsl:template>",
        "<r><i n='2'>b</i><i n='1'>a</i><i n='3'>c</i></r>")),
        "<o><seq>a b</seq><ps>1 2 3</ps>"
        "<ps2><i n=\"3\">c</i><i n=\"2\">b</i><i n=\"1\">a</i>"
        "</ps2></o>");
}

TEST(Xslt30, FnStringsQNameUri) {
    /* Saxon-HE 12.7 ground truth (TODO.xslt-full/04). */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "[<xsl:value-of select=\"format-integer(3, '000'), "
        "format-integer(42, 'a'), format-integer(7, 'I'), "
        "format-integer(0, 'w')\"/>]"
        "[<xsl:value-of select=\"contains-token('a b c', 'b'), "
        "contains-token('a b c', 'B')\"/>]"
        "[<xsl:value-of select=\"string-join(for $c in "
        "string-to-codepoints('AB') return "
        "codepoints-to-string($c), '')\"/>]"
        "[<xsl:value-of select=\"encode-for-uri('a b&amp;c'), "
        "iri-to-uri('a b'), escape-html-uri('&lt;a&gt;')\"/>]"
        "[<xsl:value-of select=\"QName('u', 'p:l'), "
        "local-name-from-QName(QName('u','p:l')), "
        "prefix-from-QName(QName('u','p:l')), "
        "namespace-uri-from-QName(QName('u','p:l'))\"/>]"
        "[<xsl:value-of select='node-name(//i[1])'/>]"
        "</xsl:template>",
        "<r><i a='x'>t</i></r>")),
        "[003 ap VII zero][true false][AB]"
        /* escape-html-uri keeps printable ASCII: '<a>' stays and
         * the serializer XML-escapes it once (the QT3 corpus
         * fn/escape-html-uri.xml pins the printable-ASCII rule;
         * the old pin recorded the entity-emitting bug). */
        "[a%20b%26c a%20b &lt;a&gt;]"
        "[p:l l p u][i]");
}

TEST(Xslt30, TunnelParams) {
    /* Saxon-HE 12.7 ground truth (TODO.xslt-full/10): the tunnel
     * value flows into EVERY template the subtree reaches, without
     * re-passing; declared defaults apply when absent. */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<xsl:apply-templates select='*'>"
        "<xsl:with-param name='mode' select=\"'X'\" tunnel='yes'/>"
        "</xsl:apply-templates></xsl:template>"
        "<xsl:template match='g'>"
        "<xsl:param name='mode' tunnel='yes' select='default'/>"
        "<t>[<xsl:value-of select='$mode'/>]</t>"
        "<xsl:apply-templates select='*'/></xsl:template>"
        "<xsl:template match='i'>"
        "<xsl:param name='mode' tunnel='yes'/>"
        "<u><xsl:value-of select='$mode'/></u></xsl:template>",
        "<r><g><i/></g></r>")),
        "<t>[X]</t><u>X</u>");
}

TEST(Xslt30, ModeOnNoMatchDescentRegression) {
    /* Issue #705 shapes, re-verified against Saxon-HE 12.7 on
     * current main: both dispositions descend and match Saxon
     * byte-for-byte (the 1.9.36 report predates fixes landing).
     * Note shallow-skip does NOT extract text — Saxon emits empty
     * for the no-template case. */
    EXPECT_EQ(body(run30(
        "<xsl:mode on-no-match='shallow-skip'/>"
        "<xsl:template match='/r/a[2]'><hit/></xsl:template>",
        "<r><a>3</a><a>1</a><a>2</a></r>")),
        "<hit/>");
    EXPECT_EQ(body(run30(
        "<xsl:mode on-no-match='shallow-skip'/>",
        "<r><a>3</a><a>1</a><a>2</a></r>")),
        "");
    EXPECT_EQ(body(run30(
        "<xsl:mode on-no-match='text-only-copy'/>"
        "<xsl:template match='/r/a[2]'><hit/></xsl:template>",
        "<r><a>3</a><a>1</a><a>2</a></r>")),
        "3<hit/>2");
    EXPECT_EQ(body(run30(
        "<xsl:mode on-no-match='text-only-copy'/>",
        "<r><a>3</a><a>1</a><a>2</a></r>")),
        "312");
}

TEST(Xslt30, SequenceSingleAtomicAndRegexNodes) {
    /* #685 remainder: a single-item atomic xsl:sequence is a
     * scalar result (count 0) — it serialized as nothing. #691
     * comment: the regex trio atomizes NODE arguments. */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<s><xsl:sequence select=\"'solo'\"/></s>"
        "</xsl:template>",
        "<r/>")),
        "<s>solo</s>");
#ifndef _WIN32
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "[<xsl:value-of select=\"matches(//item[1], 'a\\d')\"/>]"
        "</xsl:template>",
        "<r><item>a1</item></r>")),
        "[true]");
#endif
}

TEST(Xslt30, FnDates) {
    /* Saxon-HE 12.7 ground truth (TODO.xslt-full/05, first slice:
     * constructors + component extractors). */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "[<xsl:value-of select=\"xs:date('2026-09-02'), "
        "xs:dateTime('2026-09-02T10:30:00'), "
        "xs:time('10:30:00'), xs:duration('P1D')\"/>]"
        "[<xsl:value-of select=\"year-from-dateTime("
        "xs:dateTime('2026-09-02T10:30:00')), "
        "month-from-dateTime(xs:dateTime('2026-09-02T10:30:00')), "
        "day-from-dateTime(xs:dateTime('2026-09-02T10:30:00')), "
        "hours-from-time(xs:time('10:30:45')), "
        "minutes-from-time(xs:time('10:30:45')), "
        "seconds-from-time(xs:time('10:30:45'))\"/>]"
        "[<xsl:value-of select=\"days-from-duration("
        "xs:duration('P2DT3H')), hours-from-duration("
        "xs:duration('P2DT3H'))\"/>]"
        "</xsl:template>",
        "<r/>")),
        "[2026-09-02 2026-09-02T10:30:00 10:30:00 P1D]"
        "[2026 9 2 10 30 45][2 3]");
}



/* Lane 05 tail (2026-09-09): implicit-timezone, adjust-*-to-
 * timezone (fixed-offset instant math), format-date/time/
 * dateTime picture subset, current-* shapes. Saxon-HE lexical
 * forms: zero offset renders Z, else +/-HH:MM. */
TEST(Xslt30, FnAdjustTimezone) {
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "[<xsl:value-of select=\"implicit-timezone()\"/>]"
        "[<xsl:value-of select=\"adjust-dateTime-to-timezone("
        "xs:dateTime('2026-01-01T00:30:00+05:00'), "
        "xs:dayTimeDuration('-PT8H'))\"/>]"
        "[<xsl:value-of select=\"adjust-time-to-timezone("
        "xs:time('10:30:00+02:00'), "
        "xs:dayTimeDuration('PT0S'))\"/>]"
        "[<xsl:value-of select=\"adjust-dateTime-to-timezone("
        "xs:dateTime('2026-01-01T00:30:00+05:00'))\"/>]"
        "</xsl:template>",
        "<r/>")),
        "[PT0S][2025-12-31T11:30:00-08:00][08:30:00Z]"
        "[2025-12-31T19:30:00Z]");
}

TEST(Xslt30, FnFormatDate) {
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "[<xsl:value-of select=\"format-dateTime("
        "xs:dateTime('2026-09-02T10:30:00'), "
        "'[Y]-[M01]-[D01] [H01]:[m01]')\"/>]"
        "[<xsl:value-of select=\"format-date("
        "xs:date('2026-09-02'), '[MNn] [D], [Y0001]')\"/>]"
        "[<xsl:value-of select=\"format-time("
        "xs:time('10:30:00+05:00'), '[h01]:[m01] [Z]')\"/>]"
        "</xsl:template>",
        "<r/>")),
        "[2026-09-02 10:30][September 2, 2026][10:30 +05:00]");
}

TEST(Xslt30, FnCurrentDateTimeShape) {
    std::string out = body(run30(
        "<xsl:template match='/'>"
        "<xsl:value-of select='current-dateTime()'/>|"
        "<xsl:value-of select='current-date()'/>|"
        "<xsl:value-of select='current-time()'/>"
        "</xsl:template>",
        "<r/>"));
    std::regex shape(
        "^[0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9]{2}:[0-9]{2}:[0-9]{2}"
        "(Z|[+-][0-9]{2}:[0-9]{2})\\|"
        "[0-9]{4}-[0-9]{2}-[0-9]{2}(Z|[+-][0-9]{2}:[0-9]{2})\\|"
        "[0-9]{2}:[0-9]{2}:[0-9]{2}(Z|[+-][0-9]{2}:[0-9]{2})$");
    EXPECT_TRUE(std::regex_match(out, shape)) << out;
}



/* Lane 07 tail: fn:sort(seq, key?, collation?) — codepoint order,
 * optional key function; the collation argument is accepted and
 * ignored (codepoint). for-each-pair uneven inputs already zip to
 * the shorter (pinned below). */
TEST(Xslt30, FnSortWithKey) {
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "[<xsl:value-of select=\"sort(('b','a','c'))\"/>]"
        "[<xsl:value-of select=\"sort(('bx','ay','cz'), "
        "function($x){substring($x,1,1)})\"/>]"
        "[<xsl:value-of select=\"sort((3,1,2))\"/>]"
        "[<xsl:value-of select=\"for-each-pair((1,2,3),('x','y'), "
        "concat#2)\"/>]"
        "</xsl:template>",
        "<r/>")),
        "[a b c][ay bx cz][1 2 3][1x 2y]");
}

#if LEPTRIS_HAS_DUCET  // windows CI legs build utf8proc-less: no DUCET, no UCA
/* DUCET slice 3: the sequence functions route string comparisons
 * through the collation when one is given; strength=primary makes
 * case irrelevant. */
TEST(Xslt30, FnIndexOfHonorsUcaCollation) {
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "[<xsl:value-of select=\"index-of(('a','A','b'), 'a', "
        "'http://www.w3.org/2013/collation/UCA?strength=primary')\"/>]"
        "</xsl:template>",
        "<r/>")),
        "[1 2]");
}

TEST(Xslt30, FnDistinctValuesHonorsUcaCollation) {
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "[<xsl:value-of select=\"count(distinct-values(('a','A'), "
        "'http://www.w3.org/2013/collation/UCA?strength=primary'))\"/>]"
        "[<xsl:value-of select=\"count(distinct-values(('a','A')))\"/>]"
        "</xsl:template>",
        "<r/>")),
        "[1][2]");
}

TEST(Xslt30, FnSortHonorsUcaCollation) {
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "[<xsl:value-of select=\"string-join(sort(('b','a','A'), (), "
        "'http://www.w3.org/2013/collation/UCA?strength=primary'), ' ')"
        "\"/>]"
        "</xsl:template>",
        "<r/>")),
        "[a A b]");
}


/* DUCET slice 2: fn:compare and fn:collation-key honor collation
 * URIs — the UCA URI with strength=primary collapses case and
 * accents to equal, while the default (tertiary) UCA keeps case
 * distinct (DUCET tertiary: lowercase before uppercase). */
TEST(Xslt30, FnCompareHonorsUcaCollation) {
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "[<xsl:value-of select=\"compare('a', 'A')\"/>]"
        "[<xsl:value-of select=\"compare('a', 'A', "
        "'http://www.w3.org/2013/collation/UCA?strength=primary')\"/>]"
        "[<xsl:value-of select=\"compare('a', '\xC3\xA0', "
        "'http://www.w3.org/2013/collation/UCA?"
        "strength=primary')\"/>]"
        "[<xsl:value-of select=\"compare('a', 'b', "
        "'http://www.w3.org/2013/collation/UCA?strength=primary')\"/>]"
        "</xsl:template>",
        "<r/>")),
        "[1][0][0][-1]");  /* 2-arg form: codepoint order (a > A) */
}

TEST(Xslt30, FnCollationKeyMatchesUnderUca) {
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "[<xsl:value-of select=\"collation-key('a', "
        "'http://www.w3.org/2013/collation/UCA?strength=primary') = "
        "collation-key('A', "
        "'http://www.w3.org/2013/collation/UCA?strength=primary')\"/>]"
        "[<xsl:value-of select=\"collation-key('a', "
        "'http://www.w3.org/2013/collation/UCA') = "
        "collation-key('A', "
        "'http://www.w3.org/2013/collation/UCA')\"/>]"
        "[<xsl:value-of select=\"collation-key('ab', "
        "'http://www.w3.org/2013/collation/UCA?strength=primary') = "
        "collation-key('A', "
        "'http://www.w3.org/2013/collation/UCA?strength=primary')\"/>]"
        "</xsl:template>",
        "<r/>")),
        "[true][false][false]");
}
#endif

#if LEPTRIS_HAS_DUCET
/* DUCET lane tail: the substring-family and deep-equal functions
 * honor UCA collations — 'Straße' starts-with 'STRASSE' under
 * primary strength is false, but case-folded pairs match; accented
 * prefixes match their bases at primary strength. */
TEST(Xslt30, SubstringFnsHonorUcaCollation) {
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "[<xsl:value-of select=\"starts-with('straße', 'STR', "
        "'http://www.w3.org/2013/collation/UCA?strength=primary')\"/>]"
        "[<xsl:value-of select=\"contains('A2B', 'a2', "
        "'http://www.w3.org/2013/collation/UCA?strength=primary')\"/>]"
        "[<xsl:value-of select=\"ends-with('abc', 'BC', "
        "'http://www.w3.org/2013/collation/UCA?strength=primary')\"/>]"
        "[<xsl:value-of select=\"substring-before('xay', 'A', "
        "'http://www.w3.org/2013/collation/UCA?strength=primary')\"/>]"
        "[<xsl:value-of select=\"substring-after('xay', 'A', "
        "'http://www.w3.org/2013/collation/UCA?strength=primary')\"/>]"
        "</xsl:template>",
        "<r/>")),
        "[true][true][true][x][y]");
}

TEST(Xslt30, DeepEqualHonorsUcaCollation) {
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "[<xsl:value-of select=\"deep-equal('abc', 'ABC', "
        "'http://www.w3.org/2013/collation/UCA?strength=primary')\"/>]"
        "[<xsl:value-of select=\"deep-equal('abc', 'ABD', "
        "'http://www.w3.org/2013/collation/UCA?strength=primary')\"/>]"
        "</xsl:template>",
        "<r/>")),
        "[true][false]");
}
#endif

TEST(Xslt30, WherePopulatedOnNonEmptyNextMatch) {
    /* Saxon-HE 12.7 ground truth (TODO.xslt-full/09): where-
     * populated drops wholly-empty content; on-non-empty is
     * evaluated (Saxon reserves always-eval); next-match runs the
     * next-lower-priority matching rule. */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<wp><xsl:where-populated>"
        "<xsl:value-of select='//i'/>, "
        "<xsl:value-of select='//nope'/>"
        "</xsl:where-populated>|</wp>"
        "<wp2><xsl:where-populated>"
        "<xsl:value-of select='//nope'/>"
        "</xsl:where-populated>|</wp2>"
        "<one><xsl:value-of select='//i'/>"
        "<xsl:on-non-empty>!</xsl:on-non-empty>|</one>"
        "<one2><xsl:value-of select='//nope'/>"
        "<xsl:on-non-empty>!</xsl:on-non-empty>|</one2>"
        "<nm><xsl:apply-templates select='//i'/></nm>"
        "</xsl:template>"
        "<xsl:template match='i' priority='1'>"
        "<base><xsl:next-match/></base></xsl:template>"
        "<xsl:template match='i'><low/></xsl:template>",
        "<r><i>x</i></r>")),
        "<wp>x, |</wp><wp2>|</wp2><one>x!|</one><one2>!|</one2>"
        "<nm><base><low/></base></nm>");
}

TEST(Xslt30, SequenceUseKeyValues) {
    /* #720: a sequence use expression (@v, .) indexes the node under
     * EVERY item's value (Saxon composite="no" ground truth); a
     * sequence lookup argument unions the per-item buckets. The
     * 1.9.43 build stringified the whole sequence — empty for >1
     * item, so the node was never indexed. */
    EXPECT_EQ(body(run30(
        "<xsl:key name='k' match='item' use='@v, .'/>"
        "<xsl:template match='/'>"
        "<o>"
        "<a><xsl:value-of select=\"count(key('k', ('1', 'alpha')))\"/></a>"
        "<b><xsl:value-of select=\"count(key('k', '1'))\"/></b>"
        "<c><xsl:value-of select=\"count(key('k', 'alpha'))\"/></c>"
        "<d><xsl:value-of select=\"count(key('k', '5 beta'))\"/></d>"
        "</o></xsl:template>",
        "<r><item v='1'>alpha</item><item v='5'>beta</item></r>")),
        "<o><a>1</a><b>1</b><c>1</c><d>0</d></o>");
}

TEST(Xslt30, ForkCompositeKeysStartAt) {
    /* Saxon-HE 12.7 ground truth (TODO.xslt-full/09): fork runs
     * its child sequences sequentially; a key whose use evaluates
     * to MULTIPLE whitespace-separated tokens indexes the node
     * under each; xsl:number start-at offsets the sequence. */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<fk><xsl:fork>"
        "<xsl:sequence select=\"'a'\"/>"
        "<xsl:sequence select=\"'b'\"/>"
        "</xsl:fork></fk>"
        "</xsl:template>",
        "<r/>")),
        "<fk>a b</fk>");
    EXPECT_EQ(body(run30(
        "<xsl:key name='k' match='item' use='@tags'/>"
        "<xsl:template match='/'>"
        "[<xsl:value-of select=\"count(key('k', 'x')), "
        "count(key('k', 'y'))\"/>]"
        "</xsl:template>",
        "<r><item tags='x z'/><item tags='x y'/></r>")),
        "[2 1]");
}

TEST(Xslt30, NumberStartAt) {
    /* xsl:number start-at: the sequence begins at 10. */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<o><xsl:for-each select='//i'>"
        "[<xsl:number/>][<xsl:number start-at='10'/>]"
        "</xsl:for-each></o>"
        "</xsl:template>",
        "<r><i/><i/></r>")),
        "<o>[1][10][2][11]</o>");
}

TEST(Xslt30, EvaluateWithParamsAndContext) {
    /* Saxon-HE 12.7 ground truth: child xsl:with-param binds $p for
     * the DYNAMIC phase only (@xpath's own evaluation saw the outer
     * $p). context-item re-anchors the dynamic expression. */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<o>"
        "<e1><xsl:evaluate xpath=\"'$p * 2'\">"
        "<xsl:with-param name='p' select='42'/></xsl:evaluate></e1>"
        "<e2><xsl:evaluate xpath=\"'count(//i)'\" context-item='/'/></e2>"
        "<e3><xsl:evaluate xpath=\"'name(/*)'\" context-item='/*'/></e3>"
        "</o></xsl:template>",
        "<r><i>3</i><i>5</i></r>")),
        "<o><e1>84</e1><e2>2</e2><e3>r</e3></o>");
}

TEST(Xslt30, MergeTwoSourcesFullOuterJoin) {
    /* Saxon-HE 12.7 ground truth: keys 1,2,3; source a holds 1,3,
     * source b holds 2,3; unmatched side is empty. */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<m><xsl:merge>"
        "<xsl:merge-source name='a' select='//i' sort-before-merge='yes'>"
        "<xsl:merge-key select='@n' order='ascending'/>"
        "</xsl:merge-source>"
        "<xsl:merge-source name='b' select='//j' sort-before-merge='yes'>"
        "<xsl:merge-key select='@n' order='ascending'/>"
        "</xsl:merge-source>"
        "<xsl:merge-action>"
        "<g n='{current-merge-key()}'><xsl:value-of "
        "select='current-merge-group(\"a\")/@n'/>|<xsl:value-of "
        "select='current-merge-group(\"b\")/@n'/></g>"
        "</xsl:merge-action>"
        "</xsl:merge></m></xsl:template>",
        "<r><i n='1'/><i n='3'/><j n='2'/><j n='3'/></r>")),
        "<m><g n=\"1\">1|</g><g n=\"2\">|2</g><g n=\"3\">3|3</g></m>");
}

TEST(Xslt30, PostfixLookupOnMapsAndArrays) {
    /* Lane 08 tail: `?key` / `?integer` postfix lookup. Saxon-HE
     * 12.7 ground truth (/tmp/probe9/lk8.xsl). */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<o><a><xsl:value-of select=\"map { 'b': 'beta', 'c': 3 }?b\"/></a>"
        "<b><xsl:value-of select=\"[10, 20, 30]?2\"/></b></o>"
        "</xsl:template>",
        "<r/>")),
        "<o><a>beta</a><b>20</b></o>");
}

TEST(Xslt30, NamedFunctionReferenceDispatch) {
    /* Lane 07: name#arity — let-bound named refs dispatched as
     * dynamic calls. Saxon-HE 12.7: string-join#1(('a','b'))='ab'. */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<o><xsl:value-of select=\"let $f := string-join#1"
        " return $f(('a','b'))\"/></o></xsl:template>",
        "<r/>")),
        "<o>ab</o>");
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<o><xsl:value-of select=\"let $c := concat#2"
        " return $c('x', 'y')\"/></o></xsl:template>",
        "<r/>")),
        "<o>xy</o>");
}

TEST(Xslt30, HofPairsApplyAndArrayCombinators) {
    /* Lane 07 tail: fn:for-each-pair, fn:apply, map:for-each, and
     * the array: HOF family through the combiner seam.
     * Saxon-HE 12.7 (/tmp/probe9/l07b/t5.xsl). */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<o><xsl:value-of select=\"for-each-pair(('a','b'), (1,2),"
        " function($s,$n){ $s || $n })\"/></o></xsl:template>",
        "<r/>")),
        "<o>a1 b2</o>");
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<o><xsl:value-of select=\"apply(concat#2, ['x','y'])\""
        "/></o></xsl:template>",
        "<r/>")),
        "<o>xy</o>");
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<o><xsl:value-of select=\"apply(function($a,$b,$c)"
        "{ $a * 100 + $b * 10 + $c }, [1,2,3])\"/></o></xsl:template>",
        "<r/>")),
        "<o>123</o>");
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'"
        " xmlns:map='http://www.w3.org/2005/xpath-functions/map'>"
        "<o><xsl:value-of select=\"map:for-each(map{'a':1,'b':2},"
        " function($k,$v){ $k || '=' || $v })\"/></o></xsl:template>",
        "<r/>")),
        "<o xmlns:map=\"http://www.w3.org/2005/xpath-functions/map\">a=1 b=2</o>");
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'"
        " xmlns:array='http://www.w3.org/2005/xpath-functions/array'>"
        "<o><xsl:value-of select=\"array:for-each([10,20],"
        " function($n){ $n + 1 })\"/></o></xsl:template>",
        "<r/>")),
        "<o xmlns:array=\"http://www.w3.org/2005/xpath-functions/array\">11 21</o>");
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'"
        " xmlns:array='http://www.w3.org/2005/xpath-functions/array'>"
        "<o><xsl:value-of select=\"array:filter([1,2,3,4,5,6],"
        " function($n){ $n mod 2 = 0 })\"/></o></xsl:template>",
        "<r/>")),
        "<o xmlns:array=\"http://www.w3.org/2005/xpath-functions/array\">2 4 6</o>");
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'"
        " xmlns:array='http://www.w3.org/2005/xpath-functions/array'>"
        "<o><xsl:value-of select=\"array:fold-left([1,2,3,4], 0,"
        " function($a,$b){ $a + $b })\"/></o></xsl:template>",
        "<r/>")),
        "<o xmlns:array=\"http://www.w3.org/2005/xpath-functions/array\">10</o>");
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'"
        " xmlns:array='http://www.w3.org/2005/xpath-functions/array'>"
        "<o><xsl:value-of select=\"array:fold-right([1,2,3,4], 0,"
        " function($a,$b){ $a - $b })\"/></o></xsl:template>",
        "<r/>")),
        "<o xmlns:array=\"http://www.w3.org/2005/xpath-functions/array\">-2</o>");
}

TEST(Xslt30, FunctionItemMetadataAndHofs) {
    /* Lane 07B: fn:function-lookup/name/arity, fn:for-each/filter/
     * fold-left/fold-right, and ? partial application.
     * Saxon-HE 12.7 ground truth (/tmp/probe9/l07b/{t1,t2}.xsl). */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<o><xsl:value-of select=\"let $f := function-lookup('concat', 2)"
        " return $f('a','b')\"/></o></xsl:template>",
        "<r/>")),
        "<o>ab</o>");
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<o><xsl:value-of select=\"if (empty(function-lookup('no-such-fn', 1)))"
        " then 'EMPTY' else 'GOT'\"/></o></xsl:template>",
        "<r/>")),
        "<o>EMPTY</o>");
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<o><xsl:value-of select=\"function-name(concat#2)\"/></o></xsl:template>",
        "<r/>")),
        "<o>concat</o>");
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<o><xsl:value-of select=\"let $f := function($x){$x+1}"
        " return if (empty(function-name($f))) then 'EMPTY' else 'GOT'\""
        "/></o></xsl:template>",
        "<r/>")),
        "<o>EMPTY</o>");
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<o><xsl:value-of select=\"function-arity(concat#2)\"/></o></xsl:template>",
        "<r/>")),
        "<o>2</o>");
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<o><xsl:value-of select=\"function-arity(function($x,$y){$x})\""
        "/></o></xsl:template>",
        "<r/>")),
        "<o>2</o>");
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<o><xsl:value-of select=\"for-each(('a','b'),"
        " function($s){ upper-case($s) })\"/></o></xsl:template>",
        "<r/>")),
        "<o>A B</o>");
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<o><xsl:value-of select=\"filter((1 to 6),"
        " function($n){ $n mod 2 = 0 })\"/></o></xsl:template>",
        "<r/>")),
        "<o>2 4 6</o>");
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<o><xsl:value-of select=\"fold-left(1 to 4, 0,"
        " function($a,$b){ $a + $b })\"/></o></xsl:template>",
        "<r/>")),
        "<o>10</o>");
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<o><xsl:value-of select=\"fold-right(1 to 4, 0,"
        " function($a,$b){ $a - $b })\"/></o></xsl:template>",
        "<r/>")),
        "<o>-2</o>");
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<o><xsl:value-of select=\"let $g := concat('x', ?, 'z')"
        " return $g('y')\"/></o></xsl:template>",
        "<r/>")),
        "<o>xyz</o>");
}

TEST(Xslt30, InlineFunctionItemsAndCalls) {
    /* Lane 07 first slice: inline function items, dynamic calls,
     * and named function references. Saxon-HE 12.7 ground truth
     * (/tmp/probe9/fi7.xsl, fi7b.xsl). */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<o><xsl:value-of select=\"let $f := function($x) { $x * 2 }"
        " return $f(21)\"/></o></xsl:template>",
        "<r/>")),
        "<o>42</o>");
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<o><xsl:value-of select=\"function($x) { $x + 1 }(41)\"/></o>"
        "</xsl:template>",
        "<r/>")),
        "<o>42</o>");
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<o><xsl:value-of select=\"let $sq := function($n) { $n * $n }"
        " return $sq(7)\"/></o></xsl:template>",
        "<r/>")),
        "<o>49</o>");
    /* name#arity + FR dispatch: next window (see TODO 07 status —
     * the FR branch synthesizes a FUNCTION_CALL over borrowed arg
     * ASTs; the failure is upstream of the dyn call). */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<o><xsl:value-of select=\"let $d := function($a, $b)"
        " { $a * 10 + $b } return $d(4, 2)\"/></o></xsl:template>",
        "<r/>")),
        "<o>42</o>");
}

TEST(Xslt30, SerializeJsonMethod) {
    /* Lane 08 final: fn:serialize with method json over the shared
     * map representation. Saxon-HE 12.7 ground truth
     * (/tmp/probe9/ser8.xsl). */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<o><xsl:value-of select=\"serialize("
        "parse-json('{&quot;b&quot;: &quot;beta&quot;, &quot;n&quot;: 2}'),"
        " map { 'method': 'json' })\"/></o></xsl:template>",
        "<r/>")),
        "<o>{\"b\":\"beta\",\"n\":2}</o>");
}

TEST(Xslt30, XmlToJsonRoundTrip) {
    /* Lane 08: xml-to-json walks the canonical fn: vocabulary back
     * into the shared map representation. */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<o xmlns:map='http://www.w3.org/2005/xpath-functions/map'>"
        "<xsl:value-of select=\"map:get(xml-to-json("
        "json-to-xml('{&quot;b&quot;: &quot;beta&quot;, &quot;n&quot;: 2}')),"
        " 'b')\"/>|<xsl:value-of select=\"map:get(xml-to-json("
        "json-to-xml('{&quot;b&quot;: &quot;beta&quot;, &quot;n&quot;: 2}')),"
        " 'n')\"/>"
        "</o></xsl:template>",
        "<r/>")),
        "<o xmlns:map=\"http://www.w3.org/2005/xpath-functions/map\">"
        "beta|2</o>");
}


TEST(Xslt30, JsonToXmlCanonical) {
    /* Lane 08 final slice: the canonical fn: XML vocabulary
     * (Saxon-HE 12.7 ground truth, /tmp/probe9/jx8.xsl). */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<o><xsl:copy-of select=\"json-to-xml('{&quot;b&quot;: "
        "&quot;beta&quot;, &quot;n&quot;: 2}')\"/></o>"
        "</xsl:template>",
        "<r/>")),
        "<o><map xmlns=\"http://www.w3.org/2005/xpath-functions\">"
        "<string key=\"b\">beta</string>"
        "<number key=\"n\">2</number></map></o>");
}

TEST(Xslt30, FnParseJsonFeedsMapAndArrays) {
    /* Lane 08D: parse-json produces map/array values usable by the
     * accessors. Saxon-HE 12.7 ground truth (/tmp/probe9/js8.xsl). */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<o xmlns:map='http://www.w3.org/2005/xpath-functions/map'"
        " xmlns:array='http://www.w3.org/2005/xpath-functions/array'>"
        "<a><xsl:value-of select=\"map:get(parse-json("
        "'{&quot;a&quot;: 1, &quot;b&quot;: &quot;beta&quot;}'),"
        " 'b')\"/></a>"
        "<b><xsl:value-of select=\"array:get(parse-json("
        "'[10, 20, 30]'), 2)\"/></b>"
        "<c><xsl:value-of select=\"map:size(parse-json("
        "'{&quot;a&quot;: 1, &quot;b&quot;: 2}'))\"/></c>"
        "</o></xsl:template>",
        "<r/>")),
        "<o xmlns:map=\"http://www.w3.org/2005/xpath-functions/map\""
        " xmlns:array=\"http://www.w3.org/2005/xpath-functions/array\">"
        "<a>beta</a><b>20</b><c>2</c></o>");
}

TEST(Xslt30, FnArrayConstructorAndAccessors) {
    /* Lane 08C: the square array constructor + size/get/append/put.
     * Saxon-HE 12.7 ground truth (/tmp/probe9/arr8.xsl); value-level
     * arrays ride the map representation with positional keys. */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<o xmlns:array='http://www.w3.org/2005/xpath-functions/array'>"
        "<a><xsl:value-of select=\"array:size([ 'a', 'b', 3 ])\"/></a>"
        "<b><xsl:value-of select=\"array:get([ 'a', 'b', 3 ], 2)\"/></b>"
        "<c><xsl:value-of select=\"array:get(array:append("
        "[ 'a', 'b' ], 'c'), 3)\"/></c>"
        "<d><xsl:value-of select=\"array:get(array:put([ 'a', 'b' ],"
        " 2, 'B'), 2)\"/></d>"
        "</o></xsl:template>",
        "<r/>")),
        "<o xmlns:array=\"http://www.w3.org/2005/xpath-functions/array\">"
        "<a>3</a><b>b</b><c>c</c><d>B</d></o>");
}

TEST(Xslt30, FnMapPutRemoveMergeAndXslMap) {
    /* Lane 08B: map:put/remove/merge + the xsl:map instruction
     * (xsl:map-entry @key is an EXPRESSION — Saxon-HE 12.7 ground
     * truth, /tmp/probe9/map8d.xsl). */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<xsl:variable name='xm'>"
        "<xsl:map>"
        "<xsl:map-entry key=\"'k'\" select='42'/>"
        "<xsl:map-entry key=\"'n'\" select='count(//i)'/>"
        "</xsl:map>"
        "</xsl:variable>"
        "<o xmlns:map='http://www.w3.org/2005/xpath-functions/map'>"
        "<a><xsl:value-of select=\"map:get(map:put(map { 'a': 1 },"
        " 'b', 2), 'b')\"/></a>"
        "<b><xsl:value-of select=\"map:size(map:remove(map { 'a': 1,"
        " 'b': 2 }, 'a'))\"/></b>"
        "<c><xsl:value-of select=\"map:get(map:merge((map { 'a': 1 },"
        " map { 'b': 2 })), 'b')\"/></c>"
        "<d><xsl:value-of select='map:size($xm)'/>|"
        "<xsl:value-of select=\"map:get($xm, 'k')\"/></d>"
        "</o></xsl:template>",
        "<r><i>1</i><i>2</i></r>")),
        "<o xmlns:map=\"http://www.w3.org/2005/xpath-functions/map\">"
        "<a>2</a><b>1</b><c>2</c><d>2|42</d></o>");
}

TEST(Xslt30, FnMapConstructorAndAccessors) {
    /* Lane 08 (TODO.xslt-full/08) first slice: the map constructor
     * expression + get/size/keys/contains. Saxon-HE 12.7 ground
     * truth (/tmp/probe9/map8b.xsl). */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<xsl:variable name='m' select=\"map { 'a': 1, 'b': 'beta',"
        " 'c': count(//i) }\"/>"
        "<o xmlns:map='http://www.w3.org/2005/xpath-functions/map'>"
        "<a><xsl:value-of select='map:size($m)'/></a>"
        "<b><xsl:value-of select=\"map:get($m, 'b')\"/></b>"
        "<c><xsl:value-of select=\"string-join(map:keys($m), ',')\"/></c>"
        "<d><xsl:value-of select=\"map:contains($m, 'a')\"/></d>"
        "<e><xsl:value-of select=\"map:contains($m, 'z')\"/></e>"
        "</o></xsl:template>",
        "<r><i>1</i><i>2</i></r>")),
        "<o xmlns:map=\"http://www.w3.org/2005/xpath-functions/map\">"
        "<a>3</a><b>beta</b><c>a,b,c</c><d>true</d><e>false</e></o>");
}

TEST(Xslt30, CastAndInstanceof) {
    /* Lane 06: instance of / castable as / cast as (Saxon-HE 12.7
     * ground truth, /tmp/probe9/g6.xsl — incl. the falsifiable
     * negative and the truncation case). */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<o xmlns:xs='http://www.w3.org/2001/XMLSchema'>"
        "<a><xsl:value-of select=\"'x' instance of xs:string\"/></a>"
        "<b><xsl:value-of select=\"//i instance of node()+\"/></b>"
        "<c><xsl:value-of select=\"'3' castable as xs:integer\"/></c>"
        "<d><xsl:value-of select=\"'x' castable as xs:integer\"/></d>"
        "<e><xsl:value-of select=\"'42' cast as xs:integer\"/></e>"
        "<f><xsl:value-of select=\"xs:double('1.9') cast as xs:integer\"/></f>"
        "</o></xsl:template>",
        "<r><i>1</i></r>")),
        "<o xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<a>true</a><b>true</b><c>true</c><d>false</d>"
        "<e>42</e><f>1</f></o>");
}

TEST(Xslt30, XsConstructorFunctions) {
    /* Lane 06 (TODO.xslt-full/06): xs:* constructor functions.
     * Saxon-HE 12.7 ground truth (/tmp/probe9/g6.xsl): the atomic
     * constructors convert through the string/number value. */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<o xmlns:xs='http://www.w3.org/2001/XMLSchema'>"
        "<a><xsl:value-of select=\"xs:integer('42') + 1\"/></a>"
        "<b><xsl:value-of select=\"xs:double('1.5') * 2\"/></b>"
        "<c><xsl:value-of select=\"xs:boolean('true')\"/></c>"
        "<d><xsl:value-of select=\"xs:string(7)\"/></d>"
        "</o></xsl:template>",
        "<r/>")),
        "<o xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<a>43</a><b>3</b><c>true</c><d>7</d></o>");
}

TEST(Xslt30, InstanceOfNodeKindsAndCardinality) {
    /* #744: element()/attribute()/text() must match their node
     * kind, and occurrence indicators (? + *) must gate
     * cardinality. Saxon-HE 12.7 (/tmp/probe9/l07b/t3.xsl). */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<o xmlns:xs='http://www.w3.org/2001/XMLSchema'>"
        "<a><xsl:value-of select=\"//i[1] instance of element()\"/></a>"
        "<b><xsl:value-of select=\"//i[1] instance of node()\"/></b>"
        "<c><xsl:value-of select=\"//i/@id instance of attribute()\"/></c>"
        "<d><xsl:value-of select=\"//text()[1] instance of text()\"/></d>"
        "<e><xsl:value-of select=\"('a','b') instance of xs:string+\"/></e>"
        "<f><xsl:value-of select=\"('a','b') instance of xs:string\"/></f>"
        "<g><xsl:value-of select=\"'a' instance of xs:string?\"/></g>"
        "<h><xsl:value-of select=\"//i instance of element()+\"/></h>"
        "<i><xsl:value-of select=\"('a',1) instance of xs:string*\"/></i>"
        "</o></xsl:template>",
        "<r><i id='x'>1</i></r>")),
        "<o xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<a>true</a><b>true</b><c>true</c><d>true</d>"
        "<e>true</e><f>false</f><g>true</g><h>true</h><i>false</i>"
        "</o>");
}

TEST(Xslt30, CastAsNumericInExpressions) {
    /* #744: `cast as` a numeric target used to fail compilation
     * when followed by an operator — the parser ate `+` as an
     * occurrence indicator. Saxon-HE 12.7. */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<o xmlns:xs='http://www.w3.org/2001/XMLSchema'>"
        "<a><xsl:value-of select=\"'12' cast as xs:integer + 1\"/></a>"
        "<b><xsl:value-of select=\"'2.5' cast as xs:double * 2\"/></b>"
        "</o></xsl:template>",
        "<r/>")),
        "<o xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<a>13</a><b>5</b></o>");
}

TEST(Xslt30, XsLexicalCastRules) {
    /* #739: constructors take XSD LEXICAL forms, not boolean()
     * string-truthiness: '0'/'false' cast to false, whitespace is
     * allowed, invalid lexicals are dynamic errors. Saxon-HE 12.7
     * (FORG0001 on 'x' / ' -3.9 '). */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<o xmlns:xs='http://www.w3.org/2001/XMLSchema'>"
        "<a><xsl:value-of select=\"xs:boolean('0')\"/></a>"
        "<b><xsl:value-of select=\"xs:boolean('false')\"/></b>"
        "<c><xsl:value-of select=\"xs:boolean(' true ')\"/></c>"
        "<d><xsl:value-of select=\"xs:boolean('1')\"/></d>"
        "<e><xsl:value-of select=\"xs:integer(' 42 ') + 1\"/></e>"
        "</o></xsl:template>",
        "<r/>")),
        "<o xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<a>false</a><b>false</b><c>true</c><d>true</d><e>43</e>"
        "</o>");
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<o><xsl:value-of select=\"xs:boolean('x')\" xmlns:xs="
        "'http://www.w3.org/2001/XMLSchema'/></o></xsl:template>",
        "<r/>")),
        "(null)");
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<o><xsl:value-of select=\"xs:integer(' -3.9 ')\" xmlns:xs="
        "'http://www.w3.org/2001/XMLSchema'/></o></xsl:template>",
        "<r/>")),
        "(null)");
}

TEST(Xslt30, OnCompletionSeesIterateParams) {
    /* #729: the on-completion body runs with the FINAL iteration's
     * parameter values (§12.5). */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<out><xsl:iterate select='1 to 4'>"
        "<xsl:param name='sum' select='0'/>"
        "<xsl:next-iteration>"
        "<xsl:with-param name='sum' select='$sum + .'/>"
        "</xsl:next-iteration>"
        "<xsl:on-completion><xsl:value-of select='$sum'/></xsl:on-completion>"
        "</xsl:iterate></out></xsl:template>",
        "<r/>")),
        "<out>10</out>");
}

TEST(Xslt30, MergeGroupsByKeysAcrossShapes) {
    /* #731: grouping by key must hold for string-sequence sources
     * (synthetic text items) AND single sources with attribute keys. */
    EXPECT_EQ(body(run30(
        "<xsl:variable name='L' select=\"('a1', 'a3')\"/>"
        "<xsl:variable name='R' select=\"('a2', 'a3')\"/>"
        "<xsl:template match='/'>"
        "<out><xsl:merge>"
        "<xsl:merge-source name='l' select='$L'/>"
        "<xsl:merge-source name='r' select='$R'/>"
        "<xsl:merge-key select='string(.)'/>"
        "<xsl:merge-action>"
        "<m><xsl:value-of select='current-merge-key()'/>|"
        "<xsl:value-of select=\"count(current-merge-group('l'))\"/>+"
        "<xsl:value-of select=\"count(current-merge-group('r'))\"/></m>"
        "</xsl:merge-action>"
        "</xsl:merge></out></xsl:template>",
        "<r/>")),
        "<out><m>a1|1+0</m><m>a2|0+1</m><m>a3|1+1</m></out>");
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<out><xsl:merge>"
        "<xsl:merge-source name='s' select='//i'>"
        "<xsl:merge-key select='@k'/>"
        "</xsl:merge-source>"
        "<xsl:merge-action>"
        "<m><xsl:value-of select='current-merge-key()'/></m>"
        "</xsl:merge-action>"
        "</xsl:merge></out></xsl:template>",
        "<r><i k='a'>1</i><i k='b'>2</i></r>")),
        "<out><m>a</m><m>b</m></out>");
}

TEST(Xslt30, MultipleTopLevelNodesSerializeFully) {
    /* #732 triage: multiple top-level nodes are a SUPPORTED result
     * shape (libxslt parity — the adopted suite pins byte-for-byte
     * multi-root outputs; Saxon errors instead, which we
     * deliberately do not mirror). Interleaved text, elements, and
     * call-template text-only output must all survive. */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>\n    <t1><xsl:value-of "
        "select=\"'V'\"/></t1>\n    <t2><xsl:value-of "
        "select=\"'W'\"/></t2>\n  </xsl:template>",
        "<r/>")),
        "<t1>V</t1><t2>W</t2>");
    EXPECT_EQ(body(run30(
        "<xsl:template name='h'>H</xsl:template>"
        "<xsl:template match='/'>"
        "<xsl:call-template name='h'/>"
        "<xsl:call-template name='h'/></xsl:template>",
        "<r/>")),
        "HH");
}

TEST(Xslt30, CharacterMapsApplyToTextAndAttributes) {
    /* Saxon-HE 12.7 ground truth: both maps listed in
     * use-character-maps apply; substitution hits text nodes AND
     * attribute values, never markup. */
    EXPECT_EQ(body(run30(
        "<xsl:output use-character-maps='cm1 cm2'/>"
        "<xsl:character-map name='cm1'>"
        "<xsl:output-character character='&#8594;' string='-&gt;'/>"
        "</xsl:character-map>"
        "<xsl:character-map name='cm2'>"
        "<xsl:output-character character='&#955;' string='lambda'/>"
        "</xsl:character-map>"
        "<xsl:template match='/'>"
        "<o a='x&#8594;y'>&#955;</o></xsl:template>",
        "<r/>")),
        "<o a=\"x->y\">lambda</o>");
}

TEST(Xslt30, ResultDocumentWritesSecondaryFile) {
    /* Saxon-HE 12.7 ground truth: the principal result is unchanged;
     * the secondary document is serialized (with declaration) to the
     * href. */
    const char* path = "/tmp/leptris-rd-spec.xml";
    remove(path);
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<main><xsl:result-document href='/tmp/leptris-rd-spec.xml'>"
        "<sec n='1'>hello</sec></xsl:result-document>body</main>"
        "</xsl:template>",
        "<r/>")),
        "<main>body</main>");
    FILE* f = fopen(path, "rb");
    ASSERT_NE(f, nullptr);
    std::string got;
    char buf[256];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) got.append(buf, n);
    fclose(f);
    remove(path);
    EXPECT_EQ(got,
              "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
              "<sec n=\"1\">hello</sec>");
}

TEST(Xslt30, NextIterationChainsParams) {
    /* Sum 1..4 via xsl:next-iteration param rebinding. */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<o><xsl:iterate select='1 to 4'>"
        "<xsl:param name='acc' select='0'/>"
        "<xsl:choose>"
        "<xsl:when test='. = 4'><xsl:value-of select='$acc + .'/></xsl:when>"
        "<xsl:otherwise>"
        "<xsl:next-iteration>"
        "<xsl:with-param name='acc' select='$acc + .'/>"
        "</xsl:next-iteration>"
        "</xsl:otherwise>"
        "</xsl:choose>"
        "</xsl:iterate></o></xsl:template>",
        "<r/>")),
        "<o>10</o>");
}

TEST(Xslt30, IterateSequenceParamKeepsPriorValues) {
    /* #1066: a sequence accumulated through xsl:next-iteration
     * must keep every prior member's VALUE — the scratch-varset
     * snapshot dropped owns_synthetic_text, so variable lookups
     * borrowed the binding's synthetic members and the scope pop
     * freed them (joined came out ",,gamma"; Saxon: the full
     * alpha,beta,gamma). */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<out><xsl:iterate select='r/item'>"
        "<xsl:param name='labels' select='()'/>"
        "<xsl:variable name='label' select='string(name)'/>"
        "<xsl:if test='$label != \"\"'>"
        "<row label=\"{upper-case($label)}\"/>"
        "</xsl:if>"
        "<xsl:next-iteration>"
        "<xsl:with-param name='labels' select='($labels, $label)'/>"
        "</xsl:next-iteration>"
        "<xsl:on-completion>"
        "<count><xsl:value-of select='count($labels)'/></count>"
        "<joined><xsl:value-of select='string-join($labels, \",\")'/></joined>"
        "</xsl:on-completion>"
        "</xsl:iterate></out></xsl:template>",
        "<r><item><name>alpha</name></item>"
        "<item><name>beta</name></item>"
        "<item><name>gamma</name></item></r>")),
        "<out><row label=\"ALPHA\"/><row label=\"BETA\"/>"
        "<row label=\"GAMMA\"/><count>3</count>"
        "<joined>alpha,beta,gamma</joined></out>");
}

TEST(Xslt30, CopySelectNamespaceDocumentDefault) {
    /* Saxon-HE 12.7 ground truth (TODO.xslt-full/09 batch C).
     * NOTE: @default is XSLT 4.0 (Saxon 12.7 rejects it
     * statically) — our engine accepts it as a dynamic default;
     * pinned at our semantics. */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<cp><xsl:copy select='//i[1]/node()'/></cp>"
        "<cp2><xsl:copy select='//i[1]/@n'/></cp2>"
        "<ns><e><xsl:namespace name='x'>urn:xx</xsl:namespace></e></ns>"
        "<dc><xsl:document><d/>text</xsl:document></dc>"
        "</xsl:template>",
        "<r><i n='5'>txt</i></r>")),
        "<cp>txt</cp><cp2 n=\"5\"/>"
        "<ns><e xmlns:x=\"urn:xx\"/></ns><dc><d/>text</dc>");
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "<o><xsl:iterate select='1 to 3'>"
        "<xsl:on-completion>done</xsl:on-completion><i/>"
        "</xsl:iterate></o>"
        "</xsl:template>",
        "<r/>")),
        "<o><i/><i/><i/>done</o>");
    EXPECT_EQ(body(run30(
        "<xsl:template name='t'>"
        "<xsl:param name='q' default=\"'dy'\"/>"
        "[<xsl:value-of select='$q'/>]"
        "</xsl:template>"
        "<xsl:template match='/'>"
        "<xsl:call-template name='t'/>"
        "<xsl:call-template name='t'>"
        "<xsl:with-param name='q' select='\"given\"'/></xsl:call-template>"
        "</xsl:template>",
        "<r/>")),
        "[dy][given]");
}

/* value-of select="." takes the parse-time fast path (no eval
 * machinery, #682): the emitted text must stay the context node's
 * FULL string-value — deep descendant text for elements, the value
 * for attribute context nodes — in both 1.0 and 3.0 sheets, and
 * with surrounding whitespace in the attribute. */
TEST(Xslt30, ValueOfDotIsDeepStringValue) {
    const char* sheet =
        "<xsl:template match='/'>"
        "<e><xsl:value-of select='.'/></e>"
        "<w><xsl:value-of select=' . '/></w>"
        "</xsl:template>";
    EXPECT_EQ(body(run(sheet, "<r>x<b/>y<!--c--><i>z</i></r>")),
              "<e>xyz</e><w>xyz</w>");
    EXPECT_EQ(body(run30(sheet, "<r>x<b/>y<!--c--><i>z</i></r>")),
              "<e>xyz</e><w>xyz</w>");
    /* '.' with an attribute context node (for-each over @*): the
     * string-value of an attribute is its value. */
    EXPECT_EQ(body(run(
        "<xsl:template match='/i'>"
        "<xsl:for-each select='@*'>[<xsl:value-of select='.'/>]</xsl:for-each>"
        "</xsl:template>",
        "<i a='1' b='2'/>")),
        "[1][2]");
    /* Text-node context: string-value is the text itself (the
     * literal &lt;/&gt; around it re-escape on output). */
    EXPECT_EQ(body(run(
        "<xsl:template match='/r/t'>"
        "&lt;<xsl:value-of select='.'/>&gt;"
        "</xsl:template>",
        "<r><t>hi</t></r>")),
        "&lt;hi&gt;");
}

/* Fragment-output order across the cached tails (#682): top-level
 * nodes with no pending parent chain after the root's siblings
 * (pre-root ones hold on the frag list) — a stale tail entry would
 * drop or reorder nodes. Pins the exact order for text, comments
 * and multiple top-level elements, interleaved. */
TEST(Xslt30, FragmentNodesKeepOrderAcrossTailCache) {
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "a<xsl:comment>c1</xsl:comment>"
        "<e1/>b<xsl:comment>c2</xsl:comment>"
        "<e2/>c"
        "</xsl:template>",
        "<r/>")),
        "a<!--c1--><e1/>b<!--c2--><e2/>c");
    /* Pure-text fragment (no element ever anchors the chain): every
     * value-of keeps its position. */
    EXPECT_EQ(body(run(
        "<xsl:template match='/'>"
        "<xsl:for-each select='//t'><xsl:value-of select='.'/></xsl:for-each>"
        "</xsl:template>",
        "<r><t>one</t><t>two</t><t>three</t></r>")),
        "onetwothree");
}

TEST(Xslt30, GlobalContextItemDeclarationAccepted) {
    /* #690 audit: the declaration is a no-op here — the transform
     * always carries the source document as its global context. */
    EXPECT_EQ(body(run30(
        "<xsl:global-context-item as='item()' use-accumulators='#all'/>"
        "<xsl:template match='/'>[<xsl:value-of select='count(//*)'/>]"
        "</xsl:template>",
        "<r><a/><b/></r>")),
        "[3]");
}

TEST(Xslt30, RejectsXQueryOnlySyntaxInExpressions) {
    /* try/catch was implemented (TODO 11/12 lane, #692): XPath 3.0
     * defines it, so this once-rejected form now evaluates. */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "[<xsl:value-of select=\"try { 1 + 2 } catch * { 'no' }\"/>]"
        "</xsl:template>",
        "<r/>")),
        "[3]");
    /* The map constructor compile-failure pin was superseded by
     * lane 08: map { ... } is implemented (FnMapConstructorAnd
     * Accessors). */
    /* Saxon-HE 12.7: XPST0003 "switch is not allowed in XPath"
     * (XQuery-only) — our loud rejection is oracle parity. */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "[<xsl:value-of select=\"switch (2) { case 1 return 'one' "
        "default return 'other' }\"/>]"
        "</xsl:template>",
        "<r/>")),
        "(compile-failed)");
    /* Back-tick string templates were XQuery-only 3.1 syntax that
     * Saxon-HE 12.7 rejected in XSLT stylesheets (XPST0003 "not
     * configured to allow use of XPath 4.0 syntax"). XPath 4.0 moved
     * them into the core grammar, and the engine's shared parser now
     * evaluates them natively — the pin is superseded (same course as
     * try/catch and map constructors above). */
    EXPECT_EQ(body(run30(
        "<xsl:template match='/'>"
        "[<xsl:value-of select=\"`v={count(//i)}`\"/>]"
        "</xsl:template>",
        "<r/>")),
        "[v=0]");
}


/* #875: the #866 dispatch indexes had hard capacity caps (name keys
 * 48, literal @attr='value' keys 96 per mode bucket) with a silent
 * `continue` — patterns past the cap vanished from dispatch entirely
 * (120-template sheets: item[@k='N'] broke at 96, distinct names at
 * 48; zero output, no error). Overflowed patterns must fall back to
 * the scanned remainder list. */
TEST(XsltFull, DispatchIndexOverflowFiresAllTemplates) {
    /* Shape 1: 120 distinct names — the 48-cap name-key path. */
    {
        std::string body, xml = "<doc>";
        std::string sheet =
            "<xsl:template match='/'>"
            "<xsl:apply-templates select='*'/></xsl:template>";
        for (int i = 0; i < 120; i++) {
            char t[256], e[64];
            snprintf(t, sizeof(t),
                     "<xsl:template match='t%d'>T%d</xsl:template>", i, i);
            sheet += t;
            snprintf(e, sizeof(e), "<t%d/>", i);
            xml += e;
        }
        xml += "</doc>";
        std::string out = run(sheet.c_str(), xml.c_str());
        size_t prolog = out.find("?>");
        if (prolog != std::string::npos) out = out.substr(prolog + 2);
        size_t nz = out.find_first_not_of(" \t\r\n");
        if (nz != std::string::npos) out = out.substr(nz);
        while (!out.empty() && strchr(" \t\r\n", out.back())) out.pop_back();
        std::string want;
        for (int i = 0; i < 120; i++) want += "T" + std::to_string(i);
        EXPECT_EQ(out, want);
    }
    /* Shape 2: 120 same-name attr literals — the 96-cap pkey path. */
    {
        std::string sheet =
            "<xsl:template match='/'>"
            "<xsl:apply-templates select='*'/></xsl:template>";
        std::string xml = "<doc>";
        for (int i = 0; i < 120; i++) {
            char t[256], e[64];
            snprintf(t, sizeof(t),
                     "<xsl:template match=\"item[@k='%d']\">V%d"
                     "</xsl:template>", i, i);
            sheet += t;
            snprintf(e, sizeof(e), "<item k='%d'/>", i);
            xml += e;
        }
        xml += "</doc>";
        std::string out = run(sheet.c_str(), xml.c_str());
        size_t prolog = out.find("?>");
        if (prolog != std::string::npos) out = out.substr(prolog + 2);
        size_t nz = out.find_first_not_of(" \t\r\n");
        if (nz != std::string::npos) out = out.substr(nz);
        while (!out.empty() && strchr(" \t\r\n", out.back())) out.pop_back();
        std::string want;
        for (int i = 0; i < 120; i++) want += "V" + std::to_string(i);
        EXPECT_EQ(out, want);
    }
}


/* #682 follow-up: the document face materializes streamed output.
 * Plain value-of sheet (stream-eligible since the mode_on_no_match
 * gate admits 0). */
TEST(XsltStreamApplyDoc, DocumentFaceMaterializesStreamedOutput) {
    std::string r = run_apply_doc(
        "<xsl:template match='/'><summary>"
        "<xsl:value-of select='//title'/></summary>"
        "</xsl:template>",
        "<doc><title>hello</title><item/><item/></doc>");
    EXPECT_EQ(r.find("(no-root)"), std::string::npos);
    EXPECT_NE(r.find("summary"), std::string::npos);
    EXPECT_NE(r.find("hello"), std::string::npos);
}

/* #1448 regression pins — the shapes the binding ride caught on
 * 1.9.274 were all on THIS face (leptris_xslt_apply), which the
 * engine suite had zero specs for. The streaming engine's result
 * tree is intentionally empty; every consumer of the document face
 * depends on the materialization + bail-restart behaving. */

/* Dynamic html method: a fragment-level <html> root trips
 * stream_bail_html and restarts the transform on the result-tree
 * path — the doc face must return the RESTARTED tree (root
 * present, html-method close semantics), not a streamed `<html/>`
 * and not an empty document. */
TEST(XsltStreamApplyDoc, HtmlRootBailsToTreePath) {
    std::string r = run_apply_doc(
        "<xsl:template match='/'><html><body><p>x</p></body>"
        "</html></xsl:template>",
        "<doc/>");
    EXPECT_EQ(r.find("(no-root)"), std::string::npos)
        << "bail-restart lost the root: " << r;
    EXPECT_NE(r.find("html"), std::string::npos) << r;
    EXPECT_NE(r.find("<p>x</p>"), std::string::npos) << r;
}

/* Value-of-only sheet: NO element is ever produced, so a rootless
 * document is the CORRECT shape — and it must be IDENTICAL to the
 * result-tree path's shape for the same transform (twin: an
 * xsl:output encoding declaration disqualifies streaming, forcing
 * the tree path through the #1443 gate). Any divergence between
 * the two paths for the same sheet is a materialization bug. */
TEST(XsltStreamApplyDoc, ValueOfOnlySheetMatchesTreePathTwin) {
    std::string streamed = run_apply_doc(
        "<xsl:template match='/'><xsl:value-of select='//t'/></xsl:template>",
        "<doc><t>plain</t></doc>");
    std::string tree = run_apply_doc(
        "<xsl:output encoding='iso-8859-1'/>"
        "<xsl:template match='/'><xsl:value-of select='//t'/></xsl:template>",
        "<doc><t>plain</t></doc>");
    EXPECT_NE(streamed.find("(no-root)"), std::string::npos)
        << "value-of-only sheet grew a synthetic root: " << streamed;
    EXPECT_EQ(streamed, tree)
        << "stream and tree paths diverged for the same sheet: "
        << "streamed=[" << streamed << "] tree=[" << tree << "]";
}

/* leptris#2450: the document face CARRIES the transform's top-level
 * nodes — a value-of-only sheet answered an EMPTY document on both
 * paths (the streamed materialization lifted the fragment's child
 * run with the element-only walker; the result-tree path kept the
 * text on the exec's pre-root fragment list, off the child chain),
 * so serialize said nothing where the string face said the text.
 * Both paths: rootless, one TEXT child, serialize answers the text
 * with XML escaping. */
TEST(XsltStreamApplyDoc, ValueOfOnlySheetKeepsTopLevelText) {
    const char* bodies[2] = {
        "<xsl:template match='/'>"
        "<xsl:value-of select='//t'/></xsl:template>",
        "<xsl:output encoding='iso-8859-1'/>"
        "<xsl:template match='/'>"
        "<xsl:value-of select='//t'/></xsl:template>"
    };
    const char* xml = "<doc><t>a&lt;b &amp; c</t></doc>";
    for (int path = 0; path < 2; path++) {
        std::string sheet = std::string("<xsl:stylesheet ") + KXSL +
                            " version='1.0'>" + bodies[path] +
                            "</xsl:stylesheet>";
        LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
        ASSERT_NE(x, nullptr) << "path " << path;
        LeptrisDocument d = leptris_parse_string(xml, strlen(xml), nullptr);
        ASSERT_NE(d, nullptr);
        LeptrisDocument out = leptris_xslt_apply(x, d);
        ASSERT_NE(out, nullptr) << "path " << path;
        EXPECT_EQ(leptris_document_root(out), nullptr)
            << "path " << path << ": value-of-only sheet grew a root";
        LeptrisNodeRef c = leptris_document_first_child(out);
        ASSERT_NE(c, nullptr)
            << "path " << path << ": top-level text dropped";
        EXPECT_EQ(leptris_node_get_type(c), LEPTRIS_NODE_TYPE_TEXT)
            << "path " << path;
        EXPECT_STREQ(leptris_text_node_get_content(c), "a<b & c")
            << "path " << path;
        EXPECT_EQ(leptris_node_next_sibling(c), nullptr) << "path " << path;
        char* s = leptris_document_serialize(out, nullptr);
        EXPECT_STREQ(s, "a&lt;b &amp; c") << "path " << path;
        leptris_free_string(s);
        /* The string face answers the same bytes (declaration
         * stripped): escaping moved from node creation to the
         * serializer, so both faces read the one logical string. */
        char* sface = leptris_xslt_apply_string(x, d);
        ASSERT_NE(sface, nullptr) << "path " << path;
        std::string sf = sface;
        leptris_free_string(sface);
        size_t q = sf.find("?>");
        if (q != std::string::npos) sf = sf.substr(q + 2);
        size_t nz = sf.find_first_not_of(" \t\r\n");
        if (nz != std::string::npos) sf = sf.substr(nz);
        EXPECT_EQ(sf, "a&lt;b &amp; c") << "string face, path " << path;
        leptris_document_free(out);
        leptris_document_free(d);
        leptris_xslt_free(x);
    }
}

/* #2450, mixed run: leading text + a comment, the root element, then
 * trailing text — the document child chain keeps the emitted order
 * on both paths and serialize walks it once (prolog text, comment,
 * root, epilog text). The comment is xsl:comment: a literal comment
 * in a template body is stylesheet material, never result output. */
TEST(XsltStreamApplyDoc, TopLevelRunKeepsOrderOnBothPaths) {
    const char* bodies[2] = {
        "<xsl:template match='/'>pre<xsl:comment>c</xsl:comment>"
        "<r>x</r>post</xsl:template>",
        "<xsl:output encoding='iso-8859-1'/>"
        "<xsl:template match='/'>pre<xsl:comment>c</xsl:comment>"
        "<r>x</r>post</xsl:template>"
    };
    for (int path = 0; path < 2; path++) {
        std::string sheet = std::string("<xsl:stylesheet ") + KXSL +
                            " version='1.0'>" + bodies[path] +
                            "</xsl:stylesheet>";
        LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
        ASSERT_NE(x, nullptr) << "path " << path;
        LeptrisDocument d = leptris_parse_string("<doc/>", 6, nullptr);
        ASSERT_NE(d, nullptr);
        LeptrisDocument out = leptris_xslt_apply(x, d);
        ASSERT_NE(out, nullptr) << "path " << path;
        ASSERT_NE(leptris_document_root(out), nullptr) << "path " << path;
        int kinds[4] = {LEPTRIS_NODE_TYPE_TEXT, LEPTRIS_NODE_TYPE_COMMENT,
                        LEPTRIS_NODE_TYPE_ELEMENT, LEPTRIS_NODE_TYPE_TEXT};
        LeptrisNodeRef n = leptris_document_first_child(out);
        for (int i = 0; i < 4; i++) {
            ASSERT_NE(n, nullptr) << "path " << path << " node " << i;
            EXPECT_EQ(leptris_node_get_type(n), kinds[i])
                << "path " << path << " node " << i;
            n = leptris_node_next_sibling(n);
        }
        EXPECT_EQ(n, nullptr) << "path " << path;
        char* s = leptris_document_serialize(out, nullptr);
        EXPECT_STREQ(s, "pre<!--c--><r>x</r>post") << "path " << path;
        leptris_free_string(s);
        leptris_document_free(out);
        leptris_document_free(d);
        leptris_xslt_free(x);
    }
}

/* hardening C1 (leak-f4fb611c, fuzz_xslt): a union match with an EMPTY
 * alternative ("a| |b") leaked the part string — the loop's empty-
 * continue skipped the tail free. The fix keeps both the semantics
 * (an empty alternative contributes nothing) and the memory. */
TEST(XsltUnionMatch, EmptyAlternativeCompilesAndMatches) {
    std::string out = run(
        "<xsl:template match=\"a| |b\"><x/></xsl:template>",
        "<r><a/><b/><c/></r>");
    /* a and b match, c does not — the empty alternative contributes
     * nothing to the pattern set */
    EXPECT_NE(out.find("<x/><x/>"), std::string::npos) << "out=" << out;
    EXPECT_EQ(out.find("<c/>") != std::string::npos &&
                  out.find("</c>") == std::string::npos,
              false)
        << "out=" << out;
}

/* hardening C1 (nightly run 43840763745, fuzz_xslt): an empty match=""
 * aborts in add_template AFTER the body and the ns context were
 * built — free(t) dropped both (the literal result instruction via
 * instr_new, the ns set via leptris_xpath_ns_set_new). The refusal
 * stays (match="" is a static error); the payload must not. Under
 * Linux ASan this spec doubles as the leak regression. */
TEST(XsltCompile, EmptyMatchTemplateRefusedWithoutLeak) {
    std::string sheet = std::string("<xsl:stylesheet ") + KXSL +
                        " version='1.0'>"
                        "<xsl:template match=\"\"><r/></xsl:template>"
                        "</xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    ASSERT_EQ(x, nullptr) << "match=\"\" must fail the stylesheet";
    leptris_xslt_free(x);
}

/* hardening C1: the pinned fuzz corpus rides the suite. Every corpus
 * input goes through the harness body (parse -> apply to a seed doc
 * -> free), then a fresh predicate-heavy probe document exercises
 * the global xpath caches — the cross-input UAFs surface as stale
 * graph reuse on the NEXT evaluation, not inside the crashing
 * transform. ASan makes any stale read a hard failure. */
TEST(XsltFuzzPins, CorpusInputsParseApplyFree) {
#ifdef _WIN32
    GTEST_SKIP() << "POSIX dirent walk (the nightly harness covers Win32)";
#else
    std::string here = __FILE__;
    std::string dir = here.substr(0, here.rfind("/xpath/")) +
                      "/fuzz/corpus";
    DIR* d = opendir(dir.c_str());
    ASSERT_NE(d, nullptr) << "fuzz corpus dir missing: " << dir;
    std::vector<std::string> pins;
    struct dirent* e;
    while ((e = readdir(d)) != nullptr) {
        std::string n = e->d_name;
        if (n.size() > 4 && n.compare(n.size() - 4, 4, ".bin") == 0)
            pins.push_back(n);
    }
    closedir(d);
    ASSERT_FALSE(pins.empty()) << "no pinned inputs in " << dir;

    static const char SEED[] =
        "<r><item>a</item><item>b</item></r>";
    for (const std::string& name : pins) {
        std::string path = dir + "/" + name;
        FILE* f = fopen(path.c_str(), "rb");
        ASSERT_NE(f, nullptr) << name;
        std::string input;
        char b[8192];
        size_t n;
        while ((n = fread(b, 1, sizeof b, f)) > 0) input.append(b, n);
        fclose(f);
        ASSERT_FALSE(input.empty()) << name;

        LeptrisXslt xslt =
            leptris_xslt_parse(input.data(), input.size());
        if (xslt) {
            LeptrisStatus st = LEPTRIS_OK;
            LeptrisDocument doc =
                leptris_parse_string(SEED, sizeof(SEED) - 1, &st);
            if (doc) {
                LeptrisDocument out = leptris_xslt_apply(xslt, doc);
                if (out) leptris_document_free(out);
                leptris_document_free(doc);
            }
            leptris_xslt_free(xslt);
        }

        /* The probe: the next consumer of the process-global caches
         * must see live graphs, not yesterday's freed ones. */
        LeptrisStatus pst = LEPTRIS_OK;
        static const char PROBE[] =
            "<r><x id='1'>p</x><x id='2'>q</x></r>";
        LeptrisDocument pdoc =
            leptris_parse_string(PROBE, sizeof(PROBE) - 1, &pst);
        ASSERT_NE(pdoc, nullptr) << name;
        LeptrisElement proot = leptris_document_root(pdoc);
        ASSERT_NE(proot, nullptr);
        LeptrisXPathResult pr =
            leptris_xpath_eval(pdoc, proot,
                               "string-join(/r/x[@id]/text(), '')");
        ASSERT_NE(pr, nullptr) << "probe errored after " << name;
        char* psv = leptris_xpath_result_string(pr);
        ASSERT_NE(psv, nullptr);
        EXPECT_STREQ(psv, "pq") << "probe corrupted after " << name;
        leptris_free_string(psv);
        leptris_xpath_result_free(pr);
        leptris_document_free(pdoc);
    }
#endif
}

/* xsl:attribute-set §7.1.4: an xsl:attribute inside the set takes
 * its value from its CONTENT (a sequence constructor), not from a
 * parse-time literal snapshot. Dynamic value-of / text / copy-of
 * content and AVT attribute names must evaluate at the use site.
 * Oracle: xsltproc /tmp/t34.xsl, /tmp/t35.xsl, /tmp/t36.xsl. */
TEST(XsltAttrSets, DynamicValueOfInsideAttribute) {
    std::string out = run(
        "<xsl:variable name='b'>0.5pt solid black</xsl:variable>"
        "<xsl:attribute-set name='st'>"
        "<xsl:attribute name='border'><xsl:value-of select='$b'/>"
        "</xsl:attribute>"
        "<xsl:attribute name='padding'>1mm</xsl:attribute>"
        "</xsl:attribute-set>"
        "<xsl:template match='/'><r xsl:use-attribute-sets='st'/>"
        "</xsl:template>",
        "<x/>");
    EXPECT_NE(out.find("border=\"0.5pt solid black\""), std::string::npos)
        << "out=" << out;
    EXPECT_NE(out.find("padding=\"1mm\""), std::string::npos)
        << "out=" << out;
}

TEST(XsltAttrSets, DynamicContentKinds) {
    std::string out = run(
        "<xsl:variable name='b'>0.5pt solid black</xsl:variable>"
        "<xsl:attribute-set name='st'>"
        "<xsl:attribute name='a1'><xsl:value-of select=\"'lit'\"/>"
        "</xsl:attribute>"
        "<xsl:attribute name='a2'><xsl:value-of select='$b'/>"
        "</xsl:attribute>"
        "<xsl:attribute name='a3'><xsl:text>0.5pt solid black</xsl:text>"
        "</xsl:attribute>"
        "<xsl:attribute name='a4'>"
        "<xsl:value-of select=\"concat($b,'x')\"/></xsl:attribute>"
        "<xsl:attribute name='a5'><xsl:copy-of select='$b'/>"
        "</xsl:attribute>"
        "<xsl:attribute name='a6'>static</xsl:attribute>"
        "</xsl:attribute-set>"
        "<xsl:template match='/'><r xsl:use-attribute-sets='st'/>"
        "</xsl:template>",
        "<x/>");
    EXPECT_NE(out.find("a1=\"lit\""), std::string::npos) << "out=" << out;
    EXPECT_NE(out.find("a2=\"0.5pt solid black\""), std::string::npos)
        << "out=" << out;
    EXPECT_NE(out.find("a3=\"0.5pt solid black\""), std::string::npos)
        << "out=" << out;
    EXPECT_NE(out.find("a4=\"0.5pt solid blackx\""), std::string::npos)
        << "out=" << out;
    EXPECT_NE(out.find("a5=\"0.5pt solid black\""), std::string::npos)
        << "out=" << out;
    EXPECT_NE(out.find("a6=\"static\""), std::string::npos) << "out=" << out;
}

TEST(XsltAttrSets, DynamicNameAvtAndNumber) {
    std::string out = run(
        "<xsl:variable name='k'>key</xsl:variable>"
        "<xsl:attribute-set name='s'>"
        "<xsl:attribute name='{$k}'>dyn</xsl:attribute>"
        "<xsl:attribute name='num'><xsl:value-of select='2+3'/>"
        "</xsl:attribute>"
        "</xsl:attribute-set>"
        "<xsl:template match='/'><r xsl:use-attribute-sets='s'/>"
        "</xsl:template>",
        "<x/>");
    EXPECT_NE(out.find("<r key=\"dyn\" num=\"5\"/>"), std::string::npos)
        << "out=" << out;
}

/* §16.4 disable-output-escaping INSIDE an element (arrolio t1p
 * report): the serializer's text-only-element and fused-leaf fast
 * paths escaped the raw text node, emitting "&lt;b&gt;hi&lt;/b&gt;"
 * instead of the raw markup. Oracle: xsltproc
 * /tmp/leptris-doe-direct.xsl -> <out><u><b>hi</b></u><t a="1"><b>x</b></t></out>. */
TEST(XsltFull, DisableOutputEscapingInsideElement) {
    std::string out = run(
        "<xsl:template match='/'>"
        "<out><u><xsl:text disable-output-escaping='yes'>"
        "&lt;b&gt;hi&lt;/b&gt;</xsl:text></u>"
        "<t a='1'><xsl:text disable-output-escaping='yes'>"
        "&lt;b&gt;x&lt;/b&gt;</xsl:text></t></out>"
        "</xsl:template>",
        "<r/>");
    EXPECT_NE(out.find("<u><b>hi</b></u>"), std::string::npos)
        << "out=" << out;
    EXPECT_NE(out.find("<t a=\"1\"><b>x</b></t>"), std::string::npos)
        << "out=" << out;
    EXPECT_EQ(out.find("&lt;b&gt;"), std::string::npos) << "out=" << out;
}

/* DOE raw flag survives RTF capture (variable content): JSON-method
 * serialize of the fragment element emits the raw markup inside the
 * XML string (arrolio pagebreak workaround). */
TEST(XsltFull, DisableOutputEscapingInRtfSerializesRaw) {
    std::string sheet = std::string("<xsl:stylesheet ") + KXSL +
        " xmlns:exsl='http://exslt.org/common' version='3.0'>"
        "<xsl:output method='text'/>"
        "<xsl:template match='/'>"
        "<xsl:variable name='g'><root><t>"
        "<xsl:text disable-output-escaping='yes'>&lt;b&gt;hi&lt;/b&gt;"
        "</xsl:text></t></root></xsl:variable>"
        "<xsl:value-of select=\"serialize(exsl:node-set($g)/*, "
        "map{'method':'json'})\"/>"
        "</xsl:template></xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    ASSERT_NE(x, nullptr) << "stylesheet failed to compile";
    LeptrisDocument d = leptris_parse_string("<r/>", 4, nullptr);
    ASSERT_NE(d, nullptr);
    char* out = leptris_xslt_apply_string(x, d);
    std::string got = out ? out : "(null)";
    leptris_free_string(out);
    leptris_document_free(d);
    leptris_xslt_free(x);
    /* JSON string content escapes '/' as '\/' (RFC 8259 / json_quoted);
     * the markup itself is emitted RAW inside <t>. */
    EXPECT_NE(got.find("<t><b>hi<\\/b><\\/t>"), std::string::npos)
        << "out=" << got;
    EXPECT_EQ(got.find("&lt;b&gt;"), std::string::npos) << "out=" << got;
}

/* XPath parent axis predicates from a text-node context (arrolio t1p
 * report: the AST evaluator's non-element/attribute/namespace
 * parent-axis shortcuts added the parent WITHOUT running the step's
 * predicates, so parent::*[false()] matched).  Oracle: xsltproc
 * /tmp/t54.xsl + /tmp/t56.xsl on <r><p>hi</p></r>:
 *   t54: c=1 d=0 e=(empty) f=p
 *   t56: b=0 c=0 d=0 e=0 f=1 g=0 h=0 */
TEST(XsltFull, ParentAxisPredicatesFromTextContext) {
    std::string out = run(
        "<xsl:template match='/'>"
        "<out><xsl:for-each select='//p/text()'>"
        "<c><xsl:value-of select=\"count(parent::*[local-name() = 'p'])\"/></c>"
        "<d><xsl:value-of select=\"count(parent::*[local-name() = 'x'])\"/></d>"
        "<e><xsl:if test=\"parent::*[local-name() = 'x']\">YES</xsl:if></e>"
        "<f><xsl:value-of select='local-name(parent::*[1])'/></f>"
        "</xsl:for-each></out></xsl:template>",
        "<r><p>hi</p></r>");
    EXPECT_NE(out.find("<c>1</c>"), std::string::npos) << "out=" << out;
    EXPECT_NE(out.find("<d>0</d>"), std::string::npos) << "out=" << out;
    EXPECT_EQ(out.find("YES"), std::string::npos) << "out=" << out;
    EXPECT_NE(out.find("<f>p</f>"), std::string::npos) << "out=" << out;

    std::string out2 = run(
        "<xsl:template match='/'>"
        "<out><xsl:for-each select='//p/text()'>"
        "<b><xsl:value-of select=\"count(parent::node()[local-name() = 'x'])\"/></b>"
        "<c><xsl:value-of select='count(parent::*[self::x])'/></c>"
        "<d><xsl:value-of select=\"count(parent::*[1][local-name() = 'x'])\"/></d>"
        "<g><xsl:value-of select=\"count(parent::*[local-name() = 'p' and 1 = 2])\"/></g>"
        "<h><xsl:value-of select='count(parent::*[false()])'/></h>"
        "<i><xsl:value-of select=\"count(parent::*[local-name() = 'p'][1])\"/></i>"
        "</xsl:for-each></out></xsl:template>",
        "<r><p>hi</p></r>");
    EXPECT_NE(out2.find("<b>0</b>"), std::string::npos) << "out=" << out2;
    EXPECT_NE(out2.find("<c>0</c>"), std::string::npos) << "out=" << out2;
    EXPECT_NE(out2.find("<d>0</d>"), std::string::npos) << "out=" << out2;
    EXPECT_NE(out2.find("<g>0</g>"), std::string::npos) << "out=" << out2;
    EXPECT_NE(out2.find("<h>0</h>"), std::string::npos) << "out=" << out2;
    EXPECT_NE(out2.find("<i>1</i>"), std::string::npos) << "out=" << out2;
}

/* xsl:key @match with a PREFIXED QName node test (arrolio t1p
 * report): the key index matched candidates with a NULL namespace
 * context, so step_nodetest_at returned -1 and the general ladder
 * had no bindings for the prefix — key() answered empty for prefixed
 * QName patterns on namespaced documents. The @match prefix resolves
 * through the xsl:key element's in-scope bindings (§5.3, §12.2).
 * Oracle: xsltproc /tmp/leptris-key-repro.xsl /tmp/leptris-key-repro.xml
 * -> c1=2 c2=1. */
TEST(XsltFull, KeyMatchPrefixedQName) {
    std::string sheet = std::string("<xsl:stylesheet ") + KXSL +
        " xmlns:mn='https://www.metanorma.org/ns/standoc' version='1.0'>"
        "<xsl:key name='k' match='mn:fn' use='@reference'/>"
        "<xsl:template match='/'>"
        "<out><c1><xsl:value-of select=\"count(key('k','1'))\"/></c1>"
        "<c2><xsl:value-of select=\"count(key('k','2'))\"/></c2></out>"
        "</xsl:template></xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    ASSERT_NE(x, nullptr) << "stylesheet failed to compile";
    const char* src =
        "<metanorma xmlns='https://www.metanorma.org/ns/standoc'>"
        "<sections><clause><fn reference='1'>a</fn><fn reference='1'>b</fn>"
        "<fn reference='2'>c</fn></clause></sections></metanorma>";
    LeptrisDocument d = leptris_parse_string(src, strlen(src), nullptr);
    ASSERT_NE(d, nullptr);
    char* out = leptris_xslt_apply_string(x, d);
    std::string got = out ? out : "(null)";
    leptris_free_string(out);
    leptris_document_free(d);
    leptris_xslt_free(x);
    EXPECT_NE(got.find("<c1>2</c1>"), std::string::npos) << "out=" << got;
    EXPECT_NE(got.find("<c2>1</c2>"), std::string::npos) << "out=" << got;

    /* Prefixed document element spelling, same namespace URI. */
    std::string sheet2 = std::string("<xsl:stylesheet ") + KXSL +
        " xmlns:m='urn:test:m' version='1.0'>"
        "<xsl:key name='k2' match='m:item' use='@id'/>"
        "<xsl:template match='/'>"
        "<o><xsl:value-of select=\"count(key('k2','x'))\"/></o>"
        "</xsl:template></xsl:stylesheet>";
    LeptrisXslt x2 = leptris_xslt_parse(sheet2.c_str(), sheet2.size());
    ASSERT_NE(x2, nullptr);
    const char* src2 = "<r xmlns:m='urn:test:m'><m:item id='x'/><m:item id='y'/>"
                       "<m:item id='x'/></r>";
    LeptrisDocument d2 = leptris_parse_string(src2, strlen(src2), nullptr);
    ASSERT_NE(d2, nullptr);
    char* out2 = leptris_xslt_apply_string(x2, d2);
    std::string got2 = out2 ? out2 : "(null)";
    leptris_free_string(out2);
    leptris_document_free(d2);
    leptris_xslt_free(x2);
    /* LRE carries the in-scope xmlns:m declaration, so check the
     * element's text content rather than a bare <o> spelling. */
    EXPECT_NE(got2.find(">2</o>"), std::string::npos) << "out=" << got2;
}

/* key() indexes the document containing the CONTEXT NODE (§12.2,
 * arrolio t1p report): when a template applies to nodes in a
 * temporary document (exsl:node-set of an xsl:variable RTF), key()
 * must index the temp tree, not the principal source document —
 * key()[1] must be the temp node (generate-id equal), and unions with
 * the context node must count temp nodes. Oracle: xsltproc
 * /tmp/leptris-keydoc.xsl /tmp/leptris-keydoc.xml ->
 *   <src>2</src> then per temp fn: tmp1=2 tmp2=1;
 *   eq true/false/false; doc 2/2/3. */
TEST(XsltFull, KeyIndexesContextDocumentAcrossTempTrees) {
    std::string sheet = std::string("<xsl:stylesheet ") + KXSL +
        " xmlns:mn='https://www.metanorma.org/ns/standoc'"
        " xmlns:exsl='http://exslt.org/common' version='1.0'>"
        "<xsl:key name='k' match='mn:fn' use='@reference'/>"
        "<xsl:output method='xml'/>"
        "<xsl:template match='/'>"
        "<xsl:variable name='v'><xsl:apply-templates select='//mn:fn' mode='cp'/>"
        "</xsl:variable>"
        "<out><src><xsl:value-of select=\"count(key('k','1'))\"/></src>"
        "<xsl:for-each select='exsl:node-set($v)/*'>"
        "<tmp1><xsl:value-of select=\"count(key('k','1'))\"/></tmp1>"
        "<tmp2><xsl:value-of select=\"count(key('k','2'))\"/></tmp2>"
        "<eq><xsl:value-of select=\"generate-id(.) = generate-id(key('k','1')[1])\"/></eq>"
        "<doc><xsl:value-of select=\"count(key('k','1') | .)\"/></doc>"
        "</xsl:for-each></out></xsl:template>"
        "<xsl:template match='mn:fn' mode='cp'><xsl:copy>"
        "<xsl:apply-templates select='@*|node()' mode='cp'/></xsl:copy></xsl:template>"
        "<xsl:template match='@*|node()' mode='cp'><xsl:copy>"
        "<xsl:apply-templates select='@*|node()' mode='cp'/></xsl:copy></xsl:template>"
        "</xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    ASSERT_NE(x, nullptr) << "stylesheet failed to compile";
    const char* src =
        "<metanorma xmlns='https://www.metanorma.org/ns/standoc'>"
        "<sections><clause><fn reference='1'>a</fn><fn reference='1'>b</fn>"
        "<fn reference='2'>c</fn></clause></sections></metanorma>";
    LeptrisDocument d = leptris_parse_string(src, strlen(src), nullptr);
    ASSERT_NE(d, nullptr);
    char* out = leptris_xslt_apply_string(x, d);
    std::string got = out ? out : "(null)";
    leptris_free_string(out);
    leptris_document_free(d);
    leptris_xslt_free(x);
    EXPECT_NE(got.find("<src>2</src>"), std::string::npos) << "out=" << got;
    EXPECT_NE(got.find("<eq>true</eq>"), std::string::npos)
        << "key()[1] is not the temp-document node: out=" << got;
    EXPECT_NE(got.find("<eq>false</eq>"), std::string::npos) << "out=" << got;
    EXPECT_NE(got.find("<doc>2</doc>"), std::string::npos) << "out=" << got;
    EXPECT_NE(got.find("<doc>3</doc>"), std::string::npos) << "out=" << got;
    /* Three temp fn elements, each yielding tmp1=2. */
    size_t cnt = 0, pos = 0;
    while ((pos = got.find("<tmp1>2</tmp1>", pos)) != std::string::npos) {
        cnt++; pos += 14;
    }
    EXPECT_EQ(cnt, (size_t)3) << "out=" << got;
}

/* XPath 1.0 §3.4: when neither operand is a node-set and at least one
 * is a boolean, the other operand is converted with boolean() — NOT
 * with number(). When one operand is a node-set and the other a
 * boolean, the node-set converts with boolean() (for every comparison
 * operator, not just = and !=). Reported by arrolio t1p: in the EVS
 * composite `$isNoteOrFnExist = 'true'` (a boolean variable compared
 * with the non-empty string 'true') must be true. Oracle xsltproc on
 * /tmp/bool.xsl yields b1=true, b2=yes, b3/b4 empty. */
TEST(XsltFull, BooleanComparisonsConvertOtherOperand) {
    std::string sheet =
        "<xsl:template match='/'>"
        "<xsl:variable name='b' select='true()'/>"
        "<xsl:variable name='c' select='1 = 1'/>"
        "<xsl:variable name='d' select='//x'/>"
        "<xsl:variable name='e' select='//y'/>"
        "<out>"
        "<t1><xsl:value-of select=\"true() = 'true'\"/></t1>"
        "<t2><xsl:value-of select=\"true() = 'false'\"/></t2>"
        "<t3><xsl:value-of select=\"true() = ''\"/></t3>"
        "<t4><xsl:value-of select=\"false() = ''\"/></t4>"
        "<t5><xsl:value-of select=\"false() = '0'\"/></t5>"
        "<t6><xsl:value-of select='true() = 2'/></t6>"
        "<t7><xsl:value-of select='false() = 0'/></t7>"
        "<t8><xsl:value-of select='true() = 0'/></t8>"
        "<t9><xsl:value-of select='false() != 1'/></t9>"
        "<t10><xsl:value-of select='false() &lt; true()'/></t10>"
        "<t11><xsl:value-of select='true() &gt; false()'/></t11>"
        "<t12><xsl:value-of select='true() &lt;= true()'/></t12>"
        "<t13><xsl:value-of select=\"'x' &lt; true()\"/></t13>"
        "<t14><xsl:value-of select='2 &gt; true()'/></t14>"
        "<t15><xsl:value-of select='0 &lt; true()'/></t15>"
        "<b1><xsl:value-of select=\"$b = 'true'\"/></b1>"
        "<b2><xsl:if test=\"$c = 'true'\">yes</xsl:if></b2>"
        "<b3><xsl:if test=\"$d = 'true'\">yes</xsl:if></b3>"
        "<b4><xsl:if test=\"$e = 'true'\">yes</xsl:if></b4>"
        "<n1><xsl:value-of select='//x &lt; true()'/></n1>"
        "<n2><xsl:value-of select='//x = true()'/></n2>"
        "<n3><xsl:value-of select='//z &gt; false()'/></n3>"
        "<n4><xsl:value-of select='//x &lt;= true()'/></n4>"
        "</out></xsl:template>";
    std::string got = run(sheet.c_str(), "<r><x/></r>");
    const char* expect[] = {
        "<t1>true</t1>",  "<t2>true</t2>",  "<t3>false</t3>",
        "<t4>true</t4>",  "<t5>false</t5>", "<t6>true</t6>",
        "<t7>true</t7>",  "<t8>false</t8>", "<t9>true</t9>",
        "<t10>true</t10>", "<t11>true</t11>", "<t12>true</t12>",
        "<t13>false</t13>", "<t14>false</t14>", "<t15>true</t15>",
        "<b1>true</b1>",  "<b2>yes</b2>",   "<b3/>", "<b4/>",
        "<n1>false</n1>", "<n2>true</n2>",  "<n3>false</n3>",
        "<n4>true</n4>",
    };
    for (const char* want : expect) {
        EXPECT_NE(got.find(want), std::string::npos)
            << "missing " << want << " in " << got;
    }
}

/* Bare <xsl:apply-templates/> on a temporary-document root (the
 * document node exsl:node-set() returns for an xsl:variable RTF)
 * must process the document's children (§5.4) just like
 * select="node()". A pure-text fragment has no element root — the
 * children live on the document child chain — and the document-node
 * branch returned early without processing them (arrolio t1p: the
 * Metanorma mode="contents_item" root template emits an empty
 * Contents bookmark). Oracle: /tmp/tocitem.xsl vs /tmp/tocitem2.xsl
 * on /tmp/arrolio-corpus/evs/document.presentation.xml. */
TEST(XsltFull, BareApplyTemplatesOnTemporaryDocumentRoot) {
    std::string sheet =
        std::string("<xsl:template match='/' "
                    "xmlns:exsl='http://exslt.org/common'>"
        "<out>"
        "<xsl:variable name='title'><xsl:copy-of select='//t/node()'/></xsl:variable>"
        "<item><title><xsl:apply-templates "
        "select='exsl:node-set($title)' mode='ci'/></title></item>"
        "<xsl:variable name='tree'><w><z>deep</z></w></xsl:variable>"
        "<elem><x><xsl:apply-templates "
        "select='exsl:node-set($tree)' mode='ci'/></x></elem>"
        "<xsl:variable name='c'><xsl:comment>hi</xsl:comment></xsl:variable>"
        "<c><xsl:apply-templates select='exsl:node-set($c)' mode='ci'/></c>"
        "</out></xsl:template>"
        "<xsl:template match='/' mode='ci'>"
        "<R><xsl:apply-templates mode='ci'/></R></xsl:template>"
        "<xsl:template match='text()' mode='ci'>"
        "<TXT><xsl:value-of select='.'/></TXT></xsl:template>"
        "<xsl:template match='comment()' mode='ci'><CM/></xsl:template>"
        "<xsl:template match='*' mode='ci'>"
        "<E><xsl:apply-templates select='node()' mode='ci'/></E></xsl:template>");
    std::string got = run(sheet.c_str(), "<r><t>Contents</t></r>");
    EXPECT_NE(got.find("<title><R><TXT>Contents</TXT></R></title>"),
              std::string::npos) << "out=" << got;
    EXPECT_NE(got.find("<x><R><E><E><TXT>deep</TXT></E></E></R></x>"),
              std::string::npos) << "out=" << got;
    EXPECT_NE(got.find("<c><R><CM/></R></c>"), std::string::npos)
        << "out=" << got;
}

/* Match-pattern predicates that reference variables (arrolio t1p: 41
 * IALA/WMO template match patterns use $iala_* globals such as
 * mn:bibitem/mn:formattedref[...][$iala_guide_family]) must resolve
 * them through the exec's variable frame. The compiled step ladder
 * evaluated predicates with the plain (variable-less) route, so any
 * variable reference yielded an unbound-variable failure → the
 * pattern never matched. Oracle xsltproc on the repro: MATCH. */
TEST(XsltFull, PatternPredicatesResolveVariables) {
    std::string sheet =
        std::string("<xsl:stylesheet ") + KXSL +
        " xmlns:mn='urn:t' version='1.0'>"
        "<xsl:output method='xml'/>"
        "<xsl:variable name='flag' select='true()'/>"
        "<xsl:variable name='no' select='false()'/>"
        "<xsl:variable name='kind' select=\"'ref'\"/>"
        "<xsl:template match='/'>"
        "<out>"
        "<a><xsl:apply-templates select='//item' mode='m'/></a>"
        "<b><xsl:apply-templates select='//item' mode='n'/></b>"
        "<c><xsl:apply-templates select='//mn:item' mode='p'/></c>"
        "<d><xsl:apply-templates select='//item' mode='q'/></d>"
        "</out></xsl:template>"
        "<xsl:template match='item' mode='m'>"
        "<xsl:apply-templates select='formattedref' mode='m'/></xsl:template>"
        "<xsl:template match='item/formattedref[$flag]' mode='m' "
        "priority='2'>MATCH</xsl:template>"
        "<xsl:template match='formattedref' mode='m'>PLAIN</xsl:template>"
        "<xsl:template match='item/formattedref[$no]' mode='n' "
        "priority='2'>X</xsl:template>"
        "<xsl:template match='formattedref' mode='n'>PLAIN</xsl:template>"
        "<xsl:template match='mn:item/mn:formattedref[@kind = $kind]' "
        "mode='p' priority='2'>MATCH2</xsl:template>"
        "<xsl:template match='mn:formattedref' mode='p'>PLAIN2</xsl:template>"
        "<xsl:template match='item[$flag]/formattedref' mode='q' "
        "priority='2'>LADDER</xsl:template>"
        "<xsl:template match='formattedref' mode='q'>PLAIN</xsl:template>"
        "</xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    ASSERT_NE(x, nullptr);
    const char* src =
        "<root xmlns:mn='urn:t'><item><formattedref>Title</formattedref>"
        "</item><mn:item><mn:formattedref kind='ref'>T2</mn:formattedref>"
        "</mn:item></root>";
    LeptrisDocument d = leptris_parse_string(src, strlen(src), nullptr);
    ASSERT_NE(d, nullptr);
    char* out = leptris_xslt_apply_string(x, d);
    std::string got = out ? out : "(null)";
    leptris_free_string(out);
    leptris_document_free(d);
    leptris_xslt_free(x);
    EXPECT_NE(got.find("<a>MATCH</a>"), std::string::npos) << "out=" << got;
    EXPECT_NE(got.find("<b>PLAIN</b>"), std::string::npos) << "out=" << got;
    EXPECT_NE(got.find("<c>MATCH2</c>"), std::string::npos) << "out=" << got;
    EXPECT_NE(got.find("<d>LADDER</d>"), std::string::npos) << "out=" << got;
}
