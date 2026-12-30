// test/parser/test_recover_partial.cpp — issue #2548: recover-mode
// partial-tree salvage and the documented RECOVER heuristic contract.
//
// libxml2 XML_PARSE_RECOVER builds a best-effort tree for malformed
// input. Before #2548 a still-unrecoverable failure after a root
// element had started returned NULL (flags lane) / the #547 rootless
// empty document (leptris_parse_string_ex): the dominant
// `recover:leptris-empty` divergence of the libxml2 differential
// harness. RECOVER now salvages the partial tree parsed so far; the
// heuristic classes the issue names are matched where low-risk and
// pinned here (the rest are documented in README.adoc's RECOVER
// section and pinned by the specs below).
//
// Every expected serialization is the libxml2 XML_PARSE_RECOVER
// oracle (xmllint 2.9.13 / lxml 2.14.6 agree on these shapes), read
// at the root element.

#include <gtest/gtest.h>

#include "leptris.h"
#include "leptris/error.h"

#include <cstring>
#include <string>
#include <vector>

namespace {

std::string recover_elem(const char* xml) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string_flags(
        xml, std::strlen(xml), LEPTRIS_PARSE_RECOVER, &st);
    if (!doc) return "<null-doc>";
    LeptrisElement root = leptris_document_root(doc);
    if (!root) {
        leptris_document_free(doc);
        return "<null-root>";
    }
    char* out = leptris_element_serialize(root, nullptr);
    std::string s = out ? out : "<null-ser>";
    if (out) leptris_free_string(out);
    leptris_document_free(doc);
    return s;
}

std::string recover_doc_xml(const char* xml) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string_flags(
        xml, std::strlen(xml), LEPTRIS_PARSE_RECOVER, &st);
    if (!doc) return "<null-doc>";
    char* out = leptris_document_serialize(doc, nullptr);
    std::string s = out ? out : "<null-ser>";
    if (out) leptris_free_string(out);
    leptris_document_free(doc);
    return s;
}

struct Diag {
    LeptrisDiagKind kind;
    std::string message;
};

std::vector<Diag> recover_diags(const char* xml) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string_flags(
        xml, std::strlen(xml), LEPTRIS_PARSE_RECOVER, &st);
    std::vector<Diag> out;
    if (!doc) return out;
    size_t n = leptris_document_parse_diag_count(doc);
    for (size_t i = 0; i < n; i++) {
        LeptrisDiagKind kind = LEPTRIS_DIAG_INVALID;
        char buf[256] = {0};
        if (leptris_document_parse_diag(doc, i, &kind, buf, sizeof buf)) {
            Diag d;
            d.kind = kind;
            d.message = buf;
            out.push_back(d);
        }
    }
    leptris_document_free(doc);
    return out;
}

bool has_diag(const std::vector<Diag>& diags, LeptrisDiagKind kind,
              const char* needle) {
    for (const auto& d : diags) {
        if (d.kind == kind && d.message.find(needle) != std::string::npos)
            return true;
    }
    return false;
}

std::string recover_attr(const char* xml, const char* name) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string_flags(
        xml, std::strlen(xml), LEPTRIS_PARSE_RECOVER, &st);
    if (!doc) return "<null-doc>";
    LeptrisElement root = leptris_document_root(doc);
    const char* v = root ? leptris_element_attribute(root, name) : nullptr;
    std::string s = v ? v : "<null-attr>";
    leptris_document_free(doc);
    return s;
}

}  // namespace

/* The three issue #2548 seed shapes. The libxml2 recover tree keeps
 * the parsed prefix and then applies its malformed-'/' and malformed
 * close-tag heuristics; leptris now matches those trees exactly. */
TEST(RecoverPartial2548, IssueExampleSlashInStartTagKeepsTree) {
    const char* xml = "<r a=\"1\" b=\"2\"><a id=\"1\">x<z/a><b/</r\n>";
    EXPECT_EQ(recover_elem(xml),
              "<r a=\"1\" b=\"2\"><a id=\"1\">x<z/>/a&gt;<b/>/</a></r>");
    std::vector<Diag> d = recover_diags(xml);
    /* z and b each record the malformed-'/' pair, the mismatched
     * </r> closes <a>, and the still-open <r> closes at EOF. */
    EXPECT_TRUE(has_diag(d, LEPTRIS_DIAG_RECOVER,
                         "error parsing attribute name"));
    EXPECT_TRUE(has_diag(d, LEPTRIS_DIAG_UNCLOSED_ELEMENT,
                         "Couldn't find end of Start Tag z"));
    EXPECT_TRUE(has_diag(d, LEPTRIS_DIAG_UNCLOSED_ELEMENT,
                         "Couldn't find end of Start Tag b"));
    EXPECT_TRUE(has_diag(d, LEPTRIS_DIAG_MISMATCHED_TAG, ""));
    EXPECT_TRUE(has_diag(d, LEPTRIS_DIAG_UNCLOSED_ELEMENT,
                         "Element r still open at end of document"));
}

TEST(RecoverPartial2548, IssueExampleSlashNewlineKeepsTree) {
    const char* xml =
        "<?xml version=\"1.0\"?>\n<r>\n  <a id=\"1\">x</a>\n  <b/\n>\n</r>\n";
    EXPECT_EQ(recover_elem(xml),
              "<r>\n  <a id=\"1\">x</a>\n  <b/>/\n&gt;\n</r>");
    std::vector<Diag> d = recover_diags(xml);
    EXPECT_TRUE(has_diag(d, LEPTRIS_DIAG_RECOVER,
                         "error parsing attribute name"));
    EXPECT_TRUE(has_diag(d, LEPTRIS_DIAG_UNCLOSED_ELEMENT,
                         "Couldn't find end of Start Tag b"));
    /* The declaration survives on the document. */
    EXPECT_EQ(recover_doc_xml(xml),
              "<?xml version=\"1.0\"?><r>\n  <a id=\"1\">x</a>\n"
              "  <b/>/\n&gt;\n</r>");
    EXPECT_EQ(recover_doc_xml(xml).find("encoding="), std::string::npos);
}

TEST(RecoverPartial2548, IssueExampleMalformedCloseTagKeepsTree) {
    const char* xml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?><r lang=\"ja\">"
        "caf\xC3\xA9 \xE2\x98\x83 \xE6\x97\xA5\xE6\x9C\xAC "
        "<b>\xE2\x9C\x93</b></xml version=\"1.0\" encodir>";
    EXPECT_EQ(recover_elem(xml),
              "<r lang=\"ja\">caf\xC3\xA9 \xE2\x98\x83 \xE6\x97\xA5\xE6\x9C\xAC "
              "<b>\xE2\x9C\x93</b></r>");
    std::vector<Diag> d = recover_diags(xml);
    EXPECT_TRUE(has_diag(d, LEPTRIS_DIAG_RECOVER, "expected '>'"));
    EXPECT_TRUE(has_diag(d, LEPTRIS_DIAG_MISMATCHED_TAG, ""));
    /* The trailing tail is ignored as extra content. */
    EXPECT_TRUE(has_diag(d, LEPTRIS_DIAG_RECOVER,
                         "Extra content at the end of the document"));
    EXPECT_EQ(recover_doc_xml(xml),
              "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
              "<r lang=\"ja\">caf\xC3\xA9 \xE2\x98\x83 \xE6\x97\xA5\xE6\x9C\xAC "
              "<b>\xE2\x9C\x93</b></r>");
}

/* The #547 empty-document fallback in leptris_parse_string_ex was the
 * `recover:leptris-empty` class. With a partial tree available the
 * options entry returns the tree (status OK, like every other
 * recovered parse); the empty document stays only for failures with
 * no tree (already pinned by the entity-limit and no-root specs). */
TEST(RecoverPartial2548, PartialTreeThroughStringEx) {
    struct { const char* xml; const char* root_xml; } cases[] = {
        {"<r a=\"1\" b=\"2\"><a id=\"1\">x<z/a><b/</r\n>",
         "<r a=\"1\" b=\"2\"><a id=\"1\">x<z/>/a&gt;<b/>/</a></r>"},
        {"<r><a>x</a><![CDATA[unterminated",
         "<r><a>x</a></r>"},
    };
    for (const auto& c : cases) {
        LeptrisParseOptions opts;
        memset(&opts, 0, sizeof opts);
        opts.recover = 1;
        opts.strict_mode = -1;
        LeptrisStatus st = LEPTRIS_ERROR_PARSE;
        LeptrisDocument doc = leptris_parse_string_ex(
            c.xml, std::strlen(c.xml), &opts, &st);
        ASSERT_NE(doc, nullptr) << c.xml;
        EXPECT_EQ(st, LEPTRIS_OK) << c.xml;
        LeptrisElement root = leptris_document_root(doc);
        ASSERT_NE(root, nullptr) << c.xml;
        char* out = leptris_element_serialize(root, nullptr);
        ASSERT_NE(out, nullptr);
        EXPECT_STREQ(out, c.root_xml) << c.xml;
        leptris_free_string(out);
        leptris_document_free(doc);
    }
}

TEST(RecoverPartial2548, StrictLaneStillRejects) {
    const char* cases[] = {
        "<r a=\"1\" b=\"2\"><a id=\"1\">x<z/a><b/</r\n>",
        "<?xml version=\"1.0\"?>\n<r>\n  <a id=\"1\">x</a>\n  <b/\n>\n</r>\n",
        "<r><![CADTaA[",
        "<r>a<",
        "<r><!-- unclosed",
        "<r a=\"1\"/x>",
        "<r><z/a></r>",
    };
    for (const char* xml : cases) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument doc = leptris_parse_string(
            xml, std::strlen(xml), &st);
        EXPECT_EQ(doc, nullptr) << xml;
        EXPECT_EQ(st, LEPTRIS_ERROR_PARSE) << xml;
        if (doc) leptris_document_free(doc);
    }
}

/* Salvage covers the remaining unrecoverable-in-loop failure sites:
 * an unterminated CDATA (or comment) leaves the root/children parsed
 * so far; a trailing '<' is dropped like libxml2. */
TEST(RecoverPartial2548, SalvageAfterUnterminatedMarkup) {
    EXPECT_EQ(recover_elem("<r><![CDATA[abc"), "<r/>");
    EXPECT_EQ(recover_elem("<r>a<![CDATA[b"), "<r>a</r>");
    EXPECT_EQ(recover_elem("<r><a>x</a><![CDATA[oops"), "<r><a>x</a></r>");
    EXPECT_EQ(recover_elem("<r><!-- unclosed"), "<r/>");
    EXPECT_EQ(recover_elem("<r>a<!-- unclosed"), "<r>a</r>");
    /* trailing '<' at EOF: recover folds it into the text run */
    EXPECT_EQ(recover_elem("<r>a<"), "<r>a</r>");
    /* after the root closed it is extra content (root commits) */
    EXPECT_EQ(recover_elem("<r/>\n<"), "<r/>");
    EXPECT_EQ(recover_elem("<r/>"), "<r/>");
    std::vector<Diag> d = recover_diags("<r>a<![CDATA[b");
    EXPECT_TRUE(has_diag(d, LEPTRIS_DIAG_RECOVER,
                         "CData section not finished"));
    EXPECT_TRUE(has_diag(d, LEPTRIS_DIAG_UNCLOSED_ELEMENT, "Element r"));
    d = recover_diags("<r><!-- unclosed");
    EXPECT_TRUE(has_diag(d, LEPTRIS_DIAG_RECOVER,
                         "Comment not terminated"));
}

/* `<!` that opens none of comment / CDATA / DOCTYPE is an invalid
 * start tag in libxml2 recover: the '<' is dropped and the rest of
 * the run stays text. */
TEST(RecoverPartial2548, InvalidBangMarkupBecomesText) {
    EXPECT_EQ(recover_elem("<r><![CADTaA["), "<r>![CADTaA[</r>");
    EXPECT_EQ(recover_elem("<r><!- x -->"), "<r>!- x --&gt;</r>");
    EXPECT_EQ(recover_elem("<r><!x>"), "<r>!x&gt;</r>");
    EXPECT_EQ(recover_elem("<r><! foo>"), "<r>! foo&gt;</r>");
    std::vector<Diag> d = recover_diags("<r><!x>");
    EXPECT_TRUE(has_diag(d, LEPTRIS_DIAG_UNESCAPED_LT, ""));
}

/* `/' followed by anything but '>' closes the start tag as an empty
 * element at the '/'; the '/' and the rest of the run become text
 * (libxml2 "error parsing attribute name" + "Couldn't find end of
 * Start Tag"). */
TEST(RecoverPartial2548, MalformedSlashDelimiterRecovers) {
    EXPECT_EQ(recover_elem("<r><z/a></r>"), "<r><z/>/a&gt;</r>");
    EXPECT_EQ(recover_elem("<r><z/a>x</r>"), "<r><z/>/a&gt;x</r>");
    EXPECT_EQ(recover_elem("<r><b/\n></r>"), "<r><b/>/\n&gt;</r>");
    EXPECT_EQ(recover_elem("<r><b/ x></r>"), "<r><b/>/ x&gt;</r>");
    EXPECT_EQ(recover_elem("<r><b/ ></r>"), "<r><b/>/ &gt;</r>");
    EXPECT_EQ(recover_elem("<r><b//></r>"), "<r><b/>//&gt;</r>");
    /* After attributes the malformed '/' is an attribute-construct
     * error; the element keeps the attributes parsed so far. */
    EXPECT_EQ(recover_elem("<r a=\"1\"/x>"), "<r a=\"1\"/>");
    EXPECT_EQ(recover_elem("<r a=\"1\"/x>tail"), "<r a=\"1\"/>");
    std::vector<Diag> d = recover_diags("<r><z/a></r>");
    EXPECT_TRUE(has_diag(d, LEPTRIS_DIAG_UNCLOSED_ELEMENT,
                         "Couldn't find end of Start Tag z"));
    d = recover_diags("<r a=\"1\"/x>");
    EXPECT_TRUE(has_diag(d, LEPTRIS_DIAG_RECOVER,
                         "attributes construct error"));
}

/* XML 1.0 requires S before every attribute. libxml2 recover stops
 * the start tag at the missing-whitespace point, commits the
 * attributes parsed so far, and resumes parsing at that attribute
 * name as content. */
TEST(RecoverPartial2548, MissingWhitespaceAttributeStops) {
    EXPECT_EQ(recover_elem("<r a=\"1\" b=\"2\"zc=\"3\" d=\"4\" e=\"5\"/>"),
              "<r a=\"1\" b=\"2\"/>");
    EXPECT_EQ(recover_elem("<r><e1 a=\"1\"b=\"2\"/></r>"),
              "<r><e1 a=\"1\"/>b=\"2\"/&gt;</r>");
    EXPECT_EQ(recover_elem("<r a=\"1\"b=\"2\"/>"), "<r a=\"1\"/>");
    EXPECT_EQ(recover_elem("<r a b=\"2\"/>"), "<r/>");
    std::vector<Diag> d =
        recover_diags("<r a=\"1\" b=\"2\"zc=\"3\" d=\"4\" e=\"5\"/>");
    EXPECT_TRUE(has_diag(d, LEPTRIS_DIAG_RECOVER,
                         "attributes construct error"));
    EXPECT_TRUE(has_diag(d, LEPTRIS_DIAG_UNCLOSED_ELEMENT,
                         "Couldn't find end of Start Tag r"));
}

TEST(RecoverPartial2548, ValuelessAttributeThenAttrAborts) {
    EXPECT_EQ(recover_elem("<r><e1 ie2 id=\"2\">"),
              "<r><e1/>id=\"2\"&gt;</r>");
    EXPECT_EQ(recover_elem("<r><e1 ie2 id=\"2\"></e1></r>"),
              "<r><e1/>id=\"2\"&gt;</r>");
    std::vector<Diag> d = recover_diags("<r><e1 ie2 id=\"2\">");
    EXPECT_TRUE(has_diag(d, LEPTRIS_DIAG_RECOVER,
                         "Specification mandates value for attribute ie2"));
    EXPECT_TRUE(has_diag(d, LEPTRIS_DIAG_RECOVER,
                         "attributes construct error"));
    EXPECT_TRUE(has_diag(d, LEPTRIS_DIAG_UNCLOSED_ELEMENT,
                         "Couldn't find end of Start Tag e1"));
    /* The #2440 shapes are unchanged: a valueless attribute at the
     * tag end is dropped and the tag still closes normally. */
    EXPECT_EQ(recover_elem("<r a><b/></r>"), "<r><b/></r>");
    EXPECT_EQ(recover_elem("<r a=\"1\" b><c/></r>"),
              "<r a=\"1\"><c/></r>");
    EXPECT_EQ(recover_elem("<r a=\"1\" b=\"2\" c/>"), "<r a=\"1\" b=\"2\"/>");
}

/* PI target separator: when the byte after the target is not
 * whitespace (and not the dataless '?'), libxml2 recover records
 * "ParsePI: PI %s space expected" and keeps the bytes as PI data
 * without dropping the separator byte into a single space. */
TEST(RecoverPartial2548, MalformedPiSeparatorSplits) {
    EXPECT_EQ(recover_doc_xml(
                  "<?x\" edconing=\"UTFp-->8\"?><r/>"),
              "<?x \" edconing=\"UTFp-->8\"?><r/>");
    EXPECT_EQ(recover_doc_xml("<r><?x\"y\"?></r>"),
              "<r><?x \"y\"?></r>");
    std::vector<Diag> d = recover_diags("<?x\" edconing=\"UTFp-->8\"?><r/>");
    EXPECT_TRUE(has_diag(d, LEPTRIS_DIAG_RECOVER,
                         "ParsePI: PI x space expected"));
}

/* Malformed entity/char references in attribute values follow the
 * same recover contract as text (#2428): valid references decode and
 * the malformed reference's consumed prefix drops. An undefined
 * entity in a namespace declaration is dropped the same way. */
TEST(RecoverPartial2548, AttributeMalformedRefsRecoverLikeLibxml2) {
    EXPECT_EQ(recover_attr(
                  "<r t=\"a&quot;b&#9;c&#10b;d&#13;e&lt;f&amp;g\">",
                  "t"),
              "a\"b\tcb;d\re<f&g");
    EXPECT_EQ(recover_attr("<r a=\"x&e;y\"/>", "a"), "xy");
    EXPECT_EQ(recover_attr("<r a=\"a& b\"/>", "a"), "a b");
    /* Well-formed predefined/numeric refs keep decoding. */
    EXPECT_EQ(recover_attr("<r a=\"a&quot;b&quot;c\"/>", "a"),
              "a\"b\"c");
    EXPECT_EQ(recover_attr("<r a=\"a&amp;b\"/>", "a"), "a&b");
}

TEST(RecoverPartial2548, XmlnsMalformedRefDropped) {
    EXPECT_EQ(recover_doc_xml("<r xmlns:m=\"urn:m&e;n'\"/>"),
              "<r xmlns:m=\"urn:mn'\"/>");
    EXPECT_EQ(recover_doc_xml("<r xmlns=\"urn:a&e;b\"/>"),
              "<r xmlns=\"urn:ab\"/>");
    EXPECT_EQ(recover_doc_xml("<r xmlns:m=\"urn:m&amp;n\"/>"),
              "<r xmlns:m=\"urn:m&amp;n\"/>");
}

/* REJECT_DOCTYPE is an explicit caller policy, never recovered: a
 * RECOVER parse that hits a DOCTYPE still fails with no tree. */
TEST(RecoverPartial2548, SalvageBlockedByRejectDoctype) {
    const char xml[] = "<r/><!DOCTYPE x>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string_flags(
        xml, std::strlen(xml),
        (LeptrisParseFlags)(LEPTRIS_PARSE_RECOVER |
                            LEPTRIS_PARSE_REJECT_DOCTYPE),
        &st);
    EXPECT_EQ(doc, nullptr);
    EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);
    if (doc) leptris_document_free(doc);
}

/* A max-depth cap breach is a caller policy limit (like the entity
 * budget), never recovered: RECOVER must not turn the truncated parse
 * into a successful partial tree — bindings (leptris-rs
 * parse_with_options_max_depth_bounds_the_parse) pin Error::Parse. */
TEST(RecoverPartial2548, SalvageBlockedByMaxDepthCap) {
    const char xml[] = "<a><b><c/></b></a>";
    LeptrisStatus st = LEPTRIS_OK;
    leptris_set_max_depth(1);
    LeptrisDocument doc = leptris_parse_string_flags(
        xml, std::strlen(xml), LEPTRIS_PARSE_RECOVER, &st);
    leptris_set_max_depth(0);
    EXPECT_EQ(doc, nullptr);
    EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);
    if (doc) leptris_document_free(doc);

    /* leptris_parse_string_ex: the #547 fallback returns a rootless
     * empty document with status PARSE. */
    LeptrisParseOptions opts;
    memset(&opts, 0, sizeof opts);
    opts.recover = 1;
    opts.strict_mode = -1;
    opts.max_depth = 1;
    st = LEPTRIS_OK;
    doc = leptris_parse_string_ex(xml, std::strlen(xml), &opts, &st);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);
    EXPECT_EQ(leptris_document_root(doc), nullptr);
    leptris_document_free(doc);
}
