/* test/parser/test_noblanks_mixed_content.cpp — leptris#2511/#2591/#2605.
 *
 * LEPTRIS_PARSE_DROP_WS_TEXT (ParseOptions.noblanks) classifies each
 * whitespace-only run against its parent element following libxml2's
 * XML_PARSE_NOBLANKS policy (Nokogiri noblanks, libxml2 2.13.9
 * areBlanks): an element-only model drops blank runs, while a blank
 * run inside a whitespace-only element that closes immediately is
 * kept.
 *
 * The issue repro: `<r>t\n<b/>\n</r>` with noblanks must keep the
 * trailing "\n" (the element's first kept child is the text node
 * `t\n`); `<r>\n<a/>\n</r>` (element-only) still drops both runs.
 *
 * #2605: there is NO sticky mixed-content state. libxml2 areBlanks
 * keeps a whitespace-only run iff
 *   - the element is under xml:space="preserve", or
 *   - the run is the element's only content before its end tag, or
 *   - the last kept child is XML_TEXT_NODE, or
 *   - the first kept child is XML_TEXT_NODE.
 * CDATA and comments are never text nodes for the first/last checks,
 * and dropped blank runs are not children. Text between elements that
 * is neither the first child nor adjacent to the run does not keep a
 * later blank run: `<a><b/>x<c/>\n</a>` drops the trailing "\n".
 *
 * #2591: areBlanks also returns 0 (not ignorable) when the space state
 * is preserve — xml:space="preserve" on an element and its descendants
 * keeps every blank run, while xml:space="default" restores the
 * element-content heuristic. Both parse lanes (classic and the
 * interleaved record scan) implement the same space stack and
 * heuristic. */

#include <gtest/gtest.h>

#include "leptris.h"

#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

/* #2591: lane toggle (the interleaved lane is forced on with the
 * 1-byte minimum, same mechanism as test_interleaved.cpp). Windows
 * has no setenv; _putenv_s(k, "") leaves an empty value the lane
 * gates treat as unset. */
#ifdef _WIN32
extern "C" void leptris_dp_env_cache_reset(void);
static void set_env(const char* k, const char* v) {
    _putenv_s(k, v);
    leptris_dp_env_cache_reset();
}
static void unset_env(const char* k) {
    _putenv_s(k, "");
    leptris_dp_env_cache_reset();
}
#else
extern "C" void leptris_dp_env_cache_reset(void);
static void set_env(const char* k, const char* v) {
    setenv(k, v, 1);
    leptris_dp_env_cache_reset();
}
static void unset_env(const char* k) {
    unsetenv(k);
    leptris_dp_env_cache_reset();
}
#endif

LeptrisDocument parse_noblanks(const char* xml) {
    return leptris_parse_string_flags(xml, std::strlen(xml),
                                      LEPTRIS_PARSE_DROP_WS_TEXT, nullptr);
}

/* Parse with the interleaved lane forced on (il) or the classic lane
 * (default); the environment is restored before returning. */
LeptrisDocument parse_noblanks_lane(const char* xml, bool il) {
    if (il) {
        set_env("LEPTRIS_INTERLEAVED", "1");
        set_env("LEPTRIS_IL_MIN", "1");
    } else {
        unset_env("LEPTRIS_INTERLEAVED");
        unset_env("LEPTRIS_IL_MIN");
    }
    LeptrisDocument doc = parse_noblanks(xml);
    unset_env("LEPTRIS_INTERLEAVED");
    unset_env("LEPTRIS_IL_MIN");
    return doc;
}

/* "<tag>" for elements, T"content" for text nodes, D"..." for CDATA,
 * C"..." for comments, P"target|data" for PIs, joined by spaces. */
std::string children_of(LeptrisElement parent) {
    std::string out;
    for (LeptrisNodeRef n = leptris_node_first_child(
             leptris_element_as_node(parent));
         n; n = leptris_node_next_sibling(n)) {
        if (!out.empty()) out += " ";
        switch (leptris_node_get_type(n)) {
            case LEPTRIS_NODE_TYPE_TEXT: {
                const char* t = leptris_text_node_get_content(n);
                out += "T\"";
                out += t ? t : "";
                out += "\"";
                break;
            }
            case LEPTRIS_NODE_TYPE_ELEMENT: {
                const char* name =
                    leptris_element_name((LeptrisElement)n);
                out += "<";
                out += name ? name : "";
                out += ">";
                break;
            }
            case LEPTRIS_NODE_TYPE_CDATA: {
                const char* t = leptris_cdata_node_get_content(n);
                out += "D\"";
                out += t ? t : "";
                out += "\"";
                break;
            }
            case LEPTRIS_NODE_TYPE_COMMENT: {
                const char* t = leptris_comment_node_get_content(n);
                out += "C\"";
                out += t ? t : "";
                out += "\"";
                break;
            }
            case LEPTRIS_NODE_TYPE_PI: {
                const char* target = leptris_pi_node_get_target(n);
                const char* data = leptris_pi_node_get_data(n);
                out += "P\"";
                out += target ? target : "";
                out += "|";
                out += data ? data : "";
                out += "\"";
                break;
            }
            default:
                out += "?";
                break;
        }
    }
    return out;
}

std::string root_children(const char* xml) {
    LeptrisDocument doc = parse_noblanks(xml);
    if (!doc) return "(null)";
    std::string out = children_of(leptris_document_root(doc));
    leptris_document_free(doc);
    return out;
}

std::string root_children_lane(const char* xml, bool il) {
    LeptrisDocument doc = parse_noblanks_lane(xml, il);
    if (!doc) return "(null)";
    std::string out = children_of(leptris_document_root(doc));
    leptris_document_free(doc);
    return out;
}

LeptrisNodeRef nth_child(LeptrisElement parent, int idx) {
    LeptrisNodeRef n = leptris_node_first_child(
        leptris_element_as_node(parent));
    while (n && idx-- > 0) n = leptris_node_next_sibling(n);
    return n;
}

} // namespace

/* The issue's exact repro. */
TEST(ParseNoblanks, MixedContentKeepsTrailingBlank) {
    EXPECT_EQ(root_children("<r>t\n<b/>\n</r>"),
              "T\"t\n\" <b> T\"\n\"");
}

/* Element-only content is unchanged: both indentation runs drop. */
TEST(ParseNoblanks, ElementOnlyContentStillDropsBlanks) {
    EXPECT_EQ(root_children("<r>\n<a/>\n</r>"), "<a>");
    EXPECT_EQ(root_children("<r>\n  <a/>\n  <b/>\n</r>"), "<a> <b>");
}

/* #2605: text between elements that is neither the first kept child
 * nor adjacent to the trailing blank run does NOT keep that run
 * (libxml2 areBlanks has no sticky mixed-content state). */
TEST(ParseNoblanks, MixedContentDropsBlankAfterLaterElement) {
    EXPECT_EQ(root_children("<r><b/>t<c/>\n</r>"), "<b> T\"t\" <c>");
}

/* The mixed rule is per element: a mixed child keeps its blanks
 * while its element-only parent still drops the indentation around
 * it. */
TEST(ParseNoblanks, MixedChildKeepsBlanksWhileParentDrops) {
    EXPECT_EQ(root_children("<r>\n<a>t\n<b/>\n</a>\n</r>"),
              "<a>");
    LeptrisDocument doc = parse_noblanks("<r>\n<a>t\n<b/>\n</a>\n</r>");
    ASSERT_NE(doc, nullptr);
    LeptrisElement r = leptris_document_root(doc);
    LeptrisElement a = (LeptrisElement)leptris_node_first_child(
        leptris_element_as_node(r));
    ASSERT_NE(a, nullptr);
    EXPECT_EQ(children_of(a), "T\"t\n\" <b> T\"\n\"");
    leptris_document_free(doc);
}

/* A whitespace-only element's content is kept (libxml2 areBlanks: no
 * children yet and the markup is the closing tag). */
TEST(ParseNoblanks, BlankOnlyElementKeepsContent) {
    EXPECT_EQ(root_children("<r>  </r>"), "T\"  \"");
}

/* Boundary whitespace of non-blank text stays data (the #677 rule
 * folded into the same classifier); a trailing whitespace-only run
 * after the last element still drops (#2605). */
TEST(ParseNoblanks, NonBlankBoundariesStayData) {
    EXPECT_EQ(root_children("<p> leading</p>"), "T\" leading\"");
    EXPECT_EQ(root_children("<r><a/>text  <b/>  </r>"),
              "<a> T\"text  \" <b>");
}

/* ---- #2605: areBlanks heuristic rows (both DOM lanes) ---- */

/* The exact libxml2 2.13.9 / Nokogiri NOBLANKS table from #2605, plus
 * the element-only neighbour runs. */
TEST(ParseNoblanks, AreBlanksHeuristicIssueRows) {
    struct Row { const char* xml; const char* expect; };
    const Row rows[] = {
        {"<a><b/>x<c/>\n</a>", "<b> T\"x\" <c>"},
        {"<a><b/>x<c>y</c>\n</a>", "<b> T\"x\" <c>"},
        {"<a><b/>x<!--c-->\n</a>", "<b> T\"x\" C\"c\""},
        {"<a><b/>x<c/>\n<d/>\n</a>", "<b> T\"x\" <c> <d>"},
        {"<a>x<b/>\n<c/>\n</a>", "T\"x\" <b> T\"\n\" <c> T\"\n\""},
        {"<a><b/>x\n</a>", "<b> T\"x\n\""},
        {"<a>\n</a>", "T\"\n\""},
        {"<a><b/>\n</a>", "<b>"},
        {"<a><b/>\n<d/>\n</a>", "<b> <d>"},
        {"<r><a/>text  <b/>  </r>", "<a> T\"text  \" <b>"},
    };
    for (const Row& r : rows) {
        for (int lane = 0; lane < 2; lane++) {
            SCOPED_TRACE(std::string(lane ? "interleaved: " : "classic: ") +
                         r.xml);
            EXPECT_EQ(root_children_lane(r.xml, lane != 0), r.expect);
        }
    }
}

/* CDATA and comments are not XML_TEXT_NODE for either the first-child
 * or the last-child check; dropped blank runs are not children. */
TEST(ParseNoblanks, AreBlanksTextChecksExcludeCdataAndComments) {
    struct Row { const char* xml; const char* expect; };
    const Row rows[] = {
        {"<a><b/><![CDATA[x]]>\n</a>", "<b> D\"x\""},
        {"<a><![CDATA[x]]><b/>\n</a>", "D\"x\" <b>"},
        {"<a><![CDATA[x]]>\n</a>", "D\"x\""},
        {"<a><b/><!--c-->\n</a>", "<b> C\"c\""},
        {"<a><!--c--><b/>\n</a>", "C\"c\" <b>"},
        {"<a><?pi?><b/>\n</a>", "P\"pi|\" <b>"},
        /* the first-child check sees the first KEPT child: the
         * dropped blank run before <b/> is not a child */
        {"<a>  <b/>\n</a>", "<b>"},
        {"<a>  <b/>  </a>", "<b>"},
        /* CDATA does not satisfy the first-child text rule */
        {"<a><![CDATA[]]><b/>\n</a>", "D\"\" <b>"},
    };
    for (const Row& r : rows) {
        for (int lane = 0; lane < 2; lane++) {
            SCOPED_TRACE(std::string(lane ? "interleaved: " : "classic: ") +
                         r.xml);
            EXPECT_EQ(root_children_lane(r.xml, lane != 0), r.expect);
        }
    }
}

/* #2605 x #2591: xml:space="preserve" keeps the blank run regardless of
 * the sibling heuristic; "default" restores the heuristic; the state is
 * inherited by descendants until overridden. */
TEST(ParseNoblanks, AreBlanksXmlSpaceInteraction) {
    for (int lane = 0; lane < 2; lane++) {
        SCOPED_TRACE(lane ? "interleaved" : "classic");
        EXPECT_EQ(root_children_lane(
                      "<a xml:space=\"preserve\"><b/>x<c/>\n</a>",
                      lane != 0),
                  "<b> T\"x\" <c> T\"\n\"");
        EXPECT_EQ(root_children_lane(
                      "<a xml:space=\"default\"><b/>x<c/>\n</a>",
                      lane != 0),
                  "<b> T\"x\" <c>");

        const char* inherited =
            "<a xml:space=\"preserve\"><b><c/>x<d/>\n</b>\n</a>";
        LeptrisDocument doc = parse_noblanks_lane(inherited, lane != 0);
        ASSERT_NE(doc, nullptr);
        LeptrisElement a = leptris_document_root(doc);
        ASSERT_NE(a, nullptr);
        EXPECT_EQ(children_of(a), "<b> T\"\n\"");
        LeptrisNodeRef b = nth_child(a, 0);
        ASSERT_NE(b, nullptr);
        ASSERT_EQ(leptris_node_get_type(b), LEPTRIS_NODE_TYPE_ELEMENT);
        EXPECT_EQ(children_of((LeptrisElement)b), "<c> T\"x\" <d> T\"\n\"");
        leptris_document_free(doc);

        const char* overridden =
            "<a xml:space=\"preserve\"><b xml:space=\"default\">"
            "<c/>x<d/>\n</b>\n</a>";
        doc = parse_noblanks_lane(overridden, lane != 0);
        ASSERT_NE(doc, nullptr);
        a = leptris_document_root(doc);
        ASSERT_NE(a, nullptr);
        EXPECT_EQ(children_of(a), "<b> T\"\n\"");
        b = nth_child(a, 0);
        ASSERT_NE(b, nullptr);
        ASSERT_EQ(leptris_node_get_type(b), LEPTRIS_NODE_TYPE_ELEMENT);
        EXPECT_EQ(children_of((LeptrisElement)b), "<c> T\"x\" <d>");
        leptris_document_free(doc);
    }
}

/* Differential/fuzzer shape: every ordered pair and triple of
 * mixed-content tokens (blank runs, text, elements, CDATA, comments)
 * inside three space-state wrappers, checked against an independent
 * model of the areBlanks heuristic across both DOM lanes. */
namespace {

struct AreBlanksTok {
    int kind;            /* 0 = text piece, 1 = markup child */
    const char* raw;     /* XML fragment */
    const char* rendered; /* kind 1: rendered child string */
};

/* Model of areBlanks' heuristic over a token sequence. Adjacent text
 * pieces form one raw run; a whitespace-only run survives iff preserve,
 * the run is the element's only content before its end tag, the last
 * kept child is text, or the first kept child is text. */
std::string are_blanks_model(const std::vector<const AreBlanksTok*>& seq,
                             bool preserve) {
    std::vector<std::string> kids;
    bool has_children = false, first_text = false, last_text = false;
    std::string run;
    auto flush = [&](bool at_end) {
        if (run.empty()) return;
        bool blank = true;
        for (char c : run) {
            if (c != ' ' && c != '\t' && c != '\n' && c != '\r') {
                blank = false;
                break;
            }
        }
        bool keep = true;
        if (blank && !preserve) {
            if (!has_children)
                keep = at_end;
            else
                keep = last_text || first_text;
        }
        if (keep) {
            if (!has_children) first_text = true;
            has_children = true;
            last_text = true;
            kids.push_back("T\"" + run + "\"");
        }
        run.clear();
    };
    for (const AreBlanksTok* t : seq) {
        if (t->kind == 0) {
            run += t->raw;
            continue;
        }
        flush(false);
        if (!has_children) first_text = false;
        has_children = true;
        last_text = false;
        kids.push_back(t->rendered);
    }
    flush(true);
    std::string out;
    for (size_t i = 0; i < kids.size(); i++) {
        if (i) out += " ";
        out += kids[i];
    }
    return out;
}

} // namespace

TEST(ParseNoblanks, AreBlanksHeuristicTokenModelDifferential) {
    const AreBlanksTok toks[] = {
        {0, " ", " "},
        {0, "\n", "\n"},
        {0, "x", "x"},
        {1, "<b/>", "<b>"},
        {1, "<b>y</b>", "<b>"},
        {1, "<![CDATA[]]>", "D\"\""},
        {1, "<![CDATA[x]]>", "D\"x\""},
        {1, "<!--c-->", "C\"c\""},
    };
    const char* wrappers[] = {
        "<a>",
        "<a xml:space=\"default\">",
        "<a xml:space=\"preserve\">",
    };
    const size_t nt = sizeof(toks) / sizeof(toks[0]);
    for (size_t w = 0; w < 3; w++) {
        const bool preserve = (w == 2);
        auto check = [&](std::vector<const AreBlanksTok*> seq) {
            std::string xml = wrappers[w];
            for (const AreBlanksTok* t : seq) xml += t->raw;
            xml += "</a>";
            std::string want = are_blanks_model(seq, preserve);
            for (int lane = 0; lane < 2; lane++) {
                SCOPED_TRACE(std::string(lane ? "IL " : "classic ") + xml);
                EXPECT_EQ(root_children_lane(xml.c_str(), lane != 0), want);
            }
        };
        for (size_t i = 0; i < nt; i++)
            for (size_t j = 0; j < nt; j++)
                check({&toks[i], &toks[j]});
        for (size_t i = 0; i < nt; i++)
            for (size_t j = 0; j < nt; j++)
                for (size_t k = 0; k < nt; k++)
                    check({&toks[i], &toks[j], &toks[k]});
    }
}

/* ---- #2591: xml:space="preserve" / "default" (areBlanks parity) ---- */

/* The issue repro: libxml2 keeps the blank runs around <b> under
 * xml:space="preserve" (libxml2 2.13.9 / Nokogiri noblanks). */
TEST(ParseNoblanks, PreserveKeepsBlankRuns) {
    for (int lane = 0; lane < 2; lane++) {
        SCOPED_TRACE(lane ? "interleaved" : "classic");
        EXPECT_EQ(root_children_lane(
                      "<a xml:space=\"preserve\">\n  <b>x</b>\n</a>",
                      lane != 0),
                  "T\"\n  \" <b> T\"\n\"");
    }
}

/* Preserve is inherited by descendants (libxml2 spacePush copies the
 * parent's state); a whitespace-only element under preserve keeps its
 * blanks too. */
TEST(ParseNoblanks, PreserveInheritedByDescendants) {
    const char* xml =
        "<a xml:space=\"preserve\">\n"
        " <b>\n"
        "  <c>x</c>\n"
        " </b>\n"
        "</a>";
    for (int lane = 0; lane < 2; lane++) {
        SCOPED_TRACE(lane ? "interleaved" : "classic");
        LeptrisDocument doc = parse_noblanks_lane(xml, lane != 0);
        ASSERT_NE(doc, nullptr);
        LeptrisElement a = leptris_document_root(doc);
        ASSERT_NE(a, nullptr);
        EXPECT_EQ(children_of(a), "T\"\n \" <b> T\"\n\"");
        LeptrisNodeRef b = nth_child(a, 1);
        ASSERT_NE(b, nullptr);
        ASSERT_EQ(leptris_node_get_type(b), LEPTRIS_NODE_TYPE_ELEMENT);
        EXPECT_EQ(children_of((LeptrisElement)b),
                  "T\"\n  \" <c> T\"\n \"");
        leptris_document_free(doc);
    }
    for (int lane = 0; lane < 2; lane++) {
        SCOPED_TRACE(lane ? "interleaved" : "classic");
        EXPECT_EQ(root_children_lane(
                      "<a xml:space=\"preserve\">  </a>", lane != 0),
                  "T\"  \"");
    }
}

/* The issue's nested-override example: xml:space="default" on <b>
 * restores the element-content heuristic for <b>'s subtree; after
 * </b> the parent's preserve state is restored for later siblings. */
TEST(ParseNoblanks, DefaultOverrideRestoresHeuristic) {
    const char* xml =
        "<a xml:space=\"preserve\">\n"
        " <b xml:space=\"default\">\n"
        "  <c>x</c>\n"
        " </b>\n"
        " <d>x</d>\n"
        "</a>";
    for (int lane = 0; lane < 2; lane++) {
        SCOPED_TRACE(lane ? "interleaved" : "classic");
        LeptrisDocument doc = parse_noblanks_lane(xml, lane != 0);
        ASSERT_NE(doc, nullptr);
        LeptrisElement a = leptris_document_root(doc);
        ASSERT_NE(a, nullptr);
        EXPECT_EQ(children_of(a), "T\"\n \" <b> T\"\n \" <d> T\"\n\"");
        LeptrisNodeRef b = nth_child(a, 1);
        ASSERT_NE(b, nullptr);
        ASSERT_EQ(leptris_node_get_type(b), LEPTRIS_NODE_TYPE_ELEMENT);
        EXPECT_EQ(children_of((LeptrisElement)b), "<c>");
        LeptrisNodeRef c = nth_child((LeptrisElement)b, 0);
        ASSERT_NE(c, nullptr);
        ASSERT_EQ(leptris_node_get_type(c), LEPTRIS_NODE_TYPE_ELEMENT);
        EXPECT_EQ(children_of((LeptrisElement)c), "T\"x\"");
        leptris_document_free(doc);
    }
    for (int lane = 0; lane < 2; lane++) {
        SCOPED_TRACE(lane ? "interleaved" : "classic");
        EXPECT_EQ(root_children_lane(
                      "<a xml:space=\"preserve\"><b xml:space=\"default\">"
                      "\n  <c>x</c>\n</b></a>",
                      lane != 0),
                  "<b>");
    }
}

/* xml:space="default" still keeps a whitespace-only element's own
 * content (areBlanks' children==NULL && "</" rule), and the parent's
 * preserve state resumes after the close. */
TEST(ParseNoblanks, DefaultLeafBlankKept) {
    const char* xml =
        "<a xml:space=\"preserve\"><b xml:space=\"default\">\n</b>\n</a>";
    for (int lane = 0; lane < 2; lane++) {
        SCOPED_TRACE(lane ? "interleaved" : "classic");
        LeptrisDocument doc = parse_noblanks_lane(xml, lane != 0);
        ASSERT_NE(doc, nullptr);
        LeptrisElement a = leptris_document_root(doc);
        ASSERT_NE(a, nullptr);
        EXPECT_EQ(children_of(a), "<b> T\"\n\"");
        LeptrisNodeRef b = nth_child(a, 0);
        ASSERT_NE(b, nullptr);
        ASSERT_EQ(leptris_node_get_type(b), LEPTRIS_NODE_TYPE_ELEMENT);
        EXPECT_EQ(children_of((LeptrisElement)b), "T\"\n\"");
        leptris_document_free(doc);
    }
}

/* In the explicit xml:space="default" state a trailing blank run after
 * an element is kept only when a text node is the element's first
 * child (areBlanks' children[0] text rule); the default state takes
 * the same heuristic as unset. */
TEST(ParseNoblanks, DefaultHeuristicFirstChildText) {
    for (int lane = 0; lane < 2; lane++) {
        SCOPED_TRACE(lane ? "interleaved" : "classic");
        EXPECT_EQ(root_children_lane(
                      "<a xml:space=\"default\">t<c/>\n</a>", lane != 0),
                  "T\"t\" <c> T\"\n\"");
        EXPECT_EQ(root_children_lane(
                      "<a xml:space=\"default\"><b/>t<c/>\n</a>",
                      lane != 0),
                  "<b> T\"t\" <c>");
    }
}

/* Invalid xml:space values are ignored (libxml2 warns and leaves the
 * inherited state untouched): the value must match exactly. */
TEST(ParseNoblanks, InvalidXmlSpaceValueIgnored) {
    for (int lane = 0; lane < 2; lane++) {
        SCOPED_TRACE(lane ? "interleaved" : "classic");
        EXPECT_EQ(root_children_lane(
                      "<a xml:space=\"bogus\">\n <b/>\n</a>", lane != 0),
                  "<b>");
        EXPECT_EQ(root_children_lane(
                      "<a xml:space=\"preserve \">\n <b>x</b>\n</a>",
                      lane != 0),
                  "<b>");
    }
}

/* Attribute-value normalization expands character references before
 * the value is compared: xml:space="pre&#115;erve" is preserve. */
TEST(ParseNoblanks, PreserveValueWithCharacterReference) {
    for (int lane = 0; lane < 2; lane++) {
        SCOPED_TRACE(lane ? "interleaved" : "classic");
        EXPECT_EQ(root_children_lane(
                      "<a xml:space=\"pre&#115;erve\">\n <b>x</b>\n</a>",
                      lane != 0),
                  "T\"\n \" <b> T\"\n\"");
    }
}

/* A preserve child keeps its blanks while its element-only parent
 * still drops the indentation around it; RECOVER takes the same
 * classic-lane path. */
TEST(ParseNoblanks, PreserveChildKeepsBlanksWhileParentDrops) {
    const char* xml =
        "<r>\n<a xml:space=\"preserve\">t\n<b/>\n</a>\n</r>";
    for (int lane = 0; lane < 2; lane++) {
        SCOPED_TRACE(lane ? "interleaved" : "classic");
        LeptrisDocument doc = parse_noblanks_lane(xml, lane != 0);
        ASSERT_NE(doc, nullptr);
        LeptrisElement r = leptris_document_root(doc);
        ASSERT_NE(r, nullptr);
        EXPECT_EQ(children_of(r), "<a>");
        LeptrisNodeRef a = nth_child(r, 0);
        ASSERT_NE(a, nullptr);
        ASSERT_EQ(leptris_node_get_type(a), LEPTRIS_NODE_TYPE_ELEMENT);
        EXPECT_EQ(children_of((LeptrisElement)a), "T\"t\n\" <b> T\"\n\"");
        leptris_document_free(doc);
    }
    LeptrisDocument doc = leptris_parse_string_flags(
        xml, std::strlen(xml),
        (LeptrisParseFlags)(LEPTRIS_PARSE_DROP_WS_TEXT |
                            LEPTRIS_PARSE_RECOVER),
        nullptr);
    ASSERT_NE(doc, nullptr);
    LeptrisElement r = leptris_document_root(doc);
    ASSERT_NE(r, nullptr);
    LeptrisNodeRef a = nth_child(r, 0);
    ASSERT_NE(a, nullptr);
    ASSERT_EQ(leptris_node_get_type(a), LEPTRIS_NODE_TYPE_ELEMENT);
    EXPECT_EQ(children_of((LeptrisElement)a), "T\"t\n\" <b> T\"\n\"");
    leptris_document_free(doc);
}
