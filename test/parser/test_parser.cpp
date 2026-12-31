// test/parser/test_parser.cpp — Parser behavior specs.

#include <gtest/gtest.h>

#include "leptris.h"
#include "leptris/error.h"

#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace {

constexpr char kBasic[] = "<root><child>hello</child></root>";

/* #653: the WELL-FORMED shapes of the report all parse — a
 * self-closing element followed by text inside a nested parent is
 * fine. (The report's minimal repro adds a stray </y> after the
 * self-closed <y/> and is ill-formed — see the next spec.) */
TEST(ParseRegression, SelfClosingThenTextNested) {
    const char* cases[] = {
        "<r><y/>t</r>",
        "<r><a><x/></a><b/></r>",
        "<r><a/><b>t</b></r>",
        "<div><p><br/>hello</p></div>",
    };
    for (const char* xml : cases) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument d = leptris_parse_string(xml, strlen(xml), &st);
        EXPECT_NE(d, nullptr) << xml;
        if (d) leptris_document_free(d);
    }
}

/* #653 ground truth: <r><b><y/>t</y></b></r> is ILL-FORMED (the
 * self-closed <y/> leaves the trailing </y> unmatched) — libxml2
 * rejects it as a tag mismatch; so must we, in strict AND recover
 * (libxml2 --recover accepts and rc=0). */
TEST(ParseRegression, StrayCloseAfterSelfClosing) {
    const char xml[] = "<r><b><y/>t</y></b></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument d = leptris_parse_string(xml, strlen(xml), &st);
    EXPECT_EQ(d, nullptr);
    if (d) leptris_document_free(d);

    /* Recover must tolerate it like libxml2 --recover. */
    LeptrisParseOptions opts;
    memset(&opts, 0, sizeof(opts));
    opts.recover = 1;
    LeptrisDocument r = leptris_parse_string_ex(
        xml, strlen(xml), &opts, &st);
    EXPECT_NE(r, nullptr);
    if (r) leptris_document_free(r);
}

TEST(ParserBasics, RejectsUnclosedRoot) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string("<a>unclosed", 11, &st);
    EXPECT_EQ(doc, nullptr);
    EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);
}

TEST(ParserBasics, RejectsMismatchedTags) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string("<a><b></a></b>", 14, &st);
    EXPECT_EQ(doc, nullptr);
    EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);
}

TEST(ParserBasics, RejectsUnterminatedAttribute) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string("<a attr=\"unterminated", 21, &st);
    EXPECT_EQ(doc, nullptr);
    EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);
}

TEST(ParserBasics, PreservesEntitiesAsIs) {
    // The README documents that entity references are preserved as-is
    // (no expansion).  Unknown entities are accepted.
    const char xml[] = "<r>&foo; &amp; &lt;</r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    leptris_document_free(doc);
}

TEST(ParserBasics, PreservesUtf8MultibyteContent) {
    const char xml[] = "<r>café ☃ ñ 漢字</r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    leptris_document_free(doc);
}

/* Issue #626: non-ASCII ELEMENT NAMES must parse everywhere — the
 * chartype table carries UTF-8 statically, with no load-time
 * initializer that fails to run under some linkers (MSVC CI). */
TEST(ParserBasics, AcceptsUtf8ElementAndAttributeNames) {
    const char xml[] =
        "<!-- café -->\n<?target données?>\n"
        "<nom-élément attr=\"é\">crème<![CDATA[données]]></nom-élément>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr) << "status: " << (int)st;
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    EXPECT_STREQ(leptris_element_name(root), "nom-élément");
    EXPECT_STREQ(leptris_element_attribute(root, "attr"), "é");
    leptris_document_free(doc);
}

TEST(ParserBasics, ParsesAllNodeTypes) {
    const char xml[] =
        "<?xml version='1.0'?>"
        "<!-- c --><r><?pi data?>text<![CDATA[raw]]><child>kid</child></r>";

    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    EXPECT_STREQ(leptris_element_name(root), "r");

    leptris_document_free(doc);
}

// ---- Depth limit (TODO 07) -----------------------------------------------

// 256 is the default cap.  This test pins the contract.
constexpr int kDefaultMaxDepth = 256;

TEST(ParserDepthLimit, AcceptsNestingAtLimit) {
    std::string xml;
    for (int i = 0; i < kDefaultMaxDepth; i++) xml += "<a>";
    xml += 'x';
    for (int i = 0; i < kDefaultMaxDepth; i++) xml += "</a>";

    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr) << "depth " << kDefaultMaxDepth << " should succeed";
    EXPECT_EQ(st, LEPTRIS_OK);
    leptris_document_free(doc);
}

TEST(ParserDepthLimit, RejectsExcessiveNesting) {
    std::string xml;
    const int too_deep = kDefaultMaxDepth + 50;
    for (int i = 0; i < too_deep; i++) xml += "<a>";
    xml += 'x';
    for (int i = 0; i < too_deep; i++) xml += "</a>";

    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
    EXPECT_EQ(doc, nullptr) << "depth " << too_deep << " should be rejected";
    EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);
}

TEST(ParserLeaks, XmlDeclarationDoesNotLeak) {
    /* Regression for TODO 44: XML declaration + stylesheet PI +
     * entity declarations must not leak intermediate buffers. */
    const char xml[] =
        "<?xml version='1.0' encoding='UTF-8'?>"
        "<?xml-stylesheet href='x.xsl' type='text/xsl'?>"
        "<r attr='val'>text</r>";

    LeptrisStatus st;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    leptris_document_free(doc);
    /* Under leaks --atExit --: 0 bytes leaked. */
}

TEST(ParserStrictMode, DocumentScoped) {
    // Set thread-default lenient.
    leptris_set_strict_mode(0);
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string("<r/>", 4, &st);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(leptris_document_get_strict(doc), 0);

    // Override per-document.
    EXPECT_EQ(leptris_document_set_strict(doc, 1), LEPTRIS_OK);
    EXPECT_EQ(leptris_document_get_strict(doc), 1);

    // Thread-default is unchanged.
    EXPECT_EQ(leptris_get_strict_mode(), 0);

    leptris_document_free(doc);
}

TEST(ParserStrictMode, TwoDocumentsIndependent) {
    LeptrisStatus st;
    LeptrisDocument a = leptris_parse_string("<r/>", 4, &st);
    LeptrisDocument b = leptris_parse_string("<r/>", 4, &st);
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);

    leptris_document_set_strict(a, 1);
    EXPECT_EQ(leptris_document_get_strict(b), 0);  // b unaffected

    leptris_document_free(a);
    leptris_document_free(b);
}

// ---- Configurable depth limit (TODO 62) ---------------------------------

TEST(ParserConfigurableDepth, OverrideAllowsDeeperNesting) {
    leptris_set_max_depth(20);
    std::string xml;
    for (int i = 0; i < 18; i++) xml += "<a>";
    xml += 'x';
    for (int i = 0; i < 18; i++) xml += "</a>";

    LeptrisStatus st;
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
    EXPECT_NE(doc, nullptr);
    if (doc) leptris_document_free(doc);
    leptris_set_max_depth(0);
}

TEST(ParserConfigurableDepth, LowerCapRejectsShallowerNesting) {
    leptris_set_max_depth(5);
    std::string xml;
    for (int i = 0; i < 10; i++) xml += "<a>";
    xml += 'x';
    for (int i = 0; i < 10; i++) xml += "</a>";

    LeptrisStatus st;
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
    EXPECT_EQ(doc, nullptr);
    EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);
    leptris_set_max_depth(0);
}

/* leptris#1577: the open-tag guard honors the configured max depth
 * while the parser's depth stacks were fixed at DP_MAX_DEPTH (256) —
 * any document deeper than 256 under a raised cap wrote past the
 * stacks (layout-dependent state corruption). The stacks now size to
 * the cap; a 600-deep document must parse and walk cleanly. */
TEST(ParserConfigurableDepth, DeepDocumentUnderRaisedCap) {
    leptris_set_max_depth(1024);
    std::string xml;
    for (int i = 0; i < 600; i++) xml += "<d>";
    xml += 'x';
    for (int i = 0; i < 600; i++) xml += "</d>";

    LeptrisStatus st;
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);

    /* Walk to the spine bottom: 600 opens must survive intact. */
    int depth_seen = 0;
    LeptrisElement e = root;
    while (e) {
        depth_seen++;
        e = leptris_element_first_child_any(e);
    }
    EXPECT_EQ(depth_seen, 600);  /* the spine: 600 nested <d> */
    leptris_document_free(doc);
    leptris_set_max_depth(0);
}

TEST(ParserConfigurableDepth, GetReturnsEffectiveValue) {
    leptris_set_max_depth(0);
    EXPECT_EQ(leptris_get_max_depth(), 256);
    leptris_set_max_depth(1024);
    EXPECT_EQ(leptris_get_max_depth(), 1024);
    leptris_set_max_depth(0);
}

}  // namespace

TEST(ParseErrorPosition, ReportsLineAndColumn) {
    const char xml[] = "<a>\n  <b>\n</c>\n</a>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    EXPECT_EQ(doc, nullptr);

    int line = -1, column = -1;
    leptris_last_error_position(&line, &column);
    EXPECT_EQ(line, 3);
    EXPECT_EQ(column, 5);
    EXPECT_NE(leptris_last_error(), nullptr);

    /* NULL out-pointers are tolerated. */
    leptris_last_error_position(nullptr, nullptr);
}

TEST(ParseErrorPosition, EofFailureIsOnLastLine) {
    const char xml[] = "<r>\n<a/>\n</r";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    EXPECT_EQ(doc, nullptr);

    int line = -1, column = -1;
    leptris_last_error_position(&line, &column);
    EXPECT_EQ(line, 3);
    EXPECT_EQ(column, 4);
}

TEST(ParseOptions, AppliesDepthCapAndRestoresGlobal) {
    const char xml[] = "<a><b><c><d/></c></b></a>";
    int saved_depth = leptris_get_max_depth();

    LeptrisParseOptions o = {LEPTRIS_PARSE_DEFAULT, -1, 0};
    o.max_depth = 2;
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string_ex(xml, std::strlen(xml), &o, &st);
    EXPECT_EQ(doc, nullptr);
    EXPECT_NE(st, LEPTRIS_OK);
    /* The thread default is restored after the call. */
    EXPECT_EQ(leptris_get_max_depth(), saved_depth);
}

TEST(ParseOptions, DefaultsMatchPlainParse) {
    const char xml[] = "<a><b><c><d/></c></b></a>";
    LeptrisParseOptions o = {LEPTRIS_PARSE_DEFAULT, -1, 0};
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string_ex(xml, std::strlen(xml), &o, &st);
    EXPECT_NE(doc, nullptr);
    EXPECT_EQ(st, LEPTRIS_OK);
    leptris_document_free(doc);

    /* NULL options = same as leptris_parse_string. */
    doc = leptris_parse_string_ex(xml, std::strlen(xml), nullptr, &st);
    EXPECT_NE(doc, nullptr);
    leptris_document_free(doc);
}

TEST(ParseOptions, FlagsPassthrough) {
    const char xml[] = "<r>  <a/>  </r>";
    LeptrisParseOptions o = {LEPTRIS_PARSE_DEFAULT, -1, 0};
    o.flags = LEPTRIS_PARSE_DROP_WS_TEXT;
    LeptrisDocument doc = leptris_parse_string_ex(xml, std::strlen(xml), &o, nullptr);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    EXPECT_EQ(leptris_element_child_count(root), 1u);
    leptris_document_free(doc);
}

/* Issue #677: NOBLANKS drops whitespace-ONLY text nodes — the
 * boundary whitespace of NON-blank text is data and must survive
 * in the tree (libxml2 XML_PARSE_NOBLANKS parity). */
TEST(ParseOptions, DropWsKeepsNonBlankBoundaries) {
    LeptrisParseOptions o = {LEPTRIS_PARSE_DEFAULT, -1, 0};
    o.flags = LEPTRIS_PARSE_DROP_WS_TEXT;

    const char one[] = "<p> leading</p>";
    LeptrisDocument doc =
        leptris_parse_string_ex(one, std::strlen(one), &o, nullptr);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    LeptrisNodeRef t = leptris_node_first_child(leptris_element_as_node(root));
    ASSERT_NE(t, nullptr);
    EXPECT_STREQ(leptris_text_node_get_content(t), " leading");
    leptris_document_free(doc);

    const char two[] = "<p><b>b</b> after</p>";
    doc = leptris_parse_string_ex(two, std::strlen(two), &o, nullptr);
    ASSERT_NE(doc, nullptr);
    root = leptris_document_root(doc);
    LeptrisNodeRef b = leptris_node_first_child(leptris_element_as_node(root));
    LeptrisNodeRef after = leptris_node_next_sibling(b);
    ASSERT_NE(after, nullptr);
    EXPECT_STREQ(leptris_text_node_get_content(after), " after");
    leptris_document_free(doc);
}

/* Issue #606: DTD ATTLIST default attributes apply ONLY under
 * LEPTRIS_PARSE_DTDATTR (libxml2 XML_PARSE_DTDATTR opt-in parity —
 * W3C C14N ex 3.3's canonical form excludes them). */
TEST(ParseDtdAttr, DefaultsOptIn) {
    const char xml[] =
        "<!DOCTYPE doc [<!ATTLIST e9 attr CDATA \"default\">]>"
        "<doc><e9/></doc>";

    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    LeptrisElement e9 = (LeptrisElement)leptris_node_first_child(
        leptris_element_as_node(root));
    ASSERT_NE(e9, nullptr);
    EXPECT_EQ(leptris_element_attribute(e9, "attr"), nullptr)
        << "plain parse must not apply ATTLIST defaults";
    leptris_document_free(doc);

    doc = leptris_parse_string_flags(xml, std::strlen(xml),
                                     LEPTRIS_PARSE_DTDATTR, &st);
    ASSERT_NE(doc, nullptr);
    root = leptris_document_root(doc);
    e9 = (LeptrisElement)leptris_node_first_child(
        leptris_element_as_node(root));
    ASSERT_NE(e9, nullptr);
    EXPECT_STREQ(leptris_element_attribute(e9, "attr"), "default");
    leptris_document_free(doc);
}

/* Issue #576: attribute-value normalization (XML 1.0 §3.3.3). For a
 * CDATA attribute, each literal #x20/#xD/#xA/#x9 in the value is
 * replaced by a single #x20. Character references to whitespace
 * (&#9; &#xA; &#xD;) are exempt — they are not literal whitespace
 * at parse time and must survive expansion unnormalized. */
TEST(AttributeNormalization, LiteralWhitespaceBecomesSpace) {
    const char xml[] = "<root attr=\"value\twith\nwhitespace\r\"/>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    const char* v = leptris_element_attribute(root, "attr");
    ASSERT_NE(v, nullptr);
    EXPECT_STREQ(v, "value with whitespace ");
    leptris_document_free(doc);
}

TEST(AttributeNormalization, MixedRefAndLiteralKeepsRefLiteral) {
    /* a="&#9;<TAB>b" — the ref expands to a literal tab, the parsed
     * tab normalizes to a space. libxml2 returns "\t b". */
    const char xml[] = "<r a=\"&#9;\tb\"/>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    const char* v = leptris_element_attribute(root, "a");
    ASSERT_NE(v, nullptr);
    EXPECT_STREQ(v, "\t b");
    leptris_document_free(doc);
}

TEST(AttributeNormalization, CleanValuesStayZeroCopy) {
    const char xml[] = "<r a=\"plain\" b=\"with space\" c=\"&amp;\"/>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    EXPECT_STREQ(leptris_element_attribute(root, "a"), "plain");
    EXPECT_STREQ(leptris_element_attribute(root, "b"), "with space");
    leptris_document_free(doc);
}

/* The attr-value scan runs 16-byte SIMD chunks over the probe window
 * (2016-11-11 #1842 cut): the opposite quote character is ORDINARY
 * value data, and terminator positions must classify identically at
 * every offset across the chunk boundary (bytes 15/16 straddle the
 * SIMD→scalar-tail seam). Pins: opposite quote, boundary terminators,
 * flag bytes adjacent to the terminator, >48-byte memchr tail. */
namespace {
void expect_attr(const char* xml, const char* name, const char* want) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr) << xml;
    LeptrisElement root = leptris_document_root(doc);
    const char* v = leptris_element_attribute(root, name);
    ASSERT_NE(v, nullptr) << xml;
    EXPECT_STREQ(v, want) << xml;
    leptris_document_free(doc);
}
}  // namespace

TEST(AttributeValueScan, OppositeQuoteIsData) {
    expect_attr("<r a='it\"s ok'/>", "a", "it\"s ok");
    expect_attr("<r a=\"it's ok\"/>", "a", "it's ok");
    /* opposite quote inside the SIMD chunk AND at chunk edges */
    expect_attr("<r a='x\"xxxxxxxxxxxxxxxxxxx\"y'/>", "a",
                "x\"xxxxxxxxxxxxxxxxxxx\"y");
    expect_attr("<r a=\"xxxxxxxxxxxxxxxxxxx'y\"/>", "a",
                "xxxxxxxxxxxxxxxxxxx'y");
}

TEST(AttributeValueScan, TerminatorAtChunkBoundary) {
    /* 11 filler bytes put the terminator at value offset 11..17 —
     * spanning the 16-byte SIMD chunk end and the scalar tail. */
    for (int n = 8; n <= 18; n++) {
        char xml[128];
        std::snprintf(xml, sizeof(xml), "<r a='%0*d'/>", n, 0);
        char want[32];
        std::snprintf(want, sizeof(want), "%0*d", n, 0);
        expect_attr(xml, "a", want);
    }
}

TEST(AttributeValueScan, FlagByteJustBeforeTerminator) {
    /* #2537: a bare '&' in an attribute value is a well-formedness
     * error in strict mode (libxml2 rejects it), so the scan-parity
     * rows that put '&' just before the closing quote ride RECOVER.
     * #2548: RECOVER drops the malformed reference tail (libxml2
     * XML_PARSE_RECOVER: "EntityRef: expecting ';'"). */
    {
        struct { const char* xml; const char* want; } rows[] = {
            {"<r a='abc&'/>", "abc"},
            {"<r a='ab&\tc'/>", "ab c"},
        };
        for (const auto& row : rows) {
            LeptrisStatus st = LEPTRIS_OK;
            LeptrisDocument doc = leptris_parse_string_flags(
                row.xml, std::strlen(row.xml), LEPTRIS_PARSE_RECOVER, &st);
            ASSERT_NE(doc, nullptr) << row.xml;
            LeptrisElement root = leptris_document_root(doc);
            const char* v = leptris_element_attribute(root, "a");
            ASSERT_NE(v, nullptr) << row.xml;
            EXPECT_STREQ(v, row.want) << row.xml;
            leptris_document_free(doc);
        }
    }
    expect_attr("<r a='ab\tc'/>", "a", "ab c");
    expect_attr("<r a='&amp;tail'/>", "a", "&tail");
}

TEST(AttributeValueScan, LongValueMemchrTail) {
    char xml[512];
    std::snprintf(xml, sizeof(xml),
                  "<r a='%0200d&amp;end'/>", 0);
    char want[256];
    std::snprintf(want, sizeof(want), "%0200d&end", 0);
    expect_attr(xml, "a", want);
}

/* Issue #577: a PI in the epilog (after the document element) is
 * valid XML 1.0 — prolog and epilog both allow PIs. A dataless PI
 * additionally exposed a scan bug: the byte after the target name
 * is the closing '?', which the target's NUL-termination clobbered,
 * failing the whole parse. */
TEST(EpilogMisc, PiAfterRootParses) {
    const char xml[] = "<root/><?pi-after?>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(st, LEPTRIS_OK);
    ASSERT_EQ(leptris_document_pi_count(doc), 1u);
    EXPECT_STREQ(leptris_document_pi_target(doc, 0), "pi-after");
    EXPECT_STREQ(leptris_document_pi_data(doc, 0), "");
    leptris_document_free(doc);
}

TEST(EpilogMisc, PiAfterRootWithDataParses) {
    const char xml[] = "<r></r><?tail data=\"x\"?>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    ASSERT_EQ(leptris_document_pi_count(doc), 1u);
    EXPECT_STREQ(leptris_document_pi_target(doc, 0), "tail");
    EXPECT_STREQ(leptris_document_pi_data(doc, 0), "data=\"x\"");
    leptris_document_free(doc);
}

TEST(EpilogMisc, DatalessPiInsideTreeStillParses) {
    const char xml[] = "<r><child/><?ping?></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    leptris_document_free(doc);
}

/* Issue #578: comments in the epilog are valid XML 1.0 content.
 * They are parsed and retained (since #550) but were never exposed
 * through any public API, and serialization hoisted them into the
 * prolog — round-trips moved content across the root element. */
TEST(EpilogMisc, CommentAfterRootIsExposed) {
    const char xml[] = "<root/><!-- after -->";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(leptris_document_comment_count(doc), 1u);
    EXPECT_STREQ(leptris_document_comment_content(doc, 0), " after ");
    EXPECT_EQ(leptris_document_comment_content(doc, 1), nullptr);
    leptris_document_free(doc);
}

TEST(EpilogMisc, CommentChainsKeepDocumentOrder) {
    const char xml[] = "<!-- pre --><r/><!-- mid --><!-- last -->";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(leptris_document_comment_count(doc), 3u);
    EXPECT_STREQ(leptris_document_comment_content(doc, 0), " pre ");
    EXPECT_STREQ(leptris_document_comment_content(doc, 2), " last ");
    leptris_document_free(doc);
}

TEST(EpilogMisc, SerializeKeepsEpilogCommentAfterRoot) {
    const char xml[] = "<!-- pre --><root/><!-- after -->";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    char* out = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(out, nullptr);
    std::string s(out);
    size_t pre = s.find("<!-- pre -->");
    size_t root = s.find("<root/>");
    size_t post = s.find("<!-- after -->");
    ASSERT_NE(pre, std::string::npos);
    ASSERT_NE(root, std::string::npos);
    ASSERT_NE(post, std::string::npos);
    EXPECT_LT(pre, root);
    EXPECT_LT(root, post) << "epilog comment must serialize AFTER the root";
    leptris_free_string(out);
    leptris_document_free(doc);
}

/* Issue #550: parse -> serialize/xpath with NO intervening call, for
 * every parse path. The flat-path lazy-promote gap (v1.9.0) is gone —
 * these pin the contract so it cannot return: a freshly parsed,
 * valid document serializes and evaluates XPath immediately. */
TEST(FreshDocumentContract, SerializeImmediatelyAfterParse) {
    const char xml[] = "<r><a/></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    char* s = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(s, nullptr);
    EXPECT_STREQ(s, "<r><a/></r>");
    leptris_free_string(s);
    leptris_document_free(doc);
}

TEST(FreshDocumentContract, SerializeIntoSizingImmediately) {
    const char xml[] = "<r><a/></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    size_t need = 0;
    size_t n = leptris_document_serialize_into(doc, nullptr, 0, &need, nullptr);
    EXPECT_GT(n, 0u);
    /* return = buffer size (incl. NUL); out_len = string length */
    EXPECT_EQ(need + 1, n);
    /* And with options (the sizing-with-options variant from #550). */
    LeptrisSerializeOptions o = {2, 1, "UTF-8"};
    n = leptris_document_serialize_into(doc, nullptr, 0, &need, &o);
    EXPECT_GT(n, 0u);
    leptris_document_free(doc);
}

TEST(FreshDocumentContract, XpathImmediatelyAfterParse) {
    const char xml[] = "<r><a/></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisXPathResult r = leptris_xpath_eval(doc, nullptr, "count(//r)");
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(leptris_xpath_result_number(r), 1.0);
    leptris_xpath_result_free(r);
    leptris_document_free(doc);
}

TEST(FreshDocumentContract, InplacePathSameContract) {
    char buf[] = "<r a=\"1\"><a/></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string_inplace(buf, std::strlen(buf), &st);
    ASSERT_NE(doc, nullptr);
    char* s = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(s, nullptr);
    EXPECT_STREQ(s, "<r a=\"1\"><a/></r>");
    leptris_free_string(s);
    LeptrisXPathResult r = leptris_xpath_eval(doc, nullptr, "count(//a)");
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(leptris_xpath_result_number(r), 1.0);
    leptris_xpath_result_free(r);
    leptris_document_free(doc);
}

TEST(FreshDocumentContract, TruncatedLengthIsACleanParseError) {
    /* The #550 repro passed length 10 for an 11-byte document. The
     * contract: NULL document + LEPTRIS_ERROR_PARSE — never a
     * partially-built tree that later serializes to NULL/NaN. */
    const char xml[] = "<r><a/></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, 10, &st);
    EXPECT_EQ(doc, nullptr);
    EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);
}

// ---- #1200 part 2: recover diagnostics on the DOM parse -------

TEST(ParseDiag, DuplicateAttributeKeepsFirstAndReports) {
    /* libxml2/SAX-lane parity: recover-class diagnostic on the DOM
     * parse instead of silence. First definition wins (the digest's
     * first-wins semantics made official). #2545: this is the RECOVER
     * contract — the strict lane now rejects the duplicate as a
     * Unique Att Spec violation (WfcStrict2545.*). */
    const char xml[] =
        "<body lang=\"en\" xml:lang=\"en\" xml:lang=\"fr\"><div/></body>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string_flags(
        xml, strlen(xml), LEPTRIS_PARSE_RECOVER, &st);
    ASSERT_NE(doc, nullptr);

    EXPECT_EQ(leptris_document_parse_diag_count(doc), 1u);
    LeptrisDiagKind kind = (LeptrisDiagKind)-1;
    char msg[192] = {0};
    ASSERT_EQ(leptris_document_parse_diag(doc, 0, &kind, msg,
                                          sizeof(msg)), 1);
    EXPECT_EQ(kind, LEPTRIS_DIAG_RECOVER);
    EXPECT_STREQ(msg, "Attribute xml:lang redefined");

    /* First value survived; the duplicate never entered the list. */
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    EXPECT_EQ(leptris_element_attribute_count(root), 2u);
    EXPECT_STREQ(leptris_element_attribute(root, "xml:lang"), "en");
    leptris_document_free(doc);
}

TEST(ParseDiag, CleanDocumentHasNoDiags) {
    const char xml[] = "<body lang=\"en\" xml:lang=\"en\"><div/></body>";
    LeptrisDocument doc = leptris_parse_string(xml, strlen(xml), NULL);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(leptris_document_parse_diag_count(doc), 0u);
    LeptrisDiagKind kind;
    char msg[64];
    EXPECT_EQ(leptris_document_parse_diag(doc, 0, &kind, msg,
                                          sizeof(msg)), 0);
    EXPECT_EQ(leptris_document_parse_diag(NULL, 0, &kind, msg,
                                          sizeof(msg)), 0);
    EXPECT_EQ(leptris_document_parse_diag_count(NULL), 0u);
    leptris_document_free(doc);
}

/* ---- #2255 attr-shape fast path: the fall-back contract -------
 * The attrparse row's fast loop specializes NAMECHARS+ '=' quote
 * simple-value quote (space | element end) — no ':', no '&', no
 * literal tab/LF/CR, no whitespace around '='. ANY deviation must
 * abort mid-scan and produce byte-identical results through the
 * general path. These specs pin the contract on shapes the fast
 * loop must NOT claim (they pass on the pre-fast-path engine by
 * construction — they guard the abort, not the fast scan). */

TEST(AttrShapeFallback, ColonNameTakesGeneralPath) {
    /* prefixed attr between two fast-shaped attrs: the ns prefix
     * machinery (side cache + prefix materialization) must still
     * run, and the plain attrs around it must be untouched. */
    const char xml[] =
        "<e a=\"1\" xml:lang=\"en\" b=\"2\"/>";
    LeptrisDocument d = leptris_parse_string(xml, strlen(xml), NULL);
    ASSERT_NE(d, nullptr);
    LeptrisElement root = leptris_document_root(d);
    ASSERT_NE(root, nullptr);
    EXPECT_EQ(leptris_element_attribute_count(root), 3u);
    EXPECT_STREQ(leptris_element_attribute(root, "a"), "1");
    EXPECT_STREQ(leptris_element_attribute(root, "xml:lang"), "en");
    EXPECT_STREQ(leptris_element_attribute(root, "b"), "2");
    leptris_document_free(d);
}

TEST(AttrShapeFallback, EntityValueTakesGeneralPath) {
    /* '&' inside the value: entity routing must expand the plain
     * entity even though the attr sits between fast-shaped ones. */
    const char xml[] =
        "<e a=\"x&amp;y\" b=\"plain\" c=\"&lt;tag&gt;\"/>";
    LeptrisDocument d = leptris_parse_string(xml, strlen(xml), NULL);
    ASSERT_NE(d, nullptr);
    LeptrisElement root = leptris_document_root(d);
    ASSERT_NE(root, nullptr);
    EXPECT_EQ(leptris_element_attribute_count(root), 3u);
    EXPECT_STREQ(leptris_element_attribute(root, "a"), "x&y");
    EXPECT_STREQ(leptris_element_attribute(root, "b"), "plain");
    EXPECT_STREQ(leptris_element_attribute(root, "c"), "<tag>");
    leptris_document_free(d);
}

TEST(AttrShapeFallback, WsAroundEqualsTakesGeneralPath) {
    const char xml[] = "<e a = \"v\" b=\"w\"/>";
    LeptrisDocument d = leptris_parse_string(xml, strlen(xml), NULL);
    ASSERT_NE(d, nullptr);
    LeptrisElement root = leptris_document_root(d);
    ASSERT_NE(root, nullptr);
    EXPECT_EQ(leptris_element_attribute_count(root), 2u);
    EXPECT_STREQ(leptris_element_attribute(root, "a"), "v");
    EXPECT_STREQ(leptris_element_attribute(root, "b"), "w");
    leptris_document_free(d);
}

TEST(AttrShapeFallback, LiteralWsInValueNormalizes) {
    /* §3.3.3 (#576): literal tab in an attr value becomes a space;
     * the fast loop must hand the attr to the general path, which
     * owns the collapse. */
    const char xml[] = "<e a=\"x\ty\" b=\"w\"/>";
    LeptrisDocument d = leptris_parse_string(xml, strlen(xml), NULL);
    ASSERT_NE(d, nullptr);
    LeptrisElement root = leptris_document_root(d);
    ASSERT_NE(root, nullptr);
    EXPECT_EQ(leptris_element_attribute_count(root), 2u);
    EXPECT_STREQ(leptris_element_attribute(root, "a"), "x y");
    EXPECT_STREQ(leptris_element_attribute(root, "b"), "w");
    leptris_document_free(d);
}

TEST(AttrShapeFallback, XmlnsBetweenPlainAttrsStillWires) {
    /* namespace declarations get dedicated wiring (declaration list
     * + raw view); the fast loop must not swallow them. The plain
     * and prefixed attrs must stay queryable, and the declarations
     * must survive the round trip (the raw view keeps them). */
    const char xml[] =
        "<e xmlns=\"urn:def\" xmlns:p=\"urn:one\" p:a=\"1\" plain=\"2\"/>";
    LeptrisDocument d = leptris_parse_string(xml, strlen(xml), NULL);
    ASSERT_NE(d, nullptr);
    LeptrisElement root = leptris_document_root(d);
    ASSERT_NE(root, nullptr);
    EXPECT_STREQ(leptris_element_attribute(root, "p:a"), "1");
    EXPECT_STREQ(leptris_element_attribute(root, "plain"), "2");
    char* out = leptris_document_serialize(d, NULL);
    ASSERT_NE(out, nullptr);
    EXPECT_NE(strstr(out, "xmlns=\"urn:def\""), nullptr) << out;
    EXPECT_NE(strstr(out, "xmlns:p=\"urn:one\""), nullptr) << out;
    EXPECT_NE(strstr(out, "p:a=\"1\""), nullptr) << out;
    EXPECT_NE(strstr(out, "plain=\"2\""), nullptr) << out;
    leptris_free_string(out);
    leptris_document_free(d);
}

TEST(AttrShapeFallback, DuplicateAmongFastAttrsKeepsFirstWithDiag) {
    /* the dup table must see fast-path attrs exactly as it sees
     * general-path ones: first wins, the dup never enters the
     * chain, the RECOVER diag names it. (#2545: RECOVER lane — the
     * strict lane rejects the duplicate instead.) */
    const char xml[] = "<e a=\"1\" a=\"2\" b=\"3\"/>";
    LeptrisDocument d = leptris_parse_string_flags(
        xml, strlen(xml), LEPTRIS_PARSE_RECOVER, NULL);
    ASSERT_NE(d, nullptr);
    LeptrisElement root = leptris_document_root(d);
    ASSERT_NE(root, nullptr);
    EXPECT_EQ(leptris_element_attribute_count(root), 2u);
    EXPECT_STREQ(leptris_element_attribute(root, "a"), "1");
    EXPECT_STREQ(leptris_element_attribute(root, "b"), "3");
    EXPECT_EQ(leptris_document_parse_diag_count(d), 1u);
    LeptrisDiagKind kind = (LeptrisDiagKind)-1;
    char msg[192] = {0};
    ASSERT_EQ(leptris_document_parse_diag(d, 0, &kind, msg,
                                          sizeof(msg)), 1);
    EXPECT_EQ(kind, LEPTRIS_DIAG_RECOVER);
    EXPECT_STREQ(msg, "Attribute a redefined");
    leptris_document_free(d);
}

TEST(AttrShapeFallback, QuoteAndShapeVariantsStayIdentical) {
    /* single quotes, empty values, the other quote inside the
     * value, UTF-8 high bytes — shapes the fast loop either claims
     * natively or must abort on; both routes must agree with the
     * pre-fast-path verdicts. */
    const char* cases[] = {
        "<e a='sq' b=\"dq\"/>",
        "<e a=\"\" b=\"x\"/>",
        "<e a=\"it's\" b='say \"hi\"'/>",
        "<e a=\"v\xc3\xa9\" b=\"w\"/>",
        "<e a=\"1\" b = 'spaced' c=\"3\"/>",
        "<r><e a=\"1\" b=\"2\"/>tail<e c='3' d=\"4\"/></r>",
    };
    for (const char* xml : cases) {
        LeptrisDocument d = leptris_parse_string(xml, strlen(xml), NULL);
        ASSERT_NE(d, nullptr) << xml;
        char* out = leptris_document_serialize(d, NULL);
        ASSERT_NE(out, nullptr) << xml;
        /* round-trip keeps every attribute (the serializer re-quotes
         * uniformly, so byte identity with the input is NOT the
         * contract — presence of each name is). */
        EXPECT_NE(strstr(out, "a="), nullptr) << xml;
        leptris_free_string(out);
        leptris_document_free(d);
    }
}

TEST(AttrShapeFallback, TwinsShapedDocValuesSurvive) {
    /* the #2255 scoreboard shape itself: 100 elements x 50 fast-
     * shaped attrs. Every attr rides the fast loop; values and
     * counts must come out exactly as generated. */
    std::string xml = "<r>";
    for (int e = 0; e < 100; e++) {
        xml += "<e";
        for (int a = 0; a < 50; a++) {
            xml += " a" + std::to_string(a) + "=\"v" +
                   std::to_string(a) + "\"";
        }
        xml += "/>";
    }
    xml += "</r>";
    LeptrisDocument d = leptris_parse_string(
        xml.data(), xml.size(), NULL);
    ASSERT_NE(d, nullptr);
    LeptrisElement root = leptris_document_root(d);
    ASSERT_NE(root, nullptr);
    /* spot-check first/middle/last attrs on every element */
    LeptrisElement e = leptris_element_first_child_any(root);
    ASSERT_NE(e, nullptr);
    for (int i = 0; i < 100; i++) {
        ASSERT_NE(e, nullptr) << "element " << i;
        EXPECT_EQ(leptris_element_attribute_count(e), 50u) << i;
        EXPECT_STREQ(leptris_element_attribute(e, "a0"), "v0") << i;
        EXPECT_STREQ(leptris_element_attribute(e, "a25"), "v25") << i;
        EXPECT_STREQ(leptris_element_attribute(e, "a49"), "v49") << i;
        e = leptris_element_next_sibling_any(e);
    }
    EXPECT_EQ(e, nullptr);
    leptris_document_free(d);
}


/* The internal-subset extraction scan must be quote- and comment-
 * aware: ']' inside a quoted entity value ("[a-z]") or inside a
 * comment does NOT close the subset. A bare first-']' scan truncated
 * the subset mid-declaration and the tail parsed as document content
 * ("malformed input") - seen on LanguageTool's grammar.xml. */
TEST(ParseDoctype, SubsetBracketInsideQuotesAndComments) {
    const char* cases[] = {
        "<!DOCTYPE r [<!ENTITY x \"[a-z]\">]><r/>",
        "<!DOCTYPE r [<!ENTITY x \"]\">]><r/>",
        "<!DOCTYPE r [<!ENTITY x \"worryin[g']\">]><r/>",
        "<!DOCTYPE r [<!-- comment ] here --><!ENTITY x \"v\">]><r/>",
        "<!DOCTYPE r [<!ENTITY m \"a<b and ] and <!-- both\">]><r/>",
    };
    for (const char* xml : cases) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument d = leptris_parse_string(xml, strlen(xml), &st);
        ASSERT_NE(d, nullptr) << xml;
        LeptrisElement root = leptris_document_root(d);
        ASSERT_NE(root, nullptr);
        leptris_document_free(d);
    }
}

/* Nightly-fuzz find (2026-10-09, artifact crash-0a24082b): a text
 * run beginning with NUL bytes collapsed to the EMPTY sentinel —
 * the content pointer read as "" while content_len kept the run's
 * length, so serialize_text_internal walked past the 1-byte global
 * (ASAN global-buffer-overflow). The setter is length-aware now:
 * NUL-leading runs keep a real pointer and serialize verbatim. */
TEST(ParseNulTextRun, NulLeadingRunSerializesVerbatim) {
    /* between </item> and <item>: eight NULs, newline, two spaces */
    const char xml[] =
        "<?xml version=\"1.0\"?>\n<r>\n  <item id=\"1\">Hello</item>"
        "\0\0\0\0\0\0\0\0\n  <item id=\"2\">World</item>\n</r>\n";
    size_t len = sizeof(xml) - 1;
    LeptrisStatus st = LEPTRIS_OK;
    /* Through the ENGINE lane (leptris_parse_string_flags — the fuzz
     * harness's own entry, leptris_parse_string_ex): the engine keeps a
     * NUL-bearing text run as data, which is what this pin is about.
     * The encoding entries (leptris_parse_string and friends) name a
     * NUL byte in an 8-bit document at their detect stage and reject
     * it (#2293) — see test_error_channel.cpp. */
    LeptrisDocument d =
        leptris_parse_string_flags(xml, len, LEPTRIS_PARSE_DEFAULT, &st);
    ASSERT_NE(d, nullptr) << leptris_last_error();
    ASSERT_EQ(st, LEPTRIS_OK);

    char* out = leptris_document_serialize(d, NULL);
    ASSERT_NE(out, nullptr);
    /* "Hello</item>" precedes every NUL, so strstr anchors safely;
     * the run that follows must be the verbatim eight NULs + "\n  ". */
    const char* hello = strstr(out, "Hello</item>");
    ASSERT_NE(hello, nullptr);
    static const char needle[] =
        "\0\0\0\0\0\0\0\0\n  <item id=\"2\"";
    EXPECT_EQ(memcmp(hello + strlen("Hello</item>"), needle,
                     sizeof(needle) - 1),
              0)
        << "NUL-leading run not serialized verbatim";
    leptris_free_string(out);
    leptris_document_free(d);
}

/* Nightly-fuzz leak-75e0ee81: a duplicate-attribute RECOVER diag
 * (heap-realloc'd by leptris_diag_emit) emitted before an eventual
 * parse failure leaked — the dp fail path freed the line-break
 * table but not the diag array. Leak visibility is the Linux CI
 * ASAN job's (macOS cannot run LSan); this spec pins both paths:
 * the failing parse (fail-path teardown) and the recovered parse
 * (document_free owns the diags). */
TEST(ParseDiagTeardown, DuplicateAttrDiagBeforeFailureAndRecovery) {
    LeptrisStatus st = LEPTRIS_OK;
    /* RECOVER: duplicate attribute (RECOVER diag) then malformed tag
     * tail — the eventual failure still frees the diag array it
     * allocated (the nightly-fuzz leak). */
    const char bad[] = "<r a=\"1\" a=\"2\"<<<<";
    EXPECT_EQ(leptris_parse_string_flags(bad, strlen(bad),
                                         LEPTRIS_PARSE_RECOVER, &st),
              nullptr);
    EXPECT_NE(st, LEPTRIS_OK);

    /* RECOVER: duplicate attribute, well-formed rest: the doc owns
     * the diag. */
    const char ok[] = "<r a=\"1\" a=\"2\"/>";
    LeptrisDocument d = leptris_parse_string_flags(
        ok, strlen(ok), LEPTRIS_PARSE_RECOVER, &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_document_parse_diag_count(d), 1u);
    leptris_document_free(d);

    /* #2545: strict rejects the duplicate attribute outright. */
    LeptrisDocument s = leptris_parse_string(ok, strlen(ok), &st);
    EXPECT_EQ(s, nullptr);
    EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);
}

/* Nightly-fuzz crash-aac3c9bb: the fast-path "<?xml" probe bounded
 * against the ABSOLUTE length while indexing from the first
 * non-whitespace offset — "     <?xm" (9 bytes, i=5) read d[i+4]
 * one byte past the caller's buffer. The probe must bound against
 * the remaining span. */
TEST(ParseFastPath, XmlDeclProbeStaysInBoundsAfterLeadingWhitespace) {
    /* exact 9-byte heap buffer, fuzzer-shaped: a string literal's
     * terminator would land the probe's read in bounds, and stack
     * slots pad to 32 bytes (ASAN cannot see intra-object reads) */
    const char shape[] = {' ', ' ', ' ', ' ', ' ', '<', '?', 'x', 'm'};
    char* xml = (char*)malloc(sizeof(shape));
    ASSERT_NE(xml, nullptr);
    memcpy(xml, shape, sizeof(shape));
    LeptrisStatus st = LEPTRIS_OK;
    EXPECT_EQ(leptris_parse_string(xml, sizeof(shape), &st), nullptr);
    EXPECT_NE(st, LEPTRIS_OK);
    free(xml);
}

/* Nightly-fuzz leak-e3246602: a DOCTYPE internal subset with a
 * DEFAULT attribute declaration grows the DTD model's heap
 * default_decls array — and a subsequent parse failure never
 * transferred p.dtd to the document, so the fail teardown missed
 * it. Pins both paths; leak visibility is the Linux CI ASAN job. */
TEST(ParseFailTeardown, DtdModelBeforeFailureAndRecovery) {
    LeptrisStatus st = LEPTRIS_OK;
    const char bad[] =
        "<!DOCTYPE r [<!ATTLIST r a CDATA \"x\">]><r><";
    EXPECT_EQ(leptris_parse_string(bad, strlen(bad), &st), nullptr);
    EXPECT_NE(st, LEPTRIS_OK);

    const char ok[] =
        "<!DOCTYPE r [<!ATTLIST r a CDATA \"x\">]><r/>";
    LeptrisDocument d = leptris_parse_string(ok, strlen(ok), &st);
    ASSERT_NE(d, nullptr);
    leptris_document_free(d);
}

/* Nightly-fuzz leak-168da36a: a second <!DOCTYPE re-entered
 * dp_parse_doctype with the first model still in hand —
 * "dtd = parsed" orphaned it (its realloc'd default_decls array
 * leaked). The strict lane rejects the duplicate (#2537, XML 1.0
 * §2.8); the recover lane stays lenient, so the FIRST model wins
 * and the replacement is freed. Observable: the first subset's
 * entities keep expanding. */
TEST(ParseDoctype, SecondDoctypeKeepsFirstModel) {
    const char xml[] =
        "<!DOCTYPE a [<!ENTITY e \"first\">"
        "<!ATTLIST a x CDATA \"d1\">]>"
        "<!DOCTYPE a [<!ENTITY e \"second\">]>"
        "<a>&e;</a>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument d = leptris_parse_string_flags(
        xml, strlen(xml), LEPTRIS_PARSE_RECOVER, &st);
    ASSERT_NE(d, nullptr);
    LeptrisElement root = leptris_document_root(d);
    ASSERT_NE(root, nullptr);
    const char* text = leptris_element_text(root);
    ASSERT_NE(text, nullptr);
    EXPECT_STREQ(text, "first");
    leptris_document_free(d);
}

/* #2547: the strict lane validates the XML 1.0 §2.8 doctypedecl grammar
 * and the §3.2–§3.4 internal-subset markup declarations. Every listed
 * malformed shape parsed cleanly before; libxml2 rejects them all. */
TEST(ParseDoctype, StrictRejectsMalformedDoctypeAndSubsetSyntax) {
    const char* cases[] = {
        /* missing whitespace after ELEMENT */
        "<!DOCTYPE r [<!ELEMENTITY nbsp \"&#160;\">]><r/>",
        /* missing whitespace after the element name */
        "<!DOCTYPE r [<!ELEMENT r&e; ANY>]><r/>",
        /* malformed ATTLIST: missing whitespace after the attribute name */
        "<!DOCTYPE r [<!ATTLIST r a9CDATA<a b='1'> \"dv\">]><r/>",
        /* newline inside the ENTITY keyword */
        "<!DOCTYPE r [<!ENTIT\nY e \"E\">]><r/>",
        /* missing whitespace between the SystemLiteral and PUBLIC */
        "<!DOCTYPE r \"-//X//Y\"PUBLIC \"-//X//Y\" \"r.dtd\"><r/>",
        /* unterminated entity value */
        "<!DOCTYPE r [<!ENTITY mdash \"cus\"om\">]><r/>",
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        const char* xml = cases[i];
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument d = leptris_parse_string(xml, std::strlen(xml), &st);
        EXPECT_EQ(d, nullptr) << xml;
        EXPECT_EQ(st, LEPTRIS_ERROR_PARSE) << xml;
        if (d) leptris_document_free(d);
        const char* err = leptris_last_error();
        ASSERT_NE(err, nullptr) << xml;
        EXPECT_NE(*err, '\0') << xml;
        int line = -1, column = -1;
        leptris_last_error_position(&line, &column);
        EXPECT_GE(line, 1) << xml;
        EXPECT_GE(column, 1) << xml;
        if (i == 0) {
            /* the error is located inside the DOCTYPE declaration */
            EXPECT_EQ(line, 1) << xml;
            EXPECT_GT(column, 1) << xml;
        }
    }
}

TEST(ParseDoctype, StrictRejectsDtdGrammarViolations) {
    const char* cases[] = {
        /* DOCTYPE external-ID / terminator grammar */
        "<!DOCTYPE r SYSTEM\"x\"><r/>",
        "<!DOCTYPE r PUBLIC\"p\" \"s\"><r/>",
        "<!DOCTYPE r PUBLIC \"p\"><r/>",
        "<!DOCTYPE r PUBLIC \"p\"\"s\"><r/>",
        "<!DOCTYPE r PUBLIC \"p~q\" \"s\"><r/>",
        "<!DOCTYPE r SYSTEM \"x\"y><r/>",
        "<!DOCTYPE r SYSTEM \"x\" foo><r/>",
        "<!DOCTYPE r [] foo><r/>",
        "<!DOCTYPE r [<!ELEMENT r EMPTY>] garb><r/>",
        "<!DOCTYPE r",
        "<!DOCTYPE r [<!ELEMENT r EMPTY>",
        "<!DOCTYPE r [<!ELEMENT r EMPTY>]",
        "<!DOCTYPE r [<!ELEMENT r EMPTY>",
        "<!DOCTYPE r SYSTEM \"unterminated><r/>",
        "<!DOCTYPE r [",
        /* internal subset: unknown / malformed declarations */
        "<!DOCTYPE r [<!FOO>]><r/>",
        "<!DOCTYPE r [<!ELEMENT r EMPTY>foo]><r/>",
        "<!DOCTYPE r [<!ELEMENT r EMPTY foo>]><r/>",
        "<!DOCTYPE r [<!ELEMENT r EMPTYX>]><r/>",
        "<!DOCTYPE r [<!ELEMENT r(a)>]><r/>",
        "<!DOCTYPE r [<!ELEMENT r ()>]><r/>",
        "<!DOCTYPE r [<!ELEMENT r (a|)>]><r/>",
        "<!DOCTYPE r [<!ELEMENT r (a,b|c)>]><r/>",
        "<!DOCTYPE r [<!ELEMENT r (#PCDATA|a)>]><r/>",
        "<!DOCTYPE r [<!ELEMENT r (#PCDATA,a)>]><r/>",
        "<!DOCTYPE r [<!ELEMENT e \"x\">]><r/>",
        "<!DOCTYPE r [<!ELEMENT r %c;>]><r/>",
        /* ATTLIST grammar */
        "<!DOCTYPE r [<!ATTLIST r a CDATA \"v\"b CDATA \"w\">]><r/>",
        "<!DOCTYPE r [<!ATTLIST r a CDATA>]><r/>",
        "<!DOCTYPE r [<!ATTLIST r a CDATA \"v< \">]><r/>",
        "<!DOCTYPE r [<!ATTLIST r a CDATA \"v&x\">]><r/>",
        "<!DOCTYPE r [<!ATTLIST r a CDATA #FIXED\"v\">]><r/>",
        "<!DOCTYPE r [<!ATTLIST r a NOTATION(n) #IMPLIED>]><r/>",
        "<!DOCTYPE r [<!ATTLIST r a () \"x\">]><r/>",
        "<!DOCTYPE r [<!ATTLIST r a CDATA #REQUIREDx>]><r/>",
        "<!DOCTYPE r [<!ATTLIST r a CDATA \"v\" <!ELEMENT x EMPTY>]><r/>",
        /* ENTITY grammar */
        "<!DOCTYPE r [<!ENTITY e>]><r/>",
        "<!DOCTYPE r [<!ENTITY e \"v\" NDATA n>]><r/>",
        "<!DOCTYPE r [<!ENTITY e PUBLIC \"p\">]><r/>",
        "<!DOCTYPE r [<!ENTITY %p \"x\">]><r/>",
        "<!DOCTYPE r [<!ENTITY % p \"x\"><!ENTITY e \"%p;\">]><r/>",
        "<!DOCTYPE r [<!ENTITY e \"a%bx\">]><r/>",
        "<!DOCTYPE r [<!ENTITY e \"a&#X41;b\">]><r/>",
        "<!DOCTYPE r [<!ENTITY e \"a&#0;b\">]><r/>",
        "<!DOCTYPE r [<!ENTITY e \"a&#x110000;b\">]><r/>",
        "<!DOCTYPE r [<!ENTITY e \"a&#;b\">]><r/>",
        "<!DOCTYPE r [<!ENTITY e \"a&#x;b\">]><r/>",
        "<!DOCTYPE r [<!ENTITY e \"a\"b\">]><r/>",
        "<!DOCTYPE r [<!ENTITY % p SYSTEM \"x\" NDATA n>]><r/>",
        /* NOTATION grammar */
        "<!DOCTYPE r [<!NOTATION n>]><r/>",
        "<!DOCTYPE r [<!NOTATION n \"s\">]><r/>",
        "<!DOCTYPE r [<!NOTATION n PUBLIC \"p\" \"s\" \"t\">]><r/>",
        "<!DOCTYPE r [<!NOTATION n PUBLIC \"p\"\"s\">]><r/>",
        /* comments / PIs / PE refs */
        "<!DOCTYPE r [<!-- a -- b -->]><r/>",
        "<!DOCTYPE r [<!--->]><r/>",
        "<!DOCTYPE r [<!-- unterminated ]><r/>",
        "<!DOCTYPE r [<?pi!?>]><r/>",
        "<!DOCTYPE r [<?xml version=\"1.0\"?>]><r/>",
        "<!DOCTYPE r [<?pi unterminated ]><r/>",
        "<!DOCTYPE r [%p]><r/>",
        "<!DOCTYPE r [% p;]><r/>",
        "<!DOCTYPE r [<!ENTITY % p \"x\">%p]><r/>",
    };
    for (const char* xml : cases) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument d = leptris_parse_string(xml, std::strlen(xml), &st);
        EXPECT_EQ(d, nullptr) << xml;
        EXPECT_EQ(st, LEPTRIS_ERROR_PARSE) << xml;
        if (d) leptris_document_free(d);
        const char* err = leptris_last_error();
        ASSERT_NE(err, nullptr) << xml;
        EXPECT_NE(*err, '\0') << xml;
    }
}

TEST(ParseDoctype, StrictAcceptsValidDoctypeAndSubsetSyntax) {
    const char* cases[] = {
        "<!DOCTYPE r><r/>",
        "<!DOCTYPE r ><r/>",
        "<!DOCTYPE r SYSTEM \"r.dtd\"><r/>",
        "<!DOCTYPE r SYSTEM 'r.dtd'><r/>",
        "<!DOCTYPE r PUBLIC \"-//X//Y//EN\" \"r.dtd\"><r/>",
        "<!DOCTYPE r PUBLIC '-//X//Y//EN' 'r.dtd'><r/>",
        "<!DOCTYPE r PUBLIC \"-//X//Y//EN\" 'r.dtd'><r/>",
        "<!DOCTYPE r SYSTEM \"a>b[c\"><r/>",
        "<!DOCTYPE r SYSTEM \"r.dtd\" [<!ELEMENT r EMPTY>]><r/>",
        "<!DOCTYPE r SYSTEM \"r.dtd\"[<!ELEMENT r EMPTY>]><r/>",
        "<!DOCTYPE r PUBLIC \"p\" \"s\" [<!ELEMENT r EMPTY>]><r/>",
        "<!DOCTYPE r [ ]><r/>",
        "<!DOCTYPE r []><r/>",
        "<!DOCTYPE r[<!ELEMENT r EMPTY>]><r/>",
        "<!DOCTYPE r [<!ELEMENT r EMPTY>] ><r/>",
        "<!DOCTYPE r [<!ELEMENT r EMPTY><!ELEMENT a ANY>]><r/>",
        "<!DOCTYPE r [<!ELEMENT r (a|b)*>]><r/>",
        "<!DOCTYPE r [<!ELEMENT r ((a|b),c)+>]><r/>",
        "<!DOCTYPE r [<!ELEMENT r (#PCDATA)>]><r/>",
        "<!DOCTYPE r [<!ELEMENT r (#PCDATA)*>]><r/>",
        "<!DOCTYPE r [<!ELEMENT r (#PCDATA | a | b)*>]><r/>",
        "<!DOCTYPE r [<!ATTLIST r>]><r/>",
        "<!DOCTYPE r [<!ATTLIST r >]><r/>",
        "<!DOCTYPE r [<!ATTLIST r a CDATA \"default\" b ID #REQUIRED"
        " c (x|y) #IMPLIED d NOTATION (n1|n2) \"n1\" e CDATA #FIXED \"v\">]><r/>",
        "<!DOCTYPE r [<!ENTITY e \"hello\"><!ENTITY e2 'a\"b'>]><r/>",
        "<!DOCTYPE r [<!ENTITY e SYSTEM \"x\"><!ENTITY f PUBLIC \"p\" \"s\">]><r/>",
        "<!DOCTYPE r [<!ENTITY e SYSTEM \"x\" NDATA n>]><r/>",
        "<!DOCTYPE r [<!ENTITY % p \"x\">]><r/>",
        "<!DOCTYPE r [<!ENTITY % p \"<!ELEMENT r EMPTY>\">%p;]><r/>",
        "<!DOCTYPE r [<!NOTATION n SYSTEM \"s\">"
        "<!NOTATION m PUBLIC \"p\">"
        "<!NOTATION o PUBLIC \"p\" \"s\">]><r/>",
        "<!DOCTYPE r [<!-- comment ] > --><?pi x>y?>]><r/>",
        "<!DOCTYPE r [<?pi ] ?>]><r/>",
    };
    for (const char* xml : cases) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument d = leptris_parse_string(xml, std::strlen(xml), &st);
        ASSERT_NE(d, nullptr) << xml << " :: " << leptris_last_error();
        EXPECT_EQ(st, LEPTRIS_OK) << xml;
        leptris_document_free(d);
    }
}

TEST(ParseDoctype, StrictPreservesExternalIdsAndPiBracketSubset) {
    {
        const char xml[] = "<!DOCTYPE r PUBLIC \"-//X//Y//EN\" \"r.dtd\"><r/>";
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument d = leptris_parse_string(xml, std::strlen(xml), &st);
        ASSERT_NE(d, nullptr) << leptris_last_error();
        LeptrisDoctype dt = leptris_document_internal_subset(d);
        ASSERT_NE(dt, nullptr);
        EXPECT_STREQ(leptris_doctype_get_root_name(dt), "r");
        EXPECT_STREQ(leptris_doctype_get_public_id(dt), "-//X//Y//EN");
        EXPECT_STREQ(leptris_doctype_get_system_id(dt), "r.dtd");
        leptris_document_free(d);
    }
    {
        /* a '>' and '[' inside the SystemLiteral must not end the
         * DOCTYPE or open the internal subset */
        const char xml[] = "<!DOCTYPE r SYSTEM \"a>b[c\"><r/>";
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument d = leptris_parse_string(xml, std::strlen(xml), &st);
        ASSERT_NE(d, nullptr) << leptris_last_error();
        LeptrisDoctype dt = leptris_document_internal_subset(d);
        ASSERT_NE(dt, nullptr);
        EXPECT_STREQ(leptris_doctype_get_system_id(dt), "a>b[c");
        EXPECT_EQ(leptris_doctype_get_internal_subset(dt), nullptr);
        leptris_document_free(d);
    }
    {
        /* a ']' inside a PI in the internal subset is not the subset
         * terminator, and the subset text survives intact */
        const char xml[] =
            "<!DOCTYPE r [<?pi ] ?><!ELEMENT r ANY>]><r/>";
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument d = leptris_parse_string(xml, std::strlen(xml), &st);
        ASSERT_NE(d, nullptr) << leptris_last_error();
        LeptrisDoctype dt = leptris_document_internal_subset(d);
        ASSERT_NE(dt, nullptr);
        const char* subset = leptris_doctype_get_internal_subset(dt);
        ASSERT_NE(subset, nullptr);
        EXPECT_NE(std::strstr(subset, "<!ELEMENT r ANY>"), nullptr) << subset;
        leptris_document_free(d);
    }
}

TEST(ParseDoctype, RecoverKeepsBestEffortDtdSyntax) {
    const char* cases[] = {
        "<!DOCTYPE r [<!ELEMENT r&e; ANY>]><r/>",
        "<!DOCTYPE r SYSTEM\"x\"><r/>",
        "<!DOCTYPE r [<!ELEMENTITY nbsp \"x\">]><r/>",
    };
    for (const char* xml : cases) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument d = leptris_parse_string_flags(
            xml, std::strlen(xml), LEPTRIS_PARSE_RECOVER, &st);
        ASSERT_NE(d, nullptr) << xml << " :: " << leptris_last_error();
        leptris_document_free(d);
    }
}

/* leptris#1660: XML_PARSE_RECOVER parity — structural errors keep
 * the best-effort tree instead of an empty document. leptris#2428:
 * libxml2 XML_PARSE_RECOVER semantics — on a mismatched end tag,
 * close ONLY the innermost open element and drop the end tag, even
 * when the close tag names an open ancestor. Unclosed at EOF:
 * everything open closes. Each recovery records a diagnostic;
 * without the flag the parse still fails. */
TEST(ParseRecover, MismatchedCloseKeepsTreeAndDropsStray) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<root><a>x</b></root>";
    LeptrisDocument doc = leptris_parse_string_flags(
        xml, strlen(xml), LEPTRIS_PARSE_RECOVER, &st);
    ASSERT_NE(doc, nullptr) << "status " << (int)st;
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    EXPECT_STREQ(leptris_element_name(root), "root");
    LeptrisElement a = leptris_element_first_child_any(root);
    ASSERT_NE(a, nullptr);
    EXPECT_STREQ(leptris_element_name(a), "a");
    ASSERT_NE(leptris_element_text(a), nullptr);
    EXPECT_STREQ(leptris_element_text(a), "x");
    /* One recovery: </b> mismatches the innermost <a>, which closes
     * implicitly while </b> drops; </root> then matches. The #1749
     * severity contract keeps UNCLOSED_ELEMENT for the EOF class
     * only. */
    EXPECT_EQ(leptris_document_parse_diag_count(doc), 1u);
    LeptrisDiagKind kind = (LeptrisDiagKind)-1;
    char msg[128] = {0};
    ASSERT_EQ(leptris_document_parse_diag(doc, 0, &kind, msg,
                                          sizeof(msg)), 1);
    EXPECT_EQ(kind, LEPTRIS_DIAG_MISMATCHED_TAG);
    leptris_document_free(doc);
}

TEST(ParseRecover, MismatchedCloseForAncestorClosesOnlyInnermost) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<root><a>x</root>";
    LeptrisDocument doc = leptris_parse_string_flags(
        xml, strlen(xml), LEPTRIS_PARSE_RECOVER, &st);
    ASSERT_NE(doc, nullptr) << "status " << (int)st;
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    EXPECT_STREQ(leptris_element_name(root), "root");
    LeptrisElement a = leptris_element_first_child_any(root);
    ASSERT_NE(a, nullptr);
    EXPECT_STREQ(leptris_element_name(a), "a");
    ASSERT_NE(leptris_element_text(a), nullptr);
    EXPECT_STREQ(leptris_element_text(a), "x");
    /* libxml2 closes only the innermost <a> at </root> and drops the
     * end tag; the root stays open until EOF. */
    EXPECT_EQ(leptris_document_parse_diag_count(doc), 2u);
    LeptrisDiagKind kind = (LeptrisDiagKind)-1;
    char msg[128] = {0};
    ASSERT_EQ(leptris_document_parse_diag(doc, 0, &kind, msg,
                                          sizeof(msg)), 1);
    EXPECT_EQ(kind, LEPTRIS_DIAG_MISMATCHED_TAG);
    ASSERT_EQ(leptris_document_parse_diag(doc, 1, &kind, msg,
                                          sizeof(msg)), 1);
    EXPECT_EQ(kind, LEPTRIS_DIAG_UNCLOSED_ELEMENT);
    leptris_document_free(doc);
}

/* leptris#2428: the libxml2 recover shapes from the metanorma port
 * (classification tag mismatch, nested ancestor mismatch). */
TEST(ParseRecover, MismatchClosesInnermostAndKeepsFollowingSiblings) {
    const char xml[] =
        "<r><classification><tag>target</target><value>ABC</value>"
        "</classification></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string_flags(
        xml, strlen(xml), LEPTRIS_PARSE_RECOVER, &st);
    ASSERT_NE(doc, nullptr) << "status " << (int)st;
    char* out = leptris_document_serialize(doc, NULL);
    ASSERT_NE(out, nullptr);
    EXPECT_NE(std::strstr(out, "<tag>target</tag><value>ABC</value>"),
              nullptr) << out;
    leptris_free_string(out);
    leptris_document_free(doc);

    const char nested[] = "<r><a><b>x</r>";
    LeptrisDocument d2 = leptris_parse_string_flags(
        nested, strlen(nested), LEPTRIS_PARSE_RECOVER, &st);
    ASSERT_NE(d2, nullptr) << "status " << (int)st;
    char* out2 = leptris_document_serialize(d2, NULL);
    ASSERT_NE(out2, nullptr);
    EXPECT_NE(std::strstr(out2, "<r><a><b>x</b></a></r>"), nullptr)
        << out2;
    leptris_free_string(out2);
    leptris_document_free(d2);

    /* libxml2 XML_PARSE_RECOVER: once a mismatched close has closed
     * the root, the remaining content is ignored and the root
     * commits (leptris#2428). */
    const char extra[] = "<r><a>x</a></b><c>y</c></r>";
    LeptrisDocument d3 = leptris_parse_string_flags(
        extra, strlen(extra), LEPTRIS_PARSE_RECOVER, &st);
    ASSERT_NE(d3, nullptr) << "status " << (int)st;
    char* out3 = leptris_document_serialize(d3, NULL);
    ASSERT_NE(out3, nullptr);
    EXPECT_NE(std::strstr(out3, "<r><a>x</a></r>"), nullptr) << out3;
    EXPECT_EQ(std::strstr(out3, "<c>"), nullptr) << out3;
    leptris_free_string(out3);
    leptris_document_free(d3);
}

/* #2428: libxml2 records "Extra content at the end of the document"
 * for an element, text or a close tag that follows the closed root
 * — the content is ignored, the record is not (Nokogiri surfaces it
 * on doc.errors). Trailing whitespace, comments and PIs are not
 * extra content. */
TEST(ParseRecover, ExtraContentAfterRootIsRecordedLikeLibxml2) {
    const char* cases[] = {"<r/><s/>", "<r/>tail", "<r/></x>"};
    for (const char* xml : cases) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument doc = leptris_parse_string_flags(
            xml, strlen(xml), LEPTRIS_PARSE_RECOVER, &st);
        ASSERT_NE(doc, nullptr) << xml;
        ASSERT_NE(leptris_document_root(doc), nullptr) << xml;
        ASSERT_EQ(leptris_document_parse_diag_count(doc), 1u) << xml;
        LeptrisDiagKind kind = (LeptrisDiagKind)-1;
        char msg[128] = {0};
        ASSERT_EQ(leptris_document_parse_diag(doc, 0, &kind, msg,
                                              sizeof(msg)), 1);
        EXPECT_EQ(kind, LEPTRIS_DIAG_RECOVER) << xml;
        EXPECT_STREQ(msg, "Extra content at the end of the document");
        leptris_document_free(doc);
    }
    const char* quiet[] = {"<r/>   ", "<r/><!-- c -->", "<r/><?pi x?>"};
    for (const char* xml : quiet) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument doc = leptris_parse_string_flags(
            xml, strlen(xml), LEPTRIS_PARSE_RECOVER, &st);
        ASSERT_NE(doc, nullptr) << xml;
        EXPECT_EQ(leptris_document_parse_diag_count(doc), 0u) << xml;
        leptris_document_free(doc);
    }
}

/* #2440: libxml2 XML_PARSE_RECOVER commits a root for two shapes
 * that stayed on the #547 empty fallback (rootless, silent). A start
 * tag truncated at EOF still creates its element ("Couldn't find end
 * of Start Tag %s line N", fatal), and an attribute without a value
 * is dropped while the element and its content stay ("Specification
 * mandates value for attribute %s"). Verdicts read off libxml2 2.13.9. */
TEST(ParseRecover, TruncatedStartTagStillCommitsTheElement) {
    struct { const char* xml; const char* root; const char* child;
             size_t diags; } cases[] = {
        {"<broken", "broken", NULL, 1u},
        /* <r> stays open at EOF: the truncated-tag record first, then
         * the ordinary EOF close for r (libxml2 stops after the first
         * error; the tree is the same). */
        {"<r><a", "r", "a", 2u},
        {"<br/", "br", NULL, 1u},
        {"<r a=", "r", NULL, 1u},
    };
    for (const auto& c : cases) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument doc = leptris_parse_string_flags(
            c.xml, strlen(c.xml), LEPTRIS_PARSE_RECOVER, &st);
        ASSERT_NE(doc, nullptr) << c.xml << " status " << (int)st;
        LeptrisElement root = leptris_document_root(doc);
        ASSERT_NE(root, nullptr) << c.xml;
        EXPECT_STREQ(leptris_element_name(root), c.root) << c.xml;
        ASSERT_EQ(leptris_element_child_count(root), c.child ? 1u : 0u)
            << c.xml;
        if (c.child) {
            EXPECT_STREQ(leptris_element_name(
                             leptris_element_first_child_any(root)),
                         c.child) << c.xml;
        }
        ASSERT_EQ(leptris_document_parse_diag_count(doc), c.diags) << c.xml;
        LeptrisDiagKind kind = (LeptrisDiagKind)-1;
        char msg[128] = {0};
        ASSERT_EQ(leptris_document_parse_diag(doc, 0, &kind, msg,
                                              sizeof(msg)), 1);
        EXPECT_EQ(kind, LEPTRIS_DIAG_UNCLOSED_ELEMENT) << c.xml;
        /* libxml2: "Couldn't find end of Start Tag <name> line N" —
         * the record names the element whose tag never closed. */
        EXPECT_NE(strstr(msg, "Couldn't find end of Start Tag"), nullptr)
            << c.xml << " " << msg;
        EXPECT_NE(strstr(msg, c.child ? c.child : c.root), nullptr)
            << c.xml << " " << msg;
        leptris_document_free(doc);
    }
    /* A truncated tag that also carries a valueless attribute records
     * both recoveries (libxml2: the attribute error first). */
    const char both[] = "<r><a x";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string_flags(
        both, strlen(both), LEPTRIS_PARSE_RECOVER, &st);
    ASSERT_NE(doc, nullptr) << "status " << (int)st;
    ASSERT_NE(leptris_document_root(doc), nullptr);
    /* attribute x, the truncated tag, then r's ordinary EOF close. */
    ASSERT_EQ(leptris_document_parse_diag_count(doc), 3u);
    LeptrisDiagKind kind = (LeptrisDiagKind)-1;
    char msg[128] = {0};
    ASSERT_EQ(leptris_document_parse_diag(doc, 0, &kind, msg, sizeof(msg)), 1);
    EXPECT_EQ(kind, LEPTRIS_DIAG_RECOVER);
    EXPECT_STREQ(msg, "Specification mandates value for attribute x");
    kind = (LeptrisDiagKind)-1;
    msg[0] = '\0';
    ASSERT_EQ(leptris_document_parse_diag(doc, 1, &kind, msg, sizeof(msg)), 1);
    EXPECT_EQ(kind, LEPTRIS_DIAG_UNCLOSED_ELEMENT);
    EXPECT_NE(strstr(msg, "Couldn't find end of Start Tag"), nullptr) << msg;
    leptris_document_free(doc);
    /* Strict keeps failing on every one of them. */
    const char* strict_cases[] = {"<broken", "<r><a", "<r a="};
    for (const char* xml : strict_cases) {
        LeptrisStatus st = LEPTRIS_OK;
        EXPECT_EQ(leptris_parse_string(xml, strlen(xml), &st), nullptr)
            << xml;
        EXPECT_EQ(st, LEPTRIS_ERROR_PARSE) << xml;
    }
}

TEST(ParseRecover, AttributeWithoutValueIsDroppedLikeLibxml2) {
    /* The valueless attribute goes; its neighbours and the content
     * stay. */
    const char xml[] = "<r a><b/></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string_flags(
        xml, strlen(xml), LEPTRIS_PARSE_RECOVER, &st);
    ASSERT_NE(doc, nullptr) << "status " << (int)st;
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    EXPECT_EQ(leptris_element_attribute_count(root), 0u);
    ASSERT_EQ(leptris_element_child_count(root), 1u);
    EXPECT_STREQ(leptris_element_name(leptris_element_first_child_any(root)),
                 "b");
    ASSERT_EQ(leptris_document_parse_diag_count(doc), 1u);
    LeptrisDiagKind kind = (LeptrisDiagKind)-1;
    char msg[128] = {0};
    ASSERT_EQ(leptris_document_parse_diag(doc, 0, &kind, msg, sizeof(msg)), 1);
    EXPECT_EQ(kind, LEPTRIS_DIAG_RECOVER);
    EXPECT_STREQ(msg, "Specification mandates value for attribute a");
    leptris_document_free(doc);

    const char mixed[] = "<r a='1' b><c/></r>";
    doc = leptris_parse_string_flags(mixed, strlen(mixed),
                                     LEPTRIS_PARSE_RECOVER, &st);
    ASSERT_NE(doc, nullptr) << "status " << (int)st;
    root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    EXPECT_EQ(leptris_element_attribute_count(root), 1u);
    EXPECT_STREQ(leptris_element_attribute(root, "a"), "1");
    EXPECT_EQ(leptris_element_attribute(root, "b"), nullptr);
    leptris_document_free(doc);

    /* Strict keeps failing. */
    st = LEPTRIS_OK;
    EXPECT_EQ(leptris_parse_string(xml, strlen(xml), &st), nullptr);
    EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);
}

TEST(ParseRecover, UnclosedAtEofClosesEverything) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<root><a>x";
    LeptrisDocument doc = leptris_parse_string_flags(
        xml, strlen(xml), LEPTRIS_PARSE_RECOVER, &st);
    ASSERT_NE(doc, nullptr) << "status " << (int)st;
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    EXPECT_STREQ(leptris_element_name(root), "root");
    LeptrisElement a = leptris_element_first_child_any(root);
    ASSERT_NE(a, nullptr);
    EXPECT_STREQ(leptris_element_name(a), "a");
    /* Both open elements (root and a) closed implicitly. */
    EXPECT_EQ(leptris_document_parse_diag_count(doc), 2u);
    leptris_document_free(doc);
}

/* leptris#1748: a bare '<' followed by a non-markup character
 * ('< b') is unescaped text. RECOVER keeps the tree and records a
 * diagnostic; the script-with-comparison shape previously aborted
 * to the empty-document fallback SILENTLY — no tree, no diagnostic
 * — which blinded every consumer keyed on the record. The byte
 * itself is dropped (libxml2 2.13 XML_PARSE_RECOVER:
 * "StartTag: invalid element name" — `if (a < b)` recovers to
 * `if (a  b)`; #2428 parity wave). */
TEST(ParseRecover, BareLtInTextKeepsTreeAndRecords) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] =
        "<root><script>if (a < b) { c(); }</script></root>";
    LeptrisDocument doc = leptris_parse_string_flags(
        xml, strlen(xml), LEPTRIS_PARSE_RECOVER, &st);
    ASSERT_NE(doc, nullptr) << "status " << (int)st;
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    EXPECT_STREQ(leptris_element_name(root), "root");
    LeptrisElement script = leptris_element_first_child_any(root);
    ASSERT_NE(script, nullptr);
    EXPECT_STREQ(leptris_element_name(script), "script");
    /* Dropped like libxml2, as ONE text node (content is the
     * contract; the node count matches libxml2 here too). */
    const char* text = leptris_element_text(script);
    ASSERT_NE(text, nullptr);
    EXPECT_STREQ(text, "if (a  b) { c(); }");
    EXPECT_EQ(leptris_node_children(leptris_element_as_node(script),
                                    nullptr, 0), 1u);
    EXPECT_EQ(leptris_document_parse_diag_count(doc), 1u);
    LeptrisDiagKind kind = (LeptrisDiagKind)-1;
    char msg[128] = {0};
    ASSERT_EQ(leptris_document_parse_diag(doc, 0, &kind, msg,
                                          sizeof(msg)), 1);
    /* #1749: the kind carries the severity — unescaped '<' is a
     * STRICT-FATAL class recovered on the lenient lane, its own
     * kind, not the generic RECOVER bucket. */
    EXPECT_EQ(kind, LEPTRIS_DIAG_UNESCAPED_LT);
    leptris_document_free(doc);
}

TEST(ParseRecover, BareLtInTextStrictStillFails) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] =
        "<root><script>if (a < b) { c(); }</script></root>";
    LeptrisDocument doc = leptris_parse_string_flags(
        xml, strlen(xml), LEPTRIS_PARSE_DEFAULT, &st);
    EXPECT_EQ(doc, nullptr);
    EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);
}

/* The #1748 reporter shape end-to-end: DOCTYPE-prefixed HTML-
 * shaped input through the XML lane keeps the whole tree. */
TEST(ParseRecover, DoctypePrefixedHtmlShapeKeepsTree) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] =
        "<!DOCTYPE html>\n<html><head><meta charset=\"utf-8\">"
        "<title>t</title></head>\n"
        "<body><p>hello<br>world<img src=\"x.png\"><ul><li>one<li>two</ul>\n"
        "<script>if (a < b) { c(); }</script></body></html>";
    LeptrisDocument doc = leptris_parse_string_flags(
        xml, strlen(xml), LEPTRIS_PARSE_RECOVER, &st);
    ASSERT_NE(doc, nullptr) << "status " << (int)st;
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    EXPECT_STREQ(leptris_element_name(root), "html");
    EXPECT_GT(leptris_document_parse_diag_count(doc), 0u);
    leptris_document_free(doc);
}

TEST(ParseRecover, WithoutFlagStillFails) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<root><a>x</b></root>";
    LeptrisDocument doc = leptris_parse_string_flags(
        xml, strlen(xml), LEPTRIS_PARSE_DEFAULT, &st);
    EXPECT_EQ(doc, nullptr);
    EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);
    const char unclosed[] = "<root><a>x";
    doc = leptris_parse_string_flags(unclosed, strlen(unclosed),
                                     LEPTRIS_PARSE_DEFAULT, &st);
    EXPECT_EQ(doc, nullptr);
}

/* ---- leptris#1700: strict-path mismatch diagnostics -------------- */

TEST(ParseErrorPosition, StrictMismatchNamesTheTags) {
    /* A close naming nothing open INSIDE an element: the message
     * names the expected close and the one received, not a bare
     * "malformed input" at a byte offset. (A stray close at depth 0
     * — extra content after a complete document — fails the
     * depth-0 check before the mismatch path and stays generic.) */
    const char xml[] = "<r><a></b></a></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    EXPECT_EQ(doc, nullptr);
    EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);

    const char* err = leptris_last_error();
    ASSERT_NE(err, nullptr);
    EXPECT_NE(std::strstr(err, "expected </a>"), nullptr) << err;
    EXPECT_NE(std::strstr(err, "got </b>"), nullptr) << err;

    int line = -1, column = -1;
    leptris_last_error_position(&line, &column);
    EXPECT_EQ(line, 1);
    EXPECT_GT(column, 1);
}

TEST(ParseErrorPosition, StrictMismatchNamesTheAncestor) {
    /* The close names an ancestor: the message names the open
     * element and the close that didn't match it. */
    const char xml[] = "<bibdata><ext>t</bibdata>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    EXPECT_EQ(doc, nullptr);

    const char* err = leptris_last_error();
    ASSERT_NE(err, nullptr);
    EXPECT_NE(std::strstr(err, "expected </ext>"), nullptr) << err;
    EXPECT_NE(std::strstr(err, "got </bibdata>"), nullptr) << err;
}

TEST(ParseErrorPosition, GenericFailuresStayGeneric) {
    const char xml[] = "<r><a/></r";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    EXPECT_EQ(doc, nullptr);

    const char* err = leptris_last_error();
    ASSERT_NE(err, nullptr);
    EXPECT_NE(std::strstr(err, "malformed input"), nullptr) << err;
}

/* leptris#1901: linux-only round-trip attribute loss — sz/szCs w:val
 * runs vanish between parse and serialize on x86_64-linux (uniword
 * matrix: darwin green, linux red, same seed + gem versions). Pin the
 * OOXML shape so the ubuntu lane arbitrates the platform split. */
TEST(RoundTrip, OoxmlRunPropertiesKeepValAttributes) {
    const char xml[] =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
        "<w:document xmlns:w=\"http://schemas.openxmlformats.org/"
        "wordprocessingml/2006/main\"><w:body><w:p><w:pPr><w:rPr>"
        "<w:sz w:val=\"24\"/><w:szCs w:val=\"24\"/></w:rPr></w:pPr>"
        "<w:r><w:rPr><w:sz w:val=\"24\"/><w:szCs w:val=\"24\"/>"
        "</w:rPr><w:t xml:space=\"preserve\">hi there</w:t></w:r>"
        "</w:p></w:body></w:document>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc =
        leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_EQ(st, LEPTRIS_OK);
    ASSERT_NE(doc, nullptr);
    char* out = leptris_document_serialize(doc, NULL);
    ASSERT_NE(out, nullptr);
    /* all four w:val attributes survive the round trip */
    int val_count = 0;
    for (const char* p = out; (p = std::strstr(p, "w:val=\"24\"")) != NULL;
         p++)
        val_count++;
    EXPECT_EQ(val_count, 4) << out;
    EXPECT_NE(std::strstr(out, "<w:sz w:val=\"24\"/>"), nullptr);
    EXPECT_NE(std::strstr(out, "<w:szCs w:val=\"24\"/>"), nullptr);
    leptris_free_string(out);
    leptris_document_free(doc);
}

/* leptris#2033 round 2 gate teeth: a DTD custom entity requires the
 * EAGER entity path (the lazy read cannot resolve custom entities),
 * routed by the text scan's has_amp flag. The census-gated
 * pristine-text kernel must NEVER take a document whose census
 * counts '&' — forcing it leaves the entity reference raw. */
TEST(Parser, DtdCustomEntityExpandsThroughTheEagerPath) {
    const char* xml =
        "<!DOCTYPE r [<!ENTITY x \"hello\">]><r>&x; world</r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc =
        leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_EQ(st, LEPTRIS_OK);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    LeptrisNodeRef text =
        leptris_node_first_child(leptris_element_as_node(root));
    ASSERT_NE(text, nullptr);
    EXPECT_STREQ(leptris_text_node_get_content(text), "hello world");
    leptris_document_free(doc);
}

/* PR #2286 regression: the name scans grew a stop-class out-param and
 * the PI-target and DOCTYPE-name callers pass NULL — the store must be
 * guarded. Unguarded, every `<?xml ...?>` declaration, every PI and
 * every DOCTYPE was undefined behavior (observed as a hang). The
 * serialbench users fixture starts with a declaration, which is how it
 * surfaced; these three shapes are the direct teeth. */
static void expect_parses_with_root(const char* xml, const char* root_name,
                                    const char* must_contain) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_EQ(st, LEPTRIS_OK) << xml;
    ASSERT_NE(doc, nullptr) << xml;
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    EXPECT_STREQ(leptris_element_name(root), root_name);
    char* out = leptris_document_serialize(doc, NULL);
    ASSERT_NE(out, nullptr);
    EXPECT_NE(std::strstr(out, must_contain), nullptr) << out;
    leptris_free_string(out);
    leptris_document_free(doc);
}

TEST(ScanStopClass, XmlDeclarationThenElementParses) {
    expect_parses_with_root(
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?><users><user id=\"1\"/></users>",
        "users", "<users><user id=\"1\"/></users>");
}

TEST(ScanStopClass, ProcessingInstructionsParse) {
    /* Dataless PI (issue #577) and a data-bearing PI: both scan the
     * target with the NULL-class caller. */
    expect_parses_with_root("<?pi?><a/>", "a", "<a/>");
    expect_parses_with_root("<?pi data?><a/>", "a", "<a/>");
}

TEST(ScanStopClass, DoctypeNameParses) {
    expect_parses_with_root(
        "<!DOCTYPE a [<!ELEMENT a EMPTY>]><a/>", "a", "<a/>");
}

/* ---- leptris#2282: the close tag's Name must match the open tag's
 * Name — the QName, prefix included (XML 1.0 §3.1). The close-tag
 * prefix strip compared local parts only, so <a>t1</p:a> was
 * well-formed on the strict lane; libxml2 rejects every
 * prefix-mismatch shape. ------------------------------------------------ */

TEST(ParseWellFormedness, StrictRejectsPrefixMismatchedCloseTags) {
    const char* cases[] = {
        "<a>t1</p:a>",                     /* the close adds a prefix */
        "<p:a xmlns:p='urn:p'>t1</a>",     /* the close drops it */
        "<p:a xmlns:p='urn:p'>t1</q:a>",   /* the close renames it */
        "<a>t1<p:b xmlns:p='urn:p'>x</q:b></a>",
        "<r><a>t1</p:a></r>",
    };
    for (const char* xml : cases) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument doc =
            leptris_parse_string(xml, std::strlen(xml), &st);
        EXPECT_EQ(doc, nullptr) << xml;
        EXPECT_EQ(st, LEPTRIS_ERROR_PARSE) << xml;
        if (doc) leptris_document_free(doc);
    }
}

TEST(ParseWellFormedness, StrictPrefixMismatchNamesBothQNames) {
    struct Case { const char* xml; const char* expected; const char* got; };
    const Case cases[] = {
        { "<a>t1</p:a>", "expected </a>", "got </p:a>" },
        { "<p:a xmlns:p='urn:p'>t1</a>", "expected </p:a>", "got </a>" },
        { "<p:a xmlns:p='urn:p'>t1</q:a>", "expected </p:a>", "got </q:a>" },
        { "<a>t1<p:b xmlns:p='urn:p'>x</q:b></a>", "expected </p:b>",
          "got </q:b>" },
    };
    for (const Case& c : cases) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument doc =
            leptris_parse_string(c.xml, std::strlen(c.xml), &st);
        EXPECT_EQ(doc, nullptr) << c.xml;
        const char* err = leptris_last_error();
        ASSERT_NE(err, nullptr) << c.xml;
        EXPECT_NE(std::strstr(err, c.expected), nullptr) << err;
        EXPECT_NE(std::strstr(err, c.got), nullptr) << err;
        if (doc) leptris_document_free(doc);
    }
}

TEST(ParseWellFormedness, MatchingPrefixesStayWellFormed) {
    const char xml[] =
        "<p:a xmlns:p='urn:p' xmlns:q='urn:q'>"
        "<q:b>x</q:b><p:c>y</p:c></p:a>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc =
        leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr) << leptris_last_error();
    EXPECT_EQ(st, LEPTRIS_OK);
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    EXPECT_STREQ(leptris_element_name(root), "a");
    leptris_document_free(doc);
}

/* Recover keeps the best-effort tree: the element closes under its
 * OWN open name (libxml2 --recover: <a>t1</p:a> → <a>t1</a>) and the
 * mismatch is diagnosed. */
TEST(ParseRecover, PrefixMismatchedCloseRecoversUnderTheOpenName) {
    struct Case { const char* xml; const char* tree; const char* absent; };
    const Case cases[] = {
        { "<r><a>t1</p:a></r>", "<a>t1</a>", "p:a" },
        { "<p:a xmlns:p='urn:p'>t1</a>", "t1</p:a>", "</a>" },
        { "<a>t1<p:b xmlns:p='urn:p'>x</q:b></a>", "x</p:b></a>", "q:b" },
    };
    for (const Case& c : cases) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument doc = leptris_parse_string_flags(
            c.xml, std::strlen(c.xml), LEPTRIS_PARSE_RECOVER, &st);
        ASSERT_NE(doc, nullptr) << "status " << (int)st << ": " << c.xml;
        char* out = leptris_document_serialize(doc, NULL);
        ASSERT_NE(out, nullptr);
        EXPECT_NE(std::strstr(out, c.tree), nullptr) << out;
        EXPECT_EQ(std::strstr(out, c.absent), nullptr) << out;
        leptris_free_string(out);
        EXPECT_GE(leptris_document_parse_diag_count(doc), 1u) << c.xml;
        leptris_document_free(doc);
    }
}

/* ---- leptris#2284: ONE prefix-split rule for the open and the close
 * tag — the FIRST ':' (QName: PrefixedName ::= Prefix ':' LocalPart;
 * the Prefix is an NCName and cannot contain ':'). The open tag used to
 * split at the LAST colon and the close tag at the first, so
 * <a:b:c></a:b:c> — a well-formed XML 1.0 Name (§2.3 ':' is a
 * NameChar) spelled IDENTICALLY on both sides — failed as a tag
 * mismatch. Namespace-wise the name is ill-formed (an NCName has no
 * ':'), which is the namespace diagnostic's job, not a well-formedness
 * one: libxml2 accepts it without namespace processing. ---------------- */

TEST(ParseWellFormedness, IdenticalMultiColonSpellingsAreNotAMismatch) {
    const char* cases[] = {
        "<a:b:c>text</a:b:c>",
        "<r><a:b:c>x</a:b:c></r>",
        "<a:b:c xmlns:a='urn:a'>x</a:b:c>",
        "<a:b:c:d>x</a:b:c:d>",
        "<a:b:c><d:e:f>y</d:e:f></a:b:c>",
        /* A leading ':' has no Prefix, an empty LocalPart follows a
         * trailing one — neither is a separator (both sides agree),
         * and the Name is still a Name. */
        "<:ab></:ab>",
        "<ab:></ab:>",
        "<a:></a:>",
    };
    for (const char* xml : cases) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument doc =
            leptris_parse_string(xml, std::strlen(xml), &st);
        EXPECT_EQ(st, LEPTRIS_OK) << xml << ": " << leptris_last_error();
        EXPECT_NE(doc, nullptr) << xml;
        if (doc) leptris_document_free(doc);
    }
}

/* The split lands on the FIRST colon on both lanes (the classic parse
 * and the interleaved build share the rule): prefix a, local part
 * b:c. The second colon stays in the local part — it is data, not a
 * separator. */
TEST(ParseWellFormedness, MultiColonNameSplitsAtTheFirstColon) {
    const char xml[] = "<a:b:c xmlns:a='urn:a'>x</a:b:c>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc =
        leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr) << leptris_last_error();
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    EXPECT_STREQ(leptris_element_name(root), "b:c");
    ASSERT_NE(leptris_element_prefix(root), nullptr);
    EXPECT_STREQ(leptris_element_prefix(root), "a");
    /* The prefix resolves through its declaration as before. */
    ASSERT_NE(leptris_element_namespace(root), nullptr);
    EXPECT_STREQ(leptris_namespace_uri(leptris_element_namespace(root)),
                 "urn:a");
    /* Round-trips under the original spelling. */
    char* out = leptris_document_serialize(doc, NULL);
    ASSERT_NE(out, nullptr);
    EXPECT_NE(std::strstr(out, "<a:b:c"), nullptr) << out;
    EXPECT_NE(std::strstr(out, "</a:b:c>"), nullptr) << out;
    leptris_free_string(out);
    leptris_document_free(doc);
}

/* No Prefix before a leading colon, no LocalPart after a trailing one:
 * the QName production has no separator there, so the whole spelling
 * stays the element's Name (no prefix). */
TEST(ParseWellFormedness, EdgeColonsAreNotSeparators) {
    struct Case { const char* xml; const char* name; };
    const Case cases[] = {
        { "<:ab></:ab>", ":ab" },
        { "<ab:></ab:>", "ab:" },
        { "<a:></a:>", "a:" },
    };
    for (const Case& c : cases) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument doc =
            leptris_parse_string(c.xml, std::strlen(c.xml), &st);
        ASSERT_NE(doc, nullptr) << c.xml << ": " << leptris_last_error();
        LeptrisElement root = leptris_document_root(doc);
        ASSERT_NE(root, nullptr);
        EXPECT_STREQ(leptris_element_name(root), c.name) << c.xml;
        EXPECT_EQ(leptris_element_prefix(root), nullptr) << c.xml;
        leptris_document_free(doc);
    }
}

/* Under namespace processing the multi-colon name is reported on the
 * namespace channel — a recover-class parse diagnostic naming the
 * QName, like "Attribute %s redefined" — never as a tag mismatch. */
TEST(ParseWellFormedness, MultiColonNameReportsTheNamespaceDiagnostic) {
    const char xml[] = "<a:b:c xmlns:a='urn:a'>x</a:b:c>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc =
        leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr) << leptris_last_error();
    EXPECT_EQ(st, LEPTRIS_OK);
    ASSERT_GE(leptris_document_parse_diag_count(doc), 1u);
    LeptrisDiagKind kind = LEPTRIS_DIAG_INVALID;
    char msg[256] = {0};
    ASSERT_TRUE(leptris_document_parse_diag(doc, 0, &kind, msg,
                                            sizeof(msg)));
    EXPECT_EQ(kind, LEPTRIS_DIAG_RECOVER) << msg;
    EXPECT_NE(std::strstr(msg, "two colons in a QName"), nullptr) << msg;
    EXPECT_NE(std::strstr(msg, "a:b:c"), nullptr) << msg;
    leptris_document_free(doc);
}

/* One diagnostic per multi-colon ELEMENT, each naming its own QName —
 * and none for ordinary prefixed names. (Parser-emitted diagnostics
 * carry no source position, like the mismatch/unclosed records.) */
TEST(ParseWellFormedness, MultiColonDiagnosticIsPerElement) {
    const char xml[] =
        "<r xmlns:p='urn:p'><p:a>x</p:a><p:b:c>y</p:b:c>"
        "<p:d:e>z</p:d:e></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc =
        leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr) << leptris_last_error();
    ASSERT_EQ(leptris_document_parse_diag_count(doc), 2u);
    char msg[256] = {0};
    ASSERT_TRUE(leptris_document_parse_diag(doc, 0, nullptr, msg,
                                            sizeof(msg)));
    EXPECT_NE(std::strstr(msg, "p:b:c"), nullptr) << msg;
    memset(msg, 0, sizeof(msg));
    ASSERT_TRUE(leptris_document_parse_diag(doc, 1, nullptr, msg,
                                            sizeof(msg)));
    EXPECT_NE(std::strstr(msg, "p:d:e"), nullptr) << msg;
    leptris_document_free(doc);

    /* The single-colon majority stays diagnostic-free. */
    const char clean[] = "<p:a xmlns:p='urn:p'>x</p:a>";
    LeptrisDocument d2 =
        leptris_parse_string(clean, std::strlen(clean), &st);
    ASSERT_NE(d2, nullptr);
    EXPECT_EQ(leptris_document_parse_diag_count(d2), 0u);
    leptris_document_free(d2);
}

/* The rule is about WHERE the split lands, not about leniency: the
 * open and close spellings still have to agree. */
TEST(ParseWellFormedness, DifferentMultiColonSpellingsStillMismatch) {
    struct Case { const char* xml; const char* expected; const char* got; };
    const Case cases[] = {
        { "<a:b:c></a:b:d>", "expected </a:b:c>", "got </a:b:d>" },
        { "<a:b:c></a:d:c>", "expected </a:b:c>", "got </a:d:c>" },
        { "<a:b></a:b:c>", "expected </a:b>", "got </a:b:c>" },
        { "<a:b:c></a:b>", "expected </a:b:c>", "got </a:b>" },
    };
    for (const Case& c : cases) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument doc =
            leptris_parse_string(c.xml, std::strlen(c.xml), &st);
        EXPECT_EQ(doc, nullptr) << c.xml;
        EXPECT_EQ(st, LEPTRIS_ERROR_PARSE) << c.xml;
        const char* err = leptris_last_error();
        ASSERT_NE(err, nullptr) << c.xml;
        EXPECT_NE(std::strstr(err, c.expected), nullptr) << err;
        EXPECT_NE(std::strstr(err, c.got), nullptr) << err;
        if (doc) leptris_document_free(doc);
    }
}

/* The in-place entry (the caller's buffer, no pristine carve) runs the
 * same open-tag split. */
TEST(ParseWellFormedness, InplaceEntrySplitsMultiColonNamesAlike) {
    char xml[] = "<a:b:c>text</a:b:c>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string_inplace(
        xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr) << leptris_last_error();
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    EXPECT_STREQ(leptris_element_name(root), "b:c");
    leptris_document_free(doc);
}

/* ---- leptris#2302: the SAME rule for attribute names. The classic
 * lane's attribute scan kept the LAST ':' as its separator (the
 * interleaved lane already took the first), so <r a:b:c='1'/> stamped
 * the prefix "a:b" and resolved NO namespace while an element name of
 * the same spelling split at the first colon and resolved. QName:
 * PrefixedAttName ::= Prefix ':' AttName, the Prefix is an NCName (no
 * ':') — the first ':' IS the separator, a second one is local data
 * and rides the namespace diagnostic. ------------------------------- */

static LeptrisAttribute attr_named(LeptrisElement elem, const char* qname) {
    for (LeptrisAttribute a = leptris_element_first_attribute(elem); a;
         a = leptris_attribute_next(a)) {
        if (std::strcmp(leptris_attribute_get_name(a), qname) == 0) return a;
    }
    return nullptr;
}

TEST(ParseWellFormedness, MultiColonAttributeNameSplitsAtTheFirstColon) {
    const char xml[] = "<r xmlns:a='urn:a' a:b:c='1'/>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc =
        leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr) << leptris_last_error();
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    LeptrisAttribute attr = attr_named(root, "a:b:c");
    ASSERT_NE(attr, nullptr);
    /* The Name round-trips under its original spelling. */
    EXPECT_STREQ(leptris_attribute_get_name(attr), "a:b:c");
    /* The split lands on the FIRST colon — the element name's rule. */
    ASSERT_NE(leptris_attribute_prefix(attr), nullptr);
    EXPECT_STREQ(leptris_attribute_prefix(attr), "a");
    const char* uri = leptris_attribute_namespace_uri(attr);
    ASSERT_NE(uri, nullptr);
    EXPECT_STREQ(uri, "urn:a");
    /* And the second colon is the namespace diagnostic's business. */
    EXPECT_GE(leptris_document_parse_diag_count(doc), 1u);
    LeptrisDiagKind kind = LEPTRIS_DIAG_INVALID;
    char msg[256] = {0};
    ASSERT_TRUE(leptris_document_parse_diag(doc, 0, &kind, msg,
                                            sizeof(msg)));
    EXPECT_EQ(kind, LEPTRIS_DIAG_RECOVER) << msg;
    EXPECT_NE(std::strstr(msg, "two colons in a QName"), nullptr) << msg;
    EXPECT_NE(std::strstr(msg, "a:b:c"), nullptr) << msg;
    leptris_document_free(doc);
}

/* No Prefix before a leading ':' and no LocalPart after a trailing
 * one: neither separates, the whole spelling stays the attribute's
 * Name and it has no prefix. */
TEST(ParseWellFormedness, EdgeColonsAreNotSeparatorsForAttributes) {
    struct Case { const char* xml; const char* name; };
    const Case cases[] = {
        { "<r :ab='1'/>", ":ab" },
        { "<r ab:='1'/>", "ab:" },
    };
    for (const Case& c : cases) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument doc =
            leptris_parse_string(c.xml, std::strlen(c.xml), &st);
        ASSERT_NE(doc, nullptr) << c.xml << ": " << leptris_last_error();
        LeptrisElement root = leptris_document_root(doc);
        ASSERT_NE(root, nullptr);
        LeptrisAttribute attr = attr_named(root, c.name);
        ASSERT_NE(attr, nullptr) << c.xml;
        EXPECT_STREQ(leptris_attribute_get_name(attr), c.name) << c.xml;
        EXPECT_EQ(leptris_attribute_prefix(attr), nullptr) << c.xml;
        EXPECT_EQ(leptris_document_parse_diag_count(doc), 0u) << c.xml;
        leptris_document_free(doc);
    }
}

/* The single-colon majority — prefixed and plain — is unchanged, and
 * stays diagnostic-free. */
TEST(ParseWellFormedness, OrdinaryAttributeNamesAreUnchanged) {
    const char xml[] =
        "<r xmlns:p='urn:p' p:q='1' plain='2' xml:lang='en'/>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc =
        leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr) << leptris_last_error();
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    LeptrisAttribute pq = attr_named(root, "p:q");
    ASSERT_NE(pq, nullptr);
    ASSERT_NE(leptris_attribute_prefix(pq), nullptr);
    EXPECT_STREQ(leptris_attribute_prefix(pq), "p");
    LeptrisAttribute plain = attr_named(root, "plain");
    ASSERT_NE(plain, nullptr);
    EXPECT_EQ(leptris_attribute_prefix(plain), nullptr);
    LeptrisAttribute lang = attr_named(root, "xml:lang");
    ASSERT_NE(lang, nullptr);
    ASSERT_NE(leptris_attribute_prefix(lang), nullptr);
    EXPECT_STREQ(leptris_attribute_prefix(lang), "xml");
    EXPECT_EQ(leptris_document_parse_diag_count(doc), 0u);
    leptris_document_free(doc);
}

/* The in-place entry runs the same attribute split (no pristine
 * carve, the caller's buffer). */
TEST(ParseWellFormedness, InplaceEntrySplitsMultiColonAttributeNamesAlike) {
    char xml[] = "<r xmlns:a='urn:a' a:b:c='1'/>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string_inplace(
        xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr) << leptris_last_error();
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    LeptrisAttribute attr = attr_named(root, "a:b:c");
    ASSERT_NE(attr, nullptr);
    ASSERT_NE(leptris_attribute_prefix(attr), nullptr);
    EXPECT_STREQ(leptris_attribute_prefix(attr), "a");
    leptris_document_free(doc);
}

/* ---- #2459: the canonical XML declaration shapes --------------------
 * The direct lane recognizes the byte-exact canonical declaration with
 * one memcmp per shape instead of the byte-wise tokenizer. The table
 * must be self-consistent, every shape must answer the same metadata the
 * tokenizer would, and every other spelling must still take the
 * tokenizer. The parsed values are pool-owned (#2459): the setters and
 * the clear replace them with heap copies. */
extern "C" size_t leptris_dp_decl_shape_for_tests(size_t idx, const char** data,
                                                  size_t* len, size_t* ver_off,
                                                  size_t* enc_off, size_t* enc_len,
                                                  int* standalone);

TEST(Declaration, CanonicalShapeTableIsSelfConsistent) {
    size_t n = leptris_dp_decl_shape_for_tests(0, nullptr, nullptr, nullptr,
                                               nullptr, nullptr, nullptr);
    ASSERT_GT(n, 0u);
    for (size_t i = 0; i < n; i++) {
        const char* data = nullptr;
        size_t len = 0, ver_off = 0, enc_off = 0, enc_len = 0;
        int sa = -2;
        leptris_dp_decl_shape_for_tests(i, &data, &len, &ver_off, &enc_off,
                                        &enc_len, &sa);
        ASSERT_NE(data, nullptr);
        ASSERT_EQ(std::strlen(data), len) << "shape " << i;
        ASSERT_EQ(data[ver_off - 1], '"') << "shape " << i;
        ASSERT_EQ(std::string(data + ver_off, 3), "1.0") << "shape " << i;
        ASSERT_EQ(data[ver_off + 3], '"') << "shape " << i;
        if (enc_off != (size_t)-1) {
            ASSERT_EQ(data[enc_off - 1], '"') << "shape " << i;
            std::string enc(data + enc_off, enc_len);
            ASSERT_TRUE(enc == "UTF-8" || enc == "utf-8") << "shape " << i;
            ASSERT_EQ(data[enc_off + enc_len], '"') << "shape " << i;
        }
        ASSERT_TRUE(sa >= -1 && sa <= 1) << "shape " << i;
    }
}

TEST(Declaration, CanonicalShapesParseToTheTokenizerSMetadata) {
    struct { const char* xml; const char* enc; int sa; } cases[] = {
        {"<?xml version=\"1.0\" encoding=\"UTF-8\"?><r/>", "UTF-8", -1},
        {"<?xml version=\"1.0\" encoding=\"utf-8\"?><r/>", "utf-8", -1},
        {"<?xml version=\"1.0\"?><r/>", nullptr, -1},
        {"<?xml version=\"1.0\" standalone=\"yes\"?><r/>", nullptr, 1},
        {"<?xml version=\"1.0\" standalone=\"no\"?><r/>", nullptr, 0},
        {"<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?><r/>", "UTF-8", 1},
        {"<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"no\"?><r/>", "UTF-8", 0},
    };
    for (const auto& c : cases) {
        LeptrisDocument d = leptris_parse_string(c.xml, std::strlen(c.xml), nullptr);
        ASSERT_NE(d, nullptr) << c.xml;
        EXPECT_STREQ(leptris_document_version(d), "1.0") << c.xml;
        if (c.enc) EXPECT_STREQ(leptris_document_encoding(d), c.enc) << c.xml;
        else EXPECT_EQ(leptris_document_encoding(d), nullptr) << c.xml;
        EXPECT_EQ(leptris_document_standalone(d), c.sa) << c.xml;
        /* the parsed declaration serializes back */
        LeptrisSerializeOptions opts;
        memset(&opts, 0, sizeof(opts));
        opts.xml_declaration = 1;
        char* out = leptris_document_serialize(d, &opts);
        ASSERT_NE(out, nullptr);
        EXPECT_NE(std::strstr(out, "version=\"1.0\""), nullptr) << out;
        leptris_free_string(out);
        leptris_document_free(d);
    }
}

TEST(Declaration, NonCanonicalSpellingsTakeTheTokenizer) {
    struct { const char* xml; const char* ver; const char* enc; int sa; } cases[] = {
        {"<?xml version='1.0' encoding='UTF-8'?><r/>", "1.0", "UTF-8", -1},
        {"<?xml version=\"1.1\"?><r/>", "1.1", nullptr, -1},
        {"<?xml version=\"1.0\"  encoding=\"UTF-8\"?><r/>", "1.0", "UTF-8", -1},
        {"<?xml version=\"1.0\"  standalone=\"yes\"?><r/>", "1.0", nullptr, 1},
        /* #2537: swapped-order (standalone before encoding) is a
         * well-formedness error per XML 1.0 §2.8; see
         * ParseStrict.RejectsMalformedXmlDeclaration. */
    };
    for (const auto& c : cases) {
        LeptrisDocument d = leptris_parse_string(c.xml, std::strlen(c.xml), nullptr);
        ASSERT_NE(d, nullptr) << c.xml << ": " << leptris_last_error();
        EXPECT_STREQ(leptris_document_version(d), c.ver) << c.xml;
        if (c.enc) EXPECT_STREQ(leptris_document_encoding(d), c.enc) << c.xml;
        else EXPECT_EQ(leptris_document_encoding(d), nullptr) << c.xml;
        EXPECT_EQ(leptris_document_standalone(d), c.sa) << c.xml;
        leptris_document_free(d);
    }
}

TEST(Declaration, ParsedMetadataSurvivesTheSettersAndTheClear) {
    const char* xml = "<?xml version=\"1.0\" encoding=\"UTF-8\"?><r/>";
    LeptrisDocument d = leptris_parse_string(xml, std::strlen(xml), nullptr);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_document_set_encoding(d, "ISO-8859-1"), LEPTRIS_OK);
    EXPECT_STREQ(leptris_document_encoding(d), "ISO-8859-1");
    EXPECT_EQ(leptris_document_set_version(d, "1.1"), LEPTRIS_OK);
    EXPECT_STREQ(leptris_document_version(d), "1.1");
    leptris_document_free(d);

    d = leptris_parse_string(xml, std::strlen(xml), nullptr);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_document_clear_declaration(d), LEPTRIS_OK);
    EXPECT_EQ(leptris_document_encoding(d), nullptr);
    EXPECT_EQ(leptris_document_version(d), nullptr);
    EXPECT_EQ(leptris_document_standalone(d), -1);
    leptris_document_free(d);
}

/* #2604: the parsed declaration's encoding/version are views into the
 * document-owned parse scratch (no pool strdup per parse) — they must
 * stay valid after the caller's input buffer is mutated and after the
 * document's own metadata is replaced through the setters. Both the
 * canonical declaration shapes and the general tokenizer path. */
TEST(Declaration, MetadataViewsSurviveInputMutationAndFree) {
    const char* docs[] = {
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?><r a=\"1\"><b>x</b></r>",
        "<?xml version='1.0' encoding='UTF-8'?><r/>",
    };
    for (const char* src : docs) {
        size_t n = std::strlen(src);
        char* buf = (char*)std::malloc(n + 1);
        ASSERT_NE(buf, nullptr);
        std::memcpy(buf, src, n + 1);
        LeptrisDocument d = leptris_parse_string(buf, n, nullptr);
        ASSERT_NE(d, nullptr) << src;
        std::memset(buf, 'Z', n);
        EXPECT_STREQ(leptris_document_encoding(d), "UTF-8") << src;
        EXPECT_STREQ(leptris_document_version(d), "1.0") << src;
        EXPECT_EQ(leptris_document_set_encoding(d, "ISO-8859-1"), LEPTRIS_OK);
        EXPECT_STREQ(leptris_document_encoding(d), "ISO-8859-1") << src;
        EXPECT_EQ(leptris_document_clear_declaration(d), LEPTRIS_OK);
        EXPECT_EQ(leptris_document_encoding(d), nullptr) << src;
        leptris_document_free(d);
        std::free(buf);
    }
}

/* ---- #2545: strict WFC — ']]>' in CharData, duplicate attributes ----
 *
 * XML 1.0 §2.4 CharData excludes the literal ']]>' sequence and §3.1
 * WFC Unique Att Spec forbids a repeated attribute name on one start
 * tag (namespace declarations included). Both were accepted on the
 * strict lane; libxml2 is the oracle for the message and position
 * ("Sequence ']]>' not allowed in content" at the first ']',
 * "Attribute NAME redefined" at the closing '>' / '/' of the start
 * tag). RECOVER keeps its documented best-effort behavior: literal
 * text for ']]>', first definition wins + RECOVER diagnostic for
 * duplicates.
 */

namespace {

struct WfcStrictFail {
    const char* xml;
    const char* msg;
    size_t byte_off;
    int line;
    int col;
};

void expect_strict_failure(const WfcStrictFail& c) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument d =
        leptris_parse_string(c.xml, std::strlen(c.xml), &st);
    ASSERT_EQ(d, nullptr) << c.xml;
    EXPECT_EQ(st, LEPTRIS_ERROR_PARSE) << c.xml;
    const char* err = leptris_last_error();
    ASSERT_NE(err, nullptr) << c.xml;
    EXPECT_NE(std::strstr(err, c.msg), nullptr) << c.xml << ": " << err;
    std::string loc = "at byte " + std::to_string(c.byte_off) + ":";
    EXPECT_NE(std::string(err).find(loc), std::string::npos)
        << c.xml << ": " << err;
    int line = -1, col = -1;
    leptris_last_error_position(&line, &col);
    EXPECT_EQ(line, c.line) << c.xml;
    EXPECT_EQ(col, c.col) << c.xml;
}

}  // namespace

TEST(WfcStrict2545, CdataEndInContentStrictFails) {
    const char* kMsg = "Sequence ']]>' not allowed in content";
    /* Short runs (pristine SWAR probe), long runs (dispatched SIMD
     * pristine scan), '&' documents (scan_run), LF documents (the
     * dp_text_probe32 fallback), CR documents (guarded page loop),
     * and a literal ']]>' after a closed CDATA section (libxml2
     * rejects it the same way: the first ']]>' closed the CDATA, the
     * second is CharData). */
    std::string long_plain = "<r>";
    long_plain.append(100, 'x');
    long_plain += "]]> tail</r>";
    std::string long_amp = "<r>";
    long_amp.append(100, 'x');
    long_amp += "]]>&amp;</r>";
    std::string long_lf = "<r>";
    long_lf.append(100, 'x');
    long_lf += "]]>\n</r>";
    const WfcStrictFail cases[] = {
        {"<r>a ]]> b</r>", kMsg, 5, 1, 6},
        {"<r>]]></r>", kMsg, 3, 1, 4},
        {"<r><b>hello ]]> world</b></r>", kMsg, 12, 1, 13},
        {"<r><![CDATA[a ]]> b]]></r>", kMsg, 19, 1, 20},
        {"<r>a ]]> b&amp;</r>", kMsg, 5, 1, 6},
        {"<r>a ]]> b\n</r>", kMsg, 5, 1, 6},
        {"<r>a ]]> b\r\n</r>", kMsg, 5, 1, 6},
        {"<r>\n  <b>a ]]> b</b>\n</r>", kMsg, 11, 2, 8},
        {long_plain.c_str(), kMsg, 103, 1, 104},
        {long_amp.c_str(), kMsg, 103, 1, 104},
        {long_lf.c_str(), kMsg, 103, 1, 104},
    };
    for (const WfcStrictFail& c : cases) expect_strict_failure(c);
}

TEST(WfcStrict2545, CdataEndViaReferencesAndCdataStayValid) {
    const char* const ok[] = {
        /* formed through a predefined entity or character references:
         * not literal CharData, stays allowed */
        "<r>]]&gt;</r>",
        "<r>&#93;&#93;&gt;</r>",
        "<r>&#x5D;&#x5D;&gt;</r>",
        /* literal ']' / ']]' without '>' is ordinary CharData */
        "<r>a]b</r>",
        "<r>a]b]]c</r>",
        /* CDATA terminators and ']]' inside CDATA are not CharData */
        "<r><![CDATA[a ]]> b</r>",
        "<r><![CDATA[a ]] b]]></r>",
        "<r><![CDATA[a]]]]><![CDATA[> b]]></r>",
    };
    for (const char* xml : ok) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument d =
            leptris_parse_string(xml, std::strlen(xml), &st);
        ASSERT_NE(d, nullptr) << xml << ": "
                              << (leptris_last_error()
                                      ? leptris_last_error() : "");
        EXPECT_EQ(st, LEPTRIS_OK) << xml;
        leptris_document_free(d);
    }
    /* The reference forms decode to the literal characters. */
    const char* ref = "<r>]]&gt;</r>";
    LeptrisDocument d = leptris_parse_string(ref, std::strlen(ref), nullptr);
    ASSERT_NE(d, nullptr);
    EXPECT_STREQ(leptris_element_text(leptris_document_root(d)), "]]>");
    leptris_document_free(d);
    const char* lit = "<r>a]b]]c</r>";
    d = leptris_parse_string(lit, std::strlen(lit), nullptr);
    ASSERT_NE(d, nullptr);
    EXPECT_STREQ(leptris_element_text(leptris_document_root(d)), "a]b]]c");
    leptris_document_free(d);
}

TEST(WfcStrict2545, CdataEndRecoverKeepsLiteralText) {
    /* Dispositioned recover divergence: libxml2's recover collapses
     * the run to ']> b'; leptris keeps the literal text. */
    const char xml[] = "<r>a ]]> b</r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument d = leptris_parse_string_flags(
        xml, std::strlen(xml), LEPTRIS_PARSE_RECOVER, &st);
    ASSERT_NE(d, nullptr) << (leptris_last_error()
                                  ? leptris_last_error() : "");
    EXPECT_EQ(st, LEPTRIS_OK);
    EXPECT_STREQ(leptris_element_text(leptris_document_root(d)),
                 "a ]]> b");
    leptris_document_free(d);

    /* Long run through the SIMD prism of the same lane. */
    std::string big = "<r>";
    big.append(100, 'x');
    big += "]]> tail</r>";
    d = leptris_parse_string_flags(big.data(), big.size(),
                                   LEPTRIS_PARSE_RECOVER, &st);
    ASSERT_NE(d, nullptr);
    std::string want = std::string(100, 'x') + "]]> tail";
    EXPECT_STREQ(leptris_element_text(leptris_document_root(d)),
                 want.c_str());
    leptris_document_free(d);
}

TEST(WfcStrict2545, StrictRejectsDuplicateAttribute) {
    const char* kA = "Attribute a redefined";
    const char* kX = "Attribute x redefined";
    const char* kLang = "Attribute xml:lang redefined";
    /* Position = the start tag's closing '>' / '/' byte (libxml2's
     * point; verified against libxml2 2.14). */
    const WfcStrictFail cases[] = {
        {"<r a=\"1\" a=\"2\"/>", kA, 14, 1, 15},
        {"<r a=\"1\" a=\"2\"></r>", kA, 14, 1, 15},
        {"<e a=\"1\" a=\"2\" b=\"3\"/>", kA, 20, 1, 21},
        {"<e a=\"1\" a=\"2\" b=\"3\" ></e>", kA, 21, 1, 22},
        {"<r><b x=\"1\" y=\"2\" x=\"3\"/></r>", kX, 23, 1, 24},
        {"<r xml:lang=\"en\" xml:lang=\"fr\"/>", kLang, 30, 1, 31},
        {"<r>\n  <b x=\"1\" x=\"2\" y=\"2\"/>\n</r>", kX, 26, 2, 23},
        {"<r a=\"1\" a=\"2\" b=\"1\" b=\"2\"/>", kA, 26, 1, 27},
    };
    for (const WfcStrictFail& c : cases) expect_strict_failure(c);

    /* Valid attributes stay unaffected — including the same name on
     * different elements. */
    const char* const ok[] = {
        "<r a=\"1\" b=\"2\"/>",
        "<r a=\"1\"><b a=\"2\"/></r>",
        "<r><b a=\"1\"/><b a=\"2\"/></r>",
    };
    for (const char* xml : ok) {
        LeptrisDocument d =
            leptris_parse_string(xml, std::strlen(xml), nullptr);
        ASSERT_NE(d, nullptr) << xml;
        leptris_document_free(d);
    }
}

TEST(WfcStrict2545, StrictRejectsDuplicateNamespaceDeclaration) {
    const char* kP = "Attribute xmlns:p redefined";
    const char* kDef = "Attribute xmlns redefined";
    const WfcStrictFail cases[] = {
        {"<r xmlns:p=\"urn:a\" xmlns:p=\"urn:b\"/>", kP, 34, 1, 35},
        {"<r xmlns:p=\"urn:a\" xmlns:p=\"urn:b\" q=\"1\"/>", kP, 40, 1, 41},
        {"<r xmlns=\"urn:a\" xmlns=\"urn:b\"/>", kDef, 30, 1, 31},
        {"<r xmlns:p=\"urn:a\"><p:x xmlns:p=\"urn:b\" "
         "xmlns:p=\"urn:c\"/></r>", kP, 55, 1, 56},
    };
    for (const WfcStrictFail& c : cases) expect_strict_failure(c);

    /* Re-declaring a prefix on a DIFFERENT element is legal (the
     * differential corpus's 12-dup-xmlns shape), as are distinct
     * prefixes and a default namespace on a child. */
    const char* const ok[] = {
        "<root xmlns:x=\"urn:1\"><a xmlns:x=\"urn:1\"><b x:k=\"in\"/>"
        "</a><c xmlns:x=\"urn:2\"><b x:k=\"out\"/></c></root>",
        "<r xmlns:p=\"urn:a\" xmlns:q=\"urn:b\"/>",
        "<r xmlns=\"urn:a\"><b xmlns=\"urn:b\"/></r>",
    };
    for (const char* xml : ok) {
        LeptrisDocument d =
            leptris_parse_string(xml, std::strlen(xml), nullptr);
        ASSERT_NE(d, nullptr) << xml << ": "
                              << (leptris_last_error()
                                      ? leptris_last_error() : "");
        leptris_document_free(d);
    }
}

TEST(WfcStrict2545, RecoverKeepsFirstDuplicateAndDiagnostic) {
    /* Regular attribute: first definition wins, duplicate dropped,
     * one RECOVER diagnostic. Fast-loop and general-loop shapes. */
    const char* reg[] = {
        "<e a=\"1\" a=\"2\" b=\"3\"/>",
        "<r><b x=\"1\" y=\"2\" x=\"3\"/></r>",
        "<r xml:lang=\"en\" xml:lang=\"fr\"/>",
    };
    const char* names[] = {
        "Attribute a redefined",
        "Attribute x redefined",
        "Attribute xml:lang redefined",
    };
    for (int i = 0; i < 3; i++) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument d = leptris_parse_string_flags(
            reg[i], std::strlen(reg[i]), LEPTRIS_PARSE_RECOVER, &st);
        ASSERT_NE(d, nullptr) << reg[i];
        EXPECT_EQ(st, LEPTRIS_OK);
        EXPECT_EQ(leptris_document_parse_diag_count(d), 1u) << reg[i];
        LeptrisDiagKind kind = (LeptrisDiagKind)-1;
        char msg[192] = {0};
        ASSERT_EQ(leptris_document_parse_diag(d, 0, &kind, msg,
                                              sizeof(msg)), 1);
        EXPECT_EQ(kind, LEPTRIS_DIAG_RECOVER);
        EXPECT_STREQ(msg, names[i]);
        leptris_document_free(d);
    }
    const char xml[] = "<e a=\"1\" a=\"2\" b=\"3\"/>";
    LeptrisDocument d = leptris_parse_string_flags(
        xml, std::strlen(xml), LEPTRIS_PARSE_RECOVER, nullptr);
    ASSERT_NE(d, nullptr);
    LeptrisElement root = leptris_document_root(d);
    EXPECT_EQ(leptris_element_attribute_count(root), 2u);
    EXPECT_STREQ(leptris_element_attribute(root, "a"), "1");
    EXPECT_STREQ(leptris_element_attribute(root, "b"), "3");
    EXPECT_EQ(leptris_element_attributes_raw(root, nullptr, nullptr, 0),
              2u);
    leptris_document_free(d);

    /* Namespace declarations: first declaration wins, duplicate
     * dropped from both the declaration and raw-attribute surfaces. */
    const char ns[] =
        "<r xmlns:p=\"urn:a\" xmlns:p=\"urn:b\"><p:x/></r>";
    d = leptris_parse_string_flags(ns, std::strlen(ns),
                                   LEPTRIS_PARSE_RECOVER, nullptr);
    ASSERT_NE(d, nullptr);
    root = leptris_document_root(d);
    EXPECT_EQ(leptris_document_parse_diag_count(d), 1u);
    char nmsg[192] = {0};
    LeptrisDiagKind nkind = (LeptrisDiagKind)-1;
    ASSERT_EQ(leptris_document_parse_diag(d, 0, &nkind, nmsg,
                                          sizeof(nmsg)), 1);
    EXPECT_EQ(nkind, LEPTRIS_DIAG_RECOVER);
    EXPECT_STREQ(nmsg, "Attribute xmlns:p redefined");
    EXPECT_EQ(leptris_element_namespace_count(root), 1u);
    EXPECT_STREQ(leptris_element_namespace_for_prefix(root, "p"),
                 "urn:a");
    EXPECT_EQ(leptris_element_attributes_raw(root, nullptr, nullptr, 0),
              1u);
    char* ser = leptris_document_serialize(d, nullptr);
    ASSERT_NE(ser, nullptr);
    EXPECT_NE(std::strstr(ser, "xmlns:p=\"urn:a\""), nullptr) << ser;
    EXPECT_EQ(std::strstr(ser, "urn:b"), nullptr) << ser;
    leptris_free_string(ser);
    leptris_document_free(d);

    /* Default namespace duplicate, same recover contract. */
    const char defns[] = "<r xmlns=\"urn:a\" xmlns=\"urn:b\"/>";
    d = leptris_parse_string_flags(defns, std::strlen(defns),
                                   LEPTRIS_PARSE_RECOVER, nullptr);
    ASSERT_NE(d, nullptr);
    root = leptris_document_root(d);
    EXPECT_EQ(leptris_document_parse_diag_count(d), 1u);
    EXPECT_EQ(leptris_element_namespace_count(root), 1u);
    EXPECT_STREQ(leptris_element_namespace_for_prefix(root, nullptr),
                 "urn:a");
    leptris_document_free(d);
}

TEST(WfcStrict2545, InplaceAndEncodingLanesRejectTheSameWay) {
    /* The other strict entry lanes share the direct parser — the
     * in-place lane runs without probe slack (classic scalar probe
     * path), the encoding lane is the CLI's entry point. */
    const char* const cases[] = {
        "<r>a ]]> b</r>",
        "<r a=\"1\" a=\"2\"/>",
        "<r xmlns:p=\"u1\" xmlns:p=\"u2\"/>",
    };
    const char* const msgs[] = {
        "Sequence ']]>' not allowed in content",
        "Attribute a redefined",
        "Attribute xmlns:p redefined",
    };
    for (int i = 0; i < 3; i++) {
        size_t n = std::strlen(cases[i]);
        char buf[64];
        ASSERT_LT(n, sizeof(buf));
        std::memcpy(buf, cases[i], n + 1);
        LeptrisStatus st = LEPTRIS_OK;
        EXPECT_EQ(leptris_parse_string_inplace(buf, n, &st), nullptr)
            << cases[i];
        EXPECT_EQ(st, LEPTRIS_ERROR_PARSE) << cases[i];
        const char* ie = leptris_last_error();
        EXPECT_NE(std::strstr(ie ? ie : "", msgs[i]), nullptr) << cases[i];

        st = LEPTRIS_OK;
        EXPECT_EQ(leptris_parse_string_with_encoding(cases[i], n, &st),
                  nullptr)
            << cases[i];
        EXPECT_EQ(st, LEPTRIS_ERROR_PARSE) << cases[i];
        const char* ee = leptris_last_error();
        EXPECT_NE(std::strstr(ee ? ee : "", msgs[i]), nullptr) << cases[i];
    }
}

/* #2537 (libxml2 differential): strict well-formedness checks for
 * two XML 1.0 WFCs the parser used to accept — "--" inside a comment
 * (§2.5) and an XML declaration outside the very start of the
 * content / a reserved "xml" PI target (§2.8). */
TEST(ParseStrict, RejectsDoubleHyphenInComment) {
    const char* bad[] = {
        "<r><!-- a -- b --></r>",
        "<r><!-- a ---></r>",
        "<r><!-- -- --></r>",
        "<!-- a -- b --><r/>",
    };
    for (const char* xml : bad) {
        LeptrisStatus st = LEPTRIS_OK;
        EXPECT_EQ(leptris_parse_string(xml, std::strlen(xml), &st), nullptr)
            << xml;
        EXPECT_EQ(st, LEPTRIS_ERROR_PARSE) << xml;
    }
    const char* ok[] = {
        "<r><!-- a - b --></r>",
        "<r><!----></r>",
        "<r><!-- a - --></r>",
    };
    for (const char* xml : ok) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument d = leptris_parse_string(xml, std::strlen(xml), &st);
        ASSERT_NE(d, nullptr) << xml << " status " << (int)st;
        leptris_document_free(d);
    }
    /* RECOVER keeps the comment tree (libxml2 recover parity). */
    const char* rec = "<r><!-- a -- b --></r>";
    LeptrisDocument d = leptris_parse_string_flags(
        rec, std::strlen(rec), LEPTRIS_PARSE_RECOVER, nullptr);
    ASSERT_NE(d, nullptr);
    LeptrisElement root = leptris_document_root(d);
    ASSERT_NE(root, nullptr);
    LeptrisNodeRef c = leptris_node_first_child(leptris_element_as_node(root));
    ASSERT_NE(c, nullptr);
    EXPECT_EQ(leptris_node_get_type(c), LEPTRIS_NODE_TYPE_COMMENT);
    EXPECT_STREQ(leptris_comment_node_get_content(c), " a -- b ");
    leptris_document_free(d);
}

TEST(ParseStrict, XmlDeclarationOnlyAtDocumentStart) {
    const char* bad[] = {
        "<r><?xml x?></r>",
        " <?xml version=\"1.0\"?><r/>",
        "<?xml version=\"1.0\"?><?xml version=\"1.0\"?><r/>",
        "<?xml version=\"1.0\"?><r/><?xml version=\"1.0\"?>",
        "<?XML version=\"1.0\"?><r/>",
        "<?Xml version=\"1.0\"?><r/>",
        "<r><?XML x?></r>",
    };
    for (const char* xml : bad) {
        LeptrisStatus st = LEPTRIS_OK;
        EXPECT_EQ(leptris_parse_string(xml, std::strlen(xml), &st), nullptr)
            << xml;
        EXPECT_EQ(st, LEPTRIS_ERROR_PARSE) << xml;
    }
    const char* ok[] = {
        "<?xml version=\"1.0\"?><r/>",
        "<?xml version=\"1.0\"?>  <r/>",
        "<?xml-stylesheet href=\"x\"?><r/>",
        "\xEF\xBB\xBF<?xml version=\"1.0\"?><r/>",
    };
    for (const char* xml : ok) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument d = leptris_parse_string(xml, std::strlen(xml), &st);
        ASSERT_NE(d, nullptr) << xml << " status " << (int)st;
        leptris_document_free(d);
    }
    /* RECOVER keeps a misplaced/reserved declaration as a PI node
     * (libxml2's recovered tree). */
    const char* rec = "<r><?xml x?></r>";
    LeptrisDocument d = leptris_parse_string_flags(
        rec, std::strlen(rec), LEPTRIS_PARSE_RECOVER, nullptr);
    ASSERT_NE(d, nullptr);
    LeptrisElement root = leptris_document_root(d);
    ASSERT_NE(root, nullptr);
    LeptrisNodeRef c = leptris_node_first_child(leptris_element_as_node(root));
    ASSERT_NE(c, nullptr);
    EXPECT_EQ(leptris_node_get_type(c), LEPTRIS_NODE_TYPE_PI);
    EXPECT_STREQ(leptris_pi_node_get_target(c), "xml");
    EXPECT_STREQ(leptris_pi_node_get_data(c), "x");
    leptris_document_free(d);
}

TEST(ParseStrict, RejectsUnescapedLtInAttributeValue) {
    const char* bad[] = {
        "<r a=\"1<2\"/>",
        "<r a='<'>x</r>",
        "<r a=\"x\" b=\"<\"/>",
    };
    for (const char* xml : bad) {
        LeptrisStatus st = LEPTRIS_OK;
        EXPECT_EQ(leptris_parse_string(xml, std::strlen(xml), &st), nullptr)
            << xml;
        EXPECT_EQ(st, LEPTRIS_ERROR_PARSE) << xml;
    }
    /* Escaped and non-'<' forms stay legal. */
    const char* ok[] = {
        "<r a=\"1&lt;2\"/>",
        "<r a=\"1>2\"/>",
    };
    for (const char* xml : ok) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument d = leptris_parse_string(xml, std::strlen(xml), &st);
        ASSERT_NE(d, nullptr) << xml << " status " << (int)st;
        leptris_document_free(d);
    }
}

/* #2537 (libxml2 differential): the XML declaration must match the
 * XMLDecl grammar (XML 1.0 §2.8) — version first, optional encoding
 * and standalone after S, nothing else. */
TEST(ParseStrict, RejectsMalformedXmlDeclaration) {
    const char* bad[] = {
        "<?xml?><r/>",
        "<?xml version=1.0?><r/>",
        "<?xml version=\"2.0\"?><r/>",
        "<?xml encoding=\"UTF-8\"?><r/>",
        "<?xml version=\"1.0\" foo=\"bar\"?><r/>",
        "<?xml version=\"1.0\" standalone=\"maybe\"?><r/>",
        "<?xml version=\"1.0\" encoding=\"1bad\"?><r/>",
        "<?xml version=\"1.0\"encoding=\"UTF-8\"?><r/>",
        "<?xml version=\"1.0\" standalone=\"yes\" encoding=\"UTF-8\"?><r/>",
        "<?xml versionding=\"UTF-8\"?><r/>",
        "<?xml version='1.0' encoding='UTFr>\n-8'?><r/>",
    };
    for (const char* xml : bad) {
        LeptrisStatus st = LEPTRIS_OK;
        EXPECT_EQ(leptris_parse_string(xml, std::strlen(xml), &st), nullptr)
            << xml;
        EXPECT_EQ(st, LEPTRIS_ERROR_PARSE) << xml;
    }
    const char* ok[] = {
        "<?xml version='1.0'?>  <r/>",
        "<?xml version = \"1.0\" ?><r/>",
        "<?xml  version=\"1.1\" encoding='utf-8' standalone=\"yes\"?><r/>",
        "<?xml version=\"1.91\"?><r/>",
        "<?xml version=\"1.0\" encoding=\"ISO-8859-1\"?><r/>",
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?><r/>",
        "<?xml-stylesheet href=\"x\"?><r/>",
    };
    for (const char* xml : ok) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument d = leptris_parse_string(xml, std::strlen(xml), &st);
        ASSERT_NE(d, nullptr) << xml << " status " << (int)st;
        leptris_document_free(d);
    }
}

/* #2537 (libxml2 differential): only <!DOCTYPE, <!-- and <![CDATA[
 * are markup declarations (XML 1.0 §2.9); any other `<!...` is a
 * well-formedness error. */
TEST(ParseStrict, RejectsUnknownMarkupDeclarations) {
    const char* bad[] = {
        "<!?a 1?><r/>",
        "<!FOO><r/>",
        "<!ENTITY e \"v\"><r/>",
        "<!DOCTYPEr/>",
    };
    for (const char* xml : bad) {
        LeptrisStatus st = LEPTRIS_OK;
        EXPECT_EQ(leptris_parse_string(xml, std::strlen(xml), &st), nullptr)
            << xml;
        EXPECT_EQ(st, LEPTRIS_ERROR_PARSE) << xml;
    }
    const char* ok[] = {
        "<!DOCTYPE r><r/>",
        "<!DOCTYPE r [<!ELEMENT r ANY>]><r/>",
    };
    for (const char* xml : ok) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument d = leptris_parse_string(xml, std::strlen(xml), &st);
        ASSERT_NE(d, nullptr) << xml << " status " << (int)st;
        leptris_document_free(d);
    }
}

/* #2537 (libxml2 differential): S is required before every attribute
 * (XML 1.0 §3.1 [40]) — "a='1'b='2'" is not well-formed. */
TEST(ParseStrict, RejectsMissingWhitespaceBetweenAttributes) {
    const char* bad[] = {
        "<r a=\"1\"b=\"2\"/>",
        "<r a='1'b='2'/>",
        "<r a=\"1\" b=\"2\"c=\"3\"/>",
    };
    for (const char* xml : bad) {
        LeptrisStatus st = LEPTRIS_OK;
        EXPECT_EQ(leptris_parse_string(xml, std::strlen(xml), &st), nullptr)
            << xml;
        EXPECT_EQ(st, LEPTRIS_ERROR_PARSE) << xml;
    }
    const char* ok[] = {
        "<r a=\"1\" b=\"2\"/>",
        "<r\n a=\"1\"\n b=\"2\"/>",
    };
    for (const char* xml : ok) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument d = leptris_parse_string(xml, std::strlen(xml), &st);
        ASSERT_NE(d, nullptr) << xml << " status " << (int)st;
        leptris_document_free(d);
    }
}

/* #2537: the encoding declaration lookup is bounded to the XML
 * declaration — an element attribute named `encoding` must neither be
 * mistaken for the declaration's encoding nor rewritten by the
 * encoding auto-convert round-trip. */
TEST(ParseStrict, EncodingTokenOutsideDeclarationIsNotRewritten) {
    const char* xmls[] = {
        "<?xml version=\"1.0\"?><r encoding=\"1bad\"/>",
        "<?xml version=\"1.0\"?><r a=\"encoding='1bad'\"/>",
    };
    for (const char* xml : xmls) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument d = leptris_parse_string(xml, std::strlen(xml), &st);
        ASSERT_NE(d, nullptr) << xml << " status " << (int)st;
        EXPECT_EQ(leptris_document_encoding(d), nullptr) << xml;
        leptris_document_free(d);
    }
    const char* xml = "<?xml version=\"1.0\"?><r encoding=\"1bad\"/>";
    LeptrisDocument d = leptris_parse_string(xml, std::strlen(xml), nullptr);
    ASSERT_NE(d, nullptr);
    LeptrisElement r = leptris_document_root(d);
    ASSERT_NE(r, nullptr);
    EXPECT_STREQ(leptris_element_attribute(r, "encoding"), "1bad");
    char* out = leptris_document_serialize(d, nullptr);
    ASSERT_NE(out, nullptr);
    EXPECT_NE(std::strstr(out, "encoding=\"1bad\""), nullptr) << out;
    leptris_free_string(out);
    leptris_document_free(d);
}

/* #2537 (libxml2 differential): an attribute name must start with an
 * XML NameStartChar — '-', '.', digits are NameChar continuations only
 * (libxml2 "error parsing attribute name"). */
TEST(ParseStrict, RejectsInvalidAttributeNameStart) {
    const char* bad[] = {
        "<m --=\"20\"/>",
        "<r 1a=\"x\"/>",
        "<r .a=\"x\"/>",
        "<r -a=\"x\"/>",
    };
    for (const char* xml : bad) {
        LeptrisStatus st = LEPTRIS_OK;
        EXPECT_EQ(leptris_parse_string(xml, std::strlen(xml), &st), nullptr)
            << xml;
        EXPECT_EQ(st, LEPTRIS_ERROR_PARSE) << xml;
    }
    const char* ok[] = {
        "<r _a=\"1\" x-y=\"2\" x.y=\"3\" a1=\"4\"/>",
        "<r xmlns:p=\"urn:x\" p:a=\"1\"/>",
    };
    for (const char* xml : ok) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument d = leptris_parse_string(xml, std::strlen(xml), &st);
        ASSERT_NE(d, nullptr) << xml << " status " << (int)st;
        leptris_document_free(d);
    }
}

/* #2537 (libxml2 differential): PITarget must be followed by S or
 * '?>' (XML 1.0 §2.6); libxml2 "ParsePI: PI <target> space expected". */
TEST(ParseStrict, RejectsPiTargetWithoutSeparator) {
    const char* bad[] = {
        "<?x\" edconing=\"UTFp-->8\"?><r/>",
        "<?x/></r>\nml vern='1.0' encoding='UTF-8'?><r><a/></r>",
        "<?x]ml vers ion=\"1.1\"?><r/>",
        "<?x></r> <?y data?><r/>",
        "<?xm? version='1.0'?><r/>",
        "<?a 1?><?b? 2?><r/>",
    };
    for (const char* xml : bad) {
        LeptrisStatus st = LEPTRIS_OK;
        EXPECT_EQ(leptris_parse_string(xml, std::strlen(xml), &st), nullptr)
            << xml;
        EXPECT_EQ(st, LEPTRIS_ERROR_PARSE) << xml;
    }
    const char* ok[] = {
        "<?pi?><r/>",
        "<?pi data?><r/>",
        "<?pi\tdata?><r/>",
        "<?pi\ndata?><r/>",
        "<?xml-stylesheet href=\"x\"?><r/>",
    };
    for (const char* xml : ok) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument d = leptris_parse_string(xml, std::strlen(xml), &st);
        ASSERT_NE(d, nullptr) << xml << " status " << (int)st;
        leptris_document_free(d);
    }
}

/* #2537 (libxml2 differential): character/entity references in
 * attribute values are validated in strict mode — malformed character
 * references, invalid XML Char values, and unterminated entity
 * references are well-formedness errors (libxml2 CharRef /
 * EntityRef errors). */
TEST(ParseStrict, RejectsMalformedReferencesInAttributeValues) {
    const char* bad[] = {
        "<r a=\"&#1&#10;\"/>",
        "<r a=\"&#xZZ;\"/>",
        "<r a=\"&#x0;\"/>",
        "<r a=\"&#1;\"/>",
        "<r a=\"&amp\"/>",
        "<r a=\"&ce\"/>",
        "<r a=\"a&l/t;b\"/>",
    };
    for (const char* xml : bad) {
        LeptrisStatus st = LEPTRIS_OK;
        EXPECT_EQ(leptris_parse_string(xml, std::strlen(xml), &st), nullptr)
            << xml;
        EXPECT_EQ(st, LEPTRIS_ERROR_PARSE) << xml;
    }
    const char* ok[] = {
        "<r a=\"&amp;&lt;&gt;&quot;&apos;\"/>",
        "<r a=\"&#9;&#10;&#13;&#x20;&#xD7FF;&#xE000;&#xFFFD;&#x10000;\"/>",
        "<r a=\"&unknown;\"/>",
    };
    for (const char* xml : ok) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument d = leptris_parse_string(xml, std::strlen(xml), &st);
        ASSERT_NE(d, nullptr) << xml << " status " << (int)st;
        leptris_document_free(d);
    }
}

/* #2537 (libxml2 differential): character references must denote a
 * valid XML 1.0 Char (§2.2) — C0 controls other than TAB/LF/CR,
 * surrogates, U+FFFE/U+FFFF and out-of-range values are errors. */
TEST(ParseStrict, RejectsInvalidXmlCharsInCharRefs) {
    const char* bad[] = {
        "<r>&#1;</r>",
        "<r>&#25;</r>",
        "<r>&#xB;</r>",
        "<r>&#xD800;</r>",
        "<r>&#xFFFE;</r>",
        "<r>&#xFFFF;</r>",
        "<r>&#x110000;</r>",
        "<r a=\"&#1;\"/>",
        "<r a=\"&#xD800;\"/>",
    };
    for (const char* xml : bad) {
        LeptrisStatus st = LEPTRIS_OK;
        EXPECT_EQ(leptris_parse_string(xml, std::strlen(xml), &st), nullptr)
            << xml;
        EXPECT_EQ(st, LEPTRIS_ERROR_PARSE) << xml;
    }
    const char* ok[] = {
        "<r>&#9;&#10;&#13;&#x20;&#xD7FF;&#xE000;&#xFFFD;&#x10000;&#x10FFFF;</r>",
    };
    for (const char* xml : ok) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument d = leptris_parse_string(xml, std::strlen(xml), &st);
        ASSERT_NE(d, nullptr) << xml << " status " << (int)st;
        leptris_document_free(d);
    }
}

/* #2537 (libxml2 differential): PI data may contain '?' as long as it
 * is not followed by '>' (`<?pi a?b?>`), and the XML 1.0 §2.6 S run
 * after PITarget is the separator — not part of the data. */
TEST(ParseMisc, PiDataQuestionMarkAndLeadingWhitespace) {
    struct { const char* xml; const char* target; const char* data; } ok[] = {
        {"<?pi a?b?><r/>", "pi", "a?b"},
        {"<?pi a??b?><r/>", "pi", "a??b"},
        {"<?pi   a?><r/>", "pi", "a"},
        {"<?pi \ta?><r/>", "pi", "a"},
        {"<?pi a ?><r/>", "pi", "a "},
        {"<?pi?><r/>", "pi", ""},
        {"<?pi   ?><r/>", "pi", ""},
    };
    for (const auto& c : ok) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument doc = leptris_parse_string(c.xml, std::strlen(c.xml), &st);
        ASSERT_NE(doc, nullptr) << c.xml << " status " << (int)st;
        ASSERT_EQ(leptris_document_pi_count(doc), 1u) << c.xml;
        EXPECT_STREQ(leptris_document_pi_target(doc, 0), c.target) << c.xml;
        EXPECT_STREQ(leptris_document_pi_data(doc, 0), c.data) << c.xml;
        leptris_document_free(doc);
    }
}

/* #2537 (libxml2 differential): an entity reference name must start
 * with an XML NameStartChar — `&1lt;`, `&99;`, `&-lt;` are not entity
 * references (libxml2 "xmlParseEntityRef: no name"). */
TEST(ParseStrict, RejectsNonNameEntityReference) {
    const char* bad[] = {
        "<r>&1lt;</r>",
        "<r>&99;</r>",
        "<r>a&0pos;b</r>",
        "<r>a&-lt;b</r>",
        "<r a=\"&1lt;\"/>",
        "<r a=\"&99;\"/>",
    };
    for (const char* xml : bad) {
        LeptrisStatus st = LEPTRIS_OK;
        EXPECT_EQ(leptris_parse_string(xml, std::strlen(xml), &st), nullptr)
            << xml;
        EXPECT_EQ(st, LEPTRIS_ERROR_PARSE) << xml;
    }
    const char* ok[] = {
        "<r>&amp;&unknown;</r>",
        "<r a=\"&amp;&unknown;\"/>",
    };
    for (const char* xml : ok) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument d = leptris_parse_string(xml, std::strlen(xml), &st);
        ASSERT_NE(d, nullptr) << xml << " status " << (int)st;
        leptris_document_free(d);
    }
}

/* #2537 (libxml2 differential): only exactly `xmlns` or `xmlns:prefix`
 * is a namespace declaration — `xmlns9` / `xmlnsfoo` are ordinary
 * attributes (the old prefix check treated them as declarations). */
TEST(ParseMisc, XmlnsPrefixLookalikeIsOrdinaryAttribute) {
    const char xml[] =
        "<r xmlns9=\"urn:d\" xmlnsfoo=\"v\"><a><b/></a><c xmlns=\"\"/></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr) << "status " << (int)st;
    LeptrisElement r = leptris_document_root(doc);
    ASSERT_NE(r, nullptr);
    EXPECT_STREQ(leptris_element_attribute(r, "xmlns9"), "urn:d");
    EXPECT_STREQ(leptris_element_attribute(r, "xmlnsfoo"), "v");
    EXPECT_EQ(leptris_element_namespace_count(r), 0u);
    LeptrisXPathResult xr = leptris_xpath_eval(doc, NULL, "count(//@*)");
    ASSERT_NE(xr, nullptr);
    EXPECT_DOUBLE_EQ(leptris_xpath_result_number(xr), 2.0);
    leptris_xpath_result_free(xr);
    /* C14N keeps the lookalike attributes and drops the superfluous
     * xmlns="" (no default namespace is in scope). */
    char* out = leptris_c14n_canonicalize_ex(
        doc, LEPTRIS_C14N_1_0, LEPTRIS_C14N_MODE_CANONICAL, NULL, 0);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out,
        "<r xmlns9=\"urn:d\" xmlnsfoo=\"v\"><a><b></b></a><c></c></r>");
    leptris_free_string(out);
    leptris_document_free(doc);
}

/* #2537 (libxml2 differential): SystemLiteral may contain '<', '>'
 * or '[' — only the matching quote ends it (XML 1.0 §2.3 [11]);
 * PubidLiteral is limited to PubidChar (no '<'/'>'), while its
 * SystemLiteral may still carry them. The DOCTYPE scan used to stop
 * at the first '>' or '['. */
TEST(ParseMisc, DoctypeExternalIdLiteralAllowsBrackets) {
    struct { const char* xml; const char* want; } cases[] = {
        {"<!DOCTYPE r SYSTEM \"x.d<p:a>\"><r/>", "SYSTEM \"x.d<p:a>\""},
        {"<!DOCTYPE r SYSTEM \"x>y\"><r/>", "SYSTEM \"x>y\""},
        {"<!DOCTYPE r PUBLIC \"-//X//EN\" \"s>t\"><r/>",
         "PUBLIC \"-//X//EN\" \"s>t\""},
        {"<!DOCTYPE r SYSTEM \"a[b]c\"><r/>", "SYSTEM \"a[b]c\""},
    };
    for (const auto& c : cases) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument doc = leptris_parse_string(c.xml, std::strlen(c.xml),
                                                   &st);
        ASSERT_NE(doc, nullptr) << c.xml << " status " << (int)st;
        char* out = leptris_document_serialize(doc, NULL);
        ASSERT_NE(out, nullptr);
        EXPECT_NE(std::strstr(out, c.want), nullptr) << c.xml << " => " << out;
        leptris_free_string(out);
        leptris_document_free(doc);
    }
}

/* #2537 (libxml2 differential): DOCTYPE may appear only once, in the
 * prolog before the root element (XML 1.0 §2.8). libxml2 rejects a
 * DOCTYPE after the root or a second DOCTYPE; the parser used to
 * accept both. */
TEST(ParseStrict, RejectsMisplacedOrDuplicateDoctype) {
    const char* bad[] = {
        "<r/><!DOCTYPE r>",
        "<!DOCTYPE r><!DOCTYPE r><r/>",
        "<r><!DOCTYPE r></r>",
        "<!DOCTYPE r><r/><!DOCTYPE s>",
        "<r>>>t2<b>x</b>t3</r><!DOCTYPE r [<!ENTITY e 'v'>]>",
    };
    for (const char* xml : bad) {
        LeptrisStatus st = LEPTRIS_OK;
        EXPECT_EQ(leptris_parse_string(xml, std::strlen(xml), &st), nullptr)
            << xml;
        EXPECT_EQ(st, LEPTRIS_ERROR_PARSE) << xml;
    }
    const char* ok[] = {
        "<!DOCTYPE r><!--c--><r/>",
        "<?xml version=\"1.0\"?><!DOCTYPE r><r/>",
        "<!DOCTYPE r [<!ENTITY e 'v'>]><r>&e;</r>",
    };
    for (const char* xml : ok) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument d = leptris_parse_string(xml, std::strlen(xml), &st);
        ASSERT_NE(d, nullptr) << xml << " status " << (int)st;
        leptris_document_free(d);
    }
}

/* #2537 (libxml2 differential): WFC No < in Attribute Values — the
 * replacement text of an entity referenced in an attribute value must
 * not contain '<' (raw or via a character reference); direct
 * references and &lt; remain allowed. */
TEST(ParseStrict, RejectsEntityReplacementLtInAttributeValue) {
    const char* bad[] = {
        "<!DOCTYPE r [<!ENTITY e \"<!--v\">]><r a=\"&e;\"/>",
        "<!DOCTYPE r [<!ENTITY e \"&#60;\">]><r a=\"&e;\"/>",
        "<!DOCTYPE r [<!ENTITY e \"&#x3c;\">]><r a=\"&e;\"/>",
        "<!DOCTYPE r [<!ENTITY e \"a<b\">]><r a=\"&e;\"/>",
        "<!DOCTYPE r [<!ENTITY f \"&#60;\"><!ENTITY e \"&f;\">]>"
        "<r a=\"&e;\"/>",
    };
    for (const char* xml : bad) {
        LeptrisStatus st = LEPTRIS_OK;
        EXPECT_EQ(leptris_parse_string(xml, std::strlen(xml), &st), nullptr)
            << xml;
        EXPECT_EQ(st, LEPTRIS_ERROR_PARSE) << xml;
    }
    const char* ok[] = {
        "<!DOCTYPE r [<!ENTITY e \"&lt;\">]><r a=\"&e;\"/>",
        "<!DOCTYPE r [<!ENTITY e \"&amp;#60;\">]><r a=\"&e;\"/>",
        "<r a=\"&lt;\"/>",
        "<r a=\"&#60;\"/>",
    };
    for (const char* xml : ok) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument d = leptris_parse_string(xml, std::strlen(xml), &st);
        ASSERT_NE(d, nullptr) << xml << " status " << (int)st;
        leptris_document_free(d);
    }
}

/* #2537 (libxml2 differential): a PI whose target merely starts with
 * `xml` (`<?xmlxml ...?>`, `<?xml-stylesheet ...?>`) is not an XML
 * declaration — the encoding-token scan must not mistake an
 * `encoding=` inside its data for a declaration. */
TEST(ParseMisc, PiTargetBeginningWithXmlIsNotDeclaration) {
    const char* ok[] = {
        "<?xmlxml v?><r/>",
        "<?xml-stylesheet encoding=\"UTF-8\" href=\"x\"?><r/>",
        "<?xmlxml v>ersion=\"1.0\" encoding=\"UTF version=\\\"1.0\\\" "
        "en&foo;ing=\\\"UTF-8\\\"?><r lang=\"ja\">caf\xC3\xA9</r>",
    };
    for (const char* xml : ok) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument d = leptris_parse_string(xml, std::strlen(xml), &st);
        ASSERT_NE(d, nullptr) << xml << " status " << (int)st;
        EXPECT_EQ(leptris_document_encoding(d), nullptr) << xml;
        leptris_document_free(d);
    }
}
