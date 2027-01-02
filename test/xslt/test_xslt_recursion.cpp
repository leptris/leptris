/* test/xslt/test_xslt_recursion.cpp — template recursion fence:
 * deep descending recursion (SRL ISO collection presentation trees)
 * must complete up to the raised limit, while self-loops on the same
 * node still fail cleanly at the original low bound instead of
 * overflowing the C stack. */
#include <gtest/gtest.h>
extern "C" {
#include "leptris.h"
#include <leptris/error.h>
}
#include <cstring>
#include <string>

namespace {

const char* KXSL = "xmlns:xsl='http://www.w3.org/1999/XSL/Transform'";

std::string apply(const std::string& templates, const std::string& xml) {
    std::string sheet = std::string("<xsl:stylesheet ") + KXSL +
                        " version='1.0'><xsl:output "
                        "omit-xml-declaration='yes'/>" +
                        templates + "</xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    if (!x)
        return std::string("(compile) ") +
               (leptris_last_error() ? leptris_last_error() : "");
    LeptrisDocument d = leptris_parse_string(xml.c_str(), xml.size(), NULL);
    if (!d) {
        leptris_xslt_free(x);
        return "(parse)";
    }
    char* out = leptris_xslt_apply_string(x, d);
    std::string r;
    if (!out)
        r = std::string("(error) ") +
            (leptris_last_error() ? leptris_last_error() : "");
    else
        r = out;
    leptris_free_string(out);
    leptris_document_free(d);
    leptris_xslt_free(x);
    if (r.compare(0, 14, "<?xml version=") == 0) {
        size_t nl = r.find('\n');
        r = nl == std::string::npos ? r : r.substr(nl + 1);
    }
    return r;
}

/* A flat list of `count` sibling <n/> elements: the recursive
 * template walks following-sibling::n[1], so every level invokes a
 * template on a DIFFERENT node (descending recursion) without
 * exceeding the XML parser's own nesting depth limit. */
std::string siblings(int count) {
    std::string s = "<r>";
    for (int i = 0; i < count; i++) s += "<n/>";
    return s + "</r>";
}

const char* KSIBLING_TPL =
    "<xsl:template match='/'><xsl:apply-templates "
    "select='r/n[1]'/></xsl:template>"
    "<xsl:template match='n'><x><xsl:apply-templates "
    "select='following-sibling::n[1]'/></x></xsl:template>";

size_t count_sub(const std::string& hay, const std::string& needle) {
    size_t n = 0, pos = 0;
    while ((pos = hay.find(needle, pos)) != std::string::npos) {
        n++;
        pos += needle.size();
    }
    return n;
}

TEST(XsltRecursionFence, DeepDescendingRecursionSucceeds) {
    /* 500 sibling steps: every level applies templates to a different
     * node — beyond the old 100-level cap, inside the raised
     * 1000-level fence. */
    std::string got = apply(KSIBLING_TPL, siblings(500));
    ASSERT_NE(got.rfind("(compile)", 0), 0u) << got;
    ASSERT_NE(got.rfind("(error)", 0), 0u) << got;
    /* 500 elements; the deepest one is childless and serializes
     * self-closed (<x/>), so 499 explicit closing tags. */
    EXPECT_EQ(count_sub(got, "<x"), 500u);
    EXPECT_EQ(count_sub(got, "</x>"), 499u);
}

TEST(XsltRecursionFence, SameNodeIdentityLoopStillRejected) {
    /* The hardening input class: a template re-applying itself to the
     * same node forever must fail cleanly at the low same-node bound,
     * long before the raised total-depth fence. */
    std::string got = apply(
        "<xsl:template match='/'><a><xsl:apply-templates "
        "select='.'/></a></xsl:template>",
        "<r/>");
    EXPECT_EQ(got.rfind("(error)", 0), 0u) << got;
    EXPECT_NE(got.find("template recursion loop"), std::string::npos)
        << got;
    EXPECT_EQ(got.find("exceeded 1000 levels"), std::string::npos) << got;
}

TEST(XsltRecursionFence, AlternatingSameNodeLoopStillRejected) {
    std::string got = apply(
        "<xsl:template match='/'><xsl:call-template name='a'/>"
        "</xsl:template>"
        "<xsl:template name='a'><xsl:call-template name='b'/>"
        "</xsl:template>"
        "<xsl:template name='b'><xsl:call-template name='a'/>"
        "</xsl:template>",
        "<r/>");
    EXPECT_EQ(got.rfind("(error)", 0), 0u) << got;
    EXPECT_NE(got.find("template recursion loop"), std::string::npos)
        << got;
}

TEST(XsltRecursionFence, DeepDescendingBeyondLimitRejectedCleanly) {
    /* Past 1000 descending levels the transform fails cleanly with the
     * total-depth diagnostic rather than dying on the C stack. */
    std::string got = apply(KSIBLING_TPL, siblings(1200));
    EXPECT_EQ(got.rfind("(error)", 0), 0u) << got;
    EXPECT_NE(got.find("template recursion exceeded 1000 levels"),
              std::string::npos) << got;
}

}  // namespace
