/* Streaming XSLT 3.0 slice S4 (#2684): streaming accumulators —
 * event-driven state machine, before/after snapshots, per-mode
 * use-accumulators, sequence-constructor rule bodies. */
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

std::string nodecl(const std::string& body) {
    return std::string("<xsl:output omit-xml-declaration='yes'/>") + body;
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
                        size_t cap_limit = 0, unsigned flags = 0,
                        size_t chunk = 0) {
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

/* accumulator-001 shape: a reset rule (chap) and an increment rule
 * (fig); the template for fig reads accumulator-before(). */
const char* kFigXml =
    "<book><chap><fig alt='A'/><fig alt='B'/></chap>"
    "<chap><fig alt='C'/></chap></book>";

std::string kFigSheet(const std::string& before_or_after) {
    return sheet30(nodecl(
        "<xsl:mode streamable='yes' on-no-match='shallow-skip' "
        "use-accumulators='figNr'/>"
        "<xsl:accumulator name='figNr' initial-value='0'>"
        "<xsl:accumulator-rule match='chap' select='0'/>"
        "<xsl:accumulator-rule match='fig' select='$value + 1'/>"
        "</xsl:accumulator>"
        "<xsl:template match='/'><figures>"
        "<xsl:apply-templates select='book/chap'/></figures></xsl:template>"
        "<xsl:template match='chap'><c>"
        "<xsl:apply-templates select='fig'/></c></xsl:template>"
        "<xsl:template match='fig'><f>"
        "<xsl:value-of select='accumulator-" + before_or_after +
        "(\"figNr\")'/>:<xsl:value-of select='@alt'/>"
        "</f></xsl:template>"));
}

TEST(XsltStreamAcc, BeforeSnapshotCountsStartRules) {
    std::string sheet = kFigSheet("before");
    StreamResult r = run_stream(sheet, kFigXml);
    ASSERT_EQ(r.st, LEPTRIS_OK) << r.err;
    EXPECT_EQ(r.out,
              "<figures><c><f>1:A</f><f>2:B</f></c>"
              "<c><f>1:C</f></c></figures>");
    EXPECT_EQ(r.out, tree_output(sheet, kFigXml));
}

/* accumulator-005 shape: the template streams the children with
 * xsl:apply-templates and then reads accumulator-after() — by then the
 * element's end event has passed the stream. */
const char* kPaXml =
    "<doc><fig id='a'><note>n1</note><note>n2</note></fig>"
    "<fig id='b'/></doc>";

std::string kPaSheet() {
    return sheet30(nodecl(
        "<xsl:mode streamable='yes' on-no-match='shallow-skip' "
        "use-accumulators='n'/>"
        "<xsl:accumulator name='n' initial-value='0'>"
        "<xsl:accumulator-rule match='fig' select='$value + 1'/>"
        "<xsl:accumulator-rule match='note' select='$value + 10'/>"
        "</xsl:accumulator>"
        "<xsl:template match='/'><out>"
        "<xsl:apply-templates select='doc/fig'/></out></xsl:template>"
        "<xsl:template match='fig'><pix>"
        "<b><xsl:value-of select=\"accumulator-before('n')\"/></b>"
        "<xsl:apply-templates/>"
        "<a><xsl:value-of select=\"accumulator-after('n')\"/></a>"
        "</pix></xsl:template>"));
}

TEST(XsltStreamAcc, AfterSnapshotPostDescent) {
    std::string sheet = kPaSheet();
    StreamResult r = run_stream(sheet, kPaXml);
    ASSERT_EQ(r.st, LEPTRIS_OK) << r.err;
    EXPECT_EQ(r.out,
              "<out><pix><b>1</b><a>21</a></pix>"
              "<pix><b>22</b><a>22</a></pix></out>");
    EXPECT_EQ(r.out, tree_output(sheet, kPaXml));
}

/* accumulator-015 shape: a rule matching a text node
 * (match="cost/text()") with xs:integer(.) on the text value. */
TEST(XsltStreamAcc, TextNodeRulesFire) {
    const char* xml =
        "<purchase-order><cost>3</cost><cost>4</cost></purchase-order>";
    std::string sheet = sheet30(nodecl(
        "<xsl:mode streamable='yes' on-no-match='shallow-skip' "
        "use-accumulators='item-cost'/>"
        "<xsl:accumulator name='item-cost' initial-value='0'>"
        "<xsl:accumulator-rule match='cost/text()' "
        "select='$value + xs:integer(.)'/>"
        "</xsl:accumulator>"
        "<xsl:template match='purchase-order'><Total>"
        "<xsl:for-each select='cost'/>"
        "<v><xsl:value-of select=\"accumulator-after('item-cost')\"/>"
        "</v></Total></xsl:template>"
        "<xsl:template match='/'><out>"
        "<xsl:apply-templates select='purchase-order'/></out></xsl:template>"));
    StreamResult r = run_stream(sheet, xml);
    ASSERT_EQ(r.st, LEPTRIS_OK) << r.err;
    EXPECT_EQ(r.out, "<out><Total><v>7</v></Total></out>");
    EXPECT_EQ(r.out, tree_output(sheet, xml));
}

/* The document node itself has start/end events: a rule matching "/"
 * fires at document start, so accumulator-before('/') and
 * accumulator-after('/') bracket the whole stream. */
TEST(XsltStreamAcc, DocumentNodeStartAndEndEvents) {
    const char* xml =
        "<book id='b'><fig id='1'/><fig id='2'/></book>";
    std::string sheet = sheet30(nodecl(
        "<xsl:mode streamable='yes' use-accumulators='total'/>"
        "<xsl:accumulator name='total' initial-value='0'>"
        "<xsl:accumulator-rule match='/' select='100'/>"
        "<xsl:accumulator-rule match='fig' select='$value + 1'/>"
        "</xsl:accumulator>"
        "<xsl:template match='/'><out>"
        "<b><xsl:value-of select=\"accumulator-before('total')\"/></b>"
        "<xsl:apply-templates select='book/fig'/>"
        "<a><xsl:value-of select=\"accumulator-after('total')\"/></a>"
        "</out></xsl:template>"
        "<xsl:template match='fig'><f id='{@id}'>"
        "<xsl:value-of select='@id'/></f></xsl:template>"));
    StreamResult r = run_stream(sheet, xml);
    ASSERT_EQ(r.st, LEPTRIS_OK) << r.err;
    EXPECT_EQ(r.out,
              "<out><b>100</b><f id=\"1\">1</f><f id=\"2\">2</f>"
              "<a>102</a></out>");
    EXPECT_EQ(r.out, tree_output(sheet, xml));
}

/* Per-mode use-accumulators (§18.2.2): a named mode lists only `a`;
 * accumulator-before('a') answers, accumulator-before('b') is XTDE3362. */
const char* kModeXml = "<doc><fig id='1'/><fig id='2'/></doc>";

std::string modeSheet(const char* acc_name) {
    return sheet30(nodecl(
        "<xsl:mode streamable='yes'/>"
        "<xsl:mode name='m' streamable='yes' use-accumulators='a'/>"
        "<xsl:accumulator name='a' initial-value='0'>"
        "<xsl:accumulator-rule match='fig' select='$value + 1'/>"
        "</xsl:accumulator>"
        "<xsl:accumulator name='b' initial-value='0'>"
        "<xsl:accumulator-rule match='fig' select='$value + 5'/>"
        "</xsl:accumulator>"
        "<xsl:template match='/'><out>"
        "<xsl:apply-templates select='doc/fig' mode='m'/></out></xsl:template>"
        "<xsl:template match='fig' mode='m'><r>"
        "<xsl:value-of select=\"accumulator-before('" +
        std::string(acc_name) + "')\"/></r></xsl:template>"));
}

TEST(XsltStreamAcc, NamedModeUseAccumulatorsAllowsListed) {
    std::string sheet = modeSheet("a");
    StreamResult r = run_stream(sheet, kModeXml);
    ASSERT_EQ(r.st, LEPTRIS_OK) << r.err;
    EXPECT_EQ(r.out, "<out><r>1</r><r>2</r></out>");
}

TEST(XsltStreamAcc, NamedModeUseAccumulatorsRejectsUnlistedWithXTDE3362) {
    std::string sheet = modeSheet("b");
    StreamResult r = run_stream(sheet, kModeXml);
    EXPECT_NE(r.st, LEPTRIS_OK);
    EXPECT_NE(r.err.find("XTDE3362"), std::string::npos) << r.err;
}

/* Unnamed mode with no use-accumulators declaration: every
 * accumulator-* call is inapplicable (§18.2.2). */
TEST(XsltStreamAcc, UnnamedModeWithoutUseAccumulatorsIsXTDE3362) {
    std::string sheet = sheet30(nodecl(
        "<xsl:mode streamable='yes'/>"
        "<xsl:accumulator name='a' initial-value='0'>"
        "<xsl:accumulator-rule match='fig' select='$value + 1'/>"
        "</xsl:accumulator>"
        "<xsl:template match='/'><out>"
        "<xsl:apply-templates select='doc/fig'/></out></xsl:template>"
        "<xsl:template match='fig'><r>"
        "<xsl:value-of select=\"accumulator-before('a')\"/></r>"
        "</xsl:template>"));
    StreamResult r = run_stream(sheet, kModeXml);
    EXPECT_NE(r.st, LEPTRIS_OK);
    EXPECT_NE(r.err.find("XTDE3362"), std::string::npos) << r.err;
}

TEST(XsltStreamAcc, UseAccumulatorsAll) {
    std::string sheet = sheet30(nodecl(
        "<xsl:mode streamable='yes' use-accumulators='#all'/>"
        "<xsl:accumulator name='a' initial-value='0'>"
        "<xsl:accumulator-rule match='fig' select='$value + 1'/>"
        "</xsl:accumulator>"
        "<xsl:template match='/'><out>"
        "<xsl:apply-templates select='doc/fig'/></out></xsl:template>"
        "<xsl:template match='fig'><r>"
        "<xsl:value-of select=\"accumulator-before('a')\"/></r>"
        "</xsl:template>"));
    StreamResult r = run_stream(sheet, kModeXml);
    ASSERT_EQ(r.st, LEPTRIS_OK) << r.err;
    EXPECT_EQ(r.out, "<out><r>1</r><r>2</r></out>");
}

TEST(XsltStreamAcc, UndeclaredAccumulatorIsXTDE3340) {
    std::string sheet = sheet30(nodecl(
        "<xsl:mode streamable='yes' use-accumulators='#all'/>"
        "<xsl:template match='/'><out>"
        "<xsl:apply-templates select='doc/fig'/></out></xsl:template>"
        "<xsl:template match='fig'><r>"
        "<xsl:value-of select=\"accumulator-before('nope')\"/></r>"
        "</xsl:template>"));
    StreamResult r = run_stream(sheet, kModeXml);
    EXPECT_NE(r.st, LEPTRIS_OK);
    EXPECT_NE(r.err.find("XTDE3340"), std::string::npos) << r.err;
}

/* accumulator-before(.) inside an xsl:for-each body: each iterated
 * live child frame carries its own snapshot. */
TEST(XsltStreamAcc, BeforeInForEachBody) {
    const char* xml = "<doc><fig id='1'/><fig id='2'/><fig id='3'/></doc>";
    std::string sheet = sheet30(nodecl(
        "<xsl:mode streamable='yes' on-no-match='shallow-skip' "
        "use-accumulators='n'/>"
        "<xsl:accumulator name='n' initial-value='0'>"
        "<xsl:accumulator-rule match='fig' select='$value + 1'/>"
        "</xsl:accumulator>"
        "<xsl:template match='/'><out>"
        "<xsl:for-each select='doc/fig'>"
        "<f><xsl:value-of select=\"accumulator-before('n')\"/></f>"
        "</xsl:for-each></out></xsl:template>"));
    StreamResult r = run_stream(sheet, xml);
    ASSERT_EQ(r.st, LEPTRIS_OK) << r.err;
    EXPECT_EQ(r.out, "<out><f>1</f><f>2</f><f>3</f></out>");
    EXPECT_EQ(r.out, tree_output(sheet, xml));
}

/* The end phase: accumulator-rule phase="end" fires at the element's
 * end event, after its children were folded. */
TEST(XsltStreamAcc, EndPhaseRuleFiresAtEndEvent) {
    const char* xml = "<doc><fig n='2'><sub/></fig></doc>";
    std::string sheet = sheet30(nodecl(
        "<xsl:mode streamable='yes' on-no-match='shallow-skip' "
        "use-accumulators='c'/>"
        "<xsl:accumulator name='c' initial-value='0'>"
        "<xsl:accumulator-rule match='fig' select='$value + 1'/>"
        "<xsl:accumulator-rule match='fig' phase='end' "
        "select='$value + number(@n)'/>"
        "</xsl:accumulator>"
        "<xsl:template match='/'><out>"
        "<xsl:apply-templates select='doc/fig'/></out></xsl:template>"
        "<xsl:template match='fig'><r>"
        "<b><xsl:value-of select=\"accumulator-before('c')\"/></b>"
        "<xsl:apply-templates/>"
        "<a><xsl:value-of select=\"accumulator-after('c')\"/></a>"
        "</r></xsl:template>"));
    StreamResult r = run_stream(sheet, xml);
    ASSERT_EQ(r.st, LEPTRIS_OK) << r.err;
    EXPECT_EQ(r.out, "<out><r><b>1</b><a>3</a></r></out>");
    EXPECT_EQ(r.out, tree_output(sheet, xml));
}

/* Sequence-constructor rule bodies (§18.2.4): xsl:sequence content. */
TEST(XsltStreamAcc, RuleBodySequenceConstructor) {
    const char* xml = "<doc><fig/><fig/></doc>";
    std::string sheet = sheet30(nodecl(
        "<xsl:mode streamable='yes' use-accumulators='cnt'/>"
        "<xsl:accumulator name='cnt' initial-value='0'>"
        "<xsl:accumulator-rule match='fig'>"
        "<xsl:sequence select='$value + 1'/>"
        "</xsl:accumulator-rule>"
        "</xsl:accumulator>"
        "<xsl:template match='/'><out>"
        "<xsl:apply-templates select='doc/fig'/></out></xsl:template>"
        "<xsl:template match='fig'><r>"
        "<xsl:value-of select=\"accumulator-before('cnt')\"/></r>"
        "</xsl:template>"));
    StreamResult r = run_stream(sheet, xml);
    ASSERT_EQ(r.st, LEPTRIS_OK) << r.err;
    EXPECT_EQ(r.out, "<out><r>1</r><r>2</r></out>");
}

/* initial-value as a sequence constructor. */
TEST(XsltStreamAcc, InitialValueSequenceConstructor) {
    const char* xml = "<doc><fig/><fig/></doc>";
    std::string sheet = sheet30(nodecl(
        "<xsl:mode streamable='yes' use-accumulators='cnt'/>"
        "<xsl:accumulator name='cnt'>"
        "<xsl:sequence select='10'/>"
        "<xsl:accumulator-rule match='fig' select='$value + 1'/>"
        "</xsl:accumulator>"
        "<xsl:template match='/'><out>"
        "<xsl:apply-templates select='doc/fig'/></out></xsl:template>"
        "<xsl:template match='fig'><r>"
        "<xsl:value-of select=\"accumulator-before('cnt')\"/></r>"
        "</xsl:template>"));
    StreamResult r = run_stream(sheet, xml);
    ASSERT_EQ(r.st, LEPTRIS_OK) << r.err;
    EXPECT_EQ(r.out, "<out><r>11</r><r>12</r></out>");
}

/* accumulator-after() on the streamed context node before its end event
 * (no child-consuming instruction yet): not streamable, XTSE3430. */
TEST(XsltStreamAcc, AfterBeforeEndEventIsXTSE3430) {
    std::string sheet = sheet30(nodecl(
        "<xsl:mode streamable='yes' use-accumulators='a'/>"
        "<xsl:accumulator name='a' initial-value='0'>"
        "<xsl:accumulator-rule match='fig' select='$value + 1'/>"
        "</xsl:accumulator>"
        "<xsl:template match='/'><out>"
        "<xsl:apply-templates select='doc/fig'/></out></xsl:template>"
        "<xsl:template match='fig'><r>"
        "<xsl:value-of select=\"accumulator-after('a')\"/></r>"
        "</xsl:template>"));
    StreamResult r = run_stream(sheet, kModeXml);
    EXPECT_NE(r.st, LEPTRIS_OK);
    EXPECT_NE(r.err.find("XTSE3430"), std::string::npos) << r.err;
}

/* A self-referencing accumulator rule is XTDE3400. */
TEST(XsltStreamAcc, SelfReferenceInRuleIsXTDE3400) {
    std::string sheet = sheet30(nodecl(
        "<xsl:mode streamable='yes' use-accumulators='a'/>"
        "<xsl:accumulator name='a' initial-value='0'>"
        "<xsl:accumulator-rule match='fig' "
        "select=\"$value + accumulator-before('a')\"/>"
        "</xsl:accumulator>"
        "<xsl:template match='/'><out>"
        "<xsl:apply-templates select='doc/fig'/></out></xsl:template>"
        "<xsl:template match='fig'><r>"
        "<xsl:value-of select=\"accumulator-before('a')\"/></r>"
        "</xsl:template>"));
    StreamResult r = run_stream(sheet, kModeXml);
    EXPECT_NE(r.st, LEPTRIS_OK);
    EXPECT_NE(r.err.find("XTDE3400"), std::string::npos) << r.err;
}

/* Chunked output with accumulators: small chunk + many records still
 * yields the full result and the before counter is monotonic. */
TEST(XsltStreamAcc, ManyRecordsWithSmallChunk) {
    std::string xml = "<doc>";
    for (int i = 1; i <= 40; i++) xml += "<fig id='" + std::to_string(i) + "'/>";
    xml += "</doc>";
    std::string sheet = sheet30(nodecl(
        "<xsl:mode streamable='yes' use-accumulators='a'/>"
        "<xsl:accumulator name='a' initial-value='0'>"
        "<xsl:accumulator-rule match='fig' select='$value + number(@id)'/>"
        "</xsl:accumulator>"
        "<xsl:template match='/'><out>"
        "<xsl:apply-templates select='doc/fig'/></out></xsl:template>"
        "<xsl:template match='fig'><r>"
        "<xsl:value-of select=\"accumulator-before('a')\"/></r>"
        "</xsl:template>"));
    StreamResult r = run_stream(sheet, xml, 0, 0, 16);
    ASSERT_EQ(r.st, LEPTRIS_OK) << r.err;
    /* before(fig_i) = 1 + 2 + ... + i */
    std::string expect = "<out>";
    long sum = 0;
    for (int i = 1; i <= 40; i++) {
        sum += i;
        expect += "<r>" + std::to_string(sum) + "</r>";
    }
    expect += "</out>";
    EXPECT_EQ(r.out, expect);
}

}  // namespace
