/* WPT 2027 HTML5 parser regressions (leptris/leptris#2620,
 * moxml/moxml-ruby#961). Each spec pins a document-mode behaviour
 * that WPT html/syntax/parsing/resources expects: processing
 * instructions, foreign CDATA, strict doctype identifiers,
 * quirks-mode p/table, customizable select and selectedcontent,
 * search special-element fencing, and template-scoped forms/foster. */
#include <gtest/gtest.h>
extern "C" {
#include "leptris.h"
}
#include <cstring>
#include <string>

namespace {

std::string HtmlXml(const std::string& in) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_html_string(
        in.data(), in.size(), &st);
    if (!doc) return "(parse-failed)";
    LeptrisSerializeOptions opts;
    memset(&opts, 0, sizeof(opts));
    LeptrisSerializeExtOptions ext;
    memset(&ext, 0, sizeof(ext));
    ext.html_method = -1;
    char* out = leptris_document_serialize_ext_sized(
        doc, &opts, &ext, sizeof(ext));
    std::string r = out ? out : "(null)";
    leptris_free_string(out);
    leptris_document_free(doc);
    return r;
}

std::string HtmlXml(const char* in) {
    return HtmlXml(std::string(in));
}

}  // namespace

TEST(HtmlWpt, ProcessingInstructions) {
    EXPECT_EQ(HtmlXml("<body><?something>"),
              "<html><head/><body><?something?></body></html>");
    EXPECT_EQ(HtmlXml("<body><?something good>"),
              "<html><head/><body><?something good?></body></html>");
    EXPECT_EQ(HtmlXml("<body><?hey   there?>"),
              "<html><head/><body><?hey there?></body></html>");
    EXPECT_EQ(HtmlXml("<body><?good?>"),
              "<html><head/><body><?good?></body></html>");
    /* Invalid targets and xml-prefixed names stay bogus comments. */
    EXPECT_EQ(HtmlXml("<body><?1st-place>"),
              "<html><head/><body><!--?1st-place--></body></html>");
    EXPECT_EQ(HtmlXml("<body><?xml-stylesheet>"),
              "<html><head/><body><!--?xml-stylesheet--></body>"
              "</html>");
    /* Unterminated PI at EOF is dropped. */
    EXPECT_EQ(HtmlXml("<body><?start"),
              "<html><head/><body/></html>");
    /* After </head>, before <body>: PI is an html-level child. */
    EXPECT_EQ(HtmlXml("<html><head></head><?something><body>"),
              "<html><head/><?something?><body/></html>");
}

TEST(HtmlWpt, ForeignCdataAndFrameset) {
    EXPECT_EQ(HtmlXml("<svg><![CDATA[x<y]]></svg>"),
              "<html><head/><body><svg>x&lt;y</svg></body></html>");
    /* SVG title is an HTML integration point for tree rules, but its
     * namespace is SVG so CDATA still tokenizes as CDATA. */
    EXPECT_EQ(HtmlXml("<svg><title><![CDATA[x]]>"),
              "<html><head/><body><svg><title>x</title></svg></body>"
              "</html>");
    /* foreignObject is an HTML integration point: NUL is dropped
     * from its CDATA text. */
    std::string nul_cdata("<svg><foreignObject><![CDATA[a");
    nul_cdata.push_back('\0');
    nul_cdata += "b]]></foreignObject></svg>";
    EXPECT_EQ(HtmlXml(nul_cdata),
              "<html><head/><body><svg><foreignObject>ab"
              "</foreignObject></svg></body></html>");
    /* Explicit U+FFFD text in foreign content clears frameset-ok. */
    EXPECT_EQ(HtmlXml("<svg>&#xFFFD;</svg><frameset>"),
              "<html><head/><body><svg>\xEF\xBF\xBD</svg></body>"
              "</html>");
}

TEST(HtmlWpt, DoctypeIdentifierRules) {
    EXPECT_EQ(HtmlXml("<!DOCTYPE potato SYSTEMtaco \"ddd\">Hello"),
              "<!DOCTYPE potato><html><head/><body>Hello</body></html>");
    /* Missing whitespace after PUBLIC / between identifiers still
     * records both quoted identifiers (doctype01:36/37). */
    EXPECT_EQ(HtmlXml("<!DOCTYPE HTML PUBLIC\"-//W3C//DTD HTML 4.01//EN\""
                      "'http://www.w3.org/TR/html4/strict.dtd'>"),
              "<!DOCTYPE html PUBLIC \"-//W3C//DTD HTML 4.01//EN\" "
              "\"http://www.w3.org/TR/html4/strict.dtd\"><html><head/>"
              "<body/></html>");
}

TEST(HtmlWpt, QuirksModeTableInParagraph) {
    /* Standards DOCTYPE closes <p> before <table>; no DOCTYPE (quirks
     * mode) keeps the table inside <p> (tests3:286/297). */
    EXPECT_EQ(HtmlXml("<!DOCTYPE html><p><table>"),
              "<!DOCTYPE html><html><head/><body><p/><table/></body>"
              "</html>");
    EXPECT_EQ(HtmlXml("<p><table>"),
              "<html><head/><body><p><table/></p></body></html>");
    /* XHTML 1.0 Frameset is limited-quirks: closes p before table
     * (quirks01:1). */
    EXPECT_EQ(HtmlXml(
                  "<!DOCTYPE html PUBLIC \"-//W3C//DTD XHTML 1.0 Frameset//EN\" "
                  "\"http://www.w3.org/TR/xhtml1/DTD/xhtml1-frameset.dtd\">"
                  "<p><table>"),
              "<!DOCTYPE html PUBLIC \"-//W3C//DTD XHTML 1.0 Frameset//EN\" "
              "\"http://www.w3.org/TR/xhtml1/DTD/xhtml1-frameset.dtd\">"
              "<html><head/><body><p/><table/></body></html>");
}

TEST(HtmlWpt, CustomizableSelect) {
    /* Foreign content and block elements are ordinary select
     * children; end tags process normally. */
    EXPECT_EQ(HtmlXml("<select><div><i></div><option>option"),
              "<html><head/><body><select><div><i/></div><i><option>"
              "option</option></i></select></body></html>");
    EXPECT_EQ(HtmlXml("<select><div>div 1</div><button>button</button>"),
              "<html><head/><body><select><div>div 1</div><button>"
              "button</button></select></body></html>");
    EXPECT_EQ(HtmlXml("<select><keygen>"),
              "<html><head/><body><select><keygen/></select></body>"
              "</html>");
    EXPECT_EQ(HtmlXml("<select><menuitem></select>"),
              "<html><head/><body><select><menuitem/></select></body>"
              "</html>");
    EXPECT_EQ(HtmlXml("<select><plaintext></plaintext>X"),
              "<html><head/><body><select><plaintext>&lt;/plaintext&gt;"
              "X</plaintext></select></body></html>");
    /* selectedcontent mirrors the selected option's children. */
    EXPECT_EQ(HtmlXml("<select><button><selectedcontent></button>"
                      "<option>X<option selected>Y"),
              "<html><head/><body><select><button><selectedcontent>Y"
              "</selectedcontent></button><option>X</option><option "
              "selected=\"\">Y</option></select></body></html>");
}

TEST(HtmlWpt, SearchElementFencesListItems) {
    EXPECT_EQ(HtmlXml("<li>a<search><li>b"),
              "<html><head/><body><li>a<search><li>b</li></search></li>"
              "</body></html>");
    EXPECT_EQ(HtmlXml("<dd>a<search><dt>b"),
              "<html><head/><body><dd>a<search><dt>b</dt></search></dd>"
              "</body></html>");
}

TEST(HtmlWpt, TemplateFormsAndFosterBoundary) {
    /* Nested forms are allowed inside template content. */
    EXPECT_EQ(HtmlXml("<template><form><form><input></template>"),
              "<html><head><template><form><form><input/></form></form>"
              "</template></head><body/></html>");
    /* Foster parenting does not cross an open template: div stays in
     * template content after tr (template.dat:52). */
    EXPECT_EQ(HtmlXml("<table><template><tr><div></div></tr></template>"),
              "<html><head/><body><table><template><tr/><div/>"
              "</template></table></body></html>");
    /* A body-level template clears frameset-ok: frameset is ignored
     * and the body (p > template) stays (template.dat:47). */
    EXPECT_EQ(HtmlXml("<p><template></template><frameset>"),
              "<html><head/><body><p><template/></p></body></html>");
}

TEST(HtmlWpt, CRCharacterReferenceAndNullFrameset) {
    /* Character references decode after input preprocessing:
     * &#x0D; stays CR (plain-text-unsafe:1). */
    EXPECT_EQ(HtmlXml("FOO&#x000D;ZOO"),
              "<html><head/><body>FOO&#13;ZOO</body></html>");
    /* A lone NUL in foreign content does not clear frameset-ok, so
     * a following frameset replaces the body (plain-text-unsafe:19). */
    std::string s("<svg>");
    s.push_back('\0');
    s += "</svg><frameset>";
    EXPECT_EQ(HtmlXml(s),
              "<html><head/><frameset/></html>");
}
