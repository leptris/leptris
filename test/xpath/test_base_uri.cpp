// test/xpath/test_base_uri.cpp — #2278: documents carry a base/document
// URI, and fn:base-uri() / fn:document-uri() / fn:static-base-uri()
// answer from it instead of the "" constant they used to be.
//
// Surfaces:
//   (1) leptris_parse_file stamps the resolved path as the document
//       URI (leptris_document_uri — additive public API); a string
//       parse carries none; leptris_document_set_uri supplies one
//       for the in-memory shape (xmlReadMemory url / Nokogiri
//       Document.parse(string, url)).
//   (2) fn:base-uri(): the document URI resolved through every
//       xml:base on the root-to-node chain (XML Base — a relative
//       xml:base rides the inherited base, an absolute one replaces
//       it); zero-argument form = the context item; an empty
//       argument = the empty sequence.
//   (3) fn:document-uri(): the document's URI, "" when it has none —
//       and NOT the xml:base-adjusted base. fn:static-base-uri(): the
//       XQuery prolog's `declare base-uri` when the query carries one
//       (the XSD lane's schema document URI), else the context
//       document's URI.
//   (4) fn:doc() resolves a relative URI against the static base URI
//       per RFC 3986 §5.2 — a DOCUMENT-URI base yields its directory
//       (the XSD lane now stamps the schema document's own location,
//       cta0024, and assert011's relative doc() must keep resolving).
//
// Red-first on main: every XPath expectation below answered "".
#include <gtest/gtest.h>

#include <cstdio>
#include <cstring>
#include <string>

#include "leptris.h"
#include "leptris/xquery/xquery.h"

#ifdef _WIN32
#include <direct.h>
#define leptris_test_chdir(p) _chdir(p)
#define leptris_test_getcwd(b, n) _getcwd(b, (int)(n))
#else
#include <unistd.h>
#define leptris_test_chdir(p) chdir(p)
#define leptris_test_getcwd(b, n) getcwd(b, n)
#endif

namespace {

/* A temp file with the given body; returns its path. */
std::string write_temp(const char* name, const char* body) {
    std::string path = std::string(testing::TempDir()) + name;
    FILE* f = fopen(path.c_str(), "wb");
    EXPECT_NE(f, nullptr);
    if (!f) return path;
    fputs(body, f);
    fclose(f);
    return path;
}

/* Evaluate on the document node's root, as a string (caller frees). */
char* eval_string(LeptrisDocument doc, LeptrisElement ctx,
                  const char* expr) {
    LeptrisXPathResult r = leptris_xpath_eval(doc, ctx, expr);
    if (!r) return nullptr;
    char* s = leptris_xpath_result_string(r);
    leptris_xpath_result_free(r);
    return s;
}

std::string eval(LeptrisDocument doc, const char* expr,
                 LeptrisElement ctx = nullptr) {
    char* s = eval_string(doc, ctx, expr);
    std::string out = s ? s : "<null>";
    leptris_free_string(s);
    return out;
}

bool ends_with(const std::string& s, const char* suffix) {
    size_t n = strlen(suffix);
    return s.size() >= n && s.compare(s.size() - n, n, suffix) == 0;
}

/* ---- (1) the document URI on the public surface ---------------------- */

TEST(DocumentUri, ParseFileRecordsTheResolvedPath) {
    std::string path = write_temp("base_uri_doc.xml", "<r><c/></r>");
    LeptrisDocument doc = leptris_parse_file(path.c_str(), nullptr);
    ASSERT_NE(doc, nullptr);
    const char* uri = leptris_document_uri(doc);
    ASSERT_NE(uri, nullptr);
    /* absolute (a temp dir path is absolute on every platform), and
     * the file it was loaded from */
    EXPECT_TRUE(uri[0] == '/' || strchr(uri, ':') != nullptr);
    EXPECT_TRUE(ends_with(uri, "/base_uri_doc.xml"));
    remove(path.c_str());
    leptris_document_free(doc);
}

TEST(DocumentUri, ParseFileRelativePathRidesTheWorkingDirectory) {
    std::string path = write_temp("base_uri_rel.xml", "<r/>");
    std::string dir = testing::TempDir();
    char cwd[4096];
    ASSERT_NE(leptris_test_getcwd(cwd, sizeof(cwd)), nullptr);
    ASSERT_EQ(leptris_test_chdir(dir.c_str()), 0);
    LeptrisDocument doc = leptris_parse_file("base_uri_rel.xml", nullptr);
    char here[4096];
    ASSERT_NE(leptris_test_getcwd(here, sizeof(here)), nullptr);
    ASSERT_EQ(leptris_test_chdir(cwd), 0);
    ASSERT_NE(doc, nullptr);
    const char* uri = leptris_document_uri(doc);
    ASSERT_NE(uri, nullptr);
    /* the same document as the absolute-path parse: cwd + the name,
     * separators folded to the URI form */
    std::string expect = std::string(here) + "/base_uri_rel.xml";
    for (char& c : expect)
        if (c == '\\') c = '/';
    EXPECT_EQ(std::string(uri), expect);
    remove(path.c_str());
    leptris_document_free(doc);
}

TEST(DocumentUri, StringParseCarriesNoUri) {
    const char xml[] = "<r><c/></r>";
    LeptrisDocument doc =
        leptris_parse_string(xml, strlen(xml), nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(leptris_document_uri(doc), nullptr);
    /* and the XPath surface answers "" — the spec answer for a
     * URI-less document, not a stub */
    EXPECT_EQ(eval(doc, "document-uri(/)"), "");
    EXPECT_EQ(eval(doc, "base-uri(/)"), "");
    EXPECT_EQ(eval(doc, "static-base-uri()"), "");
    leptris_document_free(doc);
}

TEST(DocumentUri, SetUriSuppliesTheUrlAndClears) {
    const char xml[] = "<r><c/></r>";
    LeptrisDocument doc =
        leptris_parse_string(xml, strlen(xml), nullptr);
    ASSERT_NE(doc, nullptr);
    /* NULL document is rejected; the URI is copied (the caller's
     * buffer may go) and document-owned */
    EXPECT_EQ(leptris_document_set_uri(
                  nullptr, "http://example.org/x.xml"),
              LEPTRIS_ERROR_NULL_ARG);
    char url[] = "http://example.org/dir/x.xml";
    ASSERT_EQ(leptris_document_set_uri(doc, url), LEPTRIS_OK);
    url[0] = 'X';
    EXPECT_STREQ(leptris_document_uri(doc), "http://example.org/dir/x.xml");
    EXPECT_EQ(eval(doc, "document-uri(/)"), "http://example.org/dir/x.xml");
    EXPECT_EQ(eval(doc, "base-uri(.)"), "http://example.org/dir/x.xml");
    /* NULL (and "") clears — back to the URI-less string-parse state */
    ASSERT_EQ(leptris_document_set_uri(doc, nullptr), LEPTRIS_OK);
    EXPECT_EQ(leptris_document_uri(doc), nullptr);
    ASSERT_EQ(leptris_document_set_uri(doc, ""), LEPTRIS_OK);
    EXPECT_EQ(leptris_document_uri(doc), nullptr);
    leptris_document_free(doc);
}

/* ---- (2) fn:base-uri() ------------------------------------------------ */

TEST(BaseUri, ParsedFileAnswersItsPathForEveryNode) {
    std::string path = write_temp("cta0021.v01.xml",
                                  "<doc><event type=\"date\">"
                                  "<when>2010-10-16</when></event></doc>");
    LeptrisDocument doc = leptris_parse_file(path.c_str(), nullptr);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    /* saxonData/CTA/cta0021's own test: the verdict is decided by the
     * document's base URI — v01 loads from a path ending .v01.xml */
    EXPECT_EQ(eval(doc, "ends-with(base-uri(.), 'cta0021.v01.xml')",
                   root),
              "true");
    /* the zero-argument form rides the context item; the document
     * node answers the document URI; a descendant inherits it */
    EXPECT_EQ(eval(doc, "ends-with(base-uri(), 'cta0021.v01.xml')",
                   root),
              "true");
    EXPECT_EQ(eval(doc, "ends-with(base-uri(/), 'cta0021.v01.xml')"),
              "true");
    EXPECT_EQ(eval(doc,
                   "ends-with(base-uri(/doc/event/when), 'cta0021.v01.xml')"),
              "true");
    /* a text node rides its parent's base (XDM) */
    EXPECT_EQ(eval(doc,
                   "ends-with(base-uri(/doc/event/when/text()),"
                   " 'cta0021.v01.xml')"),
              "true");
    /* the sibling instance loaded from the other name answers the
     * other URI — the false arm that selects xs:error for n01 */
    EXPECT_EQ(eval(doc, "ends-with(base-uri(.), 'cta0021.n01.xml')",
                   root),
              "false");
    remove(path.c_str());
    leptris_document_free(doc);
}

TEST(BaseUri, XmlBaseChainResolvesOverTheDocumentUri) {
    const char xml[] =
        "<a xml:base=\"sub/\"><b xml:base=\"more/x.xml\"><c xml:base=\"y/\">"
        "<d/></c></b></a>";
    LeptrisDocument doc =
        leptris_parse_string(xml, strlen(xml), nullptr);
    ASSERT_NE(doc, nullptr);
    ASSERT_EQ(leptris_document_set_uri(
                  doc, "http://example.org/dir/doc.xml"),
              LEPTRIS_OK);
    /* each xml:base rides the base inherited from above */
    EXPECT_EQ(eval(doc, "base-uri(/a)"), "http://example.org/dir/sub/");
    EXPECT_EQ(eval(doc, "base-uri(/a/b)"),
              "http://example.org/dir/sub/more/x.xml");
    /* c's relative xml:base resolves against b's, not the document */
    EXPECT_EQ(eval(doc, "base-uri(/a/b/c)"),
              "http://example.org/dir/sub/more/y/");
    /* no xml:base: the nearest ancestor's base */
    EXPECT_EQ(eval(doc, "base-uri(/a/b/c/d)"),
              "http://example.org/dir/sub/more/y/");
    leptris_document_free(doc);
}

TEST(BaseUri, AbsoluteXmlBaseReplacesAndRelativeDotSegmentsFold) {
    const char xml[] =
        "<a xml:base=\"http://example.org/dir/doc.xml\">"
        "<b xml:base=\"http://other.org/z.xml\"><c/></b>"
        "<d xml:base=\"../up/q.xml\"><e/></d></a>";
    LeptrisDocument doc =
        leptris_parse_string(xml, strlen(xml), nullptr);
    ASSERT_NE(doc, nullptr);
    /* an absolute xml:base replaces the inherited base wholesale;
     * RFC 3986 §5.2.4 folds the ".." against the inherited dir */
    EXPECT_EQ(eval(doc, "base-uri(/a/b)"), "http://other.org/z.xml");
    EXPECT_EQ(eval(doc, "base-uri(/a/b/c)"), "http://other.org/z.xml");
    EXPECT_EQ(eval(doc, "base-uri(/a/d/e)"),
              "http://example.org/up/q.xml");
    leptris_document_free(doc);
}

TEST(BaseUri, XmlBaseOnAFileDocumentRidesTheFilePath) {
    std::string path = write_temp("base_uri_xb.xml",
                                  "<a xml:base=\"sub/\"><b/></a>");
    LeptrisDocument doc = leptris_parse_file(path.c_str(), nullptr);
    ASSERT_NE(doc, nullptr);
    const char* uri = leptris_document_uri(doc);
    ASSERT_NE(uri, nullptr);
    /* the xml:base resolves against the plain-path document URI the
     * same way it resolves against a URL */
    std::string expect = std::string(uri);
    size_t slash = expect.rfind('/');
    ASSERT_NE(slash, std::string::npos);
    expect = expect.substr(0, slash + 1) + "sub/";
    EXPECT_EQ(eval(doc, "base-uri(/a)"), expect);
    EXPECT_EQ(eval(doc, "base-uri(/a/b)"), expect);
    remove(path.c_str());
    leptris_document_free(doc);
}

TEST(BaseUri, EmptyArgumentIsTheEmptySequence) {
    const char xml[] = "<r><c/></r>";
    LeptrisDocument doc =
        leptris_parse_string(xml, strlen(xml), nullptr);
    ASSERT_NE(doc, nullptr);
    ASSERT_EQ(leptris_document_set_uri(doc, "http://e.org/d.xml"),
              LEPTRIS_OK);
    /* base-uri(()) is () — not the context item's base */
    EXPECT_EQ(eval(doc, "count(base-uri(()))"), "0");
    EXPECT_EQ(eval(doc, "count(base-uri(/r/c))"), "1");
    EXPECT_EQ(eval(doc, "count(document-uri(()))"), "0");
    leptris_document_free(doc);
}

/* ---- (3) fn:document-uri() / fn:static-base-uri() -------------------- */

TEST(DocumentUri, FunctionIsTheDocumentUriNotTheXmlBase) {
    const char xml[] = "<a xml:base=\"http://other.org/sub/\"><b/></a>";
    LeptrisDocument doc =
        leptris_parse_string(xml, strlen(xml), nullptr);
    ASSERT_NE(doc, nullptr);
    ASSERT_EQ(leptris_document_set_uri(
                  doc, "http://example.org/dir/doc.xml"),
              LEPTRIS_OK);
    /* xml:base moves the BASE, never the document URI */
    EXPECT_EQ(eval(doc, "document-uri(/)"),
              "http://example.org/dir/doc.xml");
    EXPECT_EQ(eval(doc, "document-uri(/a/b)"),
              "http://example.org/dir/doc.xml");
    EXPECT_EQ(eval(doc, "base-uri(/a/b)"), "http://other.org/sub/");
    leptris_document_free(doc);
}

TEST(StaticBaseUri, StandaloneEngineDefaultsToTheDocumentUri) {
    std::string path = write_temp("base_uri_sb.xml", "<r/>");
    LeptrisDocument doc = leptris_parse_file(path.c_str(), nullptr);
    ASSERT_NE(doc, nullptr);
    /* the XPath static context's base URI defaults to the document's */
    EXPECT_TRUE(ends_with(eval(doc, "static-base-uri()"),
                          "/base_uri_sb.xml"));
    EXPECT_EQ(eval(doc, "static-base-uri() = document-uri(/)"), "true");
    remove(path.c_str());
    leptris_document_free(doc);
}

/* ---- (4) the static base URI in an XQuery prolog -------------------- */

TEST(StaticBaseUri, PrologDeclarationIsTheStaticBaseAndResolvesDoc) {
    const char xml[] = "<r/>";
    LeptrisDocument doc =
        leptris_parse_string(xml, strlen(xml), nullptr);
    ASSERT_NE(doc, nullptr);
    std::string target = write_temp("base_uri_target.xml",
                                    "<x><y/></x>");
    /* a DOCUMENT-URI base (the XSD lane's schema document location,
     * cta0024's shape): static-base-uri() answers it verbatim, and
     * a relative doc() resolves to its DIRECTORY (RFC 3986 §5.2) */
    std::string dir = testing::TempDir();
    std::string base = dir + "host.xsd";
    for (char& c : base)
        if (c == '\\') c = '/';
    std::string q = "declare base-uri \"" + base + "\"; "
                    "static-base-uri()";
    LeptrisXQuery xq = leptris_xquery_parse(q.c_str(), q.size());
    ASSERT_NE(xq, nullptr);
    LeptrisXPathResult r = leptris_xquery_eval(xq, doc, nullptr);
    ASSERT_NE(r, nullptr);
    char* s = leptris_xpath_result_string(r);
    ASSERT_NE(s, nullptr);
    EXPECT_EQ(std::string(s), base);
    leptris_free_string(s);
    leptris_xpath_result_free(r);
    leptris_xquery_free(xq);

    q = "declare base-uri \"" + base +
        "\"; count(doc('base_uri_target.xml')/x/y)";
    xq = leptris_xquery_parse(q.c_str(), q.size());
    ASSERT_NE(xq, nullptr);
    r = leptris_xquery_eval(xq, doc, nullptr);
    ASSERT_NE(r, nullptr) << "doc() must resolve against the base's directory";
    EXPECT_EQ(leptris_xpath_result_number(r), 1.0);
    leptris_xpath_result_free(r);
    leptris_xquery_free(xq);

    /* the directory-with-trailing-slash spelling resolves the same */
    q = "declare base-uri \"" + dir +
        "/\"; count(doc('base_uri_target.xml')/x/y)";
    xq = leptris_xquery_parse(q.c_str(), q.size());
    ASSERT_NE(xq, nullptr);
    r = leptris_xquery_eval(xq, doc, nullptr);
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(leptris_xpath_result_number(r), 1.0);
    leptris_xpath_result_free(r);
    leptris_xquery_free(xq);

    /* and the loaded document names where it came from */
    q = "declare base-uri \"" + base +
        "\"; ends-with(document-uri(doc('base_uri_target.xml')),"
        " 'base_uri_target.xml')";
    xq = leptris_xquery_parse(q.c_str(), q.size());
    ASSERT_NE(xq, nullptr);
    r = leptris_xquery_eval(xq, doc, nullptr);
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(leptris_xpath_result_boolean(r), 1);
    leptris_xpath_result_free(r);
    leptris_xquery_free(xq);

    remove(target.c_str());
    leptris_document_free(doc);
}

} // namespace
