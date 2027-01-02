/* test/xslt/test_xslt_ext_compat.cpp — Xalan/EXSLT compatibility
 * aliases, xalan:evaluate, built-in redirect:write, and the
 * extension-instruction / output-sink registries (leptris#2693). */
#include <gtest/gtest.h>
extern "C" {
#include "leptris.h"
#include <leptris/error.h>
}
#include <cstring>
#include <cstdlib>
#include <cstdio>
#include <string>
#include <vector>

namespace {

const char* KXSL = "xmlns:xsl='http://www.w3.org/1999/XSL/Transform'";
const std::string XALAN = "http://xml.apache.org/xalan";
const std::string REDIRECT = "http://xml.apache.org/xalan/redirect";
const std::string EXT = "urn:leptris:test:ext";
const char* OMIT = "<xsl:output omit-xml-declaration='yes'/>";

std::string strip_decl(const std::string& s) {
    const char* decl = "<?xml version=\"1.0\"?>";
    if (s.compare(0, strlen(decl), decl) == 0) {
        size_t rest = strlen(decl);
        if (rest < s.size() && s[rest] == '\n') rest++;
        return s.substr(rest);
    }
    return s;
}

std::string sheet_of(const std::string& attrs, const std::string& body) {
    return std::string("<xsl:stylesheet ") + KXSL + " " + attrs + ">" +
           OMIT + body + "</xsl:stylesheet>";
}

std::string apply_str(LeptrisXslt x, const char* xml) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument d = leptris_parse_string(xml, std::strlen(xml), &st);
    if (!d) return "(parse-failed)";
    char* out = leptris_xslt_apply_string(x, d);
    std::string r = out ? strip_decl(out) : "(null)";
    leptris_free_string(out);
    leptris_document_free(d);
    return r;
}

LeptrisXslt compile_sheet(const std::string& sheet) {
    return leptris_xslt_parse(sheet.c_str(), sheet.size());
}

std::string read_file_text(const char* path) {
    FILE* f = std::fopen(path, "rb");
    if (!f) return "(missing)";
    std::string out;
    char buf[512];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0)
        out.append(buf, n);
    std::fclose(f);
    return out;
}

bool file_exists(const char* path) {
    FILE* f = std::fopen(path, "rb");
    if (!f) return false;
    std::fclose(f);
    return true;
}

void write_file_text(const char* path, const char* text) {
    FILE* f = std::fopen(path, "wb");
    if (!f) return;
    std::fwrite(text, 1, std::strlen(text), f);
    std::fclose(f);
}

/* ---- Xalan / EXSLT aliases ---- */

TEST(XsltExtCompat, XalanNodesetExactPrefix) {
    std::string sheet = sheet_of(
        "xmlns:xalan='" + XALAN + "' exclude-result-prefixes='xalan' version='1.0'",
        "<xsl:template match='/'><xsl:variable name='rtf'><a/><a/></xsl:variable>"
        "<out><xsl:value-of select='count(xalan:nodeset($rtf)/a)'/></out>"
        "</xsl:template>");
    LeptrisXslt x = compile_sheet(sheet);
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_str(x, "<r/>"), "<out>2</out>");
    leptris_xslt_free(x);
}

TEST(XsltExtCompat, XalanNodesetAlternatePrefix) {
    std::string sheet = sheet_of(
        "xmlns:x='" + XALAN + "' exclude-result-prefixes='x' version='1.0'",
        "<xsl:template match='/'><xsl:variable name='rtf'><a/></xsl:variable>"
        "<out><xsl:value-of select='count(x:nodeset($rtf)/a)'/>"
        "<xsl:value-of select=\"function-available('xalan:nodeset')\"/></out>"
        "</xsl:template>");
    LeptrisXslt x = compile_sheet(sheet);
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_str(x, "<r/>"), "<out>1true</out>");
    leptris_xslt_free(x);
}

TEST(XsltExtCompat, ExsltStringsUnderAlternatePrefix) {
    std::string sheet = sheet_of(
        "xmlns:s='http://exslt.org/strings' exclude-result-prefixes='s' version='1.0'",
        "<xsl:template match='/'><out>"
        "<xsl:value-of select='count(s:tokenize(\"a,b,c\", \",\"))'/>"
        "</out></xsl:template>");
    LeptrisXslt x = compile_sheet(sheet);
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_str(x, "<r/>"), "<out>3</out>");
    leptris_xslt_free(x);
}

TEST(XsltExtCompat, ExsltCommonUnderAlternatePrefix) {
    std::string sheet = sheet_of(
        "xmlns:c='http://exslt.org/common' exclude-result-prefixes='c' version='1.0'",
        "<xsl:template match='/'><xsl:variable name='rtf'><a/><a/></xsl:variable>"
        "<out><xsl:value-of select='count(c:node-set($rtf)/a)'/></out>"
        "</xsl:template>");
    LeptrisXslt x = compile_sheet(sheet);
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_str(x, "<r/>"), "<out>2</out>");
    leptris_xslt_free(x);
}

/* Canonical-prefix resolution must win over a bare core function name:
 * EXSLT str:concat(v) concatenates the node-set, while the XPath core
 * concat() takes 2+ string arguments. */
TEST(XsltExtCompat, ExsltConcatUnderAlternatePrefixBeatsCoreConcat) {
    std::string sheet = sheet_of(
        "xmlns:z='http://exslt.org/strings' exclude-result-prefixes='z' version='1.0'",
        "<xsl:template match='/'><xsl:variable name='t'>"
        "<v>ab</v><v>cd</v></xsl:variable>"
        "<out><xsl:value-of select='z:concat($t)'/></out>"
        "</xsl:template>");
    LeptrisXslt x = compile_sheet(sheet);
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_str(x, "<r/>"), "<out>abcd</out>");
    leptris_xslt_free(x);
}

/* ---- xalan:evaluate ---- */

TEST(XsltExtCompat, XalanEvaluateLiteralsAndTypes) {
    std::string sheet = sheet_of(
        "xmlns:xalan='" + XALAN +
            "' exclude-result-prefixes='xalan' version='1.0'",
        R"XSL(<xsl:template match='/'><out><s><xsl:value-of select="xalan:evaluate('&quot;hello&quot;')"/></s><n><xsl:value-of select="xalan:evaluate('1 + 2')"/></n><b><xsl:value-of select="xalan:evaluate('1 = 1')"/></b><f><xsl:value-of select="xalan:evaluate('1 = 2')"/></f><c><xsl:value-of select="xalan:evaluate('count(//item)')"/></c><nested><xsl:value-of select="xalan:evaluate('xalan:evaluate(&quot;1 + 1&quot;)')"/></nested><xsl:if test="xalan:evaluate('false()')"><bad/></xsl:if><xsl:if test="xalan:evaluate('true()')"><good/></xsl:if></out></xsl:template>)XSL");
    LeptrisXslt x = compile_sheet(sheet);
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_str(x, "<r><item/><item/><item/></r>"),
              "<out><s>hello</s><n>3</n><b>true</b><f>false</f>"
              "<c>3</c><nested>2</nested><good/></out>");
    leptris_xslt_free(x);
}

TEST(XsltExtCompat, XalanEvaluateNodesetPathAndPredicates) {
    std::string sheet = sheet_of(
        "xmlns:xalan='" + XALAN +
            "' exclude-result-prefixes='xalan' version='1.0'",
        R"XSL(<xsl:template match='/'><out><xsl:variable name='expr' select="'//item'"/><xsl:for-each select='xalan:evaluate($expr)'><v id='{@id}'><xsl:value-of select='.'/></v></xsl:for-each><first><xsl:value-of select='xalan:evaluate("//item")[1]/@id'/></first><last><xsl:value-of select='xalan:evaluate("//item")[2]/@id'/></last><two><xsl:value-of select='count(xalan:evaluate("//item[@id=2]"))'/></two><pred><xsl:value-of select="count(//item[xalan:evaluate('@id') = '2'])"/></pred><xsl:variable name='sel' select='xalan:evaluate("//item[@id=2]")'/><vc><xsl:value-of select='count($sel)'/>:<xsl:value-of select='$sel/@id'/></vc></out></xsl:template>)XSL");
    LeptrisXslt x = compile_sheet(sheet);
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_str(x,
                        "<root><item id='1'>a</item>"
                        "<item id='2'>b</item></root>"),
              "<out><v id=\"1\">a</v><v id=\"2\">b</v><first>1</first>"
              "<last>2</last><two>1</two><pred>1</pred>"
              "<vc>1:2</vc></out>");
    leptris_xslt_free(x);
}

TEST(XsltExtCompat, XalanEvaluateVariableExpressions) {
    std::string sheet = sheet_of(
        "xmlns:xalan='" + XALAN +
            "' exclude-result-prefixes='xalan' version='1.0'",
        R"XSL(<xsl:template match='/'><xsl:variable name='k' select='2'/><xsl:variable name='expr' select="'count(//item)'"/><xsl:variable name='path'>/root/item</xsl:variable><xsl:variable name='nested'>/root/item/detail</xsl:variable><out><fromvar><xsl:value-of select='xalan:evaluate($expr)'/></fromvar><inner><xsl:value-of select="xalan:evaluate('$k + 1')"/></inner><ctxid><xsl:value-of select='xalan:evaluate($path)/@id'/></ctxid><avt n="{xalan:evaluate(concat('/', $nested))/@value}"/></out></xsl:template>)XSL");
    LeptrisXslt x = compile_sheet(sheet);
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_str(x,
                        "<root><item id='42'><detail value='7'/></item>"
                        "<item id='43'/></root>"),
              "<out><fromvar>2</fromvar><inner>3</inner>"
              "<ctxid>42</ctxid><avt n=\"7\"/></out>");
    leptris_xslt_free(x);
}

TEST(XsltExtCompat, XalanEvaluateContextNodeAndFocus) {
    std::string sheet = sheet_of(
        "xmlns:xalan='" + XALAN +
            "' exclude-result-prefixes='xalan' version='1.0'",
        R"XSL(<xsl:template match='/'><out><xsl:apply-templates select='//item'/></out></xsl:template><xsl:template match='item'><it id='{@id}' got="{xalan:evaluate('@id')}" nm="{xalan:evaluate('name(.)')}"><xsl:value-of select="xalan:evaluate('concat(@id, &quot;#&quot;, position())')"/></it></xsl:template>)XSL");
    LeptrisXslt x = compile_sheet(sheet);
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_str(x, "<root><item id='a'/><item id='b'/></root>"),
              "<out><it id=\"a\" got=\"a\" nm=\"item\">a#1</it>"
              "<it id=\"b\" got=\"b\" nm=\"item\">b#2</it></out>");
    leptris_xslt_free(x);
}

TEST(XsltExtCompat, XalanEvaluateAlternatePrefixAndNamespaces) {
    std::string sheet = sheet_of(
        "xmlns:x='http://xml.apache.org/xalan' xmlns:p='urn:test' "
        "exclude-result-prefixes='x p' version='1.0'",
        R"XSL(<xsl:template match='/'><out><c><xsl:value-of select="x:evaluate('count(//p:item)')"/></c><f><xsl:value-of select="function-available('xalan:evaluate')"/></f><g><xsl:value-of select="function-available('x:evaluate')"/></g><n><xsl:value-of select="x:evaluate('name(/*)')"/></n></out></xsl:template>)XSL");
    LeptrisXslt x = compile_sheet(sheet);
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_str(x,
                        "<r xmlns:p='urn:test'><p:item/><p:item/><item/></r>"),
              "<out><c>2</c><f>true</f><g>true</g><n>r</n></out>");
    leptris_xslt_free(x);
}

TEST(XsltExtCompat, XalanEvaluateInvalidExpressionFails) {
    {
        std::string sheet = sheet_of(
            "xmlns:xalan='" + XALAN + "' version='1.0'",
            R"XSL(<xsl:template match='/'><out><xsl:value-of select="xalan:evaluate('1 +')"/></out></xsl:template>)XSL");
        LeptrisXslt x = compile_sheet(sheet);
        ASSERT_NE(x, nullptr) << leptris_last_error();
        EXPECT_EQ(apply_str(x, "<r/>"), "(null)");
        const char* err = leptris_last_error();
        ASSERT_NE(err, nullptr);
        EXPECT_NE(std::string(err).find("xalan:evaluate"),
                  std::string::npos) << err;
        EXPECT_NE(std::string(err).find("invalid XPath expression"),
                  std::string::npos) << err;
        leptris_xslt_free(x);
    }
    {
        std::string sheet = sheet_of(
            "xmlns:xalan='" + XALAN + "' version='1.0'",
            R"XSL(<xsl:template match='/'><out><xsl:value-of select="xalan:evaluate('no-such-fn()')"/></out></xsl:template>)XSL");
        LeptrisXslt x = compile_sheet(sheet);
        ASSERT_NE(x, nullptr) << leptris_last_error();
        EXPECT_EQ(apply_str(x, "<r/>"), "(null)");
        const char* err = leptris_last_error();
        ASSERT_NE(err, nullptr);
        EXPECT_NE(std::string(err).find("Unknown function"),
                  std::string::npos) << err;
        EXPECT_NE(std::string(err).find("no-such-fn"),
                  std::string::npos) << err;
        leptris_xslt_free(x);
    }
    {
        std::string sheet = sheet_of(
            "xmlns:z='urn:not-xalan' version='1.0'",
            R"XSL(<xsl:template match='/'><out><xsl:value-of select="z:evaluate('1')"/></out></xsl:template>)XSL");
        LeptrisXslt x = compile_sheet(sheet);
        ASSERT_NE(x, nullptr) << leptris_last_error();
        EXPECT_EQ(apply_str(x, "<r/>"), "(null)");
        const char* err = leptris_last_error();
        ASSERT_NE(err, nullptr);
        EXPECT_NE(std::string(err).find("Unknown function"),
                  std::string::npos) << err;
        leptris_xslt_free(x);
    }
}

/* ---- Extension instructions ---- */

struct EmitState {
    int calls = 0;
    std::string ns_uri;
    std::string local;
    size_t attr_count = 0;
    std::vector<std::string> names;
    std::vector<std::string> values;
    std::string raw_label;
    std::string label;
    std::string count_avt;
    std::string content;
    bool missing_attr_null = false;
    std::string fail_code;
    std::string fail_message;
    int fail_rc = 0;
    int freed = 0;
};

int cb_emit(LeptrisXsltExtInstrCall call, void* ud) {
    EmitState* s = (EmitState*)ud;
    s->calls++;
    const char* ns = leptris_xslt_ext_instr_namespace_uri(call);
    const char* ln = leptris_xslt_ext_instr_local_name(call);
    s->ns_uri = ns ? ns : "";
    s->local = ln ? ln : "";
    s->attr_count = leptris_xslt_ext_instr_attribute_count(call);
    for (size_t i = 0; i < s->attr_count; i++) {
        const char* an = leptris_xslt_ext_instr_attribute_name(call, i);
        const char* av = leptris_xslt_ext_instr_attribute_value(call, i);
        s->names.push_back(an ? an : "");
        s->values.push_back(av ? av : "");
    }
    const char* raw = leptris_xslt_ext_instr_attribute(call, "label");
    s->raw_label = raw ? raw : "";
    const char* avt = leptris_xslt_ext_instr_attribute_avt(call, "label");
    s->label = avt ? avt : "";
    const char* cavt = leptris_xslt_ext_instr_attribute_avt(call, "count");
    s->count_avt = cavt ? cavt : "";
    s->missing_attr_null =
        leptris_xslt_ext_instr_attribute(call, "nope") == nullptr &&
        leptris_xslt_ext_instr_attribute_avt(call, "nope") == nullptr;
    const char* content = leptris_xslt_ext_instr_content(call);
    s->content = content ? content : "";
    if (s->fail_rc != 0) {
        leptris_xslt_ext_instr_fail(call, s->fail_code.c_str(),
                                    s->fail_message.c_str());
    }
    return s->fail_rc;
}

void free_emit_state(void* ud) {
    EmitState* s = (EmitState*)ud;
    if (s) s->freed++;
}

TEST(XsltExtCompat, ExtensionInstructionAttributesAndContent) {
    std::string sheet = sheet_of(
        "xmlns:ext='" + EXT + "' extension-element-prefixes='ext' version='1.0'",
        "<xsl:template match='/'><out>X"
        "<ext:emit label='L{//item/@id}' count='{count(//item)}'>"
        "<v><xsl:value-of select='//item[1]'/></v>"
        "</ext:emit>Y</out></xsl:template>");
    LeptrisXslt x = compile_sheet(sheet);
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EmitState st;
    LeptrisXsltExtInstrHooks hooks;
    memset(&hooks, 0, sizeof(hooks));
    hooks.struct_size = sizeof(hooks);
    hooks.free_user_data = free_emit_state;
    ASSERT_EQ(leptris_xslt_register_extension_instruction_ex(
                  x, EXT.c_str(), "emit", cb_emit, &st, &hooks),
              LEPTRIS_OK);
    EXPECT_EQ(apply_str(x, "<r><item id='7'>x</item><item>y</item></r>"),
              "<out>XY</out>");
    EXPECT_EQ(st.calls, 1);
    EXPECT_EQ(st.ns_uri, EXT);
    EXPECT_EQ(st.local, "emit");
    EXPECT_EQ(st.attr_count, 2u);
    EXPECT_EQ(st.names.size(), 2u);
    EXPECT_EQ(st.raw_label, "L{//item/@id}");
    EXPECT_EQ(st.label, "L7");
    EXPECT_EQ(st.count_avt, "2");
    EXPECT_EQ(st.content, "<v>x</v>");
    EXPECT_TRUE(st.missing_attr_null);
    ASSERT_EQ(leptris_xslt_unregister_extension_instruction(
                  x, EXT.c_str(), "emit"),
              LEPTRIS_OK);
    EXPECT_EQ(st.freed, 1);
    EXPECT_EQ(leptris_xslt_unregister_extension_instruction(
                  x, EXT.c_str(), "emit"),
              LEPTRIS_ERROR_NOT_FOUND);
    /* No handler now: no fallback children -> no-op instruction. */
    EXPECT_EQ(apply_str(x, "<r/>"), "<out>XY</out>");
    /* Closing the stylesheet releases remaining registrations. */
    ASSERT_EQ(leptris_xslt_register_extension_instruction_ex(
                  x, EXT.c_str(), "emit", cb_emit, &st, &hooks),
              LEPTRIS_OK);
    leptris_xslt_free(x);
    EXPECT_EQ(st.freed, 2);
}

TEST(XsltExtCompat, ExtensionInstructionFallbackWithoutHandler) {
    std::string sheet = sheet_of(
        "xmlns:ext='" + EXT + "' extension-element-prefixes='ext' version='1.0'",
        "<xsl:template match='/'><out>X<ext:emit>"
        "<body/>"
        "<xsl:fallback><fb/></xsl:fallback>"
        "</ext:emit>Y</out></xsl:template>");
    LeptrisXslt x = compile_sheet(sheet);
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_str(x, "<r/>"), "<out>X<fb/>Y</out>");
    EmitState st;
    ASSERT_EQ(leptris_xslt_register_extension_instruction(
                  x, EXT.c_str(), "emit", cb_emit, &st),
              LEPTRIS_OK);
    EXPECT_EQ(apply_str(x, "<r/>"), "<out>XY</out>");
    EXPECT_EQ(st.calls, 1);
    EXPECT_EQ(st.content, "<body/>");
    leptris_xslt_free(x);
}

/* ---- Output sinks ---- */

struct SinkState {
    std::vector<std::string> destinations;
    std::string data;
    int writes = 0;
    int closes = 0;
    size_t short_write_by = 0;
    int freed = 0;
};

size_t sink_write(void* ud, const char* destination, const char* data,
                  size_t len) {
    SinkState* s = (SinkState*)ud;
    s->writes++;
    s->destinations.push_back(destination ? destination : "");
    if (s->short_write_by)
        return len > s->short_write_by ? len - s->short_write_by : 0;
    if (data && len) s->data.append(data, len);
    return len;
}

void sink_close(void* ud, const char* destination) {
    SinkState* s = (SinkState*)ud;
    (void)destination;
    s->closes++;
}

void sink_free(void* ud) {
    SinkState* s = (SinkState*)ud;
    if (s) s->freed++;
}

int cb_redirect(LeptrisXsltExtInstrCall call, void* ud) {
    (void)ud;
    const char* dest = leptris_xslt_ext_instr_attribute_avt(call, "file");
    if (!dest) {
        leptris_xslt_ext_instr_fail(call, "XTDE0030", "missing @file");
        return 1;
    }
    const char* content = leptris_xslt_ext_instr_content(call);
    if (!content) return 0;
    size_t len = strlen(content);
    LeptrisStatus st =
        leptris_xslt_ext_instr_write_output(call, dest, content, len);
    if (st != LEPTRIS_OK) return 1;
    return leptris_xslt_ext_instr_close_output(call, dest) == LEPTRIS_OK
        ? 0 : 1;
}

TEST(XsltExtCompat, OutputSinkRoutesRedirectWrite) {
    std::string sheet = sheet_of(
        "xmlns:redirect='" + REDIRECT +
            "' extension-element-prefixes='redirect' version='1.0'",
        "<xsl:param name='file' select=\"'mem:doc1'\"/>"
        "<xsl:template match='/'><out>X"
        "<redirect:write file='{$file}'>"
        "<content><xsl:value-of select='//item'/></content>"
        "</redirect:write>Y</out></xsl:template>");
    LeptrisXslt x = compile_sheet(sheet);
    ASSERT_NE(x, nullptr) << leptris_last_error();
    SinkState s;
    LeptrisXsltOutputSinkHooks hooks;
    memset(&hooks, 0, sizeof(hooks));
    hooks.struct_size = sizeof(hooks);
    hooks.free_user_data = sink_free;
    hooks.close_destination = sink_close;
    ASSERT_EQ(leptris_xslt_register_output_sink_ex(
                  x, "mem:", sink_write, &s, &hooks),
              LEPTRIS_OK);
    ASSERT_EQ(leptris_xslt_register_extension_instruction(
                  x, REDIRECT.c_str(), "write", cb_redirect, &s),
              LEPTRIS_OK);
    EXPECT_EQ(apply_str(x, "<r><item>hello</item></r>"), "<out>XY</out>");
    EXPECT_EQ(s.writes, 1);
    ASSERT_EQ(s.destinations.size(), 1u);
    EXPECT_EQ(s.destinations[0], "mem:doc1");
    EXPECT_EQ(s.data, "<content>hello</content>");
    EXPECT_EQ(s.closes, 1);
    /* Unmatched destination: no sink registered after unregister. */
    EXPECT_EQ(leptris_xslt_unregister_output_sink(x, "mem:"), LEPTRIS_OK);
    EXPECT_EQ(s.freed, 1);
    EXPECT_EQ(leptris_xslt_unregister_output_sink(x, "mem:"),
              LEPTRIS_ERROR_NOT_FOUND);
    EXPECT_EQ(apply_str(x, "<r><item>hello</item></r>"), "(null)");
    leptris_xslt_free(x);
}

/* Longest scheme prefix wins; a short write fails the transform. */
TEST(XsltExtCompat, OutputSinkLongestPrefixAndShortWrite) {
    std::string sheet = sheet_of(
        "xmlns:redirect='" + REDIRECT +
            "' extension-element-prefixes='redirect' version='1.0'",
        "<xsl:template match='/'><out>"
        "<redirect:write file='mem:sub:doc'><x/></redirect:write>"
        "</out></xsl:template>");
    LeptrisXslt x = compile_sheet(sheet);
    ASSERT_NE(x, nullptr) << leptris_last_error();
    SinkState broad, narrow;
    ASSERT_EQ(leptris_xslt_register_output_sink(x, "mem:", sink_write,
                                                &broad),
              LEPTRIS_OK);
    ASSERT_EQ(leptris_xslt_register_output_sink(x, "mem:sub:", sink_write,
                                                &narrow),
              LEPTRIS_OK);
    ASSERT_EQ(leptris_xslt_register_extension_instruction(
                  x, REDIRECT.c_str(), "write", cb_redirect, &narrow),
              LEPTRIS_OK);
    EXPECT_EQ(apply_str(x, "<r/>"), "<out/>");
    EXPECT_EQ(narrow.writes, 1);
    EXPECT_EQ(narrow.data, "<x/>");
    EXPECT_EQ(broad.writes, 0);
    /* Short write: the engine records a transform failure. */
    narrow.short_write_by = 1;
    EXPECT_EQ(apply_str(x, "<r/>"), "(null)");
    const char* err = leptris_last_error();
    EXPECT_NE(err ? std::string(err).find("output sink") : std::string::npos,
              std::string::npos)
        << (err ? err : "");
    leptris_xslt_free(x);
}

TEST(XsltExtCompat, ExtensionInstructionFailureCatchableByTry) {
    std::string sheet = std::string("<xsl:stylesheet ") + KXSL +
        " xmlns:ext='" + EXT + "' extension-element-prefixes='ext' "
        "version='3.0'>" + OMIT +
        "<xsl:template match='/'><out><xsl:try>"
        "<before/><ext:fail/><after/>"
        "<xsl:catch><caught/></xsl:catch>"
        "</xsl:try></out></xsl:template>"
        "</xsl:stylesheet>";
    LeptrisXslt x = compile_sheet(sheet);
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EmitState st;
    st.fail_rc = 1;
    st.fail_code = "XTDE1234";
    st.fail_message = "boom";
    ASSERT_EQ(leptris_xslt_register_extension_instruction(
                  x, EXT.c_str(), "fail", cb_emit, &st),
              LEPTRIS_OK);
    EXPECT_EQ(apply_str(x, "<r/>"), "<out><before/><caught/></out>");
    leptris_xslt_free(x);
}

TEST(XsltExtCompat, ExtensionInstructionIsolationBetweenStylesheets) {
    std::string sheet = sheet_of(
        "xmlns:ext='" + EXT + "' extension-element-prefixes='ext' version='1.0'",
        "<xsl:template match='/'><out>X<ext:emit/>Y</out></xsl:template>");
    LeptrisXslt x1 = compile_sheet(sheet);
    LeptrisXslt x2 = compile_sheet(sheet);
    ASSERT_NE(x1, nullptr);
    ASSERT_NE(x2, nullptr);
    EmitState st;
    ASSERT_EQ(leptris_xslt_register_extension_instruction(
                  x1, EXT.c_str(), "emit", cb_emit, &st),
              LEPTRIS_OK);
    EXPECT_EQ(apply_str(x1, "<r/>"), "<out>XY</out>");
    EXPECT_EQ(st.calls, 1);
    EXPECT_EQ(apply_str(x2, "<r/>"), "<out>XY</out>");
    EXPECT_EQ(st.calls, 1);
    leptris_xslt_free(x1);
    leptris_xslt_free(x2);
}

/* ---- Built-in redirect:write ---- */

const std::string ORG_REDIRECT =
    "org.apache.xalan.xslt.extensions.Redirect";

TEST(XsltExtCompat, RedirectWriteBuiltinLiteralBodyAndAvt) {
    const char* path = "/tmp/leptris-xalan-rw-literal.xml";
    std::remove(path);
    std::string sheet = sheet_of(
        "xmlns:redirect='" + REDIRECT +
            "' extension-element-prefixes='redirect' version='1.0'",
        R"XSL(<xsl:template match='/'><xsl:variable name='out' select="'/tmp/leptris-xalan-rw-literal.xml'"/><out>ok</out><redirect:write file='{$out}'><content n='{//item/@n}'>hi <xsl:value-of select='//item'/></content></redirect:write></xsl:template>)XSL");
    LeptrisXslt x = compile_sheet(sheet);
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_str(x, "<r><item n='7'>world</item></r>"),
              "<out>ok</out>");
    EXPECT_EQ(read_file_text(path),
              "<content n=\"7\">hi world</content>");
    std::remove(path);
    leptris_xslt_free(x);
}

TEST(XsltExtCompat, RedirectWriteBuiltinNestedDefaultOutput) {
    const char* path = "/tmp/leptris-xalan-rw-nested.xml";
    std::remove(path);
    std::string sheet = std::string("<xsl:stylesheet ") + KXSL +
        " xmlns:redirect='" + REDIRECT +
        "' extension-element-prefixes='redirect' version='1.0'>"
        "<xsl:template match='/'><main>top</main>"
        "<redirect:write file='" + path + "'>"
        "<a><b>hi</b><c><xsl:value-of select='//item'/></c></a>"
        "</redirect:write></xsl:template></xsl:stylesheet>";
    LeptrisXslt x = compile_sheet(sheet);
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_str(x, "<r><item>x</item></r>"), "<main>top</main>");
    EXPECT_EQ(read_file_text(path),
              "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
              "<a><b>hi</b><c>x</c></a>");
    std::remove(path);
    leptris_xslt_free(x);
}

TEST(XsltExtCompat, RedirectWriteBuiltinTextMethod) {
    const char* path = "/tmp/leptris-xalan-rw-text.txt";
    std::remove(path);
    std::string sheet = std::string("<xsl:stylesheet ") + KXSL +
        " xmlns:redirect='" + REDIRECT +
        "' extension-element-prefixes='redirect' version='1.0'>"
        "<xsl:output method='text'/>"
        "<xsl:template match='/'><out>ok</out>"
        "<redirect:write file='" + path + "'>"
        "<a><b>one</b><xsl:value-of select='//item'/></a><c>two</c>"
        "</redirect:write></xsl:template></xsl:stylesheet>";
    LeptrisXslt x = compile_sheet(sheet);
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_str(x, "<r><item>X</item></r>"), "ok");
    EXPECT_EQ(read_file_text(path), "oneXtwo");
    std::remove(path);
    leptris_xslt_free(x);
}

TEST(XsltExtCompat, RedirectWriteBuiltinAppendAndTruncate) {
    const char* path = "/tmp/leptris-xalan-rw-append.txt";
    std::remove(path);
    write_file_text(path, "A");
    std::string append_sheet = std::string("<xsl:stylesheet ") + KXSL +
        " xmlns:redirect='" + REDIRECT +
        "' extension-element-prefixes='redirect' version='1.0'>"
        "<xsl:output method='text'/>"
        "<xsl:template match='/'><redirect:write file='" + path +
        "' append='yes'>B</redirect:write></xsl:template></xsl:stylesheet>";
    LeptrisXslt xa = compile_sheet(append_sheet);
    ASSERT_NE(xa, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_str(xa, "<r/>"), "");
    EXPECT_EQ(read_file_text(path), "AB");
    leptris_xslt_free(xa);
    std::string truncate_sheet = std::string("<xsl:stylesheet ") + KXSL +
        " xmlns:redirect='" + REDIRECT +
        "' extension-element-prefixes='redirect' version='1.0'>"
        "<xsl:output method='text'/>"
        "<xsl:template match='/'><redirect:write file='" + path +
        "'>C</redirect:write></xsl:template></xsl:stylesheet>";
    LeptrisXslt xt = compile_sheet(truncate_sheet);
    ASSERT_NE(xt, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_str(xt, "<r/>"), "");
    EXPECT_EQ(read_file_text(path), "C");
    std::remove(path);
    leptris_xslt_free(xt);
}

TEST(XsltExtCompat, RedirectWriteBuiltinSelectAttribute) {
    const char* path = "/tmp/leptris-xalan-rw-select.xml";
    std::remove(path);
    std::string sheet = sheet_of(
        "xmlns:redirect='" + REDIRECT +
            "' extension-element-prefixes='redirect' version='1.0'",
        R"XSL(<xsl:template match='/'><out>ok</out><redirect:write select="concat('/tmp/leptris-xalan-rw-select', '.xml')"><sel/></redirect:write></xsl:template>)XSL");
    LeptrisXslt x = compile_sheet(sheet);
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_str(x, "<r/>"), "<out>ok</out>");
    EXPECT_EQ(read_file_text(path), "<sel/>");
    std::remove(path);
    leptris_xslt_free(x);
}

TEST(XsltExtCompat, RedirectWriteBuiltinNamespaceAndExtensionGate) {
    const char* path = "/tmp/leptris-xalan-rw-gate.xml";
    std::remove(path);
    {
        /* Wrong namespace URI in extension-element-prefixes: no built-in. */
        std::string sheet = sheet_of(
            "xmlns:redirect='urn:not-xalan' "
            "extension-element-prefixes='redirect' version='1.0'",
            std::string("<xsl:template match='/'><out>"
                        "<redirect:write file='") + path +
                "'><bad/></redirect:write></out></xsl:template>");
        LeptrisXslt x = compile_sheet(sheet);
        ASSERT_NE(x, nullptr) << leptris_last_error();
        EXPECT_EQ(apply_str(x, "<r/>"), "<out/>");
        EXPECT_FALSE(file_exists(path));
        leptris_xslt_free(x);
    }
    {
        /* Without extension-element-prefixes it is a literal result
         * element, not an instruction. */
        std::string sheet = sheet_of(
            "xmlns:redirect='" + REDIRECT + "' version='1.0'",
            std::string("<xsl:template match='/'><out>"
                        "<redirect:write file='") + path +
                "'><body/></redirect:write></out></xsl:template>");
        LeptrisXslt x = compile_sheet(sheet);
        ASSERT_NE(x, nullptr) << leptris_last_error();
        std::string out = apply_str(x, "<r/>");
        EXPECT_NE(out.find("redirect:write"), std::string::npos) << out;
        EXPECT_FALSE(file_exists(path));
        leptris_xslt_free(x);
    }
    {
        /* Any prefix bound to the Redirect namespace works. */
        std::string sheet = sheet_of(
            "xmlns:red='" + REDIRECT +
                "' extension-element-prefixes='red' version='1.0'",
            std::string("<xsl:template match='/'><out/>"
                        "<red:write file='") + path +
                "'><ok/></red:write></xsl:template>");
        LeptrisXslt x = compile_sheet(sheet);
        ASSERT_NE(x, nullptr) << leptris_last_error();
        EXPECT_EQ(apply_str(x, "<r/>"), "<out/>");
        EXPECT_EQ(read_file_text(path), "<ok/>");
        std::remove(path);
        leptris_xslt_free(x);
    }
    {
        /* Xalan's main namespace and the legacy org.apache URI. */
        std::string sheet = sheet_of(
            "xmlns:xalan='" + XALAN +
                "' extension-element-prefixes='xalan' version='1.0'",
            std::string("<xsl:template match='/'><main/>"
                        "<xalan:write file='") + path +
                "'><m/></xalan:write></xsl:template>");
        LeptrisXslt x = compile_sheet(sheet);
        ASSERT_NE(x, nullptr) << leptris_last_error();
        EXPECT_EQ(apply_str(x, "<r/>"), "<main/>");
        EXPECT_EQ(read_file_text(path), "<m/>");
        std::remove(path);
        leptris_xslt_free(x);
    }
    {
        std::string sheet = sheet_of(
            "xmlns:redirect='" + ORG_REDIRECT +
                "' extension-element-prefixes='redirect' version='1.0'",
            std::string("<xsl:template match='/'><org/>"
                        "<redirect:write file='") + path +
                "'><o/></redirect:write></xsl:template>");
        LeptrisXslt x = compile_sheet(sheet);
        ASSERT_NE(x, nullptr) << leptris_last_error();
        EXPECT_EQ(apply_str(x, "<r/>"), "<org/>");
        EXPECT_EQ(read_file_text(path), "<o/>");
        std::remove(path);
        leptris_xslt_free(x);
    }
}

TEST(XsltExtCompat, RedirectWriteBuiltinResolvesRelativeToBaseUri) {
    const char* path = "/tmp/leptris-xalan-rw-base.xml";
    std::remove(path);
    std::string sheet = sheet_of(
        "xmlns:redirect='" + REDIRECT +
            "' extension-element-prefixes='redirect' version='1.0'",
        R"XSL(<xsl:template match='/'><out>ok</out><redirect:write file='leptris-xalan-rw-base.xml'><ok/></redirect:write></xsl:template>)XSL");
    LeptrisXsltCompileOptions opts;
    std::memset(&opts, 0, sizeof(opts));
    opts.struct_size = sizeof(opts);
    opts.base_uri = "/tmp/sheet.xsl";
    LeptrisXslt x = leptris_xslt_parse_ex(sheet.c_str(), sheet.size(), &opts);
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_str(x, "<r/>"), "<out>ok</out>");
    EXPECT_EQ(read_file_text(path), "<ok/>");
    std::remove(path);
    leptris_xslt_free(x);
}

TEST(XsltExtCompat, RedirectWriteBuiltinCopyOfVariableBody) {
    const char* path = "/tmp/leptris-xalan-rw-copy.xml";
    std::remove(path);
    std::string sheet = sheet_of(
        "xmlns:redirect='" + REDIRECT +
            "' extension-element-prefixes='redirect' version='1.0'",
        R"XSL(<xsl:template match='/'><xsl:variable name='body'><x><quote id='q1'>hello</quote></x></xsl:variable><out>ok</out><redirect:write file='/tmp/leptris-xalan-rw-copy.xml'><xsl:copy-of select='$body'/></redirect:write></xsl:template>)XSL");
    LeptrisXslt x = compile_sheet(sheet);
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_str(x, "<r/>"), "<out>ok</out>");
    EXPECT_EQ(read_file_text(path),
              "<x><quote id=\"q1\">hello</quote></x>");
    std::remove(path);
    leptris_xslt_free(x);
}

TEST(XsltExtCompat, RedirectWriteBuiltinRoutesRegisteredOutputSink) {
    std::string sheet = sheet_of(
        "xmlns:redirect='" + REDIRECT +
            "' extension-element-prefixes='redirect' version='1.0'",
        R"XSL(<xsl:template match='/'><out>ok</out><redirect:write file='mem:auto'><v><xsl:value-of select='//item'/></v></redirect:write></xsl:template>)XSL");
    LeptrisXslt x = compile_sheet(sheet);
    ASSERT_NE(x, nullptr) << leptris_last_error();
    SinkState s;
    LeptrisXsltOutputSinkHooks hooks;
    memset(&hooks, 0, sizeof(hooks));
    hooks.struct_size = sizeof(hooks);
    hooks.free_user_data = sink_free;
    hooks.close_destination = sink_close;
    ASSERT_EQ(leptris_xslt_register_output_sink_ex(
                  x, "mem:", sink_write, &s, &hooks),
              LEPTRIS_OK);
    EXPECT_EQ(apply_str(x, "<r><item>x</item></r>"), "<out>ok</out>");
    EXPECT_EQ(s.writes, 1);
    ASSERT_EQ(s.destinations.size(), 1u);
    EXPECT_EQ(s.destinations[0], "mem:auto");
    EXPECT_EQ(s.data, "<v>x</v>");
    EXPECT_EQ(s.closes, 1);
    leptris_xslt_free(x);
}

TEST(XsltExtCompat, RedirectWriteBuiltinMissingFileFails) {
    std::string sheet = sheet_of(
        "xmlns:redirect='" + REDIRECT +
            "' extension-element-prefixes='redirect' version='1.0'",
        R"XSL(<xsl:template match='/'><redirect:write><x/></redirect:write></xsl:template>)XSL");
    LeptrisXslt x = compile_sheet(sheet);
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_str(x, "<r/>"), "(null)");
    const char* err = leptris_last_error();
    ASSERT_NE(err, nullptr);
    EXPECT_NE(std::string(err).find("redirect:write"),
              std::string::npos) << err;
    leptris_xslt_free(x);
}

}  // namespace
