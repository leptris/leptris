/* test/xslt/test_xslt_base_uri.cpp — stylesheet base-URI resolution
 * for xsl:include / xsl:import relative hrefs and document()
 * (relative references + file:// URIs) against the compiled
 * stylesheet's base URI. */
#include <gtest/gtest.h>
extern "C" {
#include "leptris.h"
#include <leptris/error.h>
}
#include <sys/stat.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#ifdef _WIN32
#include <direct.h>
#define LEPT_BU_MKDIR(p) _mkdir(p)
#define LEPT_BU_RMDIR(p) _rmdir(p)
#else
#define LEPT_BU_MKDIR(p) mkdir(p, 0755)
#define LEPT_BU_RMDIR(p) rmdir(p)
#endif

namespace {

const char* KXSL = "xmlns:xsl='http://www.w3.org/1999/XSL/Transform'";

std::string make_dir(const char* tag) {
    static int seq = 0;
    char buf[256];
#ifdef _WIN32
    const char* base = std::getenv("TEMP");
    if (!base || !*base) base = std::getenv("TMP");
    if (!base || !*base) base = ".";
    std::snprintf(buf, sizeof buf, "%s/leptris-bu-%s-%d-%d", base, tag,
                  seq++, (int)(clock() & 0xffff));
    for (char* p = buf; *p; p++)
        if (*p == '\\') *p = '/';
#else
    std::snprintf(buf, sizeof buf, "/tmp/leptris-bu-%s-%d-%d", tag, seq++,
                  (int)(clock() & 0xffff));
#endif
    std::string d(buf);
    LEPT_BU_MKDIR(d.c_str());
    return d;
}

void write_file(const std::string& path, const std::string& text) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return;
    std::fwrite(text.data(), 1, text.size(), f);
    std::fclose(f);
}

std::string apply_file(LeptrisXslt x, const char* xml) {
    if (!x) return std::string("(compile) ") +
                      (leptris_last_error() ? leptris_last_error() : "");
    LeptrisDocument d = leptris_parse_string(xml, std::strlen(xml), NULL);
    char* out = leptris_xslt_apply_string(x, d);
    std::string r = out ? out : "(null)";
    leptris_free_string(out);
    leptris_document_free(d);
    if (r.compare(0, 14, "<?xml version=") == 0) {
        size_t nl = r.find('\n');
        r = nl == std::string::npos ? r : r.substr(nl + 1);
    }
    return r;
}

std::string sheet(const std::string& top, const std::string& body) {
    return std::string("<xsl:stylesheet ") + KXSL + " version='1.0'>" +
           "<xsl:output omit-xml-declaration='yes'/>" + top + body +
           "</xsl:stylesheet>";
}

TEST(XsltBaseUri, IncludeRelativeToStylesheetPath) {
    std::string dir = make_dir("inc");
    write_file(dir + "/mod.xsl", sheet("",
        "<xsl:template name='greet'><hi>from-mod</hi></xsl:template>"));
    write_file(dir + "/main.xsl", sheet("<xsl:include href='mod.xsl'/>",
        "<xsl:template match='/'><out><xsl:call-template name='greet'/>"
        "</out></xsl:template>"));
    LeptrisXslt x = leptris_xslt_parse_file((dir + "/main.xsl").c_str());
    EXPECT_EQ(apply_file(x, "<r/>"), "<out><hi>from-mod</hi></out>");
    leptris_xslt_free(x);
    std::remove((dir + "/main.xsl").c_str());
    std::remove((dir + "/mod.xsl").c_str());
    LEPT_BU_RMDIR(dir.c_str());
}

TEST(XsltBaseUri, ImportRelativeToStylesheetPath) {
    std::string dir = make_dir("imp");
    write_file(dir + "/lib.xsl", sheet("",
        "<xsl:template match='item'><li><xsl:value-of select='.'/></li>"
        "</xsl:template>"));
    write_file(dir + "/main.xsl", sheet("<xsl:import href='lib.xsl'/>",
        "<xsl:template match='/'><ul><xsl:apply-templates/></ul>"
        "</xsl:template>"));
    LeptrisXslt x = leptris_xslt_parse_file((dir + "/main.xsl").c_str());
    EXPECT_EQ(apply_file(x, "<r><item>a</item></r>"), "<ul><li>a</li></ul>");
    leptris_xslt_free(x);
    std::remove((dir + "/main.xsl").c_str());
    std::remove((dir + "/lib.xsl").c_str());
    LEPT_BU_RMDIR(dir.c_str());
}

TEST(XsltBaseUri, DocumentRelativeToStylesheetPath) {
    std::string dir = make_dir("doc");
    write_file(dir + "/data.xml", "<v>42</v>");
    write_file(dir + "/main.xsl", sheet("",
        "<xsl:template match='/'><out>"
        "<xsl:value-of select=\"document('data.xml')/v\"/>"
        "</out></xsl:template>"));
    LeptrisXslt x = leptris_xslt_parse_file((dir + "/main.xsl").c_str());
    EXPECT_EQ(apply_file(x, "<r/>"), "<out>42</out>");
    leptris_xslt_free(x);
    std::remove((dir + "/main.xsl").c_str());
    std::remove((dir + "/data.xml").c_str());
    LEPT_BU_RMDIR(dir.c_str());
}

TEST(XsltBaseUri, DocumentFileUriAndAbsolutePath) {
    std::string dir = make_dir("uri");
    write_file(dir + "/data.xml", "<v>7</v>");
    std::string abs = dir + "/data.xml";
    std::string main_path = dir + "/main.xsl";
    write_file(main_path, sheet("",
        "<xsl:template match='/'><out>"
        "<xsl:value-of select=\"document('file://" + abs + "')/v\"/>-"
        "<xsl:value-of select=\"document('" + abs + "')/v\"/>"
        "</out></xsl:template>"));
    LeptrisXslt x = leptris_xslt_parse_file(main_path.c_str());
    EXPECT_EQ(apply_file(x, "<r/>"), "<out>7-7</out>");
    leptris_xslt_free(x);
    std::remove(main_path.c_str());
    std::remove((dir + "/data.xml").c_str());
    LEPT_BU_RMDIR(dir.c_str());
}

TEST(XsltBaseUri, DocumentRelativeWithExplicitCompileBaseUri) {
    std::string dir = make_dir("ex");
    write_file(dir + "/data.xml", "<v>9</v>");
    std::string src = sheet("",
        "<xsl:template match='/'><out>"
        "<xsl:value-of select=\"document('data.xml')/v\"/>"
        "</out></xsl:template>");
    LeptrisXsltCompileOptions o;
    std::memset(&o, 0, sizeof o);
    o.struct_size = sizeof o;
    std::string base = dir + "/virtual.xsl";
    o.base_uri = base.c_str();
    LeptrisXslt x = leptris_xslt_parse_ex(src.c_str(), src.size(), &o);
    EXPECT_EQ(apply_file(x, "<r/>"), "<out>9</out>");
    leptris_xslt_free(x);
    std::remove((dir + "/data.xml").c_str());
    LEPT_BU_RMDIR(dir.c_str());
}

}  // namespace
