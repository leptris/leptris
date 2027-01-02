/* test/xslt/test_xslt_result_document.cpp — xsl:result-document output
 * pipeline (#2691 / moxml-rs #139): AVT href, merged output properties
 * (unnamed xsl:output -> named @format -> instruction attributes),
 * method/encoding/indent/omit/cdata/doctype/character-map/
 * item-separator serialization, and output-sink virtual capture
 * (including from an xsl:include'd module). */
#include <gtest/gtest.h>
extern "C" {
#include "leptris.h"
#include <leptris/error.h>
}
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>
#include <string>

namespace {

const char* KXSL = "xmlns:xsl='http://www.w3.org/1999/XSL/Transform'";

std::string uniq(const char* tag) {
    static int seq = 0;
    char buf[160];
    std::snprintf(buf, sizeof buf, "/tmp/leptris-rd-%s-%d-%d", tag, seq++,
                  (int)(clock() & 0xffff));
    return std::string(buf);
}

std::string read_file(const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return "(missing)";
    std::string out;
    char buf[512];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) out.append(buf, n);
    std::fclose(f);
    return out;
}

bool file_exists(const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    std::fclose(f);
    return true;
}

void write_file(const std::string& path, const std::string& text) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return;
    std::fwrite(text.data(), 1, text.size(), f);
    std::fclose(f);
}

std::string apply_str(LeptrisXslt x, const char* xml) {
    LeptrisDocument d = leptris_parse_string(xml, std::strlen(xml), NULL);
    if (!d) return "(parse-failed)";
    char* out = leptris_xslt_apply_string(x, d);
    std::string r = out ? out : "(null)";
    leptris_free_string(out);
    leptris_document_free(d);
    const char* decl = "<?xml version=\"1.0\"?>";
    if (r.compare(0, strlen(decl), decl) == 0) {
        size_t rest = strlen(decl);
        if (rest < r.size() && r[rest] == '\n') rest++;
        r = r.substr(rest);
    }
    return r;
}

std::string sheet_of(const std::string& body,
                     const std::string& top = "") {
    return std::string("<xsl:stylesheet ") + KXSL + " version='3.0'>" +
           top + body + "</xsl:stylesheet>";
}

struct SinkState {
    std::map<std::string, std::string> docs;
    std::map<std::string, int> closes;
    int writes = 0;
    int freed = 0;
};

size_t sink_write(void* ud, const char* dest, const char* data, size_t len) {
    SinkState* s = (SinkState*)ud;
    s->writes++;
    s->docs[dest ? dest : ""].append(data ? data : "", len);
    return len;
}

void sink_close(void* ud, const char* dest) {
    SinkState* s = (SinkState*)ud;
    s->closes[dest ? dest : ""]++;
}

void sink_free(void* ud) { ((SinkState*)ud)->freed++; }

/* AVT href + method="text". */
TEST(XsltResultDocument, AvtHrefAndTextMethod) {
    std::string base = uniq("avt");
    std::string expr = base + "-";
    std::string sheet = sheet_of(
        "<xsl:template match='/'>"
        "<main><xsl:result-document href=\"{concat('" + expr +
        "', //item/@n, '.txt')}\" method='text'>"
        "<xsl:value-of select='//item'/>|<xsl:text>end</xsl:text>"
        "</xsl:result-document>ok</main>"
        "</xsl:template>");
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_str(x, "<r><item n='7'>hello</item></r>"),
              "<main>ok</main>");
    EXPECT_EQ(read_file(base + "-7.txt"), "hello|end");
    std::remove((base + "-7.txt").c_str());
    leptris_xslt_free(x);
}

/* Declaration properties: version / standalone / encoding (us-ascii
 * escapes non-ASCII as character references). */
TEST(XsltResultDocument, DeclarationVersionStandaloneEncoding) {
    std::string path = uniq("decl") + ".xml";
    std::string sheet = sheet_of(
        "<xsl:template match='/'>"
        "<main><xsl:result-document href='" + path +
        "' version='1.1' standalone='yes' encoding='us-ascii'>"
        "<t>caf\u00e9</t></xsl:result-document>ok</main>"
        "</xsl:template>");
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_str(x, "<r/>"), "<main>ok</main>");
    std::string got = read_file(path);
    std::remove(path.c_str());
    EXPECT_EQ(got,
              "<?xml version=\"1.1\" encoding=\"us-ascii\" standalone=\"yes\"?>"
              "<t>caf&#233;</t>");
}

/* Omit declaration + indent + cdata-section-elements. */
TEST(XsltResultDocument, OmitDeclIndentCdata) {
    std::string path = uniq("cd") + ".xml";
    std::string sheet = sheet_of(
        "<xsl:template match='/'>"
        "<main><xsl:result-document href='" + path +
        "' omit-xml-declaration='yes' indent='yes' "
        "cdata-section-elements='cd'>"
        "<sec><cd>a&lt;b</cd><txt>x</txt></sec>"
        "</xsl:result-document>ok</main>"
        "</xsl:template>");
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_str(x, "<r/>"), "<main>ok</main>");
    std::string got = read_file(path);
    std::remove(path.c_str());
    EXPECT_EQ(got.find("<?xml"), std::string::npos) << got;
    EXPECT_NE(got.find("<![CDATA[a<b]]>"), std::string::npos) << got;
    EXPECT_NE(got.find("\n"), std::string::npos) << got;
}

/* Named xsl:output selected by @format; instruction attributes win
 * over the named declaration, which wins over the unnamed one. */
TEST(XsltResultDocument, NamedFormatAndMergeOrder) {
    std::string p1 = uniq("fmt-txt") + ".txt";
    std::string p2 = uniq("fmt-xml") + ".xml";
    std::string top = "<xsl:output indent='yes'/>"
                      "<xsl:output name='fmt' method='text'/>";
    std::string sheet = sheet_of(
        "<xsl:template match='/'>"
        "<main>"
        "<xsl:result-document href='" + p1 + "' format='fmt'>"
        "<a>x</a><b>y</b></xsl:result-document>"
        "<xsl:result-document href='" + p2 + "' format='fmt' "
        "method='xml' omit-xml-declaration='yes'><a>x</a></xsl:result-document>"
        "</main></xsl:template>",
        top);
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_str(x, "<r/>"), "<main/>\n");
    EXPECT_EQ(read_file(p1), "xy");
    EXPECT_EQ(read_file(p2), "<a>x</a>");
    std::remove(p1.c_str());
    std::remove(p2.c_str());
    leptris_xslt_free(x);
}

/* @format naming no xsl:output declaration is a dynamic error. */
TEST(XsltResultDocument, UnknownFormatFails) {
    std::string path = uniq("badfmt") + ".xml";
    std::string sheet = sheet_of(
        "<xsl:template match='/'>"
        "<main><xsl:result-document href='" + path +
        "' format='nope'><a/></xsl:result-document></main>"
        "</xsl:template>");
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_str(x, "<r/>"), "(null)");
    const char* err = leptris_last_error();
    EXPECT_NE(err ? std::string(err).find("XTDE1460") : std::string::npos,
              std::string::npos)
        << (err ? err : "");
    EXPECT_FALSE(file_exists(path));
    leptris_xslt_free(x);
}

/* doctype-public/doctype-system follow the declaration. */
TEST(XsltResultDocument, DoctypeEmitted) {
    std::string path = uniq("dt") + ".xml";
    std::string sheet = sheet_of(
        "<xsl:template match='/'>"
        "<main><xsl:result-document href='" + path +
        "' omit-xml-declaration='yes' doctype-public='-//P//DTD X//EN' "
        "doctype-system='x.dtd'><r/></xsl:result-document>ok</main>"
        "</xsl:template>");
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_str(x, "<r/>"), "<main>ok</main>");
    EXPECT_EQ(read_file(path),
              "<!DOCTYPE r PUBLIC \"-//P//DTD X//EN\" \"x.dtd\">\n<r/>");
    std::remove(path.c_str());
    leptris_xslt_free(x);
}

/* item-separator joins top-level result items. */
TEST(XsltResultDocument, ItemSeparatorJoinsTopLevelItems) {
    std::string path = uniq("isep") + ".xml";
    std::string sheet = sheet_of(
        "<xsl:template match='/'>"
        "<main><xsl:result-document href='" + path +
        "' omit-xml-declaration='yes' item-separator='|'>"
        "<a/><b/></xsl:result-document>ok</main>"
        "</xsl:template>");
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_str(x, "<r/>"), "<main>ok</main>");
    EXPECT_EQ(read_file(path), "<a/>|<b/>");
    std::remove(path.c_str());
    leptris_xslt_free(x);
}

/* use-character-maps on the instruction selects named character maps
 * only for that result document. */
TEST(XsltResultDocument, CharacterMapSelection) {
    std::string p1 = uniq("cm1") + ".xml";
    std::string p2 = uniq("cm2") + ".xml";
    std::string top =
        "<xsl:character-map name='cm'>"
        "<xsl:output-character character='\u00e9' string='[e]'/>"
        "</xsl:character-map>";
    std::string sheet = sheet_of(
        "<xsl:template match='/'>"
        "<main>"
        "<xsl:result-document href='" + p1 +
        "' omit-xml-declaration='yes' use-character-maps='cm'>"
        "<t>caf\u00e9</t></xsl:result-document>"
        "<xsl:result-document href='" + p2 +
        "' omit-xml-declaration='yes'><t>caf\u00e9</t></xsl:result-document>"
        "</main></xsl:template>",
        top);
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_str(x, "<r/>"), "<main/>");
    EXPECT_EQ(read_file(p1), "<t>caf[e]</t>");
    EXPECT_EQ(read_file(p2), "<t>caf\u00e9</t>");
    std::remove(p1.c_str());
    std::remove(p2.c_str());
    leptris_xslt_free(x);
}

/* A catch-all output sink (scheme "") captures result-documents in
 * memory: destinations are the raw href values, no file is written,
 * and close_destination fires once per output document. */
TEST(XsltResultDocument, CatchAllSinkVirtualCapture) {
    std::string p1 = uniq("vc1") + ".xml";
    std::string sheet = sheet_of(
        "<xsl:template match='/'>"
        "<main>"
        "<xsl:result-document href='" + p1 + "'><part n='1'/></xsl:result-document>"
        "<xsl:result-document href='vmem-two.txt' method='text'>two</xsl:result-document>"
        "ok</main></xsl:template>");
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    ASSERT_NE(x, nullptr) << leptris_last_error();
    SinkState s;
    LeptrisXsltOutputSinkHooks hooks;
    std::memset(&hooks, 0, sizeof hooks);
    hooks.struct_size = sizeof hooks;
    hooks.free_user_data = sink_free;
    hooks.close_destination = sink_close;
    ASSERT_EQ(leptris_xslt_register_output_sink_ex(x, "", sink_write, &s,
                                                   &hooks),
              LEPTRIS_OK);
    EXPECT_EQ(apply_str(x, "<r/>"), "<main>ok</main>");
    EXPECT_FALSE(file_exists(p1));
    EXPECT_FALSE(file_exists("vmem-two.txt"));
    EXPECT_EQ(s.docs.size(), 2u);
    EXPECT_EQ(s.docs[p1],
              "<?xml version=\"1.0\" encoding=\"UTF-8\"?><part n=\"1\"/>");
    EXPECT_EQ(s.docs["vmem-two.txt"], "two");
    EXPECT_EQ(s.closes[p1], 1);
    EXPECT_EQ(s.closes["vmem-two.txt"], 1);
    leptris_xslt_free(x);
    EXPECT_EQ(s.freed, 1);
}

/* Virtual capture applies to result-documents declared in an
 * xsl:include'd module (engine inlines modules into one sheet). */
TEST(XsltResultDocument, CatchAllSinkCapturesIncludedModule) {
    std::string mod = uniq("mod") + ".xsl";
    std::string sheet = sheet_of(
        "<xsl:include href='" + mod + "'/>"
        "<xsl:template match='/'>"
        "<main><xsl:call-template name='emit-mod'>"
        "<xsl:with-param name='out' select=\"'vmod.xml'\"/>"
        "</xsl:call-template>ok</main></xsl:template>");
    std::string module = sheet_of(
        "<xsl:template name='emit-mod'>"
        "<xsl:param name='out'/>"
        "<xsl:result-document href='{$out}'><m>from-module</m></xsl:result-document>"
        "</xsl:template>");
    write_file(mod, module);
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    std::remove(mod.c_str());
    ASSERT_NE(x, nullptr) << leptris_last_error();
    SinkState s;
    ASSERT_EQ(leptris_xslt_register_output_sink(x, "", sink_write, &s),
              LEPTRIS_OK);
    EXPECT_EQ(apply_str(x, "<r/>"), "<main>ok</main>");
    EXPECT_FALSE(file_exists("vmod.xml"));
    ASSERT_EQ(s.docs.size(), 1u);
    EXPECT_NE(s.docs["vmod.xml"].find("<m>from-module</m>"),
              std::string::npos)
        << s.docs["vmod.xml"];
    leptris_xslt_free(x);
}

}  // namespace
