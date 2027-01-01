/* TODO.xslt-full/14 — HTML parsing mode (#659), Nokogiri-parity
 * core. Each spec parses lenient HTML and pins the resulting DOM
 * (serialized). Reference behaviors: libxml2 HTMLparser as exposed
 * by Nokogiri (no implied <tbody>, no synthesized <html>/<body>,
 * stray end tags pop-until-matched or are ignored). */
#include <gtest/gtest.h>
extern "C" {
#include "leptris.h"
}
#include <cstring>
#include <string>

static bool h389_ieq(const char* a, const char* b) {
    return a && b && strcmp(a, b) == 0;
}

namespace {

/* Tree-shape dumps force the XML method (ext.html_method = -1,
 * #1309): the HTML parse entries now default documents to HTML
 * serialization, and these specs compare TREE shape — void-element
 * form and head spelling are covered by test_html_builder. */
static char* dump_xml(LeptrisDocument doc) {
    LeptrisSerializeOptions opts;
    memset(&opts, 0, sizeof(opts));
    LeptrisSerializeExtOptions ext;
    memset(&ext, 0, sizeof(ext));
    ext.html_method = -1;
    return leptris_document_serialize_ext_sized(doc, &opts, &ext,
                                                sizeof(ext));
}

std::string Html(const char* in) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_html_string(in, std::strlen(in), &st);
    if (!doc) return "(parse-failed)";
    char* out = dump_xml(doc);
    std::string r = out ? out : "(null)";
    leptris_free_string(out);
    leptris_document_free(doc);
    /* Strip the declaration for shape comparisons. */
    const char* decl = "<?xml version=\"1.0\"?>";
    if (r.compare(0, std::strlen(decl), decl) == 0) {
        size_t rest = std::strlen(decl);
        if (rest < r.size() && r[rest] == '\n') rest++;
        r = r.substr(rest);
    }
    /* WHATWG shape is <html><head/><body>...</body></html> (head
     * always present, possibly empty) — strip the EMPTY head with
     * the wrapper so content specs stay shape-agnostic. Non-empty
     * heads (HeadContentLift) keep the full form. */
    const char* open_wh = "<html><head/><body>";
    const char* open_w = "<html><body>";
    const char* close_w = "</body></html>";
    /* Document-level prolog comments (WHATWG initial mode) ride
     * ahead of the wrapper — keep them, strip around them. */
    size_t pl = 0;
    while (r.compare(pl, 4, "<!--") == 0) {
        size_t e = r.find("-->", pl + 4);
        if (e == std::string::npos) break;
        pl = e + 3;
    }
    for (const char* ow : {open_wh, open_w}) {
        if (r.compare(pl, std::strlen(ow), ow) == 0 &&
            r.size() >= pl + std::strlen(ow) + std::strlen(close_w) &&
            r.compare(r.size() - std::strlen(close_w),
                      std::strlen(close_w), close_w) == 0) {
            return r.substr(0, pl) +
                   r.substr(pl + std::strlen(ow),
                            r.size() - pl - std::strlen(ow) -
                                std::strlen(close_w));
        }
    }
    return r;
}
std::string Html4(const char* in) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_html4_string(in, std::strlen(in), &st);
    if (!doc) return "(parse-failed)";
    char* out = dump_xml(doc);
    std::string r = out ? out : "(null)";
    leptris_free_string(out);
    leptris_document_free(doc);
    /* Strip the declaration for shape comparisons. */
    const char* decl = "<?xml version=\"1.0\"?>";
    if (r.compare(0, std::strlen(decl), decl) == 0) {
        size_t rest = std::strlen(decl);
        if (rest < r.size() && r[rest] == '\n') rest++;
        r = r.substr(rest);
    }
    /* The parser synthesizes the Nokogiri document shape
     * <html><body>...</body></html> (no empty <head> — Nokogiri
     * omits it without head content); the specs below pin the BODY
     * content (the tolerant-parsing behaviors under test). */
    const char* open_w = "<html><body>";
    const char* close_w = "</body></html>";
    if (r.compare(0, std::strlen(open_w), open_w) == 0 &&
        r.size() >= std::strlen(open_w) + std::strlen(close_w) &&
        r.compare(r.size() - std::strlen(close_w), std::strlen(close_w),
                  close_w) == 0) {
        return r.substr(std::strlen(open_w),
                        r.size() - std::strlen(open_w) -
                            std::strlen(close_w));
    }
    return r;
}


/* #659 (html5lib corpus fallout): inputs that append NOTHING
 * (stray end tag only, a doctype-only document, a second doctype,
 * an empty string) must still parse to the empty Nokogiri shape —
 * "nothing parsed" is not an error in lenient HTML mode. */
TEST(HtmlParse, EmptyShapeInputsAreDocuments) {
    const char* cases[] = {
        "", "</menuitem>", "</b>", "<!DOCTYPE html><!DOCTYPE html>",
        "<!DOCTYPE html PUBLIC \"-//W3C//DTD XHTML 1.0 Transitional//EN\"\n"
        "\"http://www.w3.org/TR/xhtml1/DTD/xhtml1-transitional.dtd\">",
    };
    for (const char* in : cases) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument doc =
            leptris_parse_html_string(in, std::strlen(in), &st);
        EXPECT_NE(doc, nullptr) << "input: " << in;
        if (!doc) continue;
        LeptrisElement root = leptris_document_root(doc);
        ASSERT_NE(root, nullptr);
        EXPECT_STREQ(leptris_element_name(root), "html");
        leptris_document_free(doc);
    }
}

TEST(HtmlParse, SynthesizesNokogiriDocumentShape) {
    /* Nokogiri/libxml2 shape is the html4 entry's contract; the
     * WHATWG entry always has a head (StructuralHeadBodyTags). */
    LeptrisStatus st = LEPTRIS_OK;
    const char in[] = "<p>x</p>";
    LeptrisDocument doc = leptris_parse_html4_string(in, std::strlen(in), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    EXPECT_STREQ(leptris_element_name(root), "html");
    /* Nokogiri shape: html > body only (no empty head). */
    EXPECT_EQ(leptris_element_child_count(root), 1u);
    LeptrisElement body = (LeptrisElement)leptris_node_first_child(
        (LeptrisNodeRef)root);
    ASSERT_NE(body, nullptr);
    EXPECT_STREQ(leptris_element_name(body), "body");
    char* out = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(out, nullptr);
    EXPECT_TRUE(std::strstr(out, "<html><body><p>x</p></body></html>") !=
                nullptr);
    leptris_free_string(out);
    leptris_document_free(doc);
}

TEST(HtmlParse, LeadingCommentsBelongToTheDocument) {
    /* WHATWG initial/before-html: a comment token inserts as a
     * child of the DOCUMENT, before the (implied) <html> element
     * (html5lib tests6/ html5test-com ground truth). Text first
     * starts body content — later comments stay in the flow. The
     * html4 entry keeps the libxml2/Nokogiri shape (comment rides
     * inside the synthesized body). */
    LeptrisStatus st = LEPTRIS_OK;

    const char w1[] = "<!-- lead --><p>hi</p>";
    LeptrisDocument d1 = leptris_parse_html_string(w1, std::strlen(w1), &st);
    ASSERT_NE(d1, nullptr);
    char* o1 = leptris_document_serialize(d1, nullptr);
    ASSERT_NE(o1, nullptr);
    EXPECT_STREQ(o1,
        "<!-- lead --><html><head></head><body><p>hi</p></body></html>");
    leptris_free_string(o1);
    leptris_document_free(d1);

    const char w2[] = "<!-- a --><!-- b --><p>x</p>";
    LeptrisDocument d2 = leptris_parse_html_string(w2, std::strlen(w2), &st);
    ASSERT_NE(d2, nullptr);
    char* o2 = leptris_document_serialize(d2, nullptr);
    ASSERT_NE(o2, nullptr);
    EXPECT_STREQ(o2,
        "<!-- a --><!-- b --><html><head></head><body><p>x</p></body>"
        "</html>");
    leptris_free_string(o2);
    leptris_document_free(d2);

    /* Non-whitespace text opens body content; the comment that
     * follows it is in-body. */
    const char w3[] = "hi<!-- c -->";
    LeptrisDocument d3 = leptris_parse_html_string(w3, std::strlen(w3), &st);
    ASSERT_NE(d3, nullptr);
    char* o3 = leptris_document_serialize(d3, nullptr);
    ASSERT_NE(o3, nullptr);
    EXPECT_STREQ(o3, "<html><head></head><body>hi<!-- c --></body></html>");
    leptris_free_string(o3);
    leptris_document_free(d3);

    const char n1[] = "<!-- lead --><p>hi</p>";
    LeptrisDocument d4 = leptris_parse_html4_string(n1, std::strlen(n1), &st);
    ASSERT_NE(d4, nullptr);
    char* o4 = leptris_document_serialize(d4, nullptr);
    ASSERT_NE(o4, nullptr);
    EXPECT_STREQ(o4, "<html><body><!-- lead --><p>hi</p></body></html>");
    leptris_free_string(o4);
    leptris_document_free(d4);
}

TEST(HtmlParse, ExplicitHtmlElementIsHonored) {
    LeptrisStatus st = LEPTRIS_OK;
    const char in[] = "<html><body><p>x</p></body></html>";
    LeptrisDocument doc = leptris_parse_html4_string(in, std::strlen(in), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    EXPECT_STREQ(leptris_element_name(root), "html");
    EXPECT_EQ(leptris_element_child_count(root), 1u);
    leptris_document_free(doc);
}

TEST(HtmlParse, VoidElementsNeverNest) {
    EXPECT_EQ(Html("<br><img src='x.png'><hr>"),
              "<br/><img src=\"x.png\"/><hr/>");
    /* A following element is a SIBLING of the void element. */
    EXPECT_EQ(Html("<br><p>hi</p>"), "<br/><p>hi</p>");
}

TEST(HtmlParse, ImpliedEndTagsForListsAndCells) {
    EXPECT_EQ(Html("<ul><li>one<li>two</ul>"),
              "<ul><li>one</li><li>two</li></ul>");
    /* WHATWG implies tbody; the html4 entry keeps it bare. */
    EXPECT_EQ(Html("<table><tr><td>a<td>b<tr><td>c</table>"),
              "<table><tbody><tr><td>a</td><td>b</td></tr>"
              "<tr><td>c</td></tr></tbody></table>");
    EXPECT_EQ(Html4("<table><tr><td>a<td>b<tr><td>c</table>"),
              "<table><tr><td>a</td><td>b</td></tr>"
              "<tr><td>c</td></tr></table>");
    /* <p> closes on block-level starts. */
    EXPECT_EQ(Html("<p>one<p>two"),
              "<p>one</p><p>two</p>");
    EXPECT_EQ(Html("<p>text<div>block</div>"),
              "<p>text</p><div>block</div>");
    EXPECT_EQ(Html("<select><option>a<option>b</select>"),
              "<select><option>a</option><option>b</option></select>");
    EXPECT_EQ(Html("<dl><dt>t<dd>d</dl>"),
              "<dl><dt>t</dt><dd>d</dd></dl>");
}

TEST(HtmlParse, NamesAndAttributesLowercased) {
    EXPECT_EQ(Html("<DIV CLASS='Big'>x</DIV>"),
              "<div class=\"Big\">x</div>");
}

TEST(HtmlParse, MinimizedAndUnquotedAttributes) {
    /* Boolean attribute: value is the EMPTY string (the
     * html5lib/Nokogiri DOM stores checked=""). */
    EXPECT_EQ(Html("<input type=checkbox checked>"),
              "<input type=\"checkbox\" checked=\"\"/>");
    /* Unquoted values end at whitespace (HTML5 §13.2.5.43): the
     * remainder is a NEW minimized attribute, exactly as libxml2. */
    EXPECT_EQ(Html("<a href=/x>y</a>"),
              "<a href=\"/x\">y</a>");
    EXPECT_EQ(Html("<a href=/x y.html>t</a>"),
              "<a href=\"/x\" y.html=\"\">t</a>");
}

TEST(HtmlParse, ScriptAndStyleAreRawText) {
    /* Raw text: the DOM text keeps < and > verbatim (assert on the
     * text content — XML-method serialization escaping is
     * orthogonal; the html method emits it raw). */
    LeptrisStatus st = LEPTRIS_OK;
    const char in[] = "<script>if (a < b) { x(); }</script>"
                      "<style>p > b { color: red }</style>";
    LeptrisDocument doc = leptris_parse_html4_string(in, std::strlen(in), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisXPathResult r = leptris_xpath_eval(doc, nullptr, "//script");
    ASSERT_NE(r, nullptr);
    ASSERT_EQ(leptris_xpath_result_count(r), 1u);
    LeptrisElement sc = (LeptrisElement)leptris_xpath_result_get(r, 0);
    ASSERT_NE(sc, nullptr);
    EXPECT_STREQ(leptris_element_text(sc), "if (a < b) { x(); }");
    leptris_xpath_result_free(r);
    LeptrisXPathResult r2 = leptris_xpath_eval(doc, nullptr, "//style");
    ASSERT_NE(r2, nullptr);
    LeptrisElement stl = (LeptrisElement)leptris_xpath_result_get(r2, 0);
    ASSERT_NE(stl, nullptr);
    EXPECT_STREQ(leptris_element_text(stl), "p > b { color: red }");
    leptris_xpath_result_free(r2);
    leptris_document_free(doc);
    /* Uppercase close still ends raw text (html4 entry: the
     * leading-script-in-body libxml2 shape this spec pins). */
    LeptrisStatus st2 = LEPTRIS_OK;
    LeptrisDocument d2 = leptris_parse_html4_string(
        "<script>1<2</SCRIPT>after",
        sizeof("<script>1<2</SCRIPT>after") - 1, &st2);
    ASSERT_NE(d2, nullptr);
    LeptrisXPathResult r3 =
        leptris_xpath_eval(d2, nullptr, "string(/html/body/script)");
    ASSERT_NE(r3, nullptr);
    char* sv3 = leptris_xpath_result_string(r3);
    EXPECT_STREQ(sv3 ? sv3 : "", "1<2");
    leptris_free_string(sv3);
    leptris_xpath_result_free(r3);
    leptris_document_free(d2);
}

TEST(HtmlParse, EntitiesDecodeInTextAndValues) {
    /* &nbsp; &amp; &copy; numeric — text and attribute values. */
    LeptrisStatus st = LEPTRIS_OK;
    const char in[] = "<p title='a &amp; b'>x &nbsp;&copy; &#65;</p>";
    LeptrisDocument doc = leptris_parse_html_string(in, std::strlen(in), &st);
    ASSERT_NE(doc, nullptr);
    /* The wrapper puts <p> under html/body; XPath reaches it. */
    LeptrisXPathResult pr = leptris_xpath_eval(doc, nullptr, "//p");
    ASSERT_NE(pr, nullptr);
    ASSERT_EQ(leptris_xpath_result_count(pr), 1u);
    LeptrisElement root = (LeptrisElement)leptris_xpath_result_get(pr, 0);
    ASSERT_NE(root, nullptr);
    EXPECT_STREQ(leptris_element_name(root), "p");
    EXPECT_STREQ(leptris_element_attribute(root, "title"), "a & b");
    leptris_xpath_result_free(pr);
    /* nbsp serializes as the raw UTF-8 byte; copy as U+00A9. */
    char* out = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(out, nullptr);
    EXPECT_TRUE(std::strstr(out, "x \xC2\xA0\xC2\xA9 A") != nullptr);
    leptris_free_string(out);
    leptris_document_free(doc);
}

TEST(HtmlParse, CommentsAndDoctypeSurvive) {
    EXPECT_EQ(Html("<!-- note --><p>x</p>"),
              "<!-- note --><p>x</p>");
    /* Legacy doctype strings are accepted verbatim. */
    LeptrisStatus st = LEPTRIS_OK;
    const char in[] =
        "<!DOCTYPE HTML PUBLIC \"-//W3C//DTD HTML 4.01//EN\" "
        "\"http://www.w3.org/TR/html4/strict.dtd\"><html/>";
    LeptrisDocument doc = leptris_parse_html_string(in, std::strlen(in), &st);
    EXPECT_NE(doc, nullptr);   /* never a hard failure */
    if (doc) leptris_document_free(doc);
}

TEST(HtmlParse, HeadCommentsNestIntoHead) {
    /* WHATWG "in head": a comment token is a child of the head
     * element — it must not end the head run (html5lib
     * tests19.dat:87 class). The html4 entry keeps the libxml2
     * shape (comment rides in body). */
    LeptrisStatus st = LEPTRIS_OK;

    const char w1[] =
        "<!doctype html><head><!--c--><meta charset=\"utf8\">";
    LeptrisDocument d1 = leptris_parse_html_string(w1, std::strlen(w1), &st);
    ASSERT_NE(d1, nullptr);
    char* o1 = leptris_document_serialize(d1, nullptr);
    ASSERT_NE(o1, nullptr);
    EXPECT_STREQ(o1,
        "<!DOCTYPE html><html><head><!--c-->"
        "<meta charset=\"utf8\"></head><body></body></html>");
    leptris_free_string(o1);
    leptris_document_free(d1);

    /* A comment BETWEEN head elements must not truncate the run. */
    const char w2[] = "<head><meta><!--c--><title>T</title><p>x";
    LeptrisDocument d2 = leptris_parse_html_string(w2, std::strlen(w2), &st);
    ASSERT_NE(d2, nullptr);
    char* o2 = leptris_document_serialize(d2, nullptr);
    ASSERT_NE(o2, nullptr);
    EXPECT_STREQ(o2,
        "<html><head><meta><!--c--><title>T</title></head>"
        "<body><p>x</p></body></html>");
    leptris_free_string(o2);
    leptris_document_free(d2);

    const char n1[] =
        "<!doctype html><head><!--c--><meta charset=\"utf8\">";
    LeptrisDocument d3 = leptris_parse_html4_string(n1, std::strlen(n1), &st);
    ASSERT_NE(d3, nullptr);
    char* o3 = leptris_document_serialize(d3, nullptr);
    ASSERT_NE(o3, nullptr);
    EXPECT_STREQ(o3,
        "<!DOCTYPE html><html><body><!--c-->"
        "<meta charset=\"utf8\"></body></html>");
    leptris_free_string(o3);
    leptris_document_free(d3);
}

TEST(HtmlParse, BeforeHeadCommentsStayHtmlChildren) {
    /* #659 "before head" (13.2.6.3.2): a comment tokenized before
     * the head phase begins is a child of the HTML element, ahead
     * of the spliced <head> (tests19:2/3, comments01:16). */
    EXPECT_EQ(Html("<!doctype html><html></p><!--foo-->"),
              "<!DOCTYPE html><html><!--foo--><head/><body/></html>");
    /* A structural <head> tag ends before-head: later comments are
     * head content again (tests19:87). */
    EXPECT_EQ(Html("<head><!--c--><meta charset=\"utf8\">"),
              "<html><head><!--c-->"
              "<meta charset=\"utf8\"/></head><body/></html>");
}

TEST(HtmlParse, AfterHeadAndAfterBodyComments) {
    /* #659 "after head" (13.2.6.4.3): a comment after the head
     * element closed is an html child BETWEEN head and body
     * (tests19:3); "after body" (13.2.6.4.20): after </body>, a
     * comment is an html child AFTER the body while text keeps
     * flowing into the body (tests19:21, tests25:19). */
    EXPECT_EQ(Html("<!doctype html><head></head></p><!--foo-->"),
              "<!DOCTYPE html><html><head/><!--foo--><body/></html>");
    EXPECT_EQ(Html("<!doctype html><div></body><!--foo-->"),
              "<!DOCTYPE html><html><head/><body><div/></body>"
              "<!--foo--></html>");
    EXPECT_EQ(Html("<!DOCTYPE html><head></head></keygen>A"),
              "<!DOCTYPE html><html><head/><body>A</body></html>");
}

TEST(HtmlParse, DdDtStartsCloseSiblings) {
    /* #659 (13.2.6.4.7): a dd/dt start closes the nearest open
     * dd/dt in scope — sibling definition items even with content
     * in between (tests19:30). */
    EXPECT_EQ(Html("<!doctype html><dd><optgroup><dd>"),
              "<!DOCTYPE html><html><head/><body><dd><optgroup/>"
              "</dd><dd/></body></html>");
    EXPECT_EQ(Html("<dt>a<dd>b"),
              "<dt>a</dt><dd>b</dd>");
}

TEST(HtmlParse, RubyAnnotationBoxesAreSiblings) {
    /* #659 (13.2.6.4.12/.13): every ruby-child start closes a
     * current rb/rt/rp; rb/rtc also close an open rtc, but rt/rp
     * nest INSIDE it (ruby.dat:3-18). */
    EXPECT_EQ(Html("<ruby>a<rb>b<rtc>"),
              "<ruby>a<rb>b</rb><rtc/></ruby>");
    EXPECT_EQ(Html("<ruby>a<rt>b<rb>"),
              "<ruby>a<rt>b</rt><rb/></ruby>");
    EXPECT_EQ(Html("<ruby>a<rtc>b<rt>c<rt>d"),
              "<ruby>a<rtc>b<rt>c</rt><rt>d</rt></rtc></ruby>");
}

TEST(HtmlParse, ImageStartTagIsRenamedImg) {
    /* #659 (13.2.6.4.7): <image> is renamed <img> and
     * reprocessed (tests1:90). */
    EXPECT_EQ(Html("<p><image></p>"), "<p><img/></p>");
}

TEST(HtmlParse, ExplicitHeadIsAdoptedAndKeepsWsText) {
    /* #659: an explicit <head> child of html IS the head element —
     * adopted, never wrapped (tests1:7/8); "in head" whitespace
     * stays head content while non-ws text switches to body
     * (tests1:51). */
    EXPECT_EQ(Html("<html><head>"),
              "<html><head/><body/></html>");
    EXPECT_EQ(Html("<html><head></head>"),
              "<html><head/><body/></html>");
    /* The whitespace between </script> and --> is a HEAD
     * character token (13.2.6.4.4) - the body run starts at the
     * first non-ws char (tests5:7 alignment; the corpus twin
     * tests1:51 agrees). */
    EXPECT_EQ(Html("<!DOCTYPE html><script> <!-- </script> --> "
                   "</script> EOF"),
              "<!DOCTYPE html><html><head><script> &lt;!-- "
              "</script> </head><body>--&gt;  EOF</body></html>");
}

TEST(HtmlParse, BrEndTagActsAsBrStartAtAnyDepth) {
    /* #659 (13.2.6.4.7): </br> is a <br> start tag with attrs
     * dropped — even at top level with nothing open
     * (webkit01:18/20); a trailing-colon tag name keeps its whole
     * token as the local name, never splitting to an empty one
     * (webkit01:14). */
    EXPECT_EQ(Html("<body></br foo=\"bar\"></body>"), "<br/>");
    EXPECT_EQ(Html("<body></body></br foo=\"bar\">"), "<br/>");
    EXPECT_EQ(Html("<rdar://problem/6869687>"),
              "<rdar: problem=\"\""
              " 6869687=\"\"/>");
}

TEST(HtmlParse, SecondHtmlTagMergesAttributes) {
    /* #659 (13.2.6.3): a second <html> start tag merges its
     * attributes onto the existing html element and is dropped
     * (tests19:37/38). */
    EXPECT_EQ(Html("<!doctype html><html a=b><body></html>"
                   "<html c=d>"),
              "<!DOCTYPE html><html a=\"b\" c=\"d\"><head/><body/>"
              "</html>");
}

TEST(HtmlParse, StrayEndTagsAreIgnoredOrPop) {
    /* libxml2 shape (stray </i> ignored, no clone) — the WHATWG
     * entry keeps the adopted empty <i> (adoption agency). */
    EXPECT_EQ(Html4("<b><i>x</b></i>"), "<b><i>x</i></b>");
    EXPECT_EQ(Html("</p>x"), "x");
    EXPECT_EQ(Html("<ul><li>a</ul></li>"), "<ul><li>a</li></ul>");
}

TEST(HtmlParse, UnclosedElementsCloseAtEof) {
    EXPECT_EQ(Html("<div><span>x"), "<div><span>x</span></div>");
}

TEST(HtmlParse, NakedTextAndLtInTextSurvive) {
    EXPECT_EQ(Html("a < b & c"), "a &lt; b &amp; c");
}

TEST(HtmlParse, CaseInsensitiveCloseMatches) {
    EXPECT_EQ(Html("<P>x</p>"), "<p>x</p>");
}

}  // namespace


/* #659 slice 2: processing-instruction-ish bogus constructs.
 * libxml2/Nokogiri ground truth: <?target data?> becomes a PI
 * node whose data INCLUDES the trailing '?'; <!...> non-comment
 * (DOCTYPE, <![CDATA[) is dropped to first '>' and does not
 * perturb the text. */
TEST(HtmlParse, ProcessingInstructionAndBogus) {
    LeptrisDocument d = leptris_parse_html_string(
        "<div>a<?foo bar?>b</div>",
        strlen("<div>a<?foo bar?>b</div>"), NULL);
    ASSERT_NE(d, nullptr);
    LeptrisElement root = leptris_document_root(d);
    ASSERT_NE(root, nullptr);
    /* WHATWG shape is html>[head, body] — find body by name. */
    LeptrisElement body = (LeptrisElement)leptris_node_first_child(
        (LeptrisNodeRef)root);
    while (body && strcmp(leptris_element_name(body), "body") != 0)
        body = (LeptrisElement)leptris_node_next_sibling(
            (LeptrisNodeRef)body);
    ASSERT_NE(body, nullptr);
    LeptrisElement dv = leptris_element_first_child_any(body);
    ASSERT_NE(dv, nullptr);
    /* children: text "a", PI target "foo" data "bar", text "b" —
     * WPT processing-instructions.dat (2026): valid `<?target
     * data?>` is a PI node in the WHATWG lane; invalid targets and
     * "xml"-prefixed targets stay bogus comments. The html4 entry
     * keeps the libxml2 PI node. */
    LeptrisNodeRef c1 = leptris_node_first_child(
        leptris_element_as_node(dv));
    ASSERT_NE(c1, nullptr);
    EXPECT_EQ(leptris_node_get_type(c1), LEPTRIS_NODE_TYPE_TEXT);
    LeptrisNodeRef c2 = leptris_node_next_sibling(c1);
    ASSERT_NE(c2, nullptr);
    EXPECT_EQ(leptris_node_get_type(c2), LEPTRIS_NODE_TYPE_PI);
    EXPECT_STREQ(leptris_pi_node_get_target(c2), "foo");
    EXPECT_STREQ(leptris_pi_node_get_data(c2), "bar");
    LeptrisNodeRef c3 = leptris_node_next_sibling(c2);
    ASSERT_NE(c3, nullptr);
    EXPECT_EQ(leptris_node_get_type(c3), LEPTRIS_NODE_TYPE_TEXT);
    leptris_document_free(d);

    /* bogus <!...> drops to '>' without touching the text */
    LeptrisDocument d2 = leptris_parse_html_string(
        "<p>a<![CDATA[x]]>b</p>",
        strlen("<p>a<![CDATA[x]]>b</p>"), NULL);
    ASSERT_NE(d2, nullptr);
    LeptrisXPathResult r = leptris_xpath_eval(
        d2, NULL, "string(//p)");
    ASSERT_NE(r, nullptr);
    char* sv = leptris_xpath_result_string(r);
    EXPECT_STREQ(sv ? sv : "", "ab");
    leptris_free_string(sv);
    leptris_xpath_result_free(r);
    leptris_document_free(d2);
}


/* #659: head-content lift — a contiguous leading run of
 * title/meta/link/base elements moves into a synthesized <head>
 * (libxml2 shape); after body content starts, nothing lifts; no
 * empty head is synthesized. */
TEST(HtmlParse, HeadContentLift) {
    const char* h1 = "<title>t</title><p>x</p>";
    LeptrisDocument d = leptris_parse_html_string(h1, strlen(h1), NULL);
    ASSERT_NE(d, nullptr);
    LeptrisXPathResult r = leptris_xpath_eval(
        d, NULL, "name(/html/*[1])");
    ASSERT_NE(r, nullptr);
    char* sv = leptris_xpath_result_string(r);
    EXPECT_STREQ(sv ? sv : "", "head");
    leptris_free_string(sv);
    leptris_xpath_result_free(r);
    r = leptris_xpath_eval(d, NULL, "name(/html/head/*[1])");
    ASSERT_NE(r, nullptr);
    sv = leptris_xpath_result_string(r);
    EXPECT_STREQ(sv ? sv : "", "title");
    leptris_free_string(sv);
    leptris_xpath_result_free(r);
    r = leptris_xpath_eval(d, NULL, "name(/html/body/*[1])");
    ASSERT_NE(r, nullptr);
    sv = leptris_xpath_result_string(r);
    EXPECT_STREQ(sv ? sv : "", "p");
    leptris_free_string(sv);
    leptris_xpath_result_free(r);
    leptris_document_free(d);

    /* title after body content does NOT lift — it stays in body.
     * (The WHATWG entry now always has a head, possibly empty.) */
    const char* h2 = "<p>x</p><title>after</title>";
    d = leptris_parse_html_string(h2, strlen(h2), NULL);
    ASSERT_NE(d, nullptr);
    r = leptris_xpath_eval(d, NULL, "count(/html/head/*)");
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(leptris_xpath_result_number(r), 0.0);
    leptris_xpath_result_free(r);
    r = leptris_xpath_eval(d, NULL, "count(/html/body/title)");
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(leptris_xpath_result_number(r), 1.0);
    leptris_xpath_result_free(r);
    leptris_document_free(d);

    /* meta+link+base prefix lifts; no head without head elements */
    const char* h3 = "<meta charset='utf-8'><link rel='s'><b>b</b>";
    d = leptris_parse_html_string(h3, strlen(h3), NULL);
    ASSERT_NE(d, nullptr);
    r = leptris_xpath_eval(d, NULL, "count(/html/head/*)");
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(leptris_xpath_result_number(r), 2.0);
    leptris_xpath_result_free(r);
    leptris_document_free(d);
}


/* #659 characterization (Nokogiri/libxml2 ground truth, probed):
 * <template> is an ORDINARY element with its children in place
 * (libxml2 predates the WHATWG inert-fragment model), and
 * misnesting closes the formatting element at the outer end tag
 * with the stray end tag dropped - "natural nesting + stray-pop".
 * These specs lock the parity in so later slices cannot regress
 * it while chasing the html5lib corpus. */
TEST(HtmlParse, TemplateAndMisnestingLibxml2Shape) {
    const char* h1 = "<template><b>x</b>text</template><p>after</p>";
    LeptrisDocument d = leptris_parse_html4_string(h1, strlen(h1), NULL);
    ASSERT_NE(d, nullptr);
    LeptrisXPathResult r = leptris_xpath_eval(
        d, NULL, "count(/html/body/template/b)");
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(leptris_xpath_result_number(r), 1.0);
    leptris_xpath_result_free(r);
    r = leptris_xpath_eval(d, NULL, "string(/html/body/template)");
    ASSERT_NE(r, nullptr);
    char* sv = leptris_xpath_result_string(r);
    EXPECT_STREQ(sv ? sv : "", "xtext");
    leptris_free_string(sv);
    leptris_xpath_result_free(r);
    leptris_document_free(d);

    const char* h2 = "<b>1<i>2</b>3</i>";
    d = leptris_parse_html4_string(h2, strlen(h2), NULL);
    ASSERT_NE(d, nullptr);
    r = leptris_xpath_eval(d, NULL, "count(/html/body/b/i)");
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(leptris_xpath_result_number(r), 1.0);
    leptris_xpath_result_free(r);
    r = leptris_xpath_eval(d, NULL, "count(/html/body/i)");
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(leptris_xpath_result_number(r), 0.0);
    leptris_xpath_result_free(r);
    r = leptris_xpath_eval(d, NULL, "string(/html/body)");
    ASSERT_NE(r, nullptr);
    sv = leptris_xpath_result_string(r);
    EXPECT_STREQ(sv ? sv : "", "123");
    leptris_free_string(sv);
    leptris_xpath_result_free(r);
    leptris_document_free(d);
}

/* #659 two-mode split: leptris_parse_html_string is the WHATWG
 * engine (leading script/style lift into the implied head —
 * tests16's 189-case shape); leptris_parse_html4_string keeps the
 * libxml2/Nokogiri compat shape (they stay in body). Both floors
 * pin this: html5lib 285 / parity 372. */
TEST(HtmlTwoModes, LeadingScriptPlacement) {
    LeptrisStatus st = LEPTRIS_OK;
    const char html[] = "<!DOCTYPE html><script>x</script><p>t</p>";
    LeptrisDocument d5 = leptris_parse_html_string(
        html, sizeof(html) - 1, &st);
    ASSERT_NE(d5, nullptr);
    LeptrisElement html5 = leptris_document_root(d5);
    ASSERT_NE(html5, nullptr);
    LeptrisElement head5 = leptris_element_first_child_any(html5);
    ASSERT_NE(head5, nullptr);
    EXPECT_STREQ(leptris_element_name(head5), "head");
    EXPECT_EQ(leptris_element_child_count(head5), 1u);

    LeptrisDocument d4 = leptris_parse_html4_string(
        html, sizeof(html) - 1, &st);
    ASSERT_NE(d4, nullptr);
    LeptrisElement html4 = leptris_document_root(d4);
    ASSERT_NE(html4, nullptr);
    /* libxml2: no head content run -> no synthesized <head> (the
     * no-empty-head rule); script stays first in body. */
    LeptrisElement body4 = leptris_element_last_child(html4, NULL);
    ASSERT_NE(body4, nullptr);
    EXPECT_STREQ(leptris_element_name(body4), "body");
    LeptrisElement first4 = leptris_element_first_child_any(body4);
    ASSERT_NE(first4, nullptr);
    EXPECT_STREQ(leptris_element_name(first4), "script");

    leptris_document_free(d5);
    leptris_document_free(d4);
}

/* #659 foster parenting (WHATWG entry only): text and non-table
 * elements arriving in table context insert BEFORE the table in
 * its parent; table-structure elements stay inside; whitespace
 * stays in the table; the html4 entry keeps the libxml2 shape. */
TEST(HtmlTwoModes, FosterParenting) {
    LeptrisStatus st = LEPTRIS_OK;
    const char html[] = "<table>x<tr><td>c</td></tr></table>";
    LeptrisDocument d5 = leptris_parse_html_string(
        html, sizeof(html) - 1, &st);
    ASSERT_NE(d5, nullptr);
    LeptrisXPathResult r = leptris_xpath_eval(
        d5, nullptr, "string(/html/body/text())");
    ASSERT_NE(r, nullptr);
    char* sv = leptris_xpath_result_string(r);
    EXPECT_STREQ(sv ? sv : "", "x");
    leptris_free_string(sv);
    leptris_xpath_result_free(r);
    r = leptris_xpath_eval(d5, nullptr,
                           "count(/html/body/table/tbody/tr/td)");
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(leptris_xpath_result_number(r), 1.0);
    leptris_xpath_result_free(r);
    leptris_document_free(d5);

    LeptrisDocument d4 = leptris_parse_html4_string(
        html, sizeof(html) - 1, &st);
    ASSERT_NE(d4, nullptr);
    LeptrisXPathResult r4 = leptris_xpath_eval(
        d4, nullptr, "string(/html/body/table/text())");
    ASSERT_NE(r4, nullptr);
    char* sv4 = leptris_xpath_result_string(r4);
    EXPECT_STREQ(sv4 ? sv4 : "", "x");
    leptris_free_string(sv4);
    leptris_xpath_result_free(r4);
    leptris_document_free(d4);
}

/* #659 adoption agency (WHATWG entry only): a formatting element
 * closed out of order keeps its scope for later content — the
 * inner open formatting elements are cloned at the new insertion
 * point (<b>1<i>2</b>3</i> -> <b>1<i>2</i></b><i>3</i>). The html4
 * entry keeps libxml2's pop-away shape. */
TEST(HtmlTwoModes, AdoptionAgency) {
    EXPECT_EQ(Html("<b>1<i>2</b>3</i>"), "<b>1<i>2</i></b><i>3</i>");
    EXPECT_EQ(Html4("<b>1<i>2</b>3</i>"), "<b>1<i>2</i></b>3");
}

/* #659 AA step 5: the clone carries the original's attributes. */
TEST(HtmlTwoModes, AdoptionAgencyCloneKeepsAttributes) {
    EXPECT_EQ(Html(R"(<a href="h">1<i>2</a>3</i>)"),
              R"(<a href="h">1<i>2</i></a><i>3</i>)");
}

/* The adoption-agency stack splice (remove fe, insert the clone
 * above the furthest block) keeps the open-stack's PARALLEL id
 * array in sync: the implied-end and button-scope fence walks read
 * it directly. A stale entry made a later <p> pop the button
 * fence (its slot still reported the pre-splice p's id). */
TEST(HtmlParse, AdoptionAgencyKeepsOpenIdsInSync) {
    EXPECT_EQ(Html("<b><li><p><button></b></b><p>a"),
              "<b/><li><b/><p><b/><button><b/><p>a</p></button></p>"
              "</li>");
    /* Single splice: the p id must not land on the button's slot
     * (a stale id pops the button fence — p must nest INSIDE). */
    EXPECT_EQ(Html("<b><li><p><button></b><p>a"),
              "<b/><li><b/><p><b/><button><b/><p>a</p></button></p>"
              "</li>");
}

/* #659: the HTML modes record the DOCTYPE (name + legacy PUBLIC/
 * SYSTEM ids) on the document like the XML path — the corpus
 * comparator reads it via leptris_document_internal_subset. */
TEST(HtmlTwoModes, DoctypeIsRecorded) {
    LeptrisStatus st = LEPTRIS_OK;
    const char in[] = "<!doctype html><p>x";
    LeptrisDocument doc = leptris_parse_html_string(in, sizeof(in) - 1, &st);
    ASSERT_NE(doc, nullptr);
    LeptrisDoctype dt = leptris_document_internal_subset(doc);
    ASSERT_NE(dt, nullptr);
    EXPECT_STREQ(leptris_doctype_get_root_name(dt), "html");
    leptris_document_free(doc);

    const char in2[] =
        "<!DOCTYPE HTML PUBLIC \"-//W3C//DTD HTML 4.01//EN\""
        " \"http://www.w3.org/TR/html4/strict.dtd\"><p>x";
    LeptrisDocument d2 = leptris_parse_html_string(in2, sizeof(in2) - 1, &st);
    ASSERT_NE(d2, nullptr);
    LeptrisDoctype dt2 = leptris_document_internal_subset(d2);
    ASSERT_NE(dt2, nullptr);
    EXPECT_STREQ(leptris_doctype_get_root_name(dt2), "html");
    EXPECT_STREQ(leptris_doctype_get_public_id(dt2),
                 "-//W3C//DTD HTML 4.01//EN");
    EXPECT_STREQ(leptris_doctype_get_system_id(dt2),
                 "http://www.w3.org/TR/html4/strict.dtd");
    leptris_document_free(d2);

    /* No doctype -> none recorded; a second doctype does not
     * replace the first (WHATWG ignores stray doctypes in body). */
    const char in3[] = "<p>x";
    LeptrisDocument d3 = leptris_parse_html_string(in3, sizeof(in3) - 1, &st);
    ASSERT_NE(d3, nullptr);
    EXPECT_EQ(leptris_document_internal_subset(d3), nullptr);
    leptris_document_free(d3);

    const char in4[] = "<!doctype html><p>x<!doctype html2>";
    LeptrisDocument d4 = leptris_parse_html_string(in4, sizeof(in4) - 1, &st);
    ASSERT_NE(d4, nullptr);
    LeptrisDoctype dt4 = leptris_document_internal_subset(d4);
    ASSERT_NE(dt4, nullptr);
    EXPECT_STREQ(leptris_doctype_get_root_name(dt4), "html");
    leptris_document_free(d4);
}

/* 13.2.5: `>` right after the DOCTYPE keyword is the
 * missing-doctype-name error, but the doctype token is still
 * emitted - with an EMPTY name (doctype01.dat:4/5). */
TEST(HtmlTwoModes, DoctypeWithoutNameIsRecordedEmpty) {
    LeptrisStatus st = LEPTRIS_OK;
    const char in[] = "<!DOCTYPE>Hello";
    LeptrisDocument doc = leptris_parse_html_string(in, sizeof(in) - 1, &st);
    ASSERT_NE(doc, nullptr);
    LeptrisDoctype dt = leptris_document_internal_subset(doc);
    ASSERT_NE(dt, nullptr);
    EXPECT_STREQ(leptris_doctype_get_root_name(dt), "");
    leptris_document_free(doc);

    const char in2[] = "<!DOCTYPE >Hello";
    LeptrisDocument d2 = leptris_parse_html_string(in2, sizeof(in2) - 1, &st);
    ASSERT_NE(d2, nullptr);
    LeptrisDoctype dt2 = leptris_document_internal_subset(d2);
    ASSERT_NE(dt2, nullptr);
    EXPECT_STREQ(leptris_doctype_get_root_name(dt2), "");
    leptris_document_free(d2);
}

/* #659: WHATWG insertion modes — every document is html>[head,
 * body] whatever the bare structural tags look like; the html4
 * entry keeps libxml2's shape (no empty head). */
TEST(HtmlTwoModes, StructuralHeadBodyTags) {
    /* All these WHATWG-entry shapes must be html>[head, body]. */
    const char* cases[] = {
        "<html>", "<head>", "<body>", "<html><head>",
        "<html><head></head>", "<html><head></head><body>",
        "<html><body></html>", "<head></html>",
        "<html><head></body></html>",
    };
    for (const char* c : cases) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument d = leptris_parse_html_string(c, strlen(c), &st);
        ASSERT_NE(d, nullptr) << c;
        LeptrisElement root = leptris_document_root(d);
        ASSERT_NE(root, nullptr) << c;
        EXPECT_STREQ(leptris_element_name(root), "html") << c;
        LeptrisElement first =
            (LeptrisElement)leptris_node_first_child((LeptrisNodeRef)root);
        LeptrisElement second = first
            ? (LeptrisElement)leptris_node_next_sibling((LeptrisNodeRef)first)
            : nullptr;
        ASSERT_NE(first, nullptr) << c;
        ASSERT_NE(second, nullptr) << c;
        EXPECT_STREQ(leptris_element_name(first), "head") << c;
        EXPECT_STREQ(leptris_element_name(second), "body") << c;
        EXPECT_EQ(leptris_node_next_sibling((LeptrisNodeRef)second),
                  nullptr) << c;
        leptris_document_free(d);
    }
}

TEST(HtmlTwoModes, StructuralTagsKeepContentPlacement) {
    /* Bare head/body tags with content: title lifts to head, the
     * rest stays in body — no nested head/body elements. */
    LeptrisStatus st = LEPTRIS_OK;
    const char in[] = "<head><title>t</title></head><body><p>x</p>";
    LeptrisDocument d = leptris_parse_html_string(in, sizeof(in) - 1, &st);
    ASSERT_NE(d, nullptr);
    LeptrisElement root = leptris_document_root(d);
    LeptrisElement head =
        (LeptrisElement)leptris_node_first_child((LeptrisNodeRef)root);
    LeptrisElement body =
        (LeptrisElement)leptris_node_next_sibling((LeptrisNodeRef)head);
    ASSERT_NE(head, nullptr);
    ASSERT_NE(body, nullptr);
    EXPECT_STREQ(leptris_element_name(head), "head");
    EXPECT_STREQ(leptris_element_name(body), "body");
    EXPECT_STREQ(leptris_element_name(
                     (LeptrisElement)leptris_node_first_child(
                         (LeptrisNodeRef)head)),
                 "title");
    EXPECT_STREQ(leptris_element_name(
                     (LeptrisElement)leptris_node_first_child(
                         (LeptrisNodeRef)body)),
                 "p");
    leptris_document_free(d);
}

/* #659: <template> placement — leading (before any structural
 * <body>) is a HEAD element; after a structural <body> or inside
 * content it stays in place; inside an explicit <html> the same
 * head/body split applies. Comparator flattens the WHATWG content
 * marker, so children sit directly under <template>. */
TEST(HtmlTwoModes, TemplatePlacement) {
    auto first_name = [](LeptrisDocument d, const char* path) {
        LeptrisXPathResult r = leptris_xpath_eval(d, nullptr, path);
        if (!r) return std::string("(null)");
        char* s = leptris_xpath_result_string(r);
        std::string out = s ? s : "";
        leptris_free_string(s);
        leptris_xpath_result_free(r);
        return out;
    };
    struct {
        const char* in;
        const char* head_tpl;   /* name(/html/head/child1) or "" */
        const char* body_tpl;   /* name(/html/body/child1) or "" */
    } cases[] = {
        {"<body><template>Hello</template>", "", "template"},
        {"<template>Hello</template>", "template", ""},
        {"<html><template>Hello</template>", "template", ""},
        {"<div><template></div>Hello", "", "div"},
    };
    for (const auto& c : cases) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument d =
            leptris_parse_html_string(c.in, strlen(c.in), &st);
        ASSERT_NE(d, nullptr) << c.in;
        if (c.head_tpl[0]) {
            EXPECT_EQ(first_name(d, "name(/html/head/*[1])"),
                      c.head_tpl) << c.in;
        } else {
            EXPECT_EQ(first_name(d, "count(/html/head/*)"), "0") << c.in;
        }
        if (c.body_tpl[0]) {
            EXPECT_EQ(first_name(d, "name(/html/body/*[1])"),
                      c.body_tpl) << c.in;
        }
        leptris_document_free(d);
    }
}


/* ---- #659 foreign content (WHATWG 12.2.6.5) ----
 *
 * svg/math roots and their descendants carry the SVG / MathML
 * namespace URI (exposed via namespace-uri()), element names get
 * the SVG camelCase adjustment (foreignObject, viewBox), HTML
 * integration points resume HTML rules, breakout tags pop the
 * foreign scope, CDATA in foreign content is TEXT, and a select
 * swallows foreign start tags. The html4 entry keeps everything
 * plain-HTML (libxml2 knows no foreign content). */

static std::string XQ(LeptrisDocument d, const char* path) {
    LeptrisXPathResult r = leptris_xpath_eval(d, nullptr, path);
    if (!r) return std::string("(null)");
    char* s = leptris_xpath_result_string(r);
    std::string out = s ? s : "";
    leptris_free_string(s);
    leptris_xpath_result_free(r);
    return out;
}

static LeptrisDocument ForeignDoc(const char* in) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument d = leptris_parse_html_string(in, strlen(in), &st);
    return d;
}

TEST(HtmlParse, HeadContentAfterBodyContentStaysInBody) {
    /* tests15:4/6, tests7:2/5: the head-lift window closes when
     * body content begins - explicitly (</body>: meta lands in the
     * body, after-body reprocessing) or by implication (a table is
     * body content; a title inside it fosters OUT of the table into
     * the body, it does not hoist into the head). */
    EXPECT_EQ(Html("<!doctype html></body><meta>"),
              "<!DOCTYPE html><html><head/><body><meta/></body>"
              "</html>");
    EXPECT_EQ(Html("<!doctype html><table><title>X</title></table>"),
              "<!DOCTYPE html><html><head/><body><title>X</title>"
              "<table/></body></html>");
    /* Leading head content before implied body content still
     * lifts (the window closes at the FIRST body content). */
    EXPECT_EQ(Html("<title>a</title><p>b"),
              "<html><head><title>a</title></head><body><p>b</p>"
              "</body></html>");
}

TEST(HtmlParse, QualifiedHtmlNamesKeepTheirColon) {
    /* Vendored tests14:1/3: in HTML mode, an unknown qualified
     * tag name is retained literally (xyz:abc), not split to the
     * local part as an XML QName. */
    EXPECT_EQ(Html("<!DOCTYPE html><html><body><xyz:abc></xyz:abc>"),
              "<!DOCTYPE html><html><head/><body><xyz:abc/></body></html>");
}

TEST(HtmlParse, ExplicitBodyDisablesFramesetReplacement) {
    /* tests19:45/81: an explicit body start tag clears
     * frameset-ok; a later frameset token is ignored rather than
     * replacing the body. */
    EXPECT_EQ(Html("<!doctype html><body><frameset>"),
              "<!DOCTYPE html><html><head/><body/></html>");
}

TEST(HtmlParse, SpecialElementFencesStrayEndTag) {
    /* Vendored tests1:25: the any-other-end-tag walk stops at a
     * SPECIAL element that is not the target - </span> inside an
     * open <button> is ignored and "bar" joins the button's text
     * (13.2.6.4.7 step 3). */
    EXPECT_EQ(Html("<!DOCTYPE html><span><button>foo</span>bar"),
              "<!DOCTYPE html><html><head/><body><span><button>"
              "foobar</button></span></body></html>");
}

TEST(HtmlParse, FormattingCloseBehindTableIsIgnored) {
    /* Vendored tests1:21/94: </b> inside a table cell with the <b>
     * opened ABOVE the table - the formatting element is not in
     * scope, so the adoption agency ignores the token and KEEPS
     * the entry (13.2.6.4.7); the cell continues normally. */
    EXPECT_EQ(Html("<b><table><td></b><i></table>"),
              "<b><table><tbody><tr><td><i/>"
              "</td></tr></tbody></table></b>");
}

TEST(HtmlParse, SolidusOnHtmlStartTagIsIgnored) {
    /* Vendored webkit01:46: `<div id='foo'/>` - the self-closing
     * flag is ignored for HTML-namespace non-void elements; the
     * div stays open and "A" is its child (13.2.5). Foreign
     * elements still honor it. */
    EXPECT_EQ(Html("<ul><li><div id='foo'/>A</li><li>B</li></ul>"),
              "<ul><li><div id=\"foo\">A</div></li><li>B</li></ul>");
    EXPECT_EQ(Html("<svg><circle/></svg>"),
              "<svg><circle/></svg>");
}

TEST(HtmlParse, HiddenInputKeepsFramesetOk) {
    /* Vendored webkit01:51/52: <input type=hidden> does NOT clear
     * frameset-ok - a later <frameset> replaces the body; any
     * other type clears it and the frameset token is ignored. */
    EXPECT_EQ(Html("<!doctype html><input type=\"hidden\"><frameset>"),
              "<!DOCTYPE html><html><head/><frameset/></html>");
    EXPECT_EQ(Html("<!doctype html><input type=\"button\"><frameset>"),
              "<!DOCTYPE html><html><head/><body><input type=\"button\"/>"
              "</body></html>");
}

TEST(HtmlForeign, SvgInsideMathmlSubtreeIsSvgNamespaced) {
    /* Vendored corpus tests10:52-54, tests12:1-2, tests9:4,
     * tests20:64: <svg> is a namespace ROOT wherever it starts -
     * inside a MathML annotation-xml (no encoding: not an HTML
     * integration point) it opens an SVG-namespaced subtree whose
     * integration points apply, and it stays a child of the
     * annotation-xml. */
    LeptrisDocument d = ForeignDoc(
        "<math><annotation-xml><svg><desc>x</desc></svg>"
        "</annotation-xml><mi/></math>");
    ASSERT_NE(d, nullptr);
    const char* svg_ns = "namespace-uri(/html/body/*[name(.)=\"math\"]"
                         "/*[name(.)=\"annotation-xml\"]"
                         "/*[name(.)=\"svg\"])";
    EXPECT_EQ(XQ(d, svg_ns), "http://www.w3.org/2000/svg");
    /* desc is an SVG HTML integration point: x is HTML text. */
    EXPECT_EQ(XQ(d, "count(/html/body/*[name(.)=\"math\"]"
                    "/*[name(.)=\"annotation-xml\"]"
                    "/*[name(.)=\"svg\"]/*[name(.)=\"desc\"])"), "1");
    leptris_document_free(d);
}

TEST(HtmlForeign, SvgRootAndChildrenCarryNamespace) {
    LeptrisDocument d = ForeignDoc(
        "<svg viewBox=\"0 0 1 1\"><circle/></svg>");
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(XQ(d, "namespace-uri(/html/body/*[name(.)=\"svg\"])"),
              "http://www.w3.org/2000/svg");
    EXPECT_EQ(XQ(d, "count(/html/body/*[name(.)=\"svg\"]/*[namespace-uri(.)="
                    "'http://www.w3.org/2000/svg'])"),
              "1");
    /* Self-closed circle: no children, svg has exactly it. */
    EXPECT_EQ(XQ(d, "count(/html/body/*[name(.)=\"svg\"]/*[name(.)=\"circle\"]/*)"), "0");
    /* Attribute-name case adjustment (viewBox, not viewbox). */
    EXPECT_EQ(XQ(d, "string(/html/body/*[name(.)=\"svg\"]/@viewBox)"), "0 0 1 1");
    leptris_document_free(d);
}

TEST(HtmlForeign, SvgCamelCaseNameAdjustment) {
    LeptrisDocument d = ForeignDoc(
        "<svg><foreignObject>x</foreignObject></svg>");
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(XQ(d, "name(/html/body/*[name(.)=\"svg\"]/*[1])"), "foreignObject");
    EXPECT_EQ(XQ(d, "string(/html/body/*[name(.)=\"svg\"]/*[name(.)=\"foreignObject\"])"), "x");
    leptris_document_free(d);
}

TEST(HtmlForeign, MathmlNamespaceAndTextIntegration) {
    LeptrisDocument d = ForeignDoc("<math><mi><b>x</b></mi></math>");
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(XQ(d, "namespace-uri(/html/body/*[name(.)=\"math\"])"),
              "http://www.w3.org/1998/Math/MathML");
    /* mi is a MathML text integration point: <b> is HTML inside. */
    EXPECT_EQ(XQ(d, "namespace-uri(/html/body/*[name(.)=\"math\"]/*[name(.)=\"mi\"]/*[name(.)=\"b\"])"), "");
    EXPECT_EQ(XQ(d, "string(/html/body/*[name(.)=\"math\"]/*[name(.)=\"mi\"]/*[name(.)=\"b\"])"), "x");
    leptris_document_free(d);
}

TEST(HtmlForeign, ForeignObjectIsHtmlIntegrationPoint) {
    LeptrisDocument d = ForeignDoc(
        "<svg><foreignObject><div>a</div></foreignObject></svg>");
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(XQ(d, "name(/html/body/*[name(.)=\"svg\"]/*[1])"), "foreignObject");
    EXPECT_EQ(XQ(d, "string(/html/body/*[name(.)=\"svg\"]/*[name(.)=\"foreignObject\"]/*[name(.)=\"div\"])"), "a");
    EXPECT_EQ(XQ(d, "namespace-uri(/html/body/*[name(.)=\"svg\"]/*[name(.)=\"foreignObject\"]/*[name(.)=\"div\"])"),
              "");
    leptris_document_free(d);
}

TEST(HtmlForeign, BreakoutTagPopsForeignScope) {
    LeptrisDocument d = ForeignDoc("<svg><p>x</p></svg>");
    ASSERT_NE(d, nullptr);
    /* <p> is a breakout tag: svg scope popped, p is an HTML
     * sibling AFTER the (now childless) svg. */
    EXPECT_EQ(XQ(d, "count(/html/body/*)"), "2");
    EXPECT_EQ(XQ(d, "count(/html/body/*[name(.)=\"svg\"]/*)"), "0");
    EXPECT_EQ(XQ(d, "string(/html/body/p)"), "x");
    leptris_document_free(d);
}

TEST(HtmlForeign, ForeignEndTagScopesByMatch) {
    LeptrisDocument d = ForeignDoc("<svg><g>a</g>b</svg>");
    ASSERT_NE(d, nullptr);
    /* </g> closes g; text b stays INSIDE svg (</svg> closes it). */
    EXPECT_EQ(XQ(d, "string(/html/body/*[name(.)=\"svg\"]/*[name(.)=\"g\"])"), "a");
    EXPECT_EQ(XQ(d, "string(/html/body/*[name(.)=\"svg\"])"), "ab");
    EXPECT_EQ(XQ(d, "count(/html/body/*)"), "1");
    leptris_document_free(d);
}

TEST(HtmlForeign, CdataInForeignContentIsText) {
    LeptrisDocument d = ForeignDoc("<svg><![CDATA[x<y]]></svg>");
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(XQ(d, "string(/html/body/*[name(.)=\"svg\"]/text())"), "x<y");
    leptris_document_free(d);
}

TEST(HtmlForeign, SelectAllowsForeignStartTag) {
    LeptrisDocument d = ForeignDoc("<select><svg></svg></select>");
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(XQ(d, "count(/html/body/select/*)"), "1");
    EXPECT_EQ(XQ(d, "name(/html/body/select/*)"), "svg");
    leptris_document_free(d);
}

TEST(HtmlForeign, Html4EntryStaysPlainHtml) {
    LeptrisStatus st = LEPTRIS_OK;
    const char in[] = "<svg><g>a</g></svg>";
    LeptrisDocument d = leptris_parse_html4_string(in, sizeof(in) - 1, &st);
    ASSERT_NE(d, nullptr);
    /* libxml2/Nokogiri shape: plain lowercase names, no ns. */
    EXPECT_EQ(XQ(d, "string(/html/body/*[name(.)=\"svg\"]/*[name(.)=\"g\"])"), "a");
    EXPECT_EQ(XQ(d, "namespace-uri(/html/body/*[name(.)=\"svg\"])"), "");
    EXPECT_EQ(XQ(d, "namespace-uri(/html/body/*[name(.)=\"svg\"]/*[name(.)=\"g\"])"), "");
    leptris_document_free(d);
}


/* ---- #659 in-table insertion modes (WHATWG only) ----
 *
 * WHATWG 12.2.6.4: cells/rows/cols arriving where a wrapper is
 * missing get it synthesized — tr under table implies tbody;
 * td/th under table implies tbody>tr; col under table implies
 * colgroup. The html4 entry keeps libxml2/Nokogiri's
 * no-implied-tbody shape (the committed parity reference). */
TEST(HtmlTwoModes, WhatwgImpliesTbodyForBareRows) {
    EXPECT_EQ(Html("<table><tr><td>a</table>"),
              "<table><tbody><tr><td>a</td></tr></tbody></table>");
    EXPECT_EQ(Html4("<table><tr><td>a</table>"),
              "<table><tr><td>a</td></tr></table>");
}

TEST(HtmlTwoModes, WhatwgImpliesRowForBareCells) {
    EXPECT_EQ(Html("<table><td>x<td>y</table>"),
              "<table><tbody><tr><td>x</td><td>y</td>"
              "</tr></tbody></table>");
    EXPECT_EQ(Html4("<table><td>x<td>y</table>"),
              "<table><td>x</td><td>y</td></table>");
}

TEST(HtmlTwoModes, WhatwgImpliesColgroupForBareCols) {
    EXPECT_EQ(Html("<table><col></table>"),
              "<table><colgroup><col/></colgroup></table>");
    EXPECT_EQ(Html4("<table><col></table>"),
              "<table><col/></table>");
}

TEST(HtmlTwoModes, WhatwgSecondRowReusesTbody) {
    EXPECT_EQ(Html("<table><tr><td>a<tr><td>b</table>"),
              "<table><tbody><tr><td>a</td></tr>"
              "<tr><td>b</td></tr></tbody></table>");
}

TEST(HtmlTwoModes, WhatwgExplicitTbodyNotDuplicated) {
    EXPECT_EQ(Html("<table><tbody><tr><td>a</table>"),
              "<table><tbody><tr><td>a</td></tr></tbody></table>");
}


/* ---- #659 tests19 insertion-mode edges (WHATWG only) ---- */

/* Heading END tags pop through the NEAREST heading (any of
 * h1-h6), not just the same name — </h1> with an open h3 above
 * pops to the h3's position; content after lands in the h3's
 * parent. html4 keeps exact-name matching. */
TEST(HtmlTwoModes, HeadingEndTagPopsNearestHeading) {
    EXPECT_EQ(Html("<h1><div><h3><span></h1>foo"),
              "<h1><div><h3><span/></h3>foo</div></h1>");
    EXPECT_EQ(Html("<h3><li>abc</h2>foo"),
              "<h3><li>abc</li></h3>foo");
    EXPECT_EQ(Html4("<h1><div><h3><span></h1>foo"),
              "<h1><div><h3><span/></h3></div></h1>foo");
}

/* Ruby annotation structure: rb/rt/rp close an open p like any
 * block; rt/rp close an open rb/rt/rp so annotations become
 * siblings; rb closes rb. */
TEST(HtmlTwoModes, RubyAnnotationsNestAsSiblings) {
    EXPECT_EQ(Html("<ruby>a<rb>b<rt></ruby>"),
              "<ruby>a<rb>b</rb><rt/></ruby>");
    EXPECT_EQ(Html("<ruby><p><rp>x"),
              "<ruby><p/><rp>x</rp></ruby>");
    EXPECT_EQ(Html("<ruby><rb>a<rb>b</ruby>"),
              "<ruby><rb>a</rb><rb>b</rb></ruby>");
}

/* plaintext closes p and consumes the rest of the input as raw
 * text (RAWTEXT to EOF). */
TEST(HtmlTwoModes, PlaintextClosesPAndEatsRest) {
    EXPECT_EQ(Html("<p><plaintext><b>x"),
              "<p/><plaintext>&lt;b&gt;x</plaintext>");
}

/* html5lib's tree serialization writes comments as
 * "<!-- data -->" with wrapping spaces — the comparator strips
 * that convention (our DOM keeps the data verbatim). */
TEST(HtmlTwoModes, CommentInteriorWhitespacePreserved) {
    EXPECT_EQ(Html("<table>abc<!--foo-->"),
              "abc<table><!--foo--></table>");
}


/* ---- #659 frameset mode + structural-tag attributes (WHATWG) ---- */

/* A <frameset> arriving before any body content REPLACES the
 * would-be body: html > [head, frameset]. Content after is
 * frameset content (<frame> is void). html4 keeps libxml2's
 * ordinary-element shape. */
TEST(HtmlTwoModes, FramesetReplacesEmptyBody) {
    /* The frameset is html's SECOND child — no body exists. */
    LeptrisStatus st = LEPTRIS_OK;
    const char in[] = "<frameset><frame src=a>";
    LeptrisDocument d = leptris_parse_html_string(in, sizeof(in) - 1, &st);
    ASSERT_NE(d, nullptr);
    LeptrisXPathResult r = leptris_xpath_eval(
        d, nullptr, "count(/html/body)");
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(leptris_xpath_result_number(r), 0.0);
    leptris_xpath_result_free(r);
    r = leptris_xpath_eval(d, nullptr,
                           "name(/html/*[2])");
    ASSERT_NE(r, nullptr);
    char* ns_ = leptris_xpath_result_string(r);
    EXPECT_STREQ(ns_ ? ns_ : "", "frameset");
    leptris_free_string(ns_);
    leptris_xpath_result_free(r);
    leptris_document_free(d);
    /* html4 entry: ordinary elements inside a body. */
    LeptrisDocument d4 = leptris_parse_html4_string(in, sizeof(in) - 1, &st);
    ASSERT_NE(d4, nullptr);
    /* html4: ordinary elements inside the body (html > body). */
    LeptrisXPathResult r4 = leptris_xpath_eval(
        d4, nullptr, "name(/html/*[1])");
    ASSERT_NE(r4, nullptr);
    char* n4 = leptris_xpath_result_string(r4);
    EXPECT_STREQ(n4 ? n4 : "", "body");
    leptris_free_string(n4);
    leptris_xpath_result_free(r4);
    leptris_document_free(d4);
}

/* <frameset> AFTER body content is ignored (body wins). */
TEST(HtmlTwoModes, FramesetAfterContentIsIgnored) {
    EXPECT_EQ(Html("<p>x<frameset></frameset>"),
              "<p>x</p>");
}

/* Structural <head> start tags keep their ATTRIBUTES on the
 * synthesized head. */
TEST(HtmlTwoModes, StructuralHeadKeepsAttributes) {
    LeptrisStatus st = LEPTRIS_OK;
    const char in[] = "<head profile=\"p1\"><title>t";
    LeptrisDocument d = leptris_parse_html_string(in, sizeof(in) - 1, &st);
    ASSERT_NE(d, nullptr);
    LeptrisXPathResult r = leptris_xpath_eval(
        d, nullptr, "string(/html/head/@profile)");
    ASSERT_NE(r, nullptr);
    char* s2 = leptris_xpath_result_string(r);
    EXPECT_STREQ(s2 ? s2 : "", "p1");
    leptris_free_string(s2);
    leptris_xpath_result_free(r);
    leptris_document_free(d);
}

TEST(HtmlTwoModes, StructuralBodyAttributesLandOnBody) {
    LeptrisStatus st = LEPTRIS_OK;
    const char in[] = "<body bgcolor=\"red\" onload='f()'><p>x";
    LeptrisDocument d = leptris_parse_html_string(in, sizeof(in) - 1, &st);
    ASSERT_NE(d, nullptr);
    LeptrisXPathResult r = leptris_xpath_eval(
        d, nullptr, "string(/html/body/@bgcolor)");
    ASSERT_NE(r, nullptr);
    char* s = leptris_xpath_result_string(r);
    EXPECT_STREQ(s ? s : "", "red");
    leptris_free_string(s);
    leptris_xpath_result_free(r);
    leptris_document_free(d);
}


/* ---- #659 "in head noscript" (scripting off) ----
 *
 * <noscript> opened in head phase: comments and head content
 * stay inside; the first body-ish token pops it (reprocessed at
 * body level); <html> attrs merge onto the html element;
 * </br> means <br>; <noframes> is RAWTEXT. */
TEST(HtmlTwoModes, NoscriptInHeadPopsOnBodyTag) {
    LeptrisStatus st = LEPTRIS_OK;
    const char in[] = "<head><noscript><p>x</noscript>";
    LeptrisDocument d = leptris_parse_html_string(in, sizeof(in) - 1, &st);
    ASSERT_NE(d, nullptr);
    LeptrisXPathResult r = leptris_xpath_eval(
        d, nullptr, "name(/html/head/*[1])");
    ASSERT_NE(r, nullptr);
    char* s = leptris_xpath_result_string(r);
    EXPECT_STREQ(s ? s : "", "noscript");
    leptris_free_string(s);
    leptris_xpath_result_free(r);
    r = leptris_xpath_eval(d, nullptr,
                           "count(/html/head/noscript/*)");
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(leptris_xpath_result_number(r), 0.0);
    leptris_xpath_result_free(r);
    r = leptris_xpath_eval(d, nullptr, "string(/html/body/p)");
    ASSERT_NE(r, nullptr);
    s = leptris_xpath_result_string(r);
    EXPECT_STREQ(s ? s : "", "x");
    leptris_free_string(s);
    leptris_xpath_result_free(r);
    leptris_document_free(d);
}

TEST(HtmlTwoModes, NoscriptInHeadKeepsComments) {
    LeptrisStatus st = LEPTRIS_OK;
    const char in[] = "<head><noscript><!--foo--></noscript>";
    LeptrisDocument d = leptris_parse_html_string(in, sizeof(in) - 1, &st);
    ASSERT_NE(d, nullptr);
    LeptrisXPathResult r = leptris_xpath_eval(
        d, nullptr, "count(/html/head/noscript/comment())");
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(leptris_xpath_result_number(r), 1.0);
    leptris_xpath_result_free(r);
    leptris_document_free(d);
}

TEST(HtmlTwoModes, NoscriptHtmlAttrsMerge) {
    LeptrisStatus st = LEPTRIS_OK;
    const char in[] = "<head><noscript><html class=foo></noscript>";
    LeptrisDocument d = leptris_parse_html_string(in, sizeof(in) - 1, &st);
    ASSERT_NE(d, nullptr);
    LeptrisXPathResult r = leptris_xpath_eval(
        d, nullptr, "string(/html/@class)");
    ASSERT_NE(r, nullptr);
    char* s = leptris_xpath_result_string(r);
    EXPECT_STREQ(s ? s : "", "foo");
    leptris_free_string(s);
    leptris_xpath_result_free(r);
    leptris_document_free(d);
}

TEST(HtmlTwoModes, EndBrMeansBrStart) {
    LeptrisStatus st = LEPTRIS_OK;
    const char in[] = "<div>a</br>";
    LeptrisDocument d = leptris_parse_html_string(in, sizeof(in) - 1, &st);
    ASSERT_NE(d, nullptr);
    LeptrisXPathResult r = leptris_xpath_eval(
        d, nullptr, "count(/html/body/div/br)");
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(leptris_xpath_result_number(r), 1.0);
    leptris_xpath_result_free(r);
    leptris_document_free(d);
}

TEST(HtmlTwoModes, NoframesIsRawText) {
    LeptrisStatus st = LEPTRIS_OK;
    const char in[] = "<noframes>XXX</noscript></noframes>";
    LeptrisDocument d = leptris_parse_html_string(in, sizeof(in) - 1, &st);
    ASSERT_NE(d, nullptr);
    LeptrisXPathResult r = leptris_xpath_eval(
        d, nullptr, "string(/html/head/noframes)");
    ASSERT_NE(r, nullptr);
    char* s = leptris_xpath_result_string(r);
    EXPECT_STREQ(s ? s : "", "XXX</noscript>");
    leptris_free_string(s);
    leptris_xpath_result_free(r);
    leptris_document_free(d);
}


/* ---- #659 character-reference decoding (WHATWG 12.2.5.72-78) ----
 *
 * Legacy references decode WITHOUT the semicolon (longest
 * prefix); in attributes a missing ';' followed by '=' or an
 * alphanumeric stays literal; numeric references decode with or
 * without the ';'. */
TEST(HtmlParse, LegacyEntityDecodesWithoutSemicolon) {
    EXPECT_EQ(Html("FOO&gtBAR"), "FOO&gt;BAR");
    EXPECT_EQ(Html("FOO&amp x"), "FOO&amp; x");
}

TEST(HtmlParse, LongestPrefixMatch) {
    /* "notit;" is not an entity; the longest match "not" wins. */
    EXPECT_EQ(Html("I&apos;m &notit; I tell you"),
              "I'm \xC2\xACit; I tell you");
}

TEST(HtmlParse, AttrEntityLiteralGuard) {
    LeptrisStatus st = LEPTRIS_OK;
    const char in[] = "<div bar=\"ZZ&pound_id=23\" b2=\"ZZ&pound=23\""
                      " b3=\"ZZ&gt YY\">";
    LeptrisDocument d = leptris_parse_html_string(in, sizeof(in) - 1, &st);
    ASSERT_NE(d, nullptr);
    LeptrisXPathResult r = leptris_xpath_eval(
        d, nullptr, "string(/html/body/div/@bar)");
    ASSERT_NE(r, nullptr);
    char* s = leptris_xpath_result_string(r);
    EXPECT_STREQ(s ? s : "", "ZZ\xC2\xA3_id=23");
    leptris_free_string(s);
    leptris_xpath_result_free(r);
    r = leptris_xpath_eval(d, nullptr, "string(/html/body/div/@b2)");
    ASSERT_NE(r, nullptr);
    s = leptris_xpath_result_string(r);
    EXPECT_STREQ(s ? s : "", "ZZ&pound=23");
    leptris_free_string(s);
    leptris_xpath_result_free(r);
    r = leptris_xpath_eval(d, nullptr, "string(/html/body/div/@b3)");
    ASSERT_NE(r, nullptr);
    s = leptris_xpath_result_string(r);
    EXPECT_STREQ(s ? s : "", "ZZ> YY");
    leptris_free_string(s);
    leptris_xpath_result_free(r);
    leptris_document_free(d);
}

TEST(HtmlParse, NumericRefDecodesWithoutSemicolon) {
    EXPECT_EQ(Html("FOO&#41BAR"), "FOO)BAR");
    EXPECT_EQ(Html("FOO&#x41BAR"), "FOO\xE4\x86\xBA" "R");
}


/* ---- #659 comment tokenizer edges (WHATWG 12.2.5.x) ---- */
TEST(HtmlParse, CommentCloseForms) {
    EXPECT_EQ(Html("FOO<!-- BAR --!>BAZ"), "FOO<!-- BAR -->BAZ");
    EXPECT_EQ(Html("FOO<!-- BAR -- <QUX> -- MUX --!>BAZ"),
              "FOO<!-- BAR -- <QUX> -- MUX -->BAZ");
    /* EOF inside a comment: data runs to the end, verbatim. */
    EXPECT_EQ(Html("FOO<!-- BAR --!"), "FOO<!-- BAR --!-->");
}

TEST(HtmlParse, EmptyCommentForms) {
    EXPECT_EQ(Html("FOO<!--->BAZ"), "FOO<!---->BAZ");
    EXPECT_EQ(Html("FOO<!-->BAZ"), "FOO<!---->BAZ");
}

TEST(HtmlParse, AdoptionAgencyMisnest) {
    /* WHATWG 13.2.6.4.7 adoption agency (html5lib adoption01.dat
     * + spec walkthroughs 13.2.10.1/.2): a formatting end tag
     * whose scope holds a special element adopts the furthest
     * block out of the formatting element and re-opens a clone
     * inside it; with no block it pops through and the active
     * formatting list reconstructs at the next insertion. */
    EXPECT_EQ(Html("<a><p></a></p>"), "<a/><p><a/></p>");
    EXPECT_EQ(Html("<a>1<p>2</a>3</p>"), "<a>1</a><p><a>2</a>3</p>");
    EXPECT_EQ(Html("<a>1<button>2</a>3</button>"),
              "<a>1</a><button><a>2</a>3</button>");
    EXPECT_EQ(Html("<a>1<b>2</a>3</b>"), "<a>1<b>2</b></a><b>3</b>");
    EXPECT_EQ(Html("<a>1<div>2<div>3</a>4</div>5</div>"),
              "<a>1</a><div><a>2</a><div><a>3</a>4</div>5</div>");
    EXPECT_EQ(Html("<p>1<b>2<i>3</b>4</i>5</p>"),
              "<p>1<b>2<i>3</i></b><i>4</i>5</p>");
}

TEST(HtmlParse, ForeignIntegrationPointsAreScopeBoundaries) {
    /* WHATWG 13.2.4.2 "in scope": MathML text integration points
     * (mi/mo/mn/ms/mtext/annotation-xml) and SVG integration
     * points (foreignObject/desc/title) terminate every scope
     * walk (html5lib tests10:34-37,7). Consequences: a block
     * start inside an integration point does NOT close an outer
     * p; a breakout start pops only down TO the integration
     * point; an HTML end tag with an integration point between
     * current node and target is ignored. */
    EXPECT_EQ(Html("<svg><desc><svg><ul>a"),
              "<svg><desc><svg/><ul>a</ul></desc></svg>");
    EXPECT_EQ(Html("<p><svg><desc><p>"), "<p><svg><desc><p/></desc></svg></p>");
    EXPECT_EQ(Html("<p><svg><title><p>"), "<p><svg><title><p/></title></svg></p>");
    EXPECT_EQ(Html("<div><svg><path><foreignObject><math></div>a"),
              "<div><svg><path><foreignObject><math>a</math></foreignObject>"
              "</path></svg></div>");
    EXPECT_EQ(Html("<div><svg><path><foreignObject><p></div>a"),
              "<div><svg><path><foreignObject><p>a</p></foreignObject>"
              "</path></svg></div>");
    /* Customizable select (WPT tests10:17/18): foreign content and
     * block starts inside <select> are ordinary content. */
    EXPECT_EQ(Html("<body><table><select><svg><g>foo</g><g>bar</g>"
                   "<p>baz</table><p>quux"),
              "<select><svg><g>foo</g><g>bar</g></svg><p>baz</p>"
              "</select><table/><p>quux</p>");
}

TEST(HtmlParse, FramesetAndInTableClearStack) {
    /* WHATWG "in frameset" (13.2.6.4.18): only frameset/frame/
     * noframes content is live — everything else drops
     * (html5lib tests10:21/22). And "in table" cell/row starts
     * CLEAR THE STACK BACK TO TABLE CONTEXT first — stray open
     * elements above the table (a foster-parented <a>) must not
     * swallow the synthesized cell (adoption01:11): the trailing
     * text then fosters BEFORE the table inside a reconstructed
     * formatting clone. */
    EXPECT_EQ(Html("<frameset><svg><g></g><g></g><p><span>"),
              "<html><head/><frameset/></html>");
    EXPECT_EQ(Html("<table><a>1<td>2</td>3</table>"),
              "<a>1</a><a>3</a><table><tbody><tr><td>2</td></tr>"
              "</tbody></table>");
}

TEST(HtmlParse, BogusMarkupEdgesAndHeadingSelfClose) {
    /* WPT tokenizer tails (2026): invalid target / eof before a tag
     * name still makes a bogus comment; valid `<?target data>` and
     * `<?target?>` are PI nodes (processing-instructions.dat).
     * Headings self-close: a heading start pops a current heading
     * (tests1:22/95). html4 keeps libxml2 PI/bogus shapes. */
    EXPECT_EQ(Html("</"), "&lt;/");
    EXPECT_EQ(Html("</#"), "<!--#--><html><head/><body/></html>");
    EXPECT_EQ(Html("<?"), "<html><head/><body/></html>");
    EXPECT_EQ(Html("<?#"), "<!--?#--><html><head/><body/></html>");
    EXPECT_EQ(Html("<!"), "<!----><html><head/><body/></html>");
    EXPECT_EQ(Html("<!#"), "<!--#--><html><head/><body/></html>");
    EXPECT_EQ(Html("<?COMMENT?>"),
              "<?COMMENT?><html><head/><body/></html>");
    EXPECT_EQ(Html("<!COMMENT>"),
              "<!--COMMENT--><html><head/><body/></html>");
    EXPECT_EQ(Html("</ COMMENT >"),
              "<!-- COMMENT --><html><head/><body/></html>");
    EXPECT_EQ(Html("<?COM--MENT?>"),
              "<?COM--MENT?><html><head/><body/></html>");
    EXPECT_EQ(Html("<!COM--MENT>"),
              "<!--COM--MENT--><html><head/><body/></html>");
    EXPECT_EQ(Html("</ COM--MENT >"),
              "<!-- COM--MENT --><html><head/><body/></html>");
    EXPECT_EQ(Html("<h1>Hello<h2>World"),
              "<h1>Hello</h1><h2>World</h2>");
    EXPECT_EQ(Html("<h1><h2>"), "<h1/><h2/>");
}

TEST(HtmlParse, ScriptDataEscapedStates) {
    /* WHATWG 13.2.5.15-.31: inside <script>, "<!--" enters the
     * escaped states; </script> closes only with a delimiter
     * after the name, "<script" re-enters double-escaped where
     * </script> only escapes one level, and --!>/--> drop back
     * out (html5lib tests16:38-48/64-72). */
    EXPECT_EQ(Html("<script><!--<script </scripta"),
              "<html><head><script>&lt;!--&lt;script &lt;/scripta"
              "</script></head><body/></html>");
    EXPECT_EQ(Html("<script><!--<script </script>"),
              "<html><head><script>&lt;!--&lt;script &lt;/script&gt;"
              "</script></head><body/></html>");
    EXPECT_EQ(Html("<script><!--<script></script><script></script>"
                   "</script>"),
              "<html><head><script>&lt;!--&lt;script&gt;&lt;/script&gt;"
              "&lt;script&gt;&lt;/script&gt;</script></head><body/>"
              "</html>");
    /* --!> inside DOUBLE-escaped is not an exit (the corpus pins
     * this: tests16:70 keeps </script>X as script text; only
     * </script> drops one level, and EOF never closes). */
    EXPECT_EQ(Html("<script><!--<script>--!></script>X"),
              "<html><head><script>&lt;!--&lt;script&gt;--!&gt;"
              "&lt;/script&gt;X</script></head><body/></html>");
}

TEST(HtmlParse, RcdataAndRawtextFamily) {
    /* WHATWG 13.2.6.2: title/textarea are RCDATA (entity-
     * decoding, no markup, first close tag ends); iframe/noembed/
     * xmp are raw text (html5lib tests16:81-99). */
    EXPECT_EQ(Html("<title><!--<title></title>--></title>"),
              "<html><head><title>&lt;!--&lt;title&gt;</title>"
              "</head><body>--&gt;</body></html>");
    EXPECT_EQ(Html("<textarea><!--<textarea></textarea>-->"
                   "</textarea>"),
              "<textarea>&lt;!--&lt;textarea&gt;</textarea>"
              "--&gt;");
    EXPECT_EQ(Html("<xmp><!--<xmp></xmp>--></xmp>"),
              "<xmp>&lt;!--&lt;xmp&gt;</xmp>--&gt;");
    EXPECT_EQ(Html("<noscript><iframe></noscript>X"),
              "<html><head><noscript/></head><body>"
              "<iframe>&lt;/noscript&gt;X</iframe></body></html>");
}

TEST(HtmlParse, NumericReferenceEndStates) {
    /* WHATWG 13.2.5.84: NUL, surrogate, and >0x10FFFF references
     * become U+FFFD; the C1 range remaps through the Windows-1252
     * table (0x80 -> euro sign); overflow digit strings become
     * U+FFFD even without a semicolon (html5lib entities01). */
    EXPECT_EQ(Html("FOO&#x0000;ZOO"), "FOO\xEF\xBF\xBDZOO");
    EXPECT_EQ(Html("FOO&#x0080;ZOO"), "FOO\xE2\x82\xACZOO");
    EXPECT_EQ(Html("FOO&#x0082;ZOO"), "FOO\xE2\x80\x9AZOO");
    EXPECT_EQ(Html("FOO&#x009F;ZOO"), "FOO\xC5\xB8ZOO");
    EXPECT_EQ(Html("FOO&#x0081;ZOO"), "FOO\xC2\x81ZOO");  /* no table row */
    EXPECT_EQ(Html("FOO&#xD800;ZOO"), "FOO\xEF\xBF\xBDZOO");
    EXPECT_EQ(Html("FOO&#x110000;ZOO"), "FOO\xEF\xBF\xBDZOO");
    EXPECT_EQ(Html("FOO&#11111111111"), "FOO\xEF\xBF\xBD");
    EXPECT_EQ(Html("FOO&#1111111111ZOO"), "FOO\xEF\xBF\xBDZOO");
}

TEST(HtmlParse, TemplateInsertion) {
    /* WHATWG "in template": end tags never pop past the nearest
     * template (the fence); structural html/body/head tags inside
     * template drop entirely, attrs NOT merged onto the outer
     * elements (html5lib template.dat:7/64-67/78-79). The
     * row/cell synthesis shapes need the per-template
     * insertion-mode stack — banked in the lane-14 ledger. */
    EXPECT_EQ(Html("<div><template></div>Hello"),
              "<div><template>Hello</template></div>");
    /* After the fence ignores </div>, the row nests in the
     * template content verbatim (template.dat:79 shape). */
    EXPECT_EQ(Html("<template><tr><td>Foo</td></tr></template>"),
              "<html><head><template><tr><td>Foo</td></tr>"
              "</template></head><body/></html>");
    EXPECT_EQ(Html("<body><template></div><tr><td>Foo</td>"
                   "</tr></template>"),
              "<template><tr><td>Foo</td></tr></template>");
    EXPECT_EQ(Html("<body a=b><template><div></div><body c=d>"
                   "<div></div></body></template>"),
              "<html><head/><body a=\"b\"><template><div/>"
              "<div/></template></body></html>");
}

TEST(HtmlParse, TemplateStartTagFence) {
    /* 13.2.4.2: an open template is a scope boundary — table-context
     * start tags arriving inside it are TEMPLATE CONTENT (the
     * template's own insertion mode owns them); the start-tag
     * close-stack never pops past the template. html5lib
     * template.dat:28/30 (thead stays in content), 32 (tr), 36
     * (bare td), 27 (td inside a thead's template). */
    EXPECT_EQ(Html("<table><template><thead></template></table>"),
              "<table><template><thead/></template></table>");
    EXPECT_EQ(Html("<table><template><tr></template></table>"),
              "<table><template><tr/></template></table>");
    EXPECT_EQ(Html("<table><template><td></template>"),
              "<table><template><td/></template></table>");
    EXPECT_EQ(Html("<table><thead><template><td></template></table>"),
              "<table><thead><template><td/></template></thead>"
              "</table>");
}

TEST(HtmlParse, TemplateFrameAndFramesetDrop) {
    /* 13.2.6.4.10 anything-else -> in-body: frame start tags are
     * ignored outright; frameset tokens inside a template vanish
     * (html5lib template.dat:41/67/93 — content stays empty). */
    EXPECT_EQ(Html("<template><frame></frame></frameset>"
                   "<frame></frame></template>"),
              "<html><head><template/></head><body/></html>");
    EXPECT_EQ(Html("<html a=b><template><frame></frame><html b=c>"
                   "<frame></frame></template>"),
              "<html a=\"b\"><head><template/></head><body/></html>");
    EXPECT_EQ(Html("<template><template><frame>"),
              "<html><head><template><template/></template>"
              "</head><body/></html>");
}

TEST(HtmlParse, TemplateColumnGroupDropsNonColTokens) {
    /* gumbo handle_in_column_group: with the template as current
     * node (not a colgroup), every token but a col start is a
     * parse error and ignored — colgroup, div and non-whitespace
     * text all vanish (html5lib template.dat:71/73/74/76). */
    EXPECT_EQ(Html("<body><template><col><colgroup>"),
              "<template><col/></template>");
    EXPECT_EQ(Html("<body><template><col><colgroup></template></body>"),
              "<template><col/></template>");
    EXPECT_EQ(Html("<body><template><col><div>"),
              "<template><col/></template>");
    EXPECT_EQ(Html("<body><template><col>Hello"),
              "<template><col/></template>");
}

TEST(HtmlParse, SelectTemplateCloseRestoresSelect) {
    /* </template> inside a select runs the in-head rules (not the
     * in-select ignore-everything gate): the select's insertion
     * point returns, so a following <option> is a select child
     * (html5lib template.dat:22). */
    EXPECT_EQ(Html("<select><template></template><option></select>"),
              "<select><template/><option/></select>");
}

TEST(HtmlParse, TemplateEndPopsThroughForeignContent) {
    /* An SVG-namespaced <template> is foreign content, not an html
     * template: </template> (in-head rules) pops through the whole
     * foreign stack down to the html template and resets, so the
     * trailing div is body content (html5lib template.dat:100). */
    EXPECT_EQ(Html("<template><svg><foo><template><foreignObject>"
                   "<div></template><div>"),
              "<html><head><template><svg><foo><template>"
              "<foreignObject><div/></foreignObject></template>"
              "</foo></svg></template></head><body><div/>"
              "</body></html>");
}

TEST(HtmlParse, TemplateInsertionModes) {
    /* The per-template insertion-mode machine (13.2.6.4.10 pushes
     * in-table/in-table-body/in-row; the reprocess chains decide
     * wrapping): after an explicit row closes, a cell gets an
     * IMPLIED tr (46); a cell without any row is bare and a tbody
     * in row/table-body context without an open section DROPS
     * (48/52); caption after a closed row drops (53); after a
     * closed section the mode is in-table: a row gets its implied
     * TBODY (69); a stray row inside body-mode content drops
     * (57). All shapes from the html5lib template.dat trees. */
    EXPECT_EQ(Html("<body><template><tr></tr><td></td></template>"),
              "<template><tr/><tr><td/></tr></template>");
    EXPECT_EQ(Html("<body><template><td></td><tbody><td></td>"
                   "</template>"),
              "<template><td/><td/></template>");
    EXPECT_EQ(Html("<body><template><tr></tr><tbody><tr></tr>"
                   "</template>"),
              "<template><tr/><tr/></template>");
    EXPECT_EQ(Html("<body><template><tr></tr><caption><tr></tr>"
                   "</template>"),
              "<template><tr/><tr/></template>");
    EXPECT_EQ(Html("<body><template><thead></thead>"
                   "<template><tr></tr></template>"
                   "<tr></tr><tfoot></tfoot></template>"),
              "<template><thead/><template><tr/></template>"
              "<tbody><tr/></tbody><tfoot/></template>");
    EXPECT_EQ(Html("<body><template><div><tr></tr></div></template>"),
              "<template><div/></template>");
}

namespace {
/* Length-explicit WHATWG parse for inputs with embedded NUL bytes
 * (std::strlen stops at them). */
std::string HtmlN(const char* in, size_t len) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_html_string(in, len, &st);
    if (!doc) return "(parse-failed)";
    char* out = dump_xml(doc);
    std::string r = out ? out : "(null)";
    leptris_free_string(out);
    leptris_document_free(doc);
    const char* decl = "<?xml version=\"1.0\"?>";
    if (r.compare(0, std::strlen(decl), decl) == 0) {
        size_t rest = std::strlen(decl);
        if (rest < r.size() && r[rest] == '\n') rest++;
        r = r.substr(rest);
    }
    return r;
}
}  // namespace

TEST(HtmlParse, FramesetOkFlagGatesBodyReplacement) {
    /* 13.2.5.4.4: a <frameset> replaces the body only while
     * frameset-ok holds. NUL is an ignored in-body token — it does
     * NOT clear the flag (plain-text-unsafe.dat 2/3/5/6); whitespace
     * does not either. */
    EXPECT_EQ(HtmlN("<html>\x00" " <frameset></frameset>", 29),
              "<html><head/><frameset/></html>");
    EXPECT_EQ(HtmlN("<html> \x00" " <frameset></frameset>", 30),
              "<html><head/><frameset/></html>");
    EXPECT_EQ(Html("<frameset></frameset>"),
              "<html><head/><frameset/></html>");
    /* Non-whitespace body text clears frameset-ok: the frameset
     * token is ignored and the body keeps the text, with the NUL
     * dropped byte-wise from the run ('a\0a' -> "aa"; case 4). */
    EXPECT_EQ(HtmlN("<html>a\x00" "a<frameset></frameset>", 30),
              "<html><head/><body>aa</body></html>");
}

TEST(HtmlParse, ForeignAttrAdjustTablesKeepSvgAndMathmlCase) {
    /* #1013: WHATWG adjust-tables apply inside foreign content —
     * element names (foreignObject/linearGradient) already adjust;
     * ATTRIBUTES must too (viewBox, attributeType, definitionURL).
     * The attributeType entry had a typo'd key ("attribution") so
     * <svg attributeType=...> stayed lowercased (tests11:1-3). */
    EXPECT_EQ(Html("<svg viewBox=\"0 0 1 1\" attributeType=\"CSS\">"
                   "<foreignObject><p>x</p></foreignObject>"
                   "<linearGradient id=\"g\"/></svg>"),
              "<svg viewBox=\"0 0 1 1\" attributeType=\"CSS\">"
              "<foreignObject><p>x</p></foreignObject>"
              "<linearGradient id=\"g\"/></svg>");
    /* MathML: definitionurl -> definitionURL (the corpus casing,
     * tests19:12). */
    EXPECT_EQ(Html("<math definitionurl=\"foo\"/>"),
              "<math definitionURL=\"foo\"/>");
    /* HTML attrs OUTSIDE foreign content stay lowercase. */
    EXPECT_EQ(Html("<p ATTRIBUTETYPE=\"x\"/>"), "<p attributetype=\"x\"/>");
}

TEST(HtmlParse, ButtonStartClosesOpenButton) {
    /* Vendored corpus tests26.dat 16: a <button> start tag in body
     * with a button already in scope closes it first - implied
     * end tags, pop through the button, then insert
     * (13.2.6.4.7). */
    EXPECT_EQ(Html("<button><p><button>"),
              "<button><p/></button><button/>");
}

TEST(HtmlParse, HtmlEndTagInForeignPopsForeignScope) {
    /* Vendored corpus tests26.dat 17-20: an HTML end tag while in
     * foreign content pops the foreign scope and reprocesses in
     * body: </p> with no p in button scope leaves an empty <p>,
     * and </br> acts as a <br> start tag. */
    EXPECT_EQ(Html("<svg></p><foo>"), "<svg/><p/><foo/>");
    EXPECT_EQ(Html("<svg></br><foo>"), "<svg/><br/><foo/>");
    EXPECT_EQ(Html("<math></p><foo>"), "<math/><p/><foo/>");
}

/* 13.2.6.3: a second <html> start tag merges only attributes
 * NOT already present (first wins) - <html xml:lang=bar><html
 * xml:lang=foo> keeps bar (tests14:4). Applies after </html> in a
 * frameset document too (tests19:38: <html c=d>...</html><html
 * a=b> keeps BOTH). */
TEST(HtmlTwoModes, SecondHtmlAttrMergeFirstWins) {
    LeptrisStatus st = LEPTRIS_OK;
    const char in[] =
        "<!DOCTYPE html><html xml:lang=bar><html xml:lang=foo>";
    LeptrisDocument doc = leptris_parse_html_string(in, sizeof(in) - 1, &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    int n = 0;
    const char* v = nullptr;
    for (LeptrisAttribute a = leptris_element_first_attribute(root); a;
         a = leptris_attribute_next(a)) {
        n++;
        if (strcmp(leptris_attribute_get_name(a), "xml:lang") == 0)
            v = leptris_attribute_get_value(root, a);
    }
    EXPECT_EQ(n, 1);
    EXPECT_STRNE(v, nullptr);
    if (v) EXPECT_STREQ(v, "bar");
    leptris_document_free(doc);

    const char in2[] =
        "<!doctype html><html c=d><body></html><html a=b>";
    LeptrisDocument d2 = leptris_parse_html_string(in2, sizeof(in2) - 1, &st);
    ASSERT_NE(d2, nullptr);
    LeptrisElement r2 = leptris_document_root(d2);
    ASSERT_NE(r2, nullptr);
    int have_c = 0, have_a = 0;
    for (LeptrisAttribute at = leptris_element_first_attribute(r2); at;
         at = leptris_attribute_next(at)) {
        const char* an = leptris_attribute_get_name(at);
        if (strcmp(an, "c") == 0) have_c = 1;
        if (strcmp(an, "a") == 0) have_a = 1;
    }
    EXPECT_TRUE(have_c);
    EXPECT_TRUE(have_a);
    leptris_document_free(d2);
}

/* 13.2.6.4.7: a <body> start tag once the body exists (explicit
 * or implied) is ignored - attrs merge, frameset-ok clears
 * (tests19:81: <div><body><frameset> keeps the body). */
TEST(HtmlParse, BodyStartWhenBodyOpenIsIgnored) {
    EXPECT_EQ(Html("<div><body>x"), "<div>x</div>");
    EXPECT_EQ(Html("<div><body><frameset>"), "<div/>");
}

/* <frame> outside a frameset body is dropped - "in body" has no
 * frame insertion rule (tests19:76). */
TEST(HtmlParse, FrameOutsideFramesetDrops) {
    EXPECT_EQ(Html("<svg>a</svg><frameset><frame>"), "<svg>a</svg>");
    EXPECT_EQ(Html("<frameset> </frameset><frame>"),
              "<html><head/><frameset> </frameset></html>");
}

/* 13.2.6.4.7: a <form> start tag while the form pointer is set
 * (a form is open) is IGNORED - <form><form> yields ONE form
 * (tests6:13); the same inside a table (tests20:46/47). */
TEST(HtmlParse, SecondFormIsIgnored) {
    EXPECT_EQ(Html("<form><form>"), "<form/>");
    EXPECT_EQ(Html("<form>x<form>y"), "<form>xy</form>");
    EXPECT_EQ(Html("<form><table><form></table></form>"),
              "<form><table/></form>");
    EXPECT_EQ(Html("<table><form><form></table>"),
              "<table><form/></table>");
}

/* 13.2.6.4.9 "in caption": a table-cell start pops the caption
 * and reprocesses in table - <table><caption><td> gives
 * table > [caption, tbody > tr > td] (tests6:16). */
TEST(HtmlParse, TdInCaptionPopsCaption) {
    EXPECT_EQ(Html("<table><caption><td>"),
              "<table><caption/><tbody><tr><td/></tr></tbody></table>");
}

/* 13.2.6.4.18/.19: frameset text runs keep EVERY whitespace
 * character and drop the non-whitespace ones (" te st" -> "  "),
 * in frameset and after </frameset> alike (tests2:7/8). */
TEST(HtmlParse, FramesetTextFiltersNonWhitespace) {
    EXPECT_EQ(Html("<!DOCTYPE html><frameset> te st"),
              "<!DOCTYPE html><html><head/><frameset>  </frameset></html>");
    EXPECT_EQ(Html("<!DOCTYPE html><frameset></frameset> te st"),
              "<!DOCTYPE html><html><head/><frameset/>  </html>");
}

/* tests20:41: </address> pops through an open button (a block
 * close is not fenced by the button scope) - "a" lands in body. */
TEST(HtmlParse, AddressEndPopsThroughButton) {
    EXPECT_EQ(Html("<address><button></address>a"),
              "<address><button/></address>a");
}

/* tests3:24 / tests20:42: <table> does NOT close an open p, and
 * the stray </p> (no p in button scope past the table) inserts an
 * empty p FOSTERED before the table - body > [p > [p, table]]. */
TEST(HtmlParse, TableDoesNotCloseP) {
    EXPECT_EQ(Html("<p><table></table>"),
              "<p><table/></p>");
    EXPECT_EQ(Html("<p><table></p>"),
              "<p><p/><table/></p>");
    /* Under an explicit <body> the reference closes the p
     * (tests3:23). */
    EXPECT_EQ(Html("<!doctype html><html><body><p><table></table>"),
              "<!DOCTYPE html><html><head/><body><p/><table/></body></html>");
}

/* tests20:63: an HTML end tag in foreign content that matches
 * nothing only pops for </br>/</p>; </svg> inside
 * <math><annotation-xml> is ignored - "x" stays in the
 * annotation-xml. */
TEST(HtmlParse, ForeignEndTagNoMatchNotBrPIsIgnored) {
    EXPECT_EQ(Html("<math><annotation-xml></svg>x"),
              "<math><annotation-xml>x</annotation-xml></math>");
}

/* 13.2.6.4.13 "in column group": non-whitespace text pops the
 * colgroup and reprocesses in table - fostered BEFORE the table
 * (tables01:4). */
TEST(HtmlParse, ColgroupTextFosters) {
    EXPECT_EQ(Html("<table><colgroup></html>foo"),
              "foo<table><colgroup/></table>");
}

/* A <caption> start with a row/section open clears back to the
 * table - caption is a TABLE child (tables01:13). */
TEST(HtmlParse, CaptionStartClearsToTable) {
    EXPECT_EQ(Html("<table><tr><caption>"),
              "<table><tbody><tr/></tbody><caption/></table>");
}

/* 13.2.6.4.7: the one-shot newline skip after <pre>/<listing>/
 * <textarea> also matches the ENTITY-encoded newline forms -
 * "&#x0a;" is dropped, not left literal (tests3:12). */
TEST(HtmlParse, PreEntityNewlineDropped) {
    EXPECT_EQ(Html("<!DOCTYPE html><pre>&#x0a;&#x0a;A</pre>"),
              "<!DOCTYPE html><html><head/><body><pre>\nA</pre></body></html>");
}

/* 13.2.6.4.13 "in column group": a non-col start (raw-text
 * family included) exits the colgroup and reprocesses in table -
 * the element fosters before the table (tests18:13). */
TEST(HtmlParse, PlaintextExitsColgroup) {
    EXPECT_EQ(Html("<!doctype html><table><colgroup><plaintext></plaintext>"),
              "<!DOCTYPE html><html><head/><body>"
              "<plaintext>&lt;/plaintext&gt;</plaintext>"
              "<table><colgroup/></table></body></html>");
}

/* 13.2.6.4.13: a FOREIGN root exits a colgroup too - the
 * math/svg element fosters before the table (tests9:17/10:16). */
TEST(HtmlParse, ForeignRootExitsColgroup) {
    EXPECT_EQ(Html("<!DOCTYPE html><body><table><colgroup><math><mi>x"),
              "<!DOCTYPE html><html><head/><body>"
              "<math><mi>x</mi></math><table><colgroup/></table>"
              "</body></html>");
}

/* dialog is in the special category: </dialog> closes through
 * the p (blocks:14). */
TEST(HtmlParse, DialogEndClosesP) {
    EXPECT_EQ(Html("<!doctype html><dialog><p>foo</dialog>bar"),
              "<!DOCTYPE html><html><head/><body>"
              "<dialog><p>foo</p></dialog>bar</body></html>");
}

/* In head-noscript (explicit <html> variant too), a raw-text
 * start is not head content - the noscript pops EMPTY and the
 * plaintext lands in the body (tests18:5). */
TEST(HtmlParse, HeadNoscriptPlaintextExits) {
    EXPECT_EQ(Html("<!doctype html><html><noscript><plaintext></plaintext>"),
              "<!DOCTYPE html><html><head><noscript/></head>"
              "<body><plaintext>&lt;/plaintext&gt;</plaintext>"
              "</body></html>");
}

/* 13.2.6.4.1: ws still in the "before head" phase drops when
 * the first body-content token arrives - the \n after an explicit
 * <html> never becomes a body child (tricky01:4); after an
 * explicit <body> tag the ws is "in body" content and STAYS
 * (tricky01:3/5/9). */
TEST(HtmlParse, BeforeHeadWsAfterExplicitHtmlDrops) {
    EXPECT_EQ(Html("<html>\n<dl><dt>a"),
              "<dl><dt>a</dt></dl>");
    EXPECT_EQ(Html("<html><body>\n<p>x"),
              "\n<p>x</p>");
}

/* 13.2.6.4.7 "any other end tag": an ORDINARY target (cite is
 * neither special nor formatting) fences at EVERY special element -
 * </cite> inside the div is ignored, D coalesces into "CD"
 * (tests1:60). */
TEST(HtmlParse, CiteEndTagFencesAtDiv) {
    EXPECT_EQ(Html("<b>A<cite>B<div>C</cite>D"),
              "<b>A<cite>B<div>CD</div></cite></b>");
}

/* 13.2.6.4.13: a <colgroup> start with a colgroup open pops it -
 * the new group is a TABLE-level sibling, not nested content
 * (tests1:107). */
TEST(HtmlParse, ColgroupStartPopsColgroup) {
    EXPECT_EQ(Html("<table><colgroup><col><colgroup><col><col></table>"),
              "<table><colgroup><col/></colgroup>"
              "<colgroup><col/><col/></colgroup></table>");
}

/* 13.2.6.4.12 "in select in table": the <table> start closes the
 * select and reprocesses in the table context - bursting across
 * the svg/foreignObject subtree; the table-in-table sibling rule
 * then puts both tables at div level and the <s> fosters between
 * them (tables01:18). */
TEST(HtmlParse, TableStartBurstsForeignSelect) {
    EXPECT_EQ(Html("<div><table><svg><foreignObject><select><table><s>"),
              "<div><svg><foreignObject><select/></foreignObject></svg>"
              "<table/><s/><table/></div>");
}

/* The table-in-table burst reaches the open table across
 * formatting/row/section entries in TABLE SCOPE (formatting does
 * not fence it); a closed nested table whose marker fences
 * nothing is pruned so later text reconstructs the entries
 * behind it (tricky01:8). */
TEST(HtmlParse, Tricky08TableScopeAndMarkerPrune) {
    EXPECT_EQ(Html("<TABLE>\n<TR>\n<CENTER><CENTER><TD></TD></TR><TR>\n"
                   "<FONT>\n<TABLE><tr></tr></TABLE>\n</P>\n"
                   "<a></font><font></a>\n"
                   "This page contains an insanely badly-nested tag sequence."),
              "<center><center/></center>"
              "<font>\n</font>"
              "<table>\n<tbody><tr>\n<td/></tr><tr>\n</tr></tbody></table>"
              "<table><tbody><tr/></tbody></table>"
              "<font>\n<p/>\n<a/></font>"
              "<a><font/></a>"
              "<font>\nThis page contains an insanely badly-nested tag "
              "sequence.</font>");
}

/* Past </html> a comment is a DOCUMENT epilog node - held on a
 * side list at parse and linked after the root at commit, so the
 * frameset assembly cannot wrap it into html (tests18:34). */
TEST(HtmlParse, AfterHtmlCommentIsDocumentEpilog) {
    EXPECT_EQ(Html("<!doctype html><frameset></frameset></html>"
                   "<noframes>abc</noframes><!--abc-->"),
              "<!DOCTYPE html><html><head/><frameset/>"
              "<noframes>abc</noframes></html><!--abc-->");
}

/* 13.2.6.1/13.2.6.4.6/13.2.6.4.7 comment placement after the body
 * phases: only IN-BODY comments (non-ws text restored the mode)
 * enter the body; after-body / after-after-body comments are html
 * children after the body; past </html> they are DOCUMENT epilog
 * nodes; </body> flips the phase even with content open
 * (webkit01:22-28, tests19:21, tests1:34). */
TEST(HtmlParse, AfterBodyCommentPhaseRouting) {
    EXPECT_EQ(Html("<html><body></body>\n   <!-- Hi there --></html>"),
              "<html><head/><body>\n   </body><!-- Hi there --></html>");
    EXPECT_EQ(Html("<html><body></body></html><!-- Hi there -->"),
              "<html><head/><body/></html><!-- Hi there -->");
    /* the post-</html> non-ws text and its comment ride the
     * document chain (corpus-validated webkit01 family shape) */
    EXPECT_EQ(Html("<html><body></body></html>x<!-- Hi there -->"),
              "x<!-- Hi there -->");
    EXPECT_EQ(Html("<!doctype html><div></body><!--foo-->"),
              "<!DOCTYPE html><html><head/><body><div/></body>"
              "<!--foo--></html>");
}

/* 13.2.6.4.6 after-head: comments after </head> are html children
 * between head and body, but head-eligible elements after them
 * still process INTO the head (tests3:3). */
TEST(HtmlParse, AfterHeadCommentsDeferStyleContinuesIntoHead) {
    EXPECT_EQ(Html("<head></head><!-- --><style>x</style><!-- -->"
                   "<script>y</script>"),
              "<html><head><style>x</style><script>y</script></head>"
              "<!-- --><!-- --><body/></html>");
}

/* AA step 14 adopts the furthest block - it is UNLINKED from the
 * formatting element before the foster splice/append (no
 * double-linked subtree); 13.2.6.4.9: a whitespace-only run in a
 * table context inserts into the current node WITHOUT the
 * in-body reconstruct (tests19:95, tricky01:6). */
TEST(HtmlParse, AdoptionUnlinksAndTableWsSkipsReconstruct) {
    EXPECT_EQ(Html("<!doctype html><table><td><table><i>a<div>b<b>c</i>d"),
              "<!DOCTYPE html><html><head/><body>"
              "<table><tbody><tr><td>"
              "<i>a</i><div><i>b<b>c</b></i><b>d</b></div>"
              "<table/></td></tr></tbody></table></body></html>");
    EXPECT_EQ(Html("<table><center> <font>a</center> <img> <tr><td> </td> </tr> </table>"),
              "<center> <font>a</font></center>"
              "<font><img/> </font>"
              "<table> <tbody><tr><td> </td> </tr> </tbody></table>");
}

/* 13.2.6.5: a table-structural end tag pops the foreign scope and
 * reprocesses under HTML table rules - </td> behind an svg <td>
 * (with HTML span content above it) closes the HTML cell; the
 * trailing text then fosters before the table
 * (namespace-sensitivity:1). */
TEST(HtmlParse, StructuralEndTagBurstsForeignScope) {
    EXPECT_EQ(Html("<body><table><tr><td><svg><td><foreignObject><span></td>Foo"),
              "Foo<table><tbody><tr><td>"
              "<svg><td><foreignObject><span/></foreignObject></td></svg>"
              "</td></tr></tbody></table>");
}

/* 13.2.6.4.11 "in cell": a nested <table> is CELL content - the
 * cell fences the table-closes-table walk (bare <table><table>
 * stays siblings, but inside a td the inner table nests;
 * a <meta> inside it is in-cell content, not fostered).
 * (tests7:6) */
TEST(HtmlParse, NestedTableIsCellContent) {
    EXPECT_EQ(Html("<table>X<tr><td><table> <meta></table></table>"),
              "X<table><tbody><tr><td><meta/>"
              "<table> </table></td></tr></tbody></table>");
}

/* html4/libxml2 parity: libxml2's htmlStartClose has no
 * table-structure pair for newTag=table, so a <table> start keeps
 * the cell, row and section it sits in — the WHATWG in-cell fence
 * above has its libxml2 counterpart here (leptris-ruby#729
 * Related: a nested table used to be moved out of the td). */
TEST(HtmlParse, Html4NestedTableStaysInCell) {
    EXPECT_EQ(Html4("<table><tr><td><table><tr><td>x</td></tr></table>"
                    "</td></tr></table>"),
              "<table><tr><td><table><tr><td>x</td></tr></table>"
              "</td></tr></table>");
    EXPECT_EQ(Html4("<table><tr><td>a<table>b</table>c</td></tr></table>"),
              "<table><tr><td>a<table>b</table>c</td></tr></table>");
    EXPECT_EQ(Html4("<table><tbody><table>x</table></tbody></table>"),
              "<table><tbody><table>x</table></tbody></table>");
    EXPECT_EQ(Html4("<table><tr><table>x</table></tr></table>"),
              "<table><tr><table>x</table></tr></table>");
}

/* 13.2.5.5 PLAINTEXT: raw to EOF - a literal </plaintext> is
 * CONTENT (tests18:23); character tokens still reconstruct the
 * active formatting list, so the text lands inside the clone
 * (tests19:102: <p><a><plaintext>b -> plaintext > a > "b"). */
TEST(HtmlParse, PlaintextRawToEofReconstructs) {
    EXPECT_EQ(Html("<!doctype html><svg><title><plaintext>a</plaintext>b"),
              "<!DOCTYPE html><html><head/><body><svg><title>"
              "<plaintext>a&lt;/plaintext&gt;b</plaintext>"
              "</title></svg></body></html>");
    EXPECT_EQ(Html("<!doctype html><p><a><plaintext>b"),
              "<!DOCTYPE html><html><head/><body>"
              "<p><a/></p><plaintext><a>b</a></plaintext>"
              "</body></html>");
}

/* A stray </head> closes an (empty) head phase: the ws after it
 * is AFTER-HEAD text and stays an html child between head and body
 * (tests6:1). */
TEST(HtmlParse, StrayHeadEndKeepsAfterHeadWs) {
    EXPECT_EQ(Html("<!doctype html></head> <head>"),
              "<!DOCTYPE html><html><head/> <body/></html>");
}

/* A <colgroup> outside any table context drops, exactly like
 * <col> (tests1:109's trailing group after </table>). */
TEST(HtmlParse, ColgroupOutsideTableDrops) {
    EXPECT_EQ(Html("<table><colgroup></table><colgroup>A"),
              "<table><colgroup/></table>A");
}

/* Without an open select, a <select> start NESTS in the open
 * optgroup/option (the hr/select optgroup closes are "in select"
 * rules only); </option> inside the select drops, D and E coalesce
 * (tests1:35). */
TEST(HtmlParse, SelectNestsInOptgroupWithoutSelect) {
    EXPECT_EQ(Html("A<option>B<optgroup>C<select>D</option>E"),
              "A<option>B</option><optgroup>C<select>DE</select></optgroup>");
}

/* Vendored hidden-input placement: inside a form-over-table the
 * hidden input pops the still-empty form and lands as the
 * table's child; the plain input after it fosters to the body
 * (html5test-com:20). */
TEST(HtmlParse, FormInTableHiddenInputPopsForm) {
    EXPECT_EQ(Html("<table><form><input type=hidden><input></form><div></div></table>"),
              "<input/><div/>"
              "<table><form/><input type=\"hidden\"/></table>");
}

/* A stray </p> with NO body content still inserts an empty <p>
 * (tests1:110). */
TEST(HtmlParse, StrayPWithNoBodyInsertsEmptyP) {
    EXPECT_EQ(Html("</strong></b></br></p>"),
              "<br/><p/>");
}

TEST(HtmlParse, AfterFramesetWhitespaceStaysHtmlChild) {
    /* 13.2.6.4.19: whitespace text in "after frameset" is inserted
     * into the current node (html); non-whitespace reprocesses into
     * the frameset and drops. Trailing run after </html> too
     * (tests6:46, tests19:41/42). */
    EXPECT_EQ(Html("<html><frameset></frameset></html> "),
              "<html><head/><frameset/> </html>");
    EXPECT_EQ(Html("<frameset></frameset>\n"),
              "<html><head/><frameset/>\n</html>");
    EXPECT_EQ(Html("<html><frameset></frameset></html> x"),
              "<html><head/><frameset/></html>");
}

TEST(HtmlParse, SelectInsertsHr) {
    /* Vendored corpus webkit02.dat 26/27: an <hr> start tag in
     * "in select" is an ordinary insert; a current <option> pops
     * first (sibling, like option-on-option). Customizable select
     * (2026): button and other elements are ordinary children too;
     * input/textarea still pop the select and reprocess in body. */
    EXPECT_EQ(Html("<select><hr>"), "<select><hr/></select>");
    EXPECT_EQ(Html("<select><option><hr>"),
              "<select><option/><hr/></select>");
    EXPECT_EQ(Html("<select><button>b</button>"),
              "<select><button>b</button></select>");
}

TEST(HtmlParse, SetTextSurvivesSerialization) {
    /* #1220: mutations on HTML-parsed documents were lost —
     * remove_all_children only cleared parent backpointers of
     * ELEMENT children, so the detached text child still validated
     * the append tail cache and the replacement text was spliced
     * onto it, leaving <p/> in the tree. */
    auto find_first_elem = [](LeptrisElement e) -> LeptrisElement {
        for (LeptrisElement c = leptris_element_first_child_any(e); c;
             c = leptris_element_next_sibling_any(c)) {
            if (leptris_node_get_type((LeptrisNodeRef)c) ==
                LEPTRIS_NODE_TYPE_ELEMENT)
                return c;
        }
        return nullptr;
    };
    auto find_body = [](LeptrisElement root) -> LeptrisElement {
        for (LeptrisElement c = leptris_element_first_child_any(root); c;
             c = leptris_element_next_sibling_any(c)) {
            if (leptris_node_get_type((LeptrisNodeRef)c) ==
                    LEPTRIS_NODE_TYPE_ELEMENT &&
                std::strcmp(leptris_element_name(c), "body") == 0)
                return c;
        }
        return nullptr;
    };

    const char* in = "<html><body><p>hi</p></body></html>";
    for (int mode = 0; mode < 2; mode++) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument doc =
            mode == 0 ? leptris_parse_html_string(in, std::strlen(in), &st)
                      : leptris_parse_html4_string(in, std::strlen(in), &st);
        ASSERT_NE(doc, nullptr);
        LeptrisElement body = find_body(leptris_document_root(doc));
        ASSERT_NE(body, nullptr);
        LeptrisElement p = find_first_elem(body);
        ASSERT_NE(p, nullptr);
        ASSERT_STREQ(leptris_element_text(p), "hi");

        ASSERT_EQ(leptris_element_set_text(p, "mutated"), LEPTRIS_OK);
        EXPECT_STREQ(leptris_element_text(p), "mutated");
        char* out = leptris_document_serialize(doc, nullptr);
        ASSERT_NE(out, nullptr);
        std::string xml(out);
        leptris_free_string(out);
        EXPECT_NE(xml.find("<p>mutated</p>"), std::string::npos)
            << "mode " << mode << ": " << xml;
        leptris_document_free(doc);
    }
}

/* leptris#389: a comment token following ignored <html>/<body>
 * start tags must insert at the current node (WHATWG 13.2.6.4.4
 * in-body comment insertion) — the ignored start tags do not
 * change where subsequent comments land, and the after-head
 * front-peel (13.2.6.4.6) does not govern the in-body window.
 * The structural <body> handler only stashes attributes; the
 * body materializes at the split, and the comment must ride the
 * rest INTO it — not peel to the html level (which orphaned it
 * when the split short-circuited on the explicit-body walk). */
TEST(HtmlParse, InBodyCommentAfterIgnoredStructuralStartTags) {
    LeptrisStatus st;
    const char* doc1 =
        "<body><html><body><!-- c --><p>Test</p></body></html></body>";
    LeptrisDocument d = leptris_parse_html_string(doc1, strlen(doc1), &st);
    ASSERT_NE(d, nullptr);
    LeptrisElement body = nullptr;
    for (LeptrisNodeRef c = leptris_node_first_child(
             (LeptrisNodeRef)leptris_document_root(d));
         c; c = leptris_node_next_sibling((LeptrisNodeRef)c))
        if (leptris_node_get_type(c) == LEPTRIS_NODE_TYPE_ELEMENT &&
            h389_ieq(leptris_element_name((LeptrisElement)c), "body"))
            body = (LeptrisElement)c;
    ASSERT_NE(body, nullptr);
    int comments = 0, elems = 0;
    for (LeptrisNodeRef c = leptris_node_first_child(
             (LeptrisNodeRef)body);
         c; c = leptris_node_next_sibling((LeptrisNodeRef)c)) {
        if (leptris_node_get_type(c) == LEPTRIS_NODE_TYPE_COMMENT)
            comments++;
        if (leptris_node_get_type(c) == LEPTRIS_NODE_TYPE_ELEMENT)
            elems++;
    }
    EXPECT_EQ(comments, 1);
    EXPECT_EQ(elems, 1);
    leptris_document_free(d);
}

TEST(HtmlParse, InBodyCommentBodyFirstShape) {
    LeptrisStatus st;
    const char* doc1 = "<body><!-- c --><p>Test</p>";
    LeptrisDocument d = leptris_parse_html_string(doc1, strlen(doc1), &st);
    ASSERT_NE(d, nullptr);
    LeptrisElement body = nullptr;
    for (LeptrisNodeRef c = leptris_node_first_child(
             (LeptrisNodeRef)leptris_document_root(d));
         c; c = leptris_node_next_sibling((LeptrisNodeRef)c))
        if (leptris_node_get_type(c) == LEPTRIS_NODE_TYPE_ELEMENT &&
            h389_ieq(leptris_element_name((LeptrisElement)c), "body"))
            body = (LeptrisElement)c;
    ASSERT_NE(body, nullptr);
    int comments = 0;
    for (LeptrisNodeRef c = leptris_node_first_child(
             (LeptrisNodeRef)body);
         c; c = leptris_node_next_sibling((LeptrisNodeRef)c))
        if (leptris_node_get_type(c) == LEPTRIS_NODE_TYPE_COMMENT)
            comments++;
    EXPECT_EQ(comments, 1);
    leptris_document_free(d);
}

/* hardening C1 (#2051): the foreign-CDATA arm fired on ANY "<!" in SVG/MathML
 * content — a 3-byte "<!x" set cs = p + 9 past end and wrapped clen
 * negative (ASAN negative-size-param in leptris_text_create; found by
 * fuzz_html, crasher pinned at test/fuzz/corpus/
 * html_foreign_cdata_short_opener.bin). A real opener is CDATA text;
 * any other "<!" in foreign content is the bogus-comment path. */
static const unsigned char k_foreign_cdata_short_opener[] = {
    0x3c, 0x21, 0x44, 0xcf, 0x43, 0x54, 0x59, 0xb0, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x12, 0x3c, 0x68, 0x74, 0x6d, 0x6c, 0x3e,
    0x3c, 0x3c, 0x73, 0x76, 0x67, 0x20, 0x24, 0x72, 0x63, 0x3d, 0x22,
    0x78, 0x2e, 0x70, 0x6e, 0x67, 0x22, 0x00, 0x2f, 0x74, 0x72, 0x3e,
    0x3c, 0x2f, 0x74, 0x61, 0x62, 0x6c, 0x65, 0x3e, 0x3c, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x3c, 0x21, 0x00, 0x00, 0x65, 0x61, 0x00, 0x00,
};

TEST(HtmlParse, ForeignShortMarkupDeclNoNegativeSize) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument d = leptris_parse_html_string(
        (const char*)k_foreign_cdata_short_opener,
        sizeof(k_foreign_cdata_short_opener), &st);
    EXPECT_NE(d, (LeptrisDocument)0);
    EXPECT_EQ(st, LEPTRIS_OK);
    leptris_document_free(d);
}

TEST(HtmlParse, ForeignCdataStillText) {
    /* The fixed arm keeps its contract: a real <![CDATA[ opener in
     * foreign content is raw text (no entity decoding). */
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument d = leptris_parse_html_string(
        "<svg><![CDATA[if (a < b) x=1;]]></svg>", 38, &st);
    ASSERT_NE(d, (LeptrisDocument)0);
    LeptrisXPathResult r = leptris_xpath_eval(d, NULL, "//text()");
    ASSERT_NE(r, (LeptrisXPathResult)0);
    /* the CDATA survives as ONE raw text node with the bytes verbatim
     * (no entity decoding — §13.2.5.42 foreign-content rule) */
    ASSERT_EQ(leptris_xpath_result_count(r), 1);
    LeptrisNodeRef text = 0;
    LeptrisXPathNodeKind kind = LEPTRIS_XPATH_NODE_OTHER;
    ASSERT_EQ(leptris_xpath_result_get_nodes_ex(r, &text, &kind, 1),
              (size_t)1);
    EXPECT_EQ(kind, LEPTRIS_XPATH_NODE_TEXT);
    const char* s = leptris_text_node_get_content(text);
    ASSERT_NE(s, (const char*)0);
    EXPECT_STREQ(s, "if (a < b) x=1;");
    leptris_xpath_result_free(r);
    leptris_document_free(d);
}

/* leptris-ruby#729: whitespace between <html> and <head> — the WHATWG
 * "before head" insertion mode ignores whitespace character tokens
 * (13.2.6.4.1) — must not stop the head adoption: the <head>'s
 * meta/title stay HEAD children, not body content. */
TEST(HtmlParse, BeforeHeadWhitespaceStillAdoptsExplicitHead) {
    const char* html =
        "<!DOCTYPE html>\n"
        "<html lang=\"zh\">\n"
        "<head>\n"
        "  <meta charset=\"UTF-8\" />\n"
        "  <title>T</title>\n"
        "</head>\n"
        "<body></body></html>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument d = leptris_parse_html_string(html, strlen(html), &st);
    ASSERT_NE(d, nullptr);
    LeptrisElement root = leptris_document_root(d);
    ASSERT_NE(root, nullptr);
    LeptrisElement head = nullptr, body = nullptr;
    for (LeptrisNodeRef c = leptris_node_first_child((LeptrisNodeRef)root); c;
         c = leptris_node_next_sibling((LeptrisNodeRef)c)) {
        if (leptris_node_get_type(c) != LEPTRIS_NODE_TYPE_ELEMENT) continue;
        const char* nm = leptris_element_name((LeptrisElement)c);
        if (h389_ieq(nm, "head")) head = (LeptrisElement)c;
        else if (h389_ieq(nm, "body")) body = (LeptrisElement)c;
    }
    ASSERT_NE(head, nullptr);
    ASSERT_NE(body, nullptr);
    int head_meta = 0, head_title = 0, body_meta = 0, body_title = 0;
    for (LeptrisNodeRef c = leptris_node_first_child((LeptrisNodeRef)head); c;
         c = leptris_node_next_sibling((LeptrisNodeRef)c)) {
        if (leptris_node_get_type(c) != LEPTRIS_NODE_TYPE_ELEMENT) continue;
        const char* nm = leptris_element_name((LeptrisElement)c);
        if (h389_ieq(nm, "meta")) head_meta++;
        if (h389_ieq(nm, "title")) head_title++;
    }
    for (LeptrisNodeRef c = leptris_node_first_child((LeptrisNodeRef)body); c;
         c = leptris_node_next_sibling((LeptrisNodeRef)c)) {
        if (leptris_node_get_type(c) != LEPTRIS_NODE_TYPE_ELEMENT) continue;
        const char* nm = leptris_element_name((LeptrisElement)c);
        if (h389_ieq(nm, "meta")) body_meta++;
        if (h389_ieq(nm, "title")) body_title++;
    }
    EXPECT_EQ(head_meta, 1);
    EXPECT_EQ(head_title, 1);
    EXPECT_EQ(body_meta, 0);
    EXPECT_EQ(body_title, 0);
    leptris_document_free(d);
}

/* #729: the same leading-whitespace failure hit the implicit-html
 * shape (no <html> token): the common "<head>\n  <meta>" document. */
TEST(HtmlParse, PrettyPrintedHeadStaysInHead) {
    const char* html =
        "<head>\n"
        "  <meta charset=\"UTF-8\" />\n"
        "  <title>T</title>\n"
        "</head><body></body>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument d = leptris_parse_html_string(html, strlen(html), &st);
    ASSERT_NE(d, nullptr);
    LeptrisElement root = leptris_document_root(d);
    ASSERT_NE(root, nullptr);
    LeptrisElement head = nullptr, body = nullptr;
    for (LeptrisNodeRef c = leptris_node_first_child((LeptrisNodeRef)root); c;
         c = leptris_node_next_sibling((LeptrisNodeRef)c)) {
        if (leptris_node_get_type(c) != LEPTRIS_NODE_TYPE_ELEMENT) continue;
        const char* nm = leptris_element_name((LeptrisElement)c);
        if (h389_ieq(nm, "head")) head = (LeptrisElement)c;
        else if (h389_ieq(nm, "body")) body = (LeptrisElement)c;
    }
    ASSERT_NE(head, nullptr);
    ASSERT_NE(body, nullptr);
    int head_meta = 0, head_title = 0, body_meta = 0, body_title = 0;
    for (LeptrisNodeRef c = leptris_node_first_child((LeptrisNodeRef)head); c;
         c = leptris_node_next_sibling((LeptrisNodeRef)c)) {
        if (leptris_node_get_type(c) != LEPTRIS_NODE_TYPE_ELEMENT) continue;
        const char* nm = leptris_element_name((LeptrisElement)c);
        if (h389_ieq(nm, "meta")) head_meta++;
        if (h389_ieq(nm, "title")) head_title++;
    }
    for (LeptrisNodeRef c = leptris_node_first_child((LeptrisNodeRef)body); c;
         c = leptris_node_next_sibling((LeptrisNodeRef)c)) {
        if (leptris_node_get_type(c) != LEPTRIS_NODE_TYPE_ELEMENT) continue;
        const char* nm = leptris_element_name((LeptrisElement)c);
        if (h389_ieq(nm, "meta")) body_meta++;
        if (h389_ieq(nm, "title")) body_title++;
    }
    EXPECT_EQ(head_meta, 1);
    EXPECT_EQ(head_title, 1);
    EXPECT_EQ(body_meta, 0);
    EXPECT_EQ(body_title, 0);
    leptris_document_free(d);
}
