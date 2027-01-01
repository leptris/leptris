/* Streaming XSLT 3.0 slice S3 (#2684): the pull-event streamed walker
 * and chunked output sink (leptris_xslt_apply_stream / _file). */
#include <gtest/gtest.h>
#include <cstdio>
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

/* Stream output without an XML declaration (the sheets used in the
 * body-equality tests declare omit-xml-declaration="yes"). */
std::string nodecl(const std::string& body) {
    return std::string("<xsl:output omit-xml-declaration='yes'/>") + body;
}

struct Sink {
    std::string out;
    size_t calls = 0;
    size_t max_chunk = 0;
    size_t limit = (size_t)-1;   /* bytes accepted across all writes */
};

size_t sink_write(void* ud, const char* data, size_t len) {
    Sink* s = (Sink*)ud;
    s->calls++;
    if (len > s->max_chunk) s->max_chunk = len;
    size_t room = s->limit > s->out.size() ? s->limit - s->out.size() : 0;
    size_t take = len < room ? len : room;
    s->out.append(data, take);
    return take;
}

struct StreamResult {
    LeptrisStatus st;
    std::string out;
    std::string err;
    size_t calls = 0;
    size_t max_chunk = 0;
};

StreamResult run_stream(const std::string& sheet, const std::string& xml,
                        size_t chunk = 0, size_t cap_limit = 0,
                        unsigned flags = 0) {
    StreamResult r;
    r.st = LEPTRIS_ERROR_XPATH;
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    if (!x) {
        r.err = "compile failed";
        return r;
    }
    Sink sink;
    LeptrisXsltOutputStream os;
    os.write = sink_write;
    os.user_data = &sink;
    LeptrisXsltStreamOptions opts;
    memset(&opts, 0, sizeof(opts));
    opts.struct_size = sizeof(opts);
    opts.flags = flags;
    opts.output_chunk = chunk;
    opts.capture_limit = cap_limit;
    char err[512];
    err[0] = 0;
    r.st = leptris_xslt_apply_stream(x, xml.data(), xml.size(), &os, &opts,
                                     err, sizeof(err));
    leptris_xslt_free(x);
    r.out = sink.out;
    r.err = err;
    r.calls = sink.calls;
    r.max_chunk = sink.max_chunk;
    return r;
}

/* Tree-path serialization with the XML declaration line stripped. */
std::string tree_output(const std::string& sheet, const std::string& xml) {
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    if (!x) return "(compile-failed)";
    LeptrisDocument d = leptris_parse_string(xml.data(), xml.size(), nullptr);
    if (!d) {
        leptris_xslt_free(x);
        return "(parse-failed)";
    }
    char* out = leptris_xslt_apply_string(x, d);
    std::string r = out ? out : "(null)";
    leptris_free_string(out);
    leptris_document_free(d);
    leptris_xslt_free(x);
    const char* decl = "<?xml version=\"1.0\"?>";
    if (r.compare(0, strlen(decl), decl) == 0) {
        size_t rest = strlen(decl);
        if (rest < r.size() && r[rest] == '\n') rest++;
        r = r.substr(rest);
    }
    return r;
}

const char* kRecordsXml =
    "<records>"
    "<record id='1'><name>Alpha</name><price>5</price></record>"
    "<record id='2'><name>Beta</name><price>20</price></record>"
    "</records>";

std::string kRecordsSheet() {
    return sheet30(nodecl(
        "<xsl:mode streamable='yes'/>"
        "<xsl:template match='/'>"
        "<out><xsl:apply-templates select='records/record'/></out>"
        "</xsl:template>"
        "<xsl:template match='record'>"
        "<rec id='{@id}'><name><xsl:value-of select='name'/></name>"
        "<xsl:if test=\"price &gt; 10\"><hi/></xsl:if></rec>"
        "</xsl:template>"));
}

TEST(XsltStream, RootTemplateApplyTemplatesSelectsNestedRecords) {
    StreamResult r = run_stream(kRecordsSheet(), kRecordsXml);
    ASSERT_EQ(r.st, LEPTRIS_OK) << r.err;
    EXPECT_EQ(r.out,
              "<out><rec id=\"1\"><name>Alpha</name></rec>"
              "<rec id=\"2\"><name>Beta</name><hi/></rec></out>");
}

TEST(XsltStream, ByteEqualWithTreePathOnSmallDoc) {
    std::string sheet = kRecordsSheet();
    StreamResult r = run_stream(sheet, kRecordsXml);
    ASSERT_EQ(r.st, LEPTRIS_OK) << r.err;
    EXPECT_EQ(r.out, tree_output(sheet, kRecordsXml));
}

/* A pass-through template on the repeat-section wrapper (apply-templates
 * select=child) must stream its children without capturing the section:
 * with a capture_limit smaller than the section, the transform still
 * succeeds and every record is visited. */
TEST(XsltStream, PassThroughTemplateDoesNotCaptureTheSection) {
    std::string sheet = sheet30(nodecl(
        "<xsl:mode streamable='yes'/>"
        "<xsl:template match='/'>"
        "<out><xsl:apply-templates select='records/record'/></out>"
        "</xsl:template>"
        "<xsl:template match='record'>"
        "<r><xsl:value-of select='@id'/></r>"
        "</xsl:template>"));
    std::string xml = "<records>";
    for (int i = 1; i <= 200; i++)
        xml += "<record id='" + std::to_string(i) + "'><name>n</name></record>";
    xml += "</records>";
    StreamResult r = run_stream(sheet, xml, 0, 512);
    ASSERT_EQ(r.st, LEPTRIS_OK) << r.err;
    EXPECT_NE(r.out.find("<r>1</r>"), std::string::npos);
    EXPECT_NE(r.out.find("<r>200</r>"), std::string::npos);
}

TEST(XsltStream, ForEachOnLiveFrame) {
    std::string sheet = sheet30(nodecl(
        "<xsl:mode streamable='yes'/>"
        "<xsl:template match='/'>"
        "<out><xsl:for-each select='items/item'>"
        "<i k='{@k}'><xsl:value-of select='v'/></i>"
        "</xsl:for-each></out>"
        "</xsl:template>"));
    std::string xml =
        "<items><item k='a'><v>1</v></item><item k='b'><v>2</v></item></items>";
    StreamResult r = run_stream(sheet, xml);
    ASSERT_EQ(r.st, LEPTRIS_OK) << r.err;
    EXPECT_EQ(r.out, "<out><i k=\"a\">1</i><i k=\"b\">2</i></out>");
}

/* Built-in deep-copy (on-no-match="deep-copy") forwards the unmatched
 * element's event stream verbatim. */
TEST(XsltStream, BuiltinDeepCopyForwardsEvents) {
    std::string sheet = sheet30(nodecl(
        "<xsl:mode streamable='yes' on-no-match='deep-copy'/>"
        "<xsl:template match='/'>"
        "<out><xsl:apply-templates select='doc'/></out>"
        "</xsl:template>"));
    std::string xml =
        "<doc a='1'><x>t&amp;t</x><!--c--><y/></doc>";
    StreamResult r = run_stream(sheet, xml);
    ASSERT_EQ(r.st, LEPTRIS_OK) << r.err;
    EXPECT_EQ(r.out, "<out><doc a=\"1\"><x>t&amp;t</x><!--c--><y/></doc></out>");
}

TEST(XsltStream, BuiltinShallowCopyDispatchesChildren) {
    std::string sheet = sheet30(nodecl(
        "<xsl:mode streamable='yes' on-no-match='shallow-copy'/>"
        "<xsl:template match='/'>"
        "<out><xsl:apply-templates select='box'/></out>"
        "</xsl:template>"));
    StreamResult r = run_stream(sheet, "<box><p>hi</p>tail</box>");
    ASSERT_EQ(r.st, LEPTRIS_OK) << r.err;
    EXPECT_EQ(r.out, "<out><box><p>hi</p>tail</box></out>");
}

TEST(XsltStream, CopyOfCapturedSubtreeDeepCopies) {
    std::string sheet = sheet30(nodecl(
        "<xsl:mode streamable='yes'/>"
        "<xsl:template match='/'>"
        "<out><xsl:apply-templates select='items/item'/></out>"
        "</xsl:template>"
        "<xsl:template match='item'>"
        "<copy><xsl:copy-of select='.'/></copy>"
        "</xsl:template>"));
    StreamResult r = run_stream(
        sheet, "<items><item id='7'><b>bold</b><c>text</c></item></items>");
    ASSERT_EQ(r.st, LEPTRIS_OK) << r.err;
    EXPECT_EQ(r.out,
              "<out><copy><item id=\"7\"><b>bold</b><c>text</c></item>"
              "</copy></out>");
}

TEST(XsltStream, ChooseTextCommentPiAndVariables) {
    std::string sheet = sheet30(nodecl(
        "<xsl:mode streamable='yes'/>"
        "<xsl:template match='/'>"
        "<out><xsl:apply-templates select='item'/></out>"
        "</xsl:template>"
        "<xsl:template match='item'>"
        "<xsl:variable name='id' select='@id'/>"
        "<xsl:variable name='label' select=\"concat('item-', $id)\"/>"
        "<e id='{$label}'>"
        "<xsl:choose>"
        "<xsl:when test=\"@kind = 'a'\"><a><xsl:value-of select='name'/></a></xsl:when>"
        "<xsl:otherwise><b><xsl:value-of select='name'/></b></xsl:otherwise>"
        "</xsl:choose>"
        "<xsl:text>!</xsl:text>"
        "<xsl:comment>c <xsl:value-of select='@id'/></xsl:comment>"
        "<xsl:processing-instruction name='pi'>data</xsl:processing-instruction>"
        "</e>"
        "</xsl:template>"));
    std::string xml =
        "<root><item id='1' kind='a'><name>N1</name></item>"
        "<item id='2' kind='b'><name>N2</name></item></root>";
    /* The document element is <root>; match '/' applies templates to
     * select='item' relative to the document node: use root/item instead
     * in a separate variant. */
    std::string sheet2 = sheet30(nodecl(
        "<xsl:mode streamable='yes'/>"
        "<xsl:template match='/'>"
        "<out><xsl:apply-templates select='root/item'/></out>"
        "</xsl:template>"
        "<xsl:template match='item'>"
        "<xsl:variable name='id' select='@id'/>"
        "<xsl:variable name='label' select=\"concat('item-', $id)\"/>"
        "<e id='{$label}'>"
        "<xsl:choose>"
        "<xsl:when test=\"@kind = 'a'\"><a><xsl:value-of select='name'/></a></xsl:when>"
        "<xsl:otherwise><b><xsl:value-of select='name'/></b></xsl:otherwise>"
        "</xsl:choose>"
        "<xsl:text>!</xsl:text>"
        "<xsl:comment>c <xsl:value-of select='@id'/></xsl:comment>"
        "<xsl:processing-instruction name='pi'>data</xsl:processing-instruction>"
        "</e>"
        "</xsl:template>"));
    (void)sheet;
    StreamResult r = run_stream(sheet2, xml);
    ASSERT_EQ(r.st, LEPTRIS_OK) << r.err;
    EXPECT_EQ(r.out,
              "<out><e id=\"item-1\"><a>N1</a>!<!--c 1--><?pi data?></e>"
              "<e id=\"item-2\"><b>N2</b>!<!--c 2--><?pi data?></e></out>");
    EXPECT_EQ(r.out, tree_output(sheet2, xml));
}

TEST(XsltStream, NamedStreamableModeWithCurrentModeDefault) {
    std::string sheet = sheet30(nodecl(
        "<xsl:mode streamable='yes'/>"
        "<xsl:mode name='m' streamable='yes'/>"
        "<xsl:template match='/'>"
        "<out><xsl:apply-templates select='items' mode='m'/></out>"
        "</xsl:template>"
        "<xsl:template match='items' mode='m'>"
        "<list><xsl:apply-templates select='item'/></list>"
        "</xsl:template>"
        "<xsl:template match='item' mode='m'>"
        "<li><xsl:value-of select='.'/></li>"
        "</xsl:template>"));
    StreamResult r = run_stream(
        sheet, "<items><item>one</item><item>two</item></items>");
    ASSERT_EQ(r.st, LEPTRIS_OK) << r.err;
    EXPECT_EQ(r.out, "<out><list><li>one</li><li>two</li></list></out>");
}

/* A multi-step match pattern (records/record) is matched against the
 * shallow path window rebuilt from the streamed ancestor stack. */
TEST(XsltStream, MultiStepMatchPatternUsesAncestorPath) {
    std::string sheet = sheet30(nodecl(
        "<xsl:mode streamable='yes'/>"
        "<xsl:template match='/'>"
        "<out><xsl:apply-templates select='doc/records'/></out>"
        "</xsl:template>"
        "<xsl:template match='records/record'>"
        "<r><xsl:value-of select='@id'/></r>"
        "</xsl:template>"));
    StreamResult r = run_stream(
        sheet, "<doc><records><record id='1'/><record id='2'/></records></doc>");
    ASSERT_EQ(r.st, LEPTRIS_OK) << r.err;
    /* The unmatched <records> wrapper is handled by the 3.0 default
     * built-in rule (text-only-copy): its children are processed but
     * the element itself is not copied. */
    EXPECT_EQ(r.out, "<out><r>1</r><r>2</r></out>");
}

TEST(XsltStream, CaptureLimitExceededIsAnError) {
    std::string sheet = sheet30(nodecl(
        "<xsl:mode streamable='yes'/>"
        "<xsl:template match='/'>"
        "<out><xsl:apply-templates select='item'/></out>"
        "</xsl:template>"
        "<xsl:template match='item'>"
        "<i><xsl:value-of select='blob'/></i>"
        "</xsl:template>"));
    std::string xml = "<item><blob>";
    xml.append(2000, 'x');
    xml += "</blob></item>";
    StreamResult r = run_stream(sheet, xml, 0, 200);
    EXPECT_EQ(r.st, LEPTRIS_ERROR_NOT_SUPPORTED);
    EXPECT_NE(r.err.find("capture limit"), std::string::npos) << r.err;
}

TEST(XsltStream, OnNoMatchFailRaisesXTDE0500) {
    std::string sheet = sheet30(nodecl(
        "<xsl:mode streamable='yes' on-no-match='fail'/>"
        "<xsl:template match='/'>"
        "<out><xsl:apply-templates select='a'/></out>"
        "</xsl:template>"));
    StreamResult r = run_stream(sheet, "<a><b/></a>");
    EXPECT_EQ(r.st, LEPTRIS_ERROR_XPATH);
    EXPECT_NE(r.err.find("XTDE0500"), std::string::npos) << r.err;
}

TEST(XsltStream, RequireStreamableFlagRejectsNonStreamableSheet) {
    std::string sheet = sheet30(nodecl(
        "<xsl:template match='/'><out/></xsl:template>"));
    StreamResult r = run_stream(sheet, "<a/>", 0, 0, 1);
    EXPECT_EQ(r.st, LEPTRIS_ERROR_XPATH);
    EXPECT_NE(r.err.find("XTSE3430"), std::string::npos) << r.err;
}

TEST(XsltStream, MalformedSourceIsAParseError) {
    StreamResult r = run_stream(kRecordsSheet(), "<records><record></records>");
    EXPECT_EQ(r.st, LEPTRIS_ERROR_PARSE);
    EXPECT_FALSE(r.err.empty());
}

TEST(XsltStream, ShortSinkWriteFails) {
    LeptrisXslt x = leptris_xslt_parse(kRecordsSheet().c_str(),
                                       kRecordsSheet().size());
    ASSERT_NE(x, nullptr);
    Sink sink;
    sink.limit = 5;
    LeptrisXsltOutputStream os;
    os.write = sink_write;
    os.user_data = &sink;
    char err[256];
    err[0] = 0;
    LeptrisStatus st = leptris_xslt_apply_stream(
        x, kRecordsXml, strlen(kRecordsXml), &os, nullptr, err, sizeof(err));
    EXPECT_EQ(st, LEPTRIS_ERROR_IO);
    EXPECT_NE(std::string(err).find("sink"), std::string::npos) << err;
    leptris_xslt_free(x);
}

TEST(XsltStream, ChunkedOutputFlushesInBoundedChunks) {
    std::string sheet = kRecordsSheet();
    StreamResult r = run_stream(sheet, kRecordsXml, 8);
    ASSERT_EQ(r.st, LEPTRIS_OK) << r.err;
    EXPECT_GT(r.calls, 1u);
    /* chunks stay bounded by the threshold plus the one emission token
     * that crossed it ("Alpha") */
    EXPECT_LE(r.max_chunk, 16u);
    StreamResult full = run_stream(sheet, kRecordsXml);
    EXPECT_EQ(r.out, full.out);
}

TEST(XsltStream, DeclarationEmittedUnlessOmitted) {
    std::string sheet = sheet30(
        "<xsl:mode streamable='yes'/>"
        "<xsl:template match='/'><out><xsl:apply-templates select='records/record'/></out></xsl:template>"
        "<xsl:template match='record'><r><xsl:value-of select='@id'/></r></xsl:template>");
    StreamResult r = run_stream(sheet, kRecordsXml);
    ASSERT_EQ(r.st, LEPTRIS_OK) << r.err;
    EXPECT_EQ(r.out.rfind("<?xml version=\"1.0\"?>\n<out>", 0), 0u)
        << r.out.substr(0, 40);
}

TEST(XsltStream, EmptyElementBecomesSelfClosed) {
    std::string sheet = sheet30(nodecl(
        "<xsl:mode streamable='yes'/>"
        "<xsl:template match='/'>"
        "<out><xsl:apply-templates select='item'/></out>"
        "</xsl:template>"
        "<xsl:template match='item'>"
        "<e><xsl:if test='false()'><x/></xsl:if></e>"
        "</xsl:template>"));
    StreamResult r = run_stream(sheet, "<item/>");
    ASSERT_EQ(r.st, LEPTRIS_OK) << r.err;
    EXPECT_EQ(r.out, "<out><e/></out>");
}

TEST(XsltStream, AttributeEscapingMatchesTreePath) {
    std::string sheet = sheet30(nodecl(
        "<xsl:mode streamable='yes'/>"
        "<xsl:template match='/'>"
        "<out><xsl:apply-templates select='item'/></out>"
        "</xsl:template>"
        "<xsl:template match='item'>"
        "<i v='{@v}'><xsl:value-of select='.'/></i>"
        "</xsl:template>"));
    std::string xml = "<item v='a&amp;b&lt;c&quot;d&gt;e'/>";
    StreamResult r = run_stream(sheet, xml);
    ASSERT_EQ(r.st, LEPTRIS_OK) << r.err;
    EXPECT_EQ(r.out, tree_output(sheet, xml));
}

TEST(XsltStream, ApplyStreamFileReadsFromDisk) {
    const char* path = "leptris_stream_s3_input.xml";
    FILE* f = fopen(path, "wb");
    ASSERT_NE(f, nullptr);
    fwrite(kRecordsXml, 1, strlen(kRecordsXml), f);
    fclose(f);
    std::string sheet = kRecordsSheet();
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    ASSERT_NE(x, nullptr);
    Sink sink;
    LeptrisXsltOutputStream os;
    os.write = sink_write;
    os.user_data = &sink;
    char err[256];
    err[0] = 0;
    LeptrisStatus st = leptris_xslt_apply_stream_file(
        x, path, &os, nullptr, err, sizeof(err));
    leptris_xslt_free(x);
    std::remove(path);
    ASSERT_EQ(st, LEPTRIS_OK) << err;
    EXPECT_EQ(sink.out,
              "<out><rec id=\"1\"><name>Alpha</name></rec>"
              "<rec id=\"2\"><name>Beta</name><hi/></rec></out>");
}

TEST(XsltStream, MissingFileIsAnIoError) {
    std::string sheet = kRecordsSheet();
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    ASSERT_NE(x, nullptr);
    Sink sink;
    LeptrisXsltOutputStream os;
    os.write = sink_write;
    os.user_data = &sink;
    char err[256];
    err[0] = 0;
    LeptrisStatus st = leptris_xslt_apply_stream_file(
        x, "/nonexistent/leptris_stream_s3_missing.xml", &os, nullptr, err,
        sizeof(err));
    leptris_xslt_free(x);
    EXPECT_EQ(st, LEPTRIS_ERROR_IO);
    EXPECT_FALSE(std::string(err).empty());
}

/* 20 000 records: the walker visits every record, output accumulates
 * correctly, and the walk never needs a document-sized allocation
 * (records are captured one at a time and freed). */
TEST(XsltStream, LargeStreamCompletesWithBoundedWindows) {
    std::string sheet = sheet30(nodecl(
        "<xsl:mode streamable='yes'/>"
        "<xsl:template match='/'>"
        "<out><xsl:apply-templates select='records/record'/></out>"
        "</xsl:template>"
        "<xsl:template match='record'>"
        "<r id='{@id}'><xsl:value-of select='v'/></r>"
        "</xsl:template>"));
    std::string xml = "<records>";
    xml.reserve(20000 * 50);
    for (int i = 0; i < 20000; i++)
        xml += "<record id='" + std::to_string(i) + "'><v>" +
               std::to_string(i * 2) + "</v></record>";
    xml += "</records>";
    StreamResult r = run_stream(sheet, xml, 4096);
    ASSERT_EQ(r.st, LEPTRIS_OK) << r.err;
    EXPECT_NE(r.out.find("<r id=\"0\">0</r>"), std::string::npos)
        << r.out.substr(0, 200) << " (len " << r.out.size() << ")";
    EXPECT_NE(r.out.find("<r id=\"19999\">39998</r>"), std::string::npos)
        << r.out.substr(r.out.size() > 200 ? r.out.size() - 200 : 0);
    EXPECT_GT(r.calls, 1u);
}

}  // namespace
