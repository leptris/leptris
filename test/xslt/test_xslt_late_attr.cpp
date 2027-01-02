/* test/xslt/test_xslt_late_attr.cpp — XSLT 1.0 §7.1.3 late
 * xsl:attribute semantics: an attribute added to an element that
 * already has a child node is ignored (Xalan drops it and logs
 * "Cannot add attribute ... after child nodes"). Attributes are not
 * children, so a run of xsl:attribute before any content survives. */
#include <gtest/gtest.h>
extern "C" {
#include "leptris.h"
#include <leptris/error.h>
}
#include <cstring>
#include <string>

namespace {

const char* KXSL = "xmlns:xsl='http://www.w3.org/1999/XSL/Transform'";

std::string run(const std::string& body, const char* xml = "<r/>") {
    std::string sheet = std::string("<xsl:stylesheet ") + KXSL +
                        " version='1.0'><xsl:output "
                        "omit-xml-declaration='yes'/>"
                        "<xsl:template match='/'>" + body +
                        "</xsl:template></xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    if (!x) return std::string("(compile) ") + (leptris_last_error() ? leptris_last_error() : "");
    LeptrisDocument d = leptris_parse_string(xml, std::strlen(xml), NULL);
    char* out = leptris_xslt_apply_string(x, d);
    std::string r = out ? out : "(null)";
    leptris_free_string(out);
    leptris_document_free(d);
    leptris_xslt_free(x);
    if (r.compare(0, 14, "<?xml version=") == 0) {
        size_t nl = r.find('\n');
        r = nl == std::string::npos ? r : r.substr(nl + 1);
    }
    return r;
}

TEST(XsltLateAttribute, AttributeAfterElementIgnored) {
    EXPECT_EQ(run("<main><x/><xsl:attribute name='late'>v</xsl:attribute>"
                  "</main>"),
              "<main><x/></main>");
}

TEST(XsltLateAttribute, AttributeAfterTextIgnored) {
    EXPECT_EQ(run("<main>t<xsl:attribute name='late'>v</xsl:attribute>"
                  "</main>"),
              "<main>t</main>");
}

TEST(XsltLateAttribute, AttributeAfterCommentIgnored) {
    EXPECT_EQ(run("<main><xsl:comment>c</xsl:comment>"
                  "<xsl:attribute name='late'>v</xsl:attribute></main>"),
              "<main><!--c--></main>");
}

TEST(XsltLateAttribute, AttributeBeforeChildKept) {
    EXPECT_EQ(run("<main><xsl:attribute name='a'>v</xsl:attribute>"
                  "<x/></main>"),
              "<main a=\"v\"><x/></main>");
}

TEST(XsltLateAttribute, ConsecutiveAttributesBeforeContentKept) {
    /* Attributes are not child nodes: a run of xsl:attribute
     * instructions before any content all survive. */
    std::string got = run(
        "<main><xsl:attribute name='a'>1</xsl:attribute>"
        "<xsl:attribute name='b'>2</xsl:attribute><x/></main>");
    EXPECT_NE(got.find("a=\"1\""), std::string::npos) << got;
    EXPECT_NE(got.find("b=\"2\""), std::string::npos) << got;
    EXPECT_NE(got.find("<x/>"), std::string::npos) << got;
}

TEST(XsltLateAttribute, LateAttributeOnNestedElementIgnored) {
    EXPECT_EQ(run("<main><p><xsl:attribute name='ok'>y</xsl:attribute>"
                  "<q/><xsl:attribute name='late'>x</xsl:attribute></p></main>"),
              "<main><p ok=\"y\"><q/></p></main>");
}

}  // namespace
