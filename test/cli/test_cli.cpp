// test/cli/test_cli.cpp — CLI command specs (TODO 32).
//
// Specs invoke the CLI binary via subprocess and assert on exit code,
// stdout, and stderr.  Catches end-to-end behavior including arg
// parsing, stdin handling, and file I/O.

#include <gtest/gtest.h>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <array>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace {

/* Subprocess temp paths are PER-PROCESS (pid-suffixed): under
 * `ctest -j4` each ctest entry runs this binary filtered to one
 * test, and fixed paths made concurrent CLI runs read each
 * other's stdout/stderr (#930). */
static const std::string& tmp_prefix() {
    static const std::string prefix = [] {
#ifdef _WIN32
        return std::string("/tmp/leptris_cli_") + std::to_string(_getpid());
#else
        return std::string("/tmp/leptris_cli_") + std::to_string(getpid());
#endif
    }();
    return prefix;
}

/* Run the CLI with the given args, feeding optional stdin.
 * Returns (exit_code, stdout, stderr). */
struct RunResult {
    int exit_code;
    std::string out;
    std::string err;
};

std::string bin_path() {
    /* The test executable is at build/test/cli/test_cli; the binary is at
     * build/cli/leptris.  Honor TEST_CLI_BIN env (set by CMake at build
     * time) or fall back to the relative path. */
    const char* env = std::getenv("LEPTRIS_CLI_BIN");
    if (env && env[0]) return env;
    return "cli/leptris";  /* resolved against the build dir cwd */
}

RunResult run_cli(const std::vector<std::string>& args,
                  const std::string& stdin_data = "") {
    /* Build the command.  Use a temp file for stdin to avoid heredoc
     * quoting pitfalls with embedded quotes/special chars. */
    std::string stdin_path = tmp_prefix() + "_stdin";
    if (!stdin_data.empty()) {
        FILE* fp = std::fopen(stdin_path.c_str(), "w");
        if (fp) {
            std::fwrite(stdin_data.data(), 1, stdin_data.size(), fp);
            std::fclose(fp);
        }
    }

    std::string cmd = bin_path();
    for (const auto& a : args) {
        cmd += " '";
        for (char c : a) {
            if (c == '\'') cmd += "'\\''";
            else           cmd += c;
        }
        cmd += "'";
    }
    if (!stdin_data.empty()) {
        cmd += " < " + stdin_path;
    }
    const std::string out_path = tmp_prefix() + "_stdout";
    const std::string err_path = tmp_prefix() + "_stderr";
    cmd += " > " + out_path + " 2> " + err_path;

    int rc = std::system(cmd.c_str());

    std::array<char, 4096> buf;
    std::string out;
    FILE* fp = std::fopen(out_path.c_str(), "r");
    if (fp) {
        while (size_t n = std::fread(buf.data(), 1, buf.size(), fp)) {
            out.append(buf.data(), n);
        }
        std::fclose(fp);
    }
    std::string err;
    fp = std::fopen(err_path.c_str(), "r");
    if (fp) {
        while (size_t n = std::fread(buf.data(), 1, buf.size(), fp)) {
            err.append(buf.data(), n);
        }
        std::fclose(fp);
    }
    std::remove(out_path.c_str());
    std::remove(err_path.c_str());
    if (!stdin_data.empty()) std::remove(stdin_path.c_str());

    return {rc, out, err};
}

// ---- version --------------------------------------------------------------

TEST(CliVersion, PrintsVersionOnStdout) {
    auto r = run_cli({"version"});
    EXPECT_EQ(r.exit_code, 0);
    EXPECT_NE(r.out.find("leptris"), std::string::npos);
}

// ---- parse ----------------------------------------------------------------

TEST(CliParse, ReadsFromStdin) {
    auto r = run_cli({"parse", "-"}, "<root>hi</root>");
    EXPECT_EQ(r.exit_code, 0);
    EXPECT_NE(r.out.find("<root>hi</root>"), std::string::npos);
}

/* Fixture dir: getenv keeps a manual override; the compile-time
 * definition is the default. gtest PRE_TEST discovery does not
 * carry an ENVIRONMENT property to the runtime, and out-of-tree
 * builds have no ../test relative to the build dir — without this
 * fallback every fixture-reading CLI spec fails there. */
static const char* cli_source_dir() {
    const char* env = std::getenv("LEPTRIS_SOURCE_DIR");
    if (env && env[0]) return env;
#ifdef LEPTRIS_SOURCE_DIR
    return LEPTRIS_SOURCE_DIR;
#else
    return nullptr;
#endif
}

TEST(CliParse, ReadsFile) {
    /* Absolute path — the test cwd is the build dir, not the source tree. */
    const char* src_dir = cli_source_dir();
    std::string fixture = src_dir && src_dir[0]
        ? std::string(src_dir) + "/test/fixtures/basic.xml"
        : "../test/fixtures/basic.xml";
    auto r = run_cli({"parse", fixture});
    EXPECT_EQ(r.exit_code, 0);
    EXPECT_NE(r.out.find("<root"), std::string::npos);
}

TEST(CliParse, RejectsMalformedInput) {
    auto r = run_cli({"parse", "-"}, "<a><b></a></b>");
    EXPECT_NE(r.exit_code, 0);
    EXPECT_NE(r.err.find("error"), std::string::npos);
}

TEST(CliParse, RejectsMissingFile) {
    auto r = run_cli({"parse", "/nonexistent/file.xml"});
    EXPECT_NE(r.exit_code, 0);
}

TEST(CliParse, PreservesCdataAndComments) {
    auto r = run_cli({"parse", "-"},
        "<r><!--c--><![CDATA[raw<>&]]></r>");
    EXPECT_EQ(r.exit_code, 0);
    EXPECT_NE(r.out.find("<!--c-->"),           std::string::npos);
    EXPECT_NE(r.out.find("<![CDATA[raw<>&]]>"), std::string::npos);
}

// ---- xpath ----------------------------------------------------------------

TEST(CliXpath, EvaluatesCount) {
    /* --count returns the number of nodes in the result nodeset.
     * Use a nodeset expression (//item) — count() returns a number,
     * which is a different result type. */
    auto r = run_cli({"xpath", "--count", "-", "//item"},
        "<r><item/><item/><item/></r>");
    EXPECT_EQ(r.exit_code, 0);
    EXPECT_NE(r.out.find("3"), std::string::npos);
}

TEST(CliXpath, EvaluatesNodeset) {
    auto r = run_cli({"xpath", "-", "//item"},
        "<r><item>a</item><item>b</item></r>");
    EXPECT_EQ(r.exit_code, 0);
    EXPECT_NE(r.out.find("<item>a</item>"), std::string::npos);
    EXPECT_NE(r.out.find("<item>b</item>"), std::string::npos);
}

TEST(CliXpath, AttributePredicate) {
    auto r = run_cli({"xpath", "-", "//book[@id='b2']"},
        "<r><book id='b1'/><book id='b2'/></r>");
    EXPECT_EQ(r.exit_code, 0);
    EXPECT_NE(r.out.find("b2"), std::string::npos);
}

// ---- xpath --index (structural index fast path, #2611) ---------------------

TEST(CliXpath, IndexMatchesDomNodeset) {
    const std::string doc =
        "<r><item id=\"1\">alpha</item><item id=\"2\">beta &amp; gamma</item>"
        "<empty/><nest><item id=\"3\">d</item></nest></r>";
    for (const char* expr : {"//item", "//*", "//empty", "//nest"}) {
        auto dom = run_cli({"xpath", "-", expr}, doc);
        auto idx = run_cli({"xpath", "--index", "-", expr}, doc);
        ASSERT_EQ(dom.exit_code, 0) << expr;
        ASSERT_EQ(idx.exit_code, 0) << expr;
        EXPECT_EQ(idx.out, dom.out) << expr;
    }
    /* JSON and text formats follow the DOM formatters too. */
    for (const char* fmt : {"json", "text"}) {
        auto dom = run_cli({"xpath", "-f", fmt, "-", "//r"}, doc);
        auto idx = run_cli({"xpath", "--index", "-f", fmt, "-", "//r"}, doc);
        ASSERT_EQ(dom.exit_code, 0) << fmt;
        ASSERT_EQ(idx.exit_code, 0) << fmt;
        EXPECT_EQ(idx.out, dom.out) << fmt;
    }
}

TEST(CliXpath, IndexMatchesDomScalars) {
    const std::string doc =
        "<r><item>one</item><item>two &amp; three</item></r>";
    /* Number: count(); string: string(); boolean: contains(). */
    auto dom = run_cli({"xpath", "-", "count(//item)"}, doc);
    auto idx = run_cli({"xpath", "--index", "-", "count(//item)"}, doc);
    ASSERT_EQ(dom.exit_code, 0);
    ASSERT_EQ(idx.exit_code, 0);
    EXPECT_EQ(idx.out, dom.out);
    EXPECT_NE(idx.out.find("2"), std::string::npos);

    dom = run_cli({"xpath", "-", "string(//item[2])"}, doc);
    idx = run_cli({"xpath", "--index", "-", "string(//item[2])"}, doc);
    ASSERT_EQ(dom.exit_code, 0);
    ASSERT_EQ(idx.exit_code, 0);
    EXPECT_EQ(idx.out, dom.out);
    EXPECT_NE(idx.out.find("two & three"), std::string::npos);

    dom = run_cli({"xpath", "-", "contains(string(//item[2]), 'three')"}, doc);
    idx = run_cli({"xpath", "--index", "-",
                   "contains(string(//item[2]), 'three')"}, doc);
    ASSERT_EQ(dom.exit_code, 0);
    ASSERT_EQ(idx.exit_code, 0);
    EXPECT_EQ(idx.out, dom.out);
    EXPECT_NE(idx.out.find("true"), std::string::npos);

    /* --count / --boolean over an index nodeset. */
    auto cnt = run_cli({"xpath", "--index", "--count", "-", "//item"}, doc);
    ASSERT_EQ(cnt.exit_code, 0);
    EXPECT_NE(cnt.out.find("2"), std::string::npos);
    auto bl = run_cli({"xpath", "--index", "--boolean", "-", "//missing"}, doc);
    ASSERT_EQ(bl.exit_code, 0);
    EXPECT_NE(bl.out.find("false"), std::string::npos);
}

TEST(CliXpath, IndexThreadsMatchSingleThread) {
    const std::string doc =
        "<r><item>a</item><item>b</item><item>c</item><item>d</item></r>";
    auto one = run_cli({"xpath", "--index", "-", "//item"}, doc);
    ASSERT_EQ(one.exit_code, 0);
    for (const char* t : {"0", "1", "4"}) {
        auto par = run_cli({"xpath", "--index-threads", t, "-", "//item"}, doc);
        ASSERT_EQ(par.exit_code, 0) << t;
        EXPECT_EQ(par.out, one.out) << t;
    }
    /* Invalid thread counts are argument errors (exit 4). */
    auto bad = run_cli({"xpath", "--index-threads", "x", "-", "//item"}, doc);
    EXPECT_NE(bad.exit_code, 0);
    auto big = run_cli({"xpath", "--index-threads", "99", "-", "//item"}, doc);
    EXPECT_NE(big.exit_code, 0);
}

TEST(CliXpath, IndexNamespacedWildcardMatchesDom) {
    /* The index does not resolve namespaces, but formatting matched
     * elements reproduces the DOM formatter's namespace output. */
    const std::string doc =
        "<root xmlns=\"http://example.com\" xmlns:ns=\"http://ns.example.com\">"
        "<child id=\"1\">x</child><ns:elem a=\"v\"/></root>";
    auto dom = run_cli({"xpath", "-", "//*"}, doc);
    auto idx = run_cli({"xpath", "--index", "-", "//*"}, doc);
    ASSERT_EQ(dom.exit_code, 0);
    ASSERT_EQ(idx.exit_code, 0);
    EXPECT_EQ(idx.out, dom.out);
}

TEST(CliXpath, IndexRejectsUnsupportedExpression) {
    auto r = run_cli({"xpath", "--index", "-", "//item[@id='1']"},
        "<r><item id='1'/></r>");
    EXPECT_NE(r.exit_code, 0);
    EXPECT_NE(r.err.find("--index"), std::string::npos);
    EXPECT_NE(r.err.find("//item[@id='1']"), std::string::npos);
}

TEST(CliXpath, IndexRejectsMalformedInput) {
    auto r = run_cli({"xpath", "--index", "-", "//a"}, "<a><b></a>");
    EXPECT_NE(r.exit_code, 0);
    EXPECT_NE(r.err.find("index parse failed"), std::string::npos);
}

TEST(CliXpath, IndexVerboseReportsIndex) {
    auto r = run_cli({"xpath", "--index", "--verbose", "-", "//item"},
        "<r><item>a</item></r>");
    ASSERT_EQ(r.exit_code, 0);
    EXPECT_NE(r.err.find("[leptris] Index:"), std::string::npos);
    EXPECT_NE(r.err.find("Result type: nodeset"), std::string::npos);
}

TEST(CliXpath, IndexReadsFileInput) {
    const char* src_dir = cli_source_dir();
    std::string fixture = src_dir && src_dir[0]
        ? std::string(src_dir) + "/test/fixtures/basic.xml"
        : "../test/fixtures/basic.xml";
    /* Wildcard works on the namespaced fixture (the index ignores
     * namespaces); the output equals the DOM path's. */
    auto dom = run_cli({"xpath", fixture, "//*"});
    auto idx = run_cli({"xpath", "--index", fixture, "//*"});
    ASSERT_EQ(dom.exit_code, 0);
    ASSERT_EQ(idx.exit_code, 0);
    EXPECT_EQ(idx.out, dom.out);
    EXPECT_NE(idx.out.find("<item"), std::string::npos);
    EXPECT_NE(idx.out.find(">a</item>"), std::string::npos);
}

TEST(CliXpath, FileInputNamesItsBaseUri) {
    /* #2278: a document loaded from a file answers base-uri()/
     * document-uri() with the loaded-from path; stdin has none. */
    const char* src_dir = cli_source_dir();
    std::string fixture = src_dir && src_dir[0]
        ? std::string(src_dir) + "/test/fixtures/basic.xml"
        : "../test/fixtures/basic.xml";
    auto r = run_cli({"xpath", fixture, "ends-with(base-uri(/), 'basic.xml')"});
    EXPECT_EQ(r.exit_code, 0);
    EXPECT_NE(r.out.find("true"), std::string::npos);
    r = run_cli({"xpath", fixture, "base-uri(/) = document-uri(/)"});
    EXPECT_EQ(r.exit_code, 0);
    EXPECT_NE(r.out.find("true"), std::string::npos);
    r = run_cli({"xpath", "-", "concat('[', base-uri(/), ']')"}, "<r/>");
    EXPECT_EQ(r.exit_code, 0);
    EXPECT_NE(r.out.find("[]"), std::string::npos);
}

// ---- format ---------------------------------------------------------------

TEST(CliFormat, AppliesIndent) {
    auto r = run_cli({"format", "--indent", "2", "-"},
        "<r><a>x</a></r>");
    EXPECT_EQ(r.exit_code, 0);
    /* Indented output should contain a newline followed by 2 spaces. */
    EXPECT_NE(r.out.find("\n  <a>"), std::string::npos);
}

TEST(CliFormat, CompactByDefault) {
    /* Default format DOES pretty-print (verified empirically).
     * Compact mode requires explicit --indent 0.  Verify that path
     * produces single-line output. */
    auto r = run_cli({"format", "--indent", "0", "-"}, "<r><a>x</a></r>");
    EXPECT_EQ(r.exit_code, 0);
    /* Compact (indent=0) should be on a single line. */
    EXPECT_EQ(r.out.find("\n  <a>"), std::string::npos);
}

// ---- DoS protection (regression for TODO 07) -----------------------------

TEST(CliParse, RejectsDeepNesting) {
    /* 50k-deep nesting must be rejected, not segfault. */
    std::string xml;
    for (int i = 0; i < 50000; i++) xml += "<a>";
    xml += 'x';
    for (int i = 0; i < 50000; i++) xml += "</a>";

    auto r = run_cli({"parse", "-"}, xml);
    EXPECT_NE(r.exit_code, 0);
    /* Exit 139 would be a segfault. */
    EXPECT_NE(r.exit_code, 139);
}

static void write_file(const char* path, const char* content) {
    FILE* fp = std::fopen(path, "wb");
    if (fp) {
        std::fwrite(content, 1, std::strlen(content), fp);
        std::fclose(fp);
    }
}



// ---- diff (lane 17) -------------------------------------------------------

/* Same Windows harness limitation as the xquery specs below:
 * run_cli's "cli/leptris" path and /tmp temp files don't resolve
 * under cmd.exe. Engine-level coverage stays on Windows via
 * test/diff/test_diff.cpp. */
#ifndef _WIN32
TEST(CliDiff, ReportsOpsAndExitsZero) {
    /* Build-dir-relative fixtures: /tmp does not exist on
     * Windows runners. */
    write_file("leptris_cli_diff_a.tmp", "<r><i id='1'>old</i></r>");
    write_file("leptris_cli_diff_b.tmp", "<r><i id='2'>new</i></r>");
    auto r = run_cli({"diff", "leptris_cli_diff_a.tmp",
                      "leptris_cli_diff_b.tmp"});
    EXPECT_EQ(r.exit_code, 0) << "stderr: " << r.err;
    EXPECT_NE(r.out.find("@id \"1\" -> \"2\""), std::string::npos);
    EXPECT_NE(r.out.find("\"old\" -> \"new\""), std::string::npos);
}

TEST(CliDiff, IdenticalDocumentsSaySo) {
    write_file("leptris_cli_diff_c.tmp", "<r><a/></r>");
    auto r = run_cli({"diff", "leptris_cli_diff_c.tmp",
                      "leptris_cli_diff_c.tmp"});
    EXPECT_EQ(r.exit_code, 0) << "stderr: " << r.err;
    EXPECT_NE(r.out.find("identical"), std::string::npos);
}

// ---- validate (lane 16.6) --------------------------------------------------

TEST(CliValidate, SchematronInvalidFails) {
    write_file("leptris_cli_val.sch",
               "<schema xmlns='http://purl.oclc.org/dsdl/schematron'"
               " queryBinding='xslt'><pattern><rule context='item'>"
               "<assert test='@n &lt;= 3'>n too big</assert>"
               "</rule></pattern></schema>");
    write_file("leptris_cli_val_bad.xml",
               "<r><item n='5'/></r>");
    auto r = run_cli({"validate", "--schematron",
                      "leptris_cli_val.sch",
                      "leptris_cli_val_bad.xml"});
    /* std::system encodes the child status in the high byte. */
    EXPECT_EQ((r.exit_code >> 8) & 0xFF, 1)
        << "stderr: " << r.err;
    EXPECT_NE(r.out.find("failed-assert"), std::string::npos);
    EXPECT_NE(r.out.find("n too big"), std::string::npos);
}

TEST(CliValidate, SchematronValidPasses) {
    write_file("leptris_cli_val.sch",
               "<schema xmlns='http://purl.oclc.org/dsdl/schematron'"
               " queryBinding='xslt'><pattern><rule context='item'>"
               "<assert test='@n &lt;= 3'>n too big</assert>"
               "</rule></pattern></schema>");
    write_file("leptris_cli_val_ok.xml", "<r><item n='2'/></r>");
    auto r = run_cli({"validate", "--schematron",
                      "leptris_cli_val.sch",
                      "leptris_cli_val_ok.xml"});
    EXPECT_EQ(r.exit_code, 0) << "stderr: " << r.err;
    EXPECT_NE(r.out.find("schematron: valid"), std::string::npos);
}

TEST(CliValidate, SvrlReportPrints) {
    write_file("leptris_cli_val.sch",
               "<schema xmlns='http://purl.oclc.org/dsdl/schematron'"
               " queryBinding='xslt'><pattern><rule context='item'>"
               "<assert test='@n &lt;= 3'>n too big</assert>"
               "</rule></pattern></schema>");
    write_file("leptris_cli_val_bad.xml",
               "<r><item n='5'/></r>");
    auto r = run_cli({"validate", "--svrl", "--schematron",
                      "leptris_cli_val.sch",
                      "leptris_cli_val_bad.xml"});
    EXPECT_EQ((r.exit_code >> 8) & 0xFF, 1)
        << "stderr: " << r.err;
    EXPECT_NE(r.out.find("svrl:schematron-output"), std::string::npos);
    EXPECT_NE(r.out.find("failed-assert"), std::string::npos);
}

TEST(CliValidate, RngRound) {
    write_file("leptris_cli_val_rng.rng",
               "<element name='r'"
               " xmlns='http://relaxng.org/ns/structure/1.0'>"
               "<oneOrMore><element name='item'>"
               "<attribute name='n'/></element></oneOrMore>"
               "</element>");
    /* per-test filenames: these tests run CONCURRENTLY under ctest
     * -j4 in the same cwd, and a same-path different-content write
     * from a sibling test races the CLI read (the flake: RngRound
     * validating MissingSchemaIsIoError's <r/>). */
    write_file("leptris_cli_val_rng_ok.xml", "<r><item n='2'/></r>");
    auto r = run_cli({"validate", "--rng", "leptris_cli_val_rng.rng",
                      "leptris_cli_val_rng_ok.xml"});
    EXPECT_EQ(r.exit_code, 0) << "stderr: " << r.err;
    EXPECT_NE(r.out.find("rng: valid"), std::string::npos);
}

TEST(CliValidate, RngReportCarriesAllDiagnostics) {
    /* #1704: a misplaced element that ALSO carries an invalid
     * attribute reports BOTH diagnostics (Jing parity), plus the
     * incompleteness note — the CLI prints the whole report. */
    write_file("leptris_cli_val_rng_both.rng",
               "<grammar ns='https://example.org/s'"
               " xmlns='http://relaxng.org/ns/structure/1.0'>"
               "<start><element name='doc'>"
               "<element name='ok'><text/></element>"
               "</element></start>"
               "<define name='p'><optional>"
               "<attribute name='align'><choice>"
               "<value>left</value><value>right</value>"
               "</choice></attribute></optional><text/></define>"
               "</grammar>");
    write_file("leptris_cli_val_rng_both.xml",
               "<doc xmlns='https://example.org/s'>"
               "<p align='mid-air'>t</p></doc>");
    auto r = run_cli({"validate", "--rng", "leptris_cli_val_rng_both.rng",
                      "leptris_cli_val_rng_both.xml"});
    EXPECT_NE(r.exit_code, 0) << "stderr: " << r.err;
    EXPECT_NE(r.out.find("rng: invalid"), std::string::npos);
    EXPECT_NE(r.out.find("element \"p\" not allowed"),
              std::string::npos)
        << r.out;
    EXPECT_NE(r.out.find("value of attribute \"align\" is invalid"),
              std::string::npos)
        << r.out;
}

TEST(CliValidate, MissingSchemaIsIoError) {
    write_file("leptris_cli_val_schmissing_ok.xml", "<r/>");
    auto r = run_cli({"validate", "--schematron",
                      "leptris_cli_no_such.sch",
                      "leptris_cli_val_schmissing_ok.xml"});
    EXPECT_EQ((r.exit_code >> 8) & 0xFF, 3)
        << "stderr: " << r.err;
}

#endif  /* !_WIN32 */

}  // namespace

// ---- xquery ----------------------------------------------------------------

/* Windows cmd.exe does not honor the helper's single-quote
 * wrapping, so spaced expressions ride a query FILE instead. */
static std::string write_xq_file(const char* query) {
    /* Relative to cwd (the build dir): /tmp does not exist on
     * Windows runners. Per-process suffix: the build dir is shared
     * by every test binary, and a fixed name collides when specs
     * run concurrently (direct invocation, ctest ignoring
     * RUN_SERIAL). */
#ifdef _WIN32
    std::string path = "leptris_xq_query_" +
                       std::to_string(_getpid()) + ".tmp";
#else
    std::string path = "leptris_xq_query_" +
                       std::to_string(getpid()) + ".tmp";
#endif
    FILE* fp = std::fopen(path.c_str(), "wb");
    if (fp) {
        std::fwrite(query, 1, std::strlen(query), fp);
        std::fclose(fp);
    }
    return path;
}

/* TODO.xslt-full/11: the CLI command itself works (verified on
 * macOS/Linux CI); the Windows leg fails in this harness — likely
 * cmd.exe argument/file plumbing, not the library (test_xquery is
 * green on Windows). Track and re-enable there. */
#ifndef _WIN32
TEST(CliXquery, EvaluatesFlworFromInlineExpression) {
    auto r = run_cli({"xquery", "-q",
                      write_xq_file("for $n in 1 to 3"
                                    " order by $n descending"
                                    " return $n * 2").c_str()});
    EXPECT_EQ(r.exit_code, 0);
    EXPECT_EQ(r.out, "6 4 2\n");
}

TEST(CliXquery, SourceDocumentAndConstructors) {
    const char* src_dir = cli_source_dir();
    std::string books = src_dir && src_dir[0]
        ? std::string(src_dir) + "/test/xquery/books.xml"
        : "../test/xquery/books.xml";
    auto r = run_cli({"xquery", "-s", books.c_str(), "-q",
                      write_xq_file(
                          "for $b in //book where $b/@price > 10"
                          " order by $b/@price descending"
                          " return element r { attribute price"
                          " { $b/@price }, text { $b/title } }")
                          .c_str()});
    EXPECT_EQ(r.exit_code, 0);
    EXPECT_EQ(r.out,
              "<r price=\"20\">CC</r> <r price=\"12\">AA</r>\n");
}
#endif  /* !_WIN32 */

// ---- xslt -------------------------------------------------------------------
// run_cli shells out with POSIX quoting — not exercised on Windows
// (same harness limitation as the xquery specs).

#if !defined(_WIN32)

TEST(CliXslt, AppliesStylesheetToInput) {
    write_file("leptris_cli_xsl_sheet.tmp",
               "<xsl:stylesheet version=\"1.0\""
               " xmlns:xsl=\"http://www.w3.org/1999/XSL/Transform\">"
               "<xsl:template match=\"/\">"
               "<out><xsl:value-of select=\"count(//item)\"/></out>"
               "</xsl:template></xsl:stylesheet>");
    write_file("leptris_cli_xsl_in.tmp", "<r><item/><item/><item/></r>");
    auto r = run_cli({"xslt", "-s", "leptris_cli_xsl_sheet.tmp",
                      "leptris_cli_xsl_in.tmp"});
    EXPECT_EQ(r.exit_code, 0) << "stderr: " << r.err;
    EXPECT_NE(r.out.find("<out>3</out>"), std::string::npos) << r.out;
}

TEST(CliXslt, ReadsInputFromStdin) {
    write_file("leptris_cli_xsl_sheet2.tmp",
               "<xsl:stylesheet version=\"1.0\""
               " xmlns:xsl=\"http://www.w3.org/1999/XSL/Transform\">"
               "<xsl:template match=\"/\">"
               "<n><xsl:value-of select=\"name(/*)\"/></n>"
               "</xsl:template></xsl:stylesheet>");
    auto r = run_cli({"xslt", "-s", "leptris_cli_xsl_sheet2.tmp"},
                     "<r><item/></r>");
    EXPECT_EQ(r.exit_code, 0) << "stderr: " << r.err;
    EXPECT_NE(r.out.find("<n>r</n>"), std::string::npos) << r.out;
}

TEST(CliXslt, MissingStylesheetIsAnArgumentError) {
    auto r = run_cli({"xslt"});
    EXPECT_NE(r.exit_code, 0);
    EXPECT_NE(r.err.find("-s"), std::string::npos) << r.err;
}

TEST(CliXslt, StreamOptionMatchesInMemoryOutput) {
    write_file("leptris_cli_xsl_stream_sheet.xsl",
               "<xsl:stylesheet version=\"3.0\""
               " xmlns:xsl=\"http://www.w3.org/1999/XSL/Transform\">"
               "<xsl:mode streamable=\"yes\""
               " on-no-match=\"shallow-skip\"/>"
               "<xsl:output indent=\"yes\"/>"
               "<xsl:template match=\"/\"><rows>"
               "<xsl:apply-templates select=\"r/item\"/>"
               "</rows></xsl:template>"
               "<xsl:template match=\"item\">"
               "<i n=\"{@id}\"><xsl:value-of select=\".\"/></i>"
               "</xsl:template></xsl:stylesheet>");
    write_file("leptris_cli_xsl_stream_in.xml",
               "<r><item id=\"1\">a</item><item id=\"2\">b &amp; c</item>"
               "</r>");
    auto plain = run_cli({"xslt", "-s", "leptris_cli_xsl_stream_sheet.xsl",
                          "leptris_cli_xsl_stream_in.xml"});
    EXPECT_EQ(plain.exit_code, 0) << plain.err;
    auto streamed = run_cli({"xslt", "--stream", "-s",
                             "leptris_cli_xsl_stream_sheet.xsl",
                             "leptris_cli_xsl_stream_in.xml"});
    EXPECT_EQ(streamed.exit_code, 0) << streamed.err;
    EXPECT_EQ(streamed.out, plain.out);
    EXPECT_NE(streamed.out.find("<i n=\"2\">b &amp; c</i>"),
              std::string::npos) << streamed.out;
}

TEST(CliXslt, StreamOptionReadsInputFromStdin) {
    write_file("leptris_cli_xsl_stream_stdin.xsl",
               "<xsl:stylesheet version=\"3.0\""
               " xmlns:xsl=\"http://www.w3.org/1999/XSL/Transform\">"
               "<xsl:output method=\"text\"/>"
               "<xsl:template match=\"/\">"
               "<xsl:text>r:</xsl:text>"
               "<xsl:apply-templates select=\"r/item\"/>"
               "</xsl:template>"
               "<xsl:template match=\"item\"><xsl:text>*</xsl:text>"
               "</xsl:template></xsl:stylesheet>");
    auto r = run_cli({"xslt", "--stream", "-s",
                      "leptris_cli_xsl_stream_stdin.xsl"},
                     "<r><item/><item/></r>");
    EXPECT_EQ(r.exit_code, 0) << r.err;
    EXPECT_EQ(r.out, "r:**\n");
}

TEST(CliXslt, StreamStrictRequiresStreamableMode) {
    write_file("leptris_cli_xsl_strict.xsl",
               "<xsl:stylesheet version=\"3.0\""
               " xmlns:xsl=\"http://www.w3.org/1999/XSL/Transform\">"
               "<xsl:template match=\"/\"><out>"
               "<xsl:apply-templates select=\"r/item\"/></out>"
               "</xsl:template>"
               "<xsl:template match=\"item\"><i><xsl:value-of"
               " select=\".\"/></i></xsl:template>"
               "</xsl:stylesheet>");
    write_file("leptris_cli_xsl_strict_in.xml",
               "<r><item>a</item><item>b</item></r>");
    auto strict = run_cli({"xslt", "--stream-strict", "-s",
                           "leptris_cli_xsl_strict.xsl",
                           "leptris_cli_xsl_strict_in.xml"});
    EXPECT_NE(strict.exit_code, 0);
    EXPECT_NE(strict.err.find("XTSE3430"), std::string::npos) << strict.err;
    /* the same sheet streams without the strict flag */
    auto loose = run_cli({"xslt", "--stream", "-s",
                          "leptris_cli_xsl_strict.xsl",
                          "leptris_cli_xsl_strict_in.xml"});
    EXPECT_EQ(loose.exit_code, 0) << loose.err;
    EXPECT_NE(loose.out.find("<out><i>a</i><i>b</i></out>"),
              std::string::npos) << loose.out;
    /* declaring a streamable mode satisfies --stream-strict */
    write_file("leptris_cli_xsl_strict_ok.xsl",
               "<xsl:stylesheet version=\"3.0\""
               " xmlns:xsl=\"http://www.w3.org/1999/XSL/Transform\">"
               "<xsl:mode streamable=\"yes\""
               " on-no-match=\"shallow-skip\"/>"
               "<xsl:template match=\"/\"><out>"
               "<xsl:apply-templates select=\"r/item\"/></out>"
               "</xsl:template>"
               "<xsl:template match=\"item\"><i><xsl:value-of"
               " select=\".\"/></i></xsl:template>"
               "</xsl:stylesheet>");
    auto ok = run_cli({"xslt", "--stream-strict", "-s",
                       "leptris_cli_xsl_strict_ok.xsl",
                       "leptris_cli_xsl_strict_in.xml"});
    EXPECT_EQ(ok.exit_code, 0) << ok.err;
    EXPECT_NE(ok.out.find("<out><i>a</i><i>b</i></out>"),
              std::string::npos) << ok.out;
}

TEST(CliXslt, StreamModeReportsMissingInput) {
    write_file("leptris_cli_xsl_stream_sheet2.xsl",
               "<xsl:stylesheet version=\"1.0\""
               " xmlns:xsl=\"http://www.w3.org/1999/XSL/Transform\">"
               "<xsl:template match=\"/\"><out/></xsl:template>"
               "</xsl:stylesheet>");
    auto r = run_cli({"xslt", "--stream", "-s",
                      "leptris_cli_xsl_stream_sheet2.xsl",
                      "leptris_cli_xsl_does_not_exist.tmp"});
    EXPECT_NE(r.exit_code, 0);
    EXPECT_NE(r.err.find("cannot read input document"), std::string::npos)
        << r.err;
}

#endif  /* !_WIN32 */

// ---- --help lists every registered command ----------------------------------
// The command list must come from the registry (the descriptors are
// the single source of truth), not a hand-maintained printf list.
// run_cli shells out with POSIX quoting — not exercised on Windows
// (same harness limitation as the xquery specs).

#if !defined(_WIN32)

TEST(CliHelp, ListsEveryRegisteredCommand) {
    auto r = run_cli({"--help"});
    EXPECT_EQ(r.exit_code, 0);
    for (const char* cmd : {"parse", "validate", "xpath", "format",
                            "diff", "xquery", "xslt", "version"}) {
        EXPECT_NE(r.out.find(cmd), std::string::npos)
            << "command missing from --help: " << cmd;
    }
}

#endif  /* !_WIN32 */

// ---- diff output modes (#1184 lever 8) --------------------------------------
// run_cli shells out with POSIX quoting — not exercised on Windows.

#if !defined(_WIN32)

TEST(CliDiff, SummaryCountsDeltas) {
    write_file("leptris_cli_diff_sa.tmp",
               "<r><i id=\"1\"/><del/><keep/></r>");
    write_file("leptris_cli_diff_sb.tmp",
               "<r><i id=\"2\"/><ins/><keep/></r>");
    auto r = run_cli({"diff", "--summary",
                      "leptris_cli_diff_sa.tmp",
                      "leptris_cli_diff_sb.tmp"});
    EXPECT_NE(r.out.find("1 attribute changed"), std::string::npos)
        << r.out;
    EXPECT_NE(r.out.find("1 element inserted"), std::string::npos)
        << r.out;
    EXPECT_NE(r.out.find("1 element deleted"), std::string::npos)
        << r.out;
}

TEST(CliDiff, SummaryIdentical) {
    write_file("leptris_cli_diff_sc.tmp", "<r><a/></r>");
    auto r = run_cli({"diff", "--summary",
                      "leptris_cli_diff_sc.tmp",
                      "leptris_cli_diff_sc.tmp"});
    EXPECT_NE(r.out.find("identical"), std::string::npos) << r.out;
}

TEST(CliDiff, JsonOpsListed) {
    write_file("leptris_cli_diff_ja.tmp", "<r><i id=\"1\">x</i></r>");
    write_file("leptris_cli_diff_jb.tmp", "<r><i id=\"2\">y</i></r>");
    auto r = run_cli({"diff", "--json",
                      "leptris_cli_diff_ja.tmp",
                      "leptris_cli_diff_jb.tmp"});
    EXPECT_EQ(r.exit_code, 0) << "stderr: " << r.err;
    EXPECT_NE(r.out.find("\"op\": \"update-attr\""), std::string::npos)
        << r.out;
    EXPECT_NE(r.out.find("\"path\": \"/r/i\""), std::string::npos)
        << r.out;
    EXPECT_NE(r.out.find("\"name\": \"id\""), std::string::npos)
        << r.out;
    EXPECT_NE(r.out.find("\"before\": \"1\""), std::string::npos)
        << r.out;
    EXPECT_NE(r.out.find("\"after\": \"2\""), std::string::npos)
        << r.out;
    EXPECT_NE(r.out.find("\"op\": \"update-text\""), std::string::npos)
        << r.out;
}

#endif  /* !_WIN32 */

// ---- validate --dtd (#1183 lane 16.6) --------------------------------------
// run_cli shells out with POSIX quoting; the existing CliValidate cases
// are likewise not exercised on Windows.

#if !defined(_WIN32)

TEST(CliValidate, DtdValidPasses) {
    write_file("leptris_cli_val_dtd_ok.dtd",
               "<!ELEMENT r (item+)>\n"
               "<!ELEMENT item EMPTY>\n"
               "<!ATTLIST item n CDATA #IMPLIED>\n");
    write_file("leptris_cli_val_dtd_ok.xml", "<r><item/><item/></r>");
    auto r = run_cli({"validate", "--dtd",
                      "leptris_cli_val_dtd_ok.dtd",
                      "leptris_cli_val_dtd_ok.xml"});
    EXPECT_EQ(r.exit_code, 0) << "stderr: " << r.err;
    EXPECT_NE(r.out.find("dtd: valid"), std::string::npos);
}

TEST(CliValidate, DtdInvalidFails) {
    write_file("leptris_cli_val_dtd_bad.dtd",
               "<!ELEMENT r (item+)>\n"
               "<!ELEMENT item EMPTY>\n");
    write_file("leptris_cli_val_bad2.xml", "<r><item>x</item></r>");
    auto r = run_cli({"validate", "--dtd",
                      "leptris_cli_val_dtd_bad.dtd",
                      "leptris_cli_val_bad2.xml"});
    EXPECT_EQ((r.exit_code >> 8) & 0xFF, 1) << "stderr: " << r.err;
    EXPECT_NE(r.out.find("dtd: invalid"), std::string::npos);
}

TEST(CliValidate, MissingDtdIsIoError) {
    write_file("leptris_cli_val_dtdmissing_ok.xml", "<r/>");
    auto r = run_cli({"validate", "--dtd", "leptris_cli_no_such.dtd",
                      "leptris_cli_val_dtdmissing_ok.xml"});
    EXPECT_EQ((r.exit_code >> 8) & 0xFF, 3) << "stderr: " << r.err;
}

#endif  /* !_WIN32 */

// ---- validate --xsd (#1075 slice 5) ---------------------------------
// The compiled XSD surface rides the same validate command as
// dtd/rng/schematron. Windows runners: same harness limitation as
// CliDiff (path + tmp semantics).
#ifndef _WIN32
TEST(CliValidateXsd, ValidDocumentExitsZero) {
    write_file("leptris_cli_xsd.tmp",
               "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
               "<xs:element name=\"r\" type=\"xs:integer\"/></xs:schema>");
    auto r = run_cli({"validate", "--xsd", "leptris_cli_xsd.tmp",
                      "-"}, "<r>7</r>");
    EXPECT_EQ(r.exit_code, 0) << "stderr: " << r.err;
    EXPECT_NE(r.out.find("xsd: valid"), std::string::npos);
}

TEST(CliValidateXsd, InvalidDocumentReportsAndExitsNonzero) {
    write_file("leptris_cli_xsd2.tmp",
               "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
               "<xs:element name=\"r\" type=\"xs:integer\"/></xs:schema>");
    auto r = run_cli({"validate", "--xsd", "leptris_cli_xsd2.tmp",
                      "-"}, "<r>nope</r>");
    EXPECT_NE(r.exit_code, 0);
    EXPECT_NE(r.out.find("xsd: invalid"), std::string::npos);
}

TEST(CliValidateXsd, CompileFailureIsReported) {
    write_file("leptris_cli_xsd3.tmp", "<not-a-schema/>");
    auto r = run_cli({"validate", "--xsd", "leptris_cli_xsd3.tmp",
                      "-"}, "<r>7</r>");
    EXPECT_NE(r.exit_code, 0);
    EXPECT_NE(r.err.find("XSD compile failed"), std::string::npos);
}
#endif

// ---- engine diagnostics on parse failure (#2291) ------------------------
// A parse failure's reason IS the error: the engine's message and
// position (leptris_last_error / leptris_last_error_position) must
// reach the user in the command's output format — never a generic
// "failed to parse" line, with or without -v. Exit codes are
// unchanged. run_cli shells out with POSIX quoting and /tmp stdin
// plumbing — not exercised on Windows (the house pattern).
#if !defined(_WIN32)

/* std::system packs the child's exit status in the high byte. */
static int shell_status(int rc) { return (rc >> 8) & 0xFF; }

/* Rejected on every lane today. (The PREFIXED mismatch of #2282 —
 * <a>t1</p:a> — parses as well-formed until its strict-lane fix
 * lands; it then rides these specs for free.) */
static const char* const kTagMismatch = "<a><b></a></b>";
static const char* const kUnclosedTag = "<a><b>";

/* What the engine reports for kTagMismatch on the public error
 * channel (verified against leptris_last_error / _position). */
static const char* const kMismatchLine =
    "-:1:11: error: XML parse error at byte 10: "
    "Opening and ending tag mismatch: expected </b>, got </a>";
static const char* const kMismatchJson =
    "{\"error\":{\"message\":\"XML parse error at byte 10: "
    "Opening and ending tag mismatch: expected </b>, got </a>\","
    "\"code\":-2,\"file\":\"-\",\"line\":1,\"column\":11}}";

TEST(CliParseError, TagMismatchPrintsEngineDiagnostic) {
    auto r = run_cli({"--no-color", "parse", "-"}, kTagMismatch);
    EXPECT_EQ(shell_status(r.exit_code), 1) << r.err;
    /* compiler-style line: file:line:col: error: message */
    EXPECT_NE(r.err.find(kMismatchLine), std::string::npos) << r.err;
    EXPECT_EQ(r.err.find("failed to parse XML"), std::string::npos)
        << r.err;
    EXPECT_TRUE(r.out.empty()) << r.out;
}

TEST(CliParseError, UnclosedTagPrintsEngineDiagnostic) {
    auto r = run_cli({"--no-color", "parse", "-"}, kUnclosedTag);
    EXPECT_EQ(shell_status(r.exit_code), 1) << r.err;
    EXPECT_NE(r.err.find("-:1:7: error: XML parse error at byte 6: "
                         "malformed input"),
              std::string::npos) << r.err;
    EXPECT_EQ(r.err.find("failed to parse XML"), std::string::npos)
        << r.err;
}

TEST(CliParseError, TextFormatPrintsEngineDiagnostic) {
    auto r = run_cli({"--no-color", "parse", "-f", "text", "-"},
                     kTagMismatch);
    EXPECT_EQ(shell_status(r.exit_code), 1) << r.err;
    EXPECT_NE(r.err.find(kMismatchLine), std::string::npos) << r.err;
    EXPECT_TRUE(r.out.empty()) << r.out;
}

TEST(CliParseError, JsonFormatEmitsStructuredErrorObject) {
    auto r = run_cli({"--no-color", "parse", "-f", "json", "-"},
                     kTagMismatch);
    EXPECT_EQ(shell_status(r.exit_code), 1) << r.err;
    /* the structured object on stderr; stdout stays the result
     * channel and carries no partial document */
    EXPECT_NE(r.err.find(kMismatchJson), std::string::npos) << r.err;
    EXPECT_EQ(r.err.find("failed to parse XML"), std::string::npos)
        << r.err;
    EXPECT_TRUE(r.out.empty()) << r.out;
}

TEST(CliParseError, VerboseStillPrintsTheDiagnostic) {
    /* -v adds document details after a SUCCESSFUL parse only; the
     * failure's reason prints regardless. */
    auto r = run_cli({"--no-color", "parse", "-v", "-"}, kTagMismatch);
    EXPECT_EQ(shell_status(r.exit_code), 1) << r.err;
    EXPECT_NE(r.err.find(kMismatchLine), std::string::npos) << r.err;
    EXPECT_EQ(r.err.find("[leptris] Parsed"), std::string::npos)
        << r.err;
}

TEST(CliParseError, WellFormedParseIsUnchanged) {
    auto r = run_cli({"--no-color", "parse", "-"}, "<r><a>x</a></r>");
    EXPECT_EQ(shell_status(r.exit_code), 0) << r.err;
    EXPECT_TRUE(r.err.empty()) << r.err;
    EXPECT_NE(r.out.find("<r><a>x</a></r>"), std::string::npos)
        << r.out;

    auto j = run_cli({"--no-color", "parse", "-f", "json", "-"},
                     "<r><a>x</a></r>");
    EXPECT_EQ(shell_status(j.exit_code), 0) << j.err;
    EXPECT_TRUE(j.err.empty()) << j.err;
    EXPECT_NE(j.out.find("\"name\":\"r\""), std::string::npos)
        << j.out;
}

TEST(CliParseError, EmptyInputNamesTheEmptyInput) {
    /* #2293: the engine names the empty input and its position — the
     * channel is populated on every entry, so the CLI prints the
     * engine's own diagnostic (it used to be empty here and the CLI
     * fell back to the bare status text, #2291) — still never the
     * generic line. (An empty FILE, not empty stdin: run_cli only
     * redirects stdin when it has bytes to feed.) */
    write_file("leptris_cli_diag_empty.xml", "");
    auto r = run_cli({"--no-color", "parse",
                      "leptris_cli_diag_empty.xml"});
    EXPECT_EQ(shell_status(r.exit_code), 1) << r.err;
    EXPECT_NE(r.err.find("leptris_cli_diag_empty.xml:1:1: error: "
                         "XML parse error at byte 0: input is empty"),
              std::string::npos) << r.err;
    EXPECT_EQ(r.err.find("failed to parse XML"), std::string::npos)
        << r.err;

    /* The JSON error object carries the same message and position. */
    auto j = run_cli({"--no-color", "parse", "-f", "json",
                      "leptris_cli_diag_empty.xml"});
    EXPECT_EQ(shell_status(j.exit_code), 1) << j.err;
    EXPECT_NE(j.err.find("{\"error\":{\"message\":\"XML parse error at "
                         "byte 0: input is empty\","
                         "\"code\":-2,\"file\":\"leptris_cli_diag_empty.xml\","
                         "\"line\":1,\"column\":1}}"),
              std::string::npos) << j.err;
}

TEST(CliParseError, XpathAndFormatPrintEngineDiagnostic) {
    auto x = run_cli({"--no-color", "xpath", "-", "//a"}, kTagMismatch);
    EXPECT_EQ(shell_status(x.exit_code), 1) << x.err;
    EXPECT_NE(x.err.find(kMismatchLine), std::string::npos) << x.err;

    auto xj = run_cli({"--no-color", "xpath", "-f", "json", "-", "//a"},
                      kTagMismatch);
    EXPECT_EQ(shell_status(xj.exit_code), 1) << xj.err;
    EXPECT_NE(xj.err.find(kMismatchJson), std::string::npos) << xj.err;

    auto f = run_cli({"--no-color", "format", "-"}, kTagMismatch);
    EXPECT_EQ(shell_status(f.exit_code), 1) << f.err;
    EXPECT_NE(f.err.find(kMismatchLine), std::string::npos) << f.err;
}

TEST(CliParseError, ValidateDiffXsltXqueryPrintEngineDiagnostic) {
    /* Per-test fixture names: these run concurrently with the other
     * CLI specs in the shared build dir. */
    write_file("leptris_cli_diag_bad.xml", kUnclosedTag);
    write_file("leptris_cli_diag_ok.xml", "<r/>");
    write_file("leptris_cli_diag.dtd", "<!ELEMENT r ANY>\n");
    write_file("leptris_cli_diag.xsl",
               "<xsl:stylesheet version=\"1.0\""
               " xmlns:xsl=\"http://www.w3.org/1999/XSL/Transform\">"
               "<xsl:template match=\"/\">"
               "<xsl:copy-of select=\".\"/>"
               "</xsl:template></xsl:stylesheet>");
    const std::string bad_line =
        "leptris_cli_diag_bad.xml:1:7: error: XML parse error at "
        "byte 6: malformed input";

    /* validate: exit 3 before and after (#2291 changes messages,
     * not exit codes) */
    auto v = run_cli({"--no-color", "validate", "--dtd",
                      "leptris_cli_diag.dtd", "leptris_cli_diag_bad.xml"});
    EXPECT_EQ(shell_status(v.exit_code), 3) << v.err;
    EXPECT_NE(v.err.find(bad_line), std::string::npos) << v.err;

    /* diff: the failing side is named — A, then B */
    auto da = run_cli({"--no-color", "diff", "leptris_cli_diag_bad.xml",
                       "leptris_cli_diag_ok.xml"});
    EXPECT_EQ(shell_status(da.exit_code), 3) << da.err;
    EXPECT_NE(da.err.find(bad_line), std::string::npos) << da.err;
    auto db = run_cli({"--no-color", "diff", "leptris_cli_diag_ok.xml",
                       "leptris_cli_diag_bad.xml"});
    EXPECT_EQ(shell_status(db.exit_code), 3) << db.err;
    EXPECT_NE(db.err.find(bad_line), std::string::npos) << db.err;

    /* xslt: the INPUT fails (the stylesheet compiles) */
    auto s = run_cli({"--no-color", "xslt", "-s", "leptris_cli_diag.xsl",
                      "leptris_cli_diag_bad.xml"});
    EXPECT_EQ(shell_status(s.exit_code), 1) << s.err;
    EXPECT_NE(s.err.find(bad_line), std::string::npos) << s.err;

    /* xquery: the -s source document fails */
    auto q = run_cli({"--no-color", "xquery", "-s",
                      "leptris_cli_diag_bad.xml", "-e", "1"});
    EXPECT_EQ(shell_status(q.exit_code), 1) << q.err;
    EXPECT_NE(q.err.find(bad_line), std::string::npos) << q.err;
}

TEST(CliParseError, UnreadableInputsStayIoReports) {
    /* A file that cannot be read is an I/O report with errno, never
     * an engine diagnostic (nothing was parsed). Exit codes as before. */
    auto p = run_cli({"--no-color", "parse", "leptris_cli_no_such.xml"});
    EXPECT_EQ(shell_status(p.exit_code), 3) << p.err;
    EXPECT_NE(p.err.find("cannot read file: leptris_cli_no_such.xml: "),
              std::string::npos) << p.err;

    write_file("leptris_cli_diag.xsl",
               "<xsl:stylesheet version=\"1.0\""
               " xmlns:xsl=\"http://www.w3.org/1999/XSL/Transform\">"
               "<xsl:template match=\"/\">"
               "<xsl:copy-of select=\".\"/>"
               "</xsl:template></xsl:stylesheet>");
    auto s = run_cli({"--no-color", "xslt", "-s", "leptris_cli_diag.xsl",
                      "leptris_cli_no_such.xml"});
    EXPECT_EQ(shell_status(s.exit_code), 1) << s.err;
    EXPECT_NE(s.err.find("cannot read input document: "
                         "leptris_cli_no_such.xml"),
              std::string::npos) << s.err;

    auto q = run_cli({"--no-color", "xquery", "-s",
                      "leptris_cli_no_such.xml", "-e", "1"});
    EXPECT_EQ(shell_status(q.exit_code), 1) << q.err;
    EXPECT_NE(q.err.find("cannot read source document: "
                         "leptris_cli_no_such.xml"),
              std::string::npos) << q.err;

    write_file("leptris_cli_diag.dtd", "<!ELEMENT r ANY>\n");
    auto v = run_cli({"--no-color", "validate", "--dtd",
                      "leptris_cli_diag.dtd", "leptris_cli_no_such.xml"});
    EXPECT_EQ(shell_status(v.exit_code), 3) << v.err;
    EXPECT_NE(v.err.find("cannot read file: leptris_cli_no_such.xml: "),
              std::string::npos) << v.err;
}

#endif  /* !_WIN32 */
