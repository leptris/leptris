/* Streaming XSLT 3.0 slice S5 (#2684): serializer completeness over
 * the streaming output sink — html/text methods, indent, declaration
 * / standalone / encoding transcode, cdata-section-elements and
 * character maps. Byte-equality against the tree-path serializer is
 * asserted wherever the feature is streamable (the tree path's DOM
 * lookahead layout is the oracle for XML indent, html indent="no"). */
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
const char* KEURO = "\xE2\x82\xAC";   /* U+20AC in UTF-8 */
const char* KECC = "\xC3\xA9";        /* U+00E9 in UTF-8 */

std::string sheet30(const std::string& body) {
    return std::string("<xsl:stylesheet ") + KXSL +
           " version='3.0'>" + body + "</xsl:stylesheet>";
}

struct Sink {
    std::string out;
};

size_t sink_write(void* ud, const char* data, size_t len) {
    Sink* s = (Sink*)ud;
    s->out.append(data, len);
    return len;
}

struct StreamResult {
    LeptrisStatus st;
    std::string out;
    std::string err;
};

StreamResult run_stream(const std::string& sheet, const std::string& xml,
                        size_t chunk = 0, unsigned flags = 0) {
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
    char err[512];
    err[0] = 0;
    r.st = leptris_xslt_apply_stream(x, xml.data(), xml.size(), &os, &opts,
                                     err, sizeof(err));
    leptris_xslt_free(x);
    r.out = sink.out;
    r.err = err;
    return r;
}

/* Full tree-path serialization (declaration and trailing newline
 * included) — the byte-parity oracle. */
std::string tree_full(const std::string& sheet, const std::string& xml) {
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
    return r;
}

StreamResult run_ok(const std::string& sheet, const std::string& xml,
                    size_t chunk = 0) {
    StreamResult r = run_stream(sheet, xml, chunk);
    EXPECT_EQ(r.st, LEPTRIS_OK) << r.err;
    return r;
}

/* ---- html output method ---- */

TEST(XsltStreamSer, HtmlMethodVoidRawAndAttributeEscaping) {
    std::string sheet = sheet30(
        "<xsl:output method='html' indent='no'/>"
        "<xsl:template match='/'><div><br/><span></span>"
        "<img src='a b.png'/>"
        "<script>if (a &lt; b &amp;&amp; c) {}</script>"
        "<p title='t&#9;n&#10;q&quot;ap'>x &amp; y</p>"
        "<input disabled='disabled'/></div></xsl:template>");
    StreamResult r = run_ok(sheet, "<doc/>");
    EXPECT_EQ(r.out, tree_full(sheet, "<doc/>"));
    EXPECT_NE(r.out.find("<br>"), std::string::npos) << r.out;
    EXPECT_NE(r.out.find("<span></span>"), std::string::npos) << r.out;
    EXPECT_NE(r.out.find("<img src=\"a%20b.png\">"), std::string::npos)
        << r.out;
    EXPECT_NE(r.out.find("<script>if (a < b && c) {}</script>"),
              std::string::npos) << r.out;
    EXPECT_EQ(r.out.find("/>"), std::string::npos) << r.out;
    EXPECT_EQ(r.out.find("<?xml"), std::string::npos) << r.out;
}

TEST(XsltStreamSer, HtmlMethodCompactLayoutWithDefaultIndent) {
    std::string sheet = sheet30(
        "<xsl:output method='html'/>"
        "<xsl:template match='/'><html><head><title>T</title></head>"
        "<body><p>hi</p></body></html></xsl:template>");
    StreamResult r = run_ok(sheet, "<doc/>");
    /* streaming html layout is compact (no DOM lookahead): the same
     * semantics the tree serializer emits with indent="no", plus the
     * indenting final newline libxslt writes. */
    std::string compact = tree_full(sheet30(
        "<xsl:output method='html' indent='no'/>"
        "<xsl:template match='/'><html><head><title>T</title></head>"
        "<body><p>hi</p></body></html></xsl:template>"), "<doc/>");
    EXPECT_EQ(r.out, compact + "\n");
    EXPECT_EQ(r.out, "<html><head><meta charset=\"UTF-8\"><title>T</title>"
                     "</head><body><p>hi</p></body></html>\n");
}

TEST(XsltStreamSer, HtmlHeadMetaInjectionAuthorMetaWins) {
    std::string sheet = sheet30(
        "<xsl:output method='html' indent='no'/>"
        "<xsl:template match='/'><html><head>"
        "<meta charset='utf-8'/><title>T</title></head>"
        "<body><p>x &amp; y</p></body></html></xsl:template>");
    StreamResult r = run_ok(sheet, "<doc/>");
    EXPECT_EQ(r.out, tree_full(sheet, "<doc/>"));
    EXPECT_NE(r.out.find("<meta charset=\"utf-8\">"), std::string::npos)
        << r.out;
    EXPECT_EQ(r.out.find("charset=\"UTF-8\""), std::string::npos) << r.out;
}

TEST(XsltStreamSer, HtmlHeadMetaInjectionEmptyHead) {
    std::string sheet = sheet30(
        "<xsl:output method='html' indent='no'/>"
        "<xsl:template match='/'><html><head></head>"
        "<body><br/></body></html></xsl:template>");
    StreamResult r = run_ok(sheet, "<doc/>");
    EXPECT_EQ(r.out, tree_full(sheet, "<doc/>"));
    EXPECT_EQ(r.out,
              "<html><head><meta charset=\"UTF-8\"></head>"
              "<body><br></body></html>");
}

TEST(XsltStreamSer, HtmlPiFormAndComments) {
    std::string sheet = sheet30(
        "<xsl:output method='html' indent='no'/>"
        "<xsl:template match='/'><html><head></head><body>"
        "<xsl:processing-instruction name='pi'>d</xsl:processing-instruction>"
        "<xsl:comment>c</xsl:comment>"
        "<script>var x=1;</script><style>a &gt; b</style>"
        "</body></html></xsl:template>");
    StreamResult r = run_ok(sheet, "<doc/>");
    EXPECT_EQ(r.out, tree_full(sheet, "<doc/>"));
    EXPECT_NE(r.out.find("<?pi d>"), std::string::npos) << r.out;
    EXPECT_EQ(r.out.find("?>"), std::string::npos) << r.out;
    EXPECT_NE(r.out.find("<!--c-->"), std::string::npos) << r.out;
    EXPECT_NE(r.out.find("<script>var x=1;</script>"), std::string::npos)
        << r.out;
    EXPECT_NE(r.out.find("<style>a > b</style>"), std::string::npos)
        << r.out;
}

TEST(XsltStreamSer, HtmlMethodSniffedFromUnqualifiedHtmlRoot) {
    std::string sheet = sheet30(
        "<xsl:template match='/'><html><body><br/>"
        "<p>x</p></body></html></xsl:template>");
    StreamResult r = run_ok(sheet, "<doc/>");
    EXPECT_EQ(r.out, "<html><body><br><p>x</p></body></html>\n");
    EXPECT_EQ(r.out.find("<?xml"), std::string::npos) << r.out;
    /* an explicit method='xml' suppresses the sniff */
    std::string xmlsheet = sheet30(
        "<xsl:output method='xml'/>"
        "<xsl:template match='/'><html><body><br/></body></html>"
        "</xsl:template>");
    StreamResult x = run_ok(xmlsheet, "<doc/>");
    EXPECT_EQ(x.out, tree_full(xmlsheet, "<doc/>"));
    EXPECT_EQ(x.out.rfind("<?xml", 0), 0u) << x.out;
}

TEST(XsltStreamSer, HtmlDoctypeAndHtml5Version) {
    std::string sheet = sheet30(
        "<xsl:output method='html' indent='no' "
        "doctype-public='-//W3C//DTD HTML 4.01//EN' "
        "doctype-system='http://www.w3.org/TR/html4/strict.dtd'/>"
        "<xsl:template match='/'><html><body/></html></xsl:template>");
    StreamResult r = run_ok(sheet, "<doc/>");
    EXPECT_EQ(r.out, tree_full(sheet, "<doc/>"));
    EXPECT_EQ(r.out.rfind("<!DOCTYPE html PUBLIC \"-//W3C//DTD HTML 4.01//EN\" "
                          "\"http://www.w3.org/TR/html4/strict.dtd\">\n",
                          0u), 0u) << r.out;
    std::string h5 = sheet30(
        "<xsl:output method='html' version='5' indent='no'/>"
        "<xsl:template match='/'><html><body><p>x</p></body></html>"
        "</xsl:template>");
    StreamResult r5 = run_ok(h5, "<doc/>");
    EXPECT_EQ(r5.out,
              "<!DOCTYPE html>\n<html><body><p>x</p></body></html>");
}

/* ---- text output method ---- */

TEST(XsltStreamSer, TextMethodEmitsOnlyTextUnescaped) {
    std::string sheet = sheet30(
        "<xsl:output method='text'/>"
        "<xsl:template match='/'><out>Hello <b>x &lt; y</b>"
        "<xsl:comment>hidden</xsl:comment>"
        "<xsl:processing-instruction name='p'>hidden</xsl:processing-instruction>"
        "<xsl:apply-templates select='doc/item'/></out></xsl:template>"
        "<xsl:template match='item'><xsl:value-of select='.'/></xsl:template>");
    StreamResult r = run_ok(sheet, "<doc><item>one</item></doc>");
    EXPECT_EQ(r.out, "Hello x < yone");
    EXPECT_EQ(r.out.find("<b>"), std::string::npos) << r.out;
    EXPECT_EQ(r.out.find("</out>"), std::string::npos) << r.out;
    EXPECT_EQ(r.out.find("hidden"), std::string::npos) << r.out;
}

TEST(XsltStreamSer, TextMethodMatchesTreeOnTopLevelText) {
    std::string sheet = sheet30(
        "<xsl:output method='text'/>"
        "<xsl:template match='/'><xsl:text>Hello </xsl:text>"
        "<xsl:apply-templates select='doc/item'/>"
        "<xsl:text>&#10;</xsl:text></xsl:template>"
        "<xsl:template match='item'><xsl:value-of select='.'/></xsl:template>");
    StreamResult r = run_ok(sheet, "<doc><item>one</item></doc>");
    EXPECT_EQ(r.out, tree_full(sheet, "<doc><item>one</item></doc>"));
    EXPECT_EQ(r.out, "Hello one\n");
}

TEST(XsltStreamSer, TextMethodDoeRawAndNestedText) {
    std::string sheet = sheet30(
        "<xsl:output method='text'/>"
        "<xsl:template match='/'><out><a>A<b>B</b></a>"
        "<xsl:value-of select=\"'&lt;'\"/></out></xsl:template>");
    StreamResult r = run_ok(sheet, "<doc/>");
    /* every text node in document order, no escaping, no markup */
    EXPECT_EQ(r.out, "AB<");
}

/* ---- XML indent (adaptive streaming pretty-print) ---- */

TEST(XsltStreamSer, XmlIndentMatchesTreeOnElementOnlyContent) {
    std::string sheet = sheet30(
        "<xsl:output indent='yes'/>"
        "<xsl:template match='/'><out><a/><b><c>x</c></b>"
        "<d>text<e/>tail</d></out></xsl:template>");
    StreamResult r = run_ok(sheet, "<doc/>");
    EXPECT_EQ(r.out, tree_full(sheet, "<doc/>"));
    EXPECT_EQ(r.out,
              "<?xml version=\"1.0\"?>\n"
              "<out>\n"
              "  <a/>\n"
              "  <b>\n"
              "    <c>x</c>\n"
              "  </b>\n"
              "  <d>text<e/>tail</d>\n"
              "</out>\n");
}

TEST(XsltStreamSer, XmlIndentCommentsPiAndWhitespaceText) {
    std::string sheet = sheet30(
        "<xsl:output indent='yes'/>"
        "<xsl:template match='/'><out>"
        "<xsl:comment>c</xsl:comment>"
        "<xsl:processing-instruction name='pi'>data</xsl:processing-instruction>"
        "<a/><b>x</b></out></xsl:template>");
    StreamResult r = run_ok(sheet, "<doc/>");
    EXPECT_EQ(r.out, tree_full(sheet, "<doc/>"));
    EXPECT_EQ(r.out,
              "<?xml version=\"1.0\"?>\n"
              "<out>\n"
              "  <!--c-->\n"
              "  <?pi data?>\n"
              "  <a/>\n"
              "  <b>x</b>\n"
              "</out>\n");
    std::string ws = sheet30(
        "<xsl:output indent='yes'/>"
        "<xsl:template match='/'><out><a><xsl:text>  </xsl:text></a>"
        "<b><xsl:text> </xsl:text><c/></b></out></xsl:template>");
    StreamResult w = run_ok(ws, "<doc/>");
    EXPECT_EQ(w.out, tree_full(ws, "<doc/>"));
    EXPECT_EQ(w.out,
              "<?xml version=\"1.0\"?>\n"
              "<out>\n"
              "  <a>  </a>\n"
              "  <b> <c/></b>\n"
              "</out>\n");
}

TEST(XsltStreamSer, XmlIndentExplicitNoMatchesTree) {
    std::string sheet = sheet30(
        "<xsl:output indent='no'/>"
        "<xsl:template match='/'><out><a/><b><c>x</c></b></out>"
        "</xsl:template>");
    StreamResult r = run_ok(sheet, "<doc/>");
    EXPECT_EQ(r.out, tree_full(sheet, "<doc/>"));
    EXPECT_EQ(r.out, "<?xml version=\"1.0\"?>\n<out><a/><b><c>x</c></b></out>");
}

TEST(XsltStreamSer, XmlIndentChunkedEqualsWhole) {
    std::string sheet = sheet30(
        "<xsl:output indent='yes'/>"
        "<xsl:template match='/'><out><a/><b><c>x</c><d/></b>"
        "<e>t</e></out></xsl:template>");
    StreamResult full = run_ok(sheet, "<doc/>");
    StreamResult small = run_ok(sheet, "<doc/>", 3);
    EXPECT_EQ(small.out, full.out);
    EXPECT_EQ(small.out, tree_full(sheet, "<doc/>"));
}

/* ---- declaration / standalone / encoding ---- */

TEST(XsltStreamSer, OmitDeclarationAndStandalone) {
    std::string omit = sheet30(
        "<xsl:output omit-xml-declaration='yes'/>"
        "<xsl:template match='/'><out/></xsl:template>");
    StreamResult r = run_ok(omit, "<doc/>");
    EXPECT_EQ(r.out, "<out/>");
    EXPECT_EQ(r.out, tree_full(omit, "<doc/>"));
    std::string sa = sheet30(
        "<xsl:output standalone='no'/>"
        "<xsl:template match='/'><out/></xsl:template>");
    StreamResult s = run_ok(sa, "<doc/>");
    EXPECT_EQ(s.out, tree_full(sa, "<doc/>"));
    EXPECT_EQ(s.out, "<?xml version=\"1.0\" standalone=\"no\"?>\n<out/>");
    std::string sa8 = sheet30(
        "<xsl:output encoding='UTF-8' standalone='yes'/>"
        "<xsl:template match='/'><out/></xsl:template>");
    StreamResult s8 = run_ok(sa8, "<doc/>");
    EXPECT_EQ(s8.out, tree_full(sa8, "<doc/>"));
    EXPECT_EQ(s8.out,
              "<?xml version=\"1.0\" encoding=\"UTF-8\" "
              "standalone=\"yes\"?>\n<out/>");
}

TEST(XsltStreamSer, EncodingLatin1TranscodesAndDeclares) {
    std::string sheet = sheet30(
        "<xsl:output encoding='ISO-8859-1'/>"
        "<xsl:template match='/'><out a='caf" + std::string(KECC) + "'>caf" +
        KECC + "</out></xsl:template>");
    StreamResult r = run_ok(sheet, "<doc/>");
    EXPECT_EQ(r.out, tree_full(sheet, "<doc/>"));
    std::string want = "<?xml version=\"1.0\" encoding=\"ISO-8859-1\"?>\n"
                       "<out a=\"caf\xE9\">caf\xE9</out>";
    EXPECT_EQ(r.out, want);
    /* tiny chunks split the two-byte UTF-8 sequence across flushes */
    for (size_t chunk : {1u, 2u, 3u, 7u}) {
        StreamResult c = run_ok(sheet, "<doc/>", chunk);
        EXPECT_EQ(c.out, want) << "chunk=" << chunk;
    }
}

TEST(XsltStreamSer, EncodingUsAsciiNumericCharacterReferences) {
    std::string sheet = sheet30(
        "<xsl:output encoding='us-ascii'/>"
        "<xsl:template match='/'><out>caf" + std::string(KECC) + " " +
        KEURO + "</out></xsl:template>");
    StreamResult r = run_ok(sheet, "<doc/>");
    EXPECT_EQ(r.out, tree_full(sheet, "<doc/>"));
    std::string want = "<?xml version=\"1.0\" encoding=\"us-ascii\"?>\n"
                       "<out>caf&#233; &#8364;</out>";
    EXPECT_EQ(r.out, want);
    StreamResult c = run_ok(sheet, "<doc/>", 5);
    EXPECT_EQ(c.out, want);
}

TEST(XsltStreamSer, EncodingHtmlMethodTranscodesAndMetaNamesIt) {
    std::string sheet = sheet30(
        "<xsl:output method='html' indent='no' encoding='ISO-8859-1'/>"
        "<xsl:template match='/'><html><head></head><body>caf" +
        std::string(KECC) + "</body></html></xsl:template>");
    StreamResult r = run_ok(sheet, "<doc/>");
    EXPECT_EQ(r.out, tree_full(sheet, "<doc/>"));
    EXPECT_EQ(r.out,
              "<html><head><meta charset=\"ISO-8859-1\"></head>"
              "<body>caf\xE9</body></html>");
    StreamResult c = run_ok(sheet, "<doc/>", 2);
    EXPECT_EQ(c.out, r.out);
}

/* ---- cdata-section-elements ---- */

TEST(XsltStreamSer, CdataSectionElementsMatchTree) {
    std::string sheet = sheet30(
        "<xsl:output cdata-section-elements='code'/>"
        "<xsl:template match='/'><out>"
        "<code>a &lt; b &amp; c</code>"
        "<code><xsl:text>  </xsl:text></code>"
        "<x><code>t1</code><code><xsl:text>a]]&gt;b</xsl:text></code></x>"
        "<code>  x  </code></out></xsl:template>");
    StreamResult r = run_ok(sheet, "<doc/>");
    EXPECT_EQ(r.out, tree_full(sheet, "<doc/>"));
    EXPECT_NE(r.out.find("<code><![CDATA[a < b & c]]></code>"),
              std::string::npos) << r.out;
    EXPECT_NE(r.out.find("<code><![CDATA[  x  ]]></code>"),
              std::string::npos) << r.out;
    EXPECT_NE(r.out.find("<![CDATA[a]]]]><![CDATA[>b]]>"),
              std::string::npos) << r.out;
    for (size_t chunk : {1u, 4u, 9u}) {
        StreamResult c = run_ok(sheet, "<doc/>", chunk);
        EXPECT_EQ(c.out, r.out) << "chunk=" << chunk;
    }
}

TEST(XsltStreamSer, CdataSectionElementsWithIndentAndEncoding) {
    std::string sheet = sheet30(
        "<xsl:output cdata-section-elements='code' encoding='us-ascii'/>"
        "<xsl:template match='/'><out><code>caf" + std::string(KECC) +
        "</code></out></xsl:template>");
    StreamResult r = run_ok(sheet, "<doc/>");
    /* us-ascii escapes non-ASCII even inside CDATA (after serialization,
     * as the tree path transcodes the whole serialized result). */
    EXPECT_EQ(r.out, tree_full(sheet, "<doc/>"));
    EXPECT_NE(r.out.find("<code><![CDATA[caf&#233;]]></code>"),
              std::string::npos) << r.out;
}

/* ---- character maps ---- */

TEST(XsltStreamSer, CharacterMapsTextAndAttributesMatchTree) {
    std::string sheet = sheet30(
        "<xsl:output use-character-maps='m'/>"
        "<xsl:character-map name='m'>"
        "<xsl:output-character character='" + std::string(KEURO) +
        "' string='[EUR]'/>"
        "<xsl:output-character character='a' string='A'/>"
        "</xsl:character-map>"
        "<xsl:template match='/'><out a='a b'>a b caf" + std::string(KEURO) +
        "</out></xsl:template>");
    StreamResult r = run_ok(sheet, "<doc/>");
    EXPECT_EQ(r.out, tree_full(sheet, "<doc/>"));
    EXPECT_EQ(r.out,
              "<?xml version=\"1.0\"?>\n"
              "<out a=\"A b\">A b cAf[EUR]</out>");
    for (size_t chunk : {2u, 5u}) {
        StreamResult c = run_ok(sheet, "<doc/>", chunk);
        EXPECT_EQ(c.out, r.out) << "chunk=" << chunk;
    }
}

TEST(XsltStreamSer, CharacterMapSkipsCdataSections) {
    std::string sheet = sheet30(
        "<xsl:output cdata-section-elements='code' use-character-maps='m'/>"
        "<xsl:character-map name='m'>"
        "<xsl:output-character character='a' string='A'/>"
        "</xsl:character-map>"
        "<xsl:template match='/'><out><code>abc</code><x>abc</x>"
        "</out></xsl:template>");
    StreamResult r = run_ok(sheet, "<doc/>");
    EXPECT_EQ(r.out, tree_full(sheet, "<doc/>"));
    /* character maps apply to text and attribute values, never inside
     * a CDATA section (tree-path parity). */
    EXPECT_NE(r.out.find("<code><![CDATA[abc]]></code>"),
              std::string::npos) << r.out;
    EXPECT_NE(r.out.find("<x>Abc</x>"), std::string::npos) << r.out;
}

/* ---- doctype (xml method) ---- */

TEST(XsltStreamSer, XmlDoctypePublicSystemMatchesTree) {
    std::string sheet = sheet30(
        "<xsl:output doctype-system='sys.dtd' doctype-public='-//PUB//EN'/>"
        "<xsl:template match='/'><root><a/></root></xsl:template>");
    StreamResult r = run_ok(sheet, "<doc/>");
    EXPECT_EQ(r.out, tree_full(sheet, "<doc/>"));
    EXPECT_EQ(r.out,
              "<?xml version=\"1.0\"?>\n"
              "<!DOCTYPE root PUBLIC \"-//PUB//EN\" \"sys.dtd\">\n"
              "<root><a/></root>");
}

}  // namespace
