/* test/xslt/test_xslt_ext_compat.cpp — Xalan/EXSLT compatibility
 * aliases and the extension-instruction / output-sink registries
 * (leptris#2693). */
#include <gtest/gtest.h>
extern "C" {
#include "leptris.h"
#include <leptris/error.h>
}
#include <cstring>
#include <cstdlib>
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

}  // namespace
