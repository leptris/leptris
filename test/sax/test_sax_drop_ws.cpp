// test/sax/test_sax_drop_ws.cpp — leptris#2593/#2605.
//
// SAX feed parity with the DOM LEPTRIS_PARSE_DROP_WS_TEXT
// classification (the same areBlanks per-element rule the DOM lanes
// implement, #2511):
//
//   - Character-reference whitespace is character data. The raw run
//     `&#32;` is not a literal blank run, so the DOM attaches a text
//     node; the SAX feed honours the same signal (the raw run contains
//     '&').
//   - An empty CDATA section is a child. The DOM keeps an empty CDATA
//     node (so the blanks around it are dropped); the SAX feed emits
//     cdata("") for it under DROP_WS_TEXT, and classifies the
//     surrounding blank runs exactly as the DOM parse does.
//   - xml:space="preserve" / "default" (#2591): the element stack
//     carries the same libxml2 space state as the DOM parse (inherited,
//     child override, exact decoded values); preserve keeps blank runs
//     even in a childless element, default keeps the element-content
//     heuristic.
//   - #2605: no sticky mixed-content state. A blank run survives only
//     under preserve, as a childless element's closing content, after
//     a text node last kept child, or when the first kept child is a
//     text node (CDATA/comments are not text; dropped blanks are not
//     children). `<a><b/>x<c/>\n</a>` drops the trailing "\n".
//
// The classification is opt-in through the existing flags slot:
// LEPTRIS_PARSE_DROP_WS_TEXT passed to
// leptris_sax_parser_set_skip_flags / leptris_pull_new_flags /
// leptris_sax_recorder_new_flags. Without the flag the SAX event
// stream is unchanged.

#include <gtest/gtest.h>

#include "leptris.h"
#include "leptris/sax/sax.h"

#include <algorithm>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>

namespace {

struct Ev {
    char kind;          // S/E element, T text, D cdata, C comment, P PI, X error
    std::string name;   // element / PI target
    std::string text;   // text / cdata / comment / PI data
};

static bool operator==(const Ev& a, const Ev& b) {
    return a.kind == b.kind && a.name == b.name && a.text == b.text;
}

static std::string escape_text(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); i++) {
        char c = s[i];
        switch (c) {
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default: out += c; break;
        }
    }
    return out;
}

static std::string render(const std::vector<Ev>& evs) {
    std::string out;
    for (size_t i = 0; i < evs.size(); i++) {
        const Ev& e = evs[i];
        out += e.kind;
        out += ':';
        if (e.kind == 'S' || e.kind == 'E') {
            out += e.name;
        } else if (e.kind == 'P') {
            out += e.name;
            out += '|';
            out += escape_text(e.text);
        } else {
            out += escape_text(e.text);
        }
        out += '\n';
    }
    return out;
}

/* SAX captures merge adjacent characters() callbacks: the SAX
 * contract splits a text node freely across chunks, while the DOM
 * holds one text node per raw run. */
static void cap_push(std::vector<Ev>* ev, char kind, const std::string& name,
                     const std::string& text) {
    if (kind == 'T' && !ev->empty() && ev->back().kind == 'T') {
        ev->back().text += text;
        return;
    }
    ev->push_back(Ev{kind, name, text});
}

struct Cap {
    std::vector<Ev> ev;
    int errors = 0;
};

static void on_start_document(void*) {}
static void on_end_document(void*) {}
static void on_start_element(void* ud, const char* name, const char**) {
    Cap* c = static_cast<Cap*>(ud);
    cap_push(&c->ev, 'S', name ? name : "", "");
}
static void on_end_element(void* ud, const char* name) {
    Cap* c = static_cast<Cap*>(ud);
    cap_push(&c->ev, 'E', name ? name : "", "");
}
static void on_characters(void* ud, const char* text, size_t len) {
    Cap* c = static_cast<Cap*>(ud);
    cap_push(&c->ev, 'T', "", std::string(text ? text : "", len));
}
static void on_comment(void* ud, const char* text) {
    Cap* c = static_cast<Cap*>(ud);
    cap_push(&c->ev, 'C', "", text ? text : "");
}
static void on_cdata(void* ud, const char* text) {
    Cap* c = static_cast<Cap*>(ud);
    cap_push(&c->ev, 'D', "", text ? text : "");
}
static void on_pi(void* ud, const char* target, const char* data) {
    Cap* c = static_cast<Cap*>(ud);
    cap_push(&c->ev, 'P', target ? target : "", data ? data : "");
}
static void on_error(void* ud, const char* msg, int, int) {
    Cap* c = static_cast<Cap*>(ud);
    c->errors++;
    cap_push(&c->ev, 'X', "", msg ? msg : "");
}

static LeptrisSAXHandler make_handler() {
    LeptrisSAXHandler h;
    std::memset(&h, 0, sizeof h);
    h.start_document = on_start_document;
    h.end_document = on_end_document;
    h.start_element = on_start_element;
    h.end_element = on_end_element;
    h.characters = on_characters;
    h.comment = on_comment;
    h.cdata = on_cdata;
    h.processing_instruction = on_pi;
    h.error = on_error;
    return h;
}

/* ---- DOM DROP_WS_TEXT reference event stream ---- */

static void dom_walk(LeptrisNodeRef n, std::vector<Ev>* out) {
    switch (leptris_node_get_type(n)) {
        case LEPTRIS_NODE_TYPE_ELEMENT: {
            const char* name = leptris_element_name((LeptrisElement)n);
            cap_push(out, 'S', name ? name : "", "");
            for (LeptrisNodeRef c = leptris_node_first_child(n); c;
                 c = leptris_node_next_sibling(c))
                dom_walk(c, out);
            cap_push(out, 'E', name ? name : "", "");
            break;
        }
        case LEPTRIS_NODE_TYPE_TEXT: {
            const char* t = leptris_text_node_get_content(n);
            cap_push(out, 'T', "", t ? t : "");
            break;
        }
        case LEPTRIS_NODE_TYPE_CDATA: {
            const char* t = leptris_cdata_node_get_content(n);
            cap_push(out, 'D', "", t ? t : "");
            break;
        }
        case LEPTRIS_NODE_TYPE_COMMENT: {
            const char* t = leptris_comment_node_get_content(n);
            cap_push(out, 'C', "", t ? t : "");
            break;
        }
        case LEPTRIS_NODE_TYPE_PI: {
            const char* target = leptris_pi_node_get_target(n);
            const char* data = leptris_pi_node_get_data(n);
            cap_push(out, 'P', target ? target : "", data ? data : "");
            break;
        }
        default:
            cap_push(out, '?', "", "");
            break;
    }
}

static std::vector<Ev> dom_events(const std::string& xml) {
    std::vector<Ev> out;
    LeptrisDocument doc = leptris_parse_string_flags(
        xml.data(), xml.size(), LEPTRIS_PARSE_DROP_WS_TEXT, nullptr);
    if (!doc) {
        cap_push(&out, 'X', "", "DOM parse failed");
        return out;
    }
    LeptrisElement root = leptris_document_root(doc);
    if (!root) {
        cap_push(&out, 'X', "", "DOM has no root");
    } else {
        dom_walk(leptris_element_as_node(root), &out);
    }
    leptris_document_free(doc);
    return out;
}

/* ---- SAX callback transport ---- */

static std::vector<Ev> run_callback(const std::string& xml, unsigned flags,
                                    int one_shot, size_t chunk) {
    Cap cap;
    LeptrisSAXHandler h = make_handler();
    LeptrisSAXParser* p = leptris_sax_parser_create(&h, &cap);
    EXPECT_NE(p, nullptr);
    if (!p) return cap.ev;
    if (flags) leptris_sax_parser_set_skip_flags(p, flags);
    if (one_shot) leptris_sax_parser_set_one_shot(p, 1);
    int rc = 0;
    if (chunk == 0 || xml.empty()) {
        rc = leptris_sax_parser_feed(p, xml.data(), xml.size(), 1);
    } else {
        size_t off = 0;
        while (off < xml.size()) {
            size_t n = std::min(chunk, xml.size() - off);
            rc = leptris_sax_parser_feed(p, xml.data() + off, n,
                                         (off + n >= xml.size()) ? 1 : 0);
            if (rc != 0) break;
            off += n;
        }
    }
    leptris_sax_parser_free(p);
    EXPECT_EQ(rc, 0) << "parse rc for: " << xml;
    EXPECT_EQ(cap.errors, 0) << "parse errors for: " << xml;
    return cap.ev;
}

/* ---- SAX pull transport ---- */

static std::vector<Ev> run_pull(const std::string& xml, unsigned flags) {
    std::vector<Ev> out;
    LeptrisPullParser p = leptris_pull_new_flags(xml.data(), xml.size(), flags);
    EXPECT_NE(p, nullptr);
    if (!p) return out;
    const LeptrisPullEvent* e;
    while ((e = leptris_pull_next(p)) != nullptr) {
        switch (e->type) {
            case LEPTRIS_PULL_START_ELEMENT:
                cap_push(&out, 'S', e->name ? e->name : "", "");
                break;
            case LEPTRIS_PULL_END_ELEMENT:
                cap_push(&out, 'E', e->name ? e->name : "", "");
                break;
            case LEPTRIS_PULL_TEXT:
                cap_push(&out, 'T', "",
                         std::string(e->text ? e->text : "", e->text_len));
                break;
            case LEPTRIS_PULL_COMMENT:
                cap_push(&out, 'C', "", e->text ? e->text : "");
                break;
            case LEPTRIS_PULL_CDATA:
                cap_push(&out, 'D', "",
                         std::string(e->text ? e->text : "", e->text_len));
                break;
            case LEPTRIS_PULL_PI:
                cap_push(&out, 'P', e->name ? e->name : "",
                         e->text ? e->text : "");
                break;
            case LEPTRIS_PULL_ERROR:
                cap_push(&out, 'X', "", e->text ? e->text : "");
                break;
            default:
                break;
        }
    }
    leptris_pull_free(p);
    return out;
}

/* ---- SAX recorder transport ---- */

static void recorder_drain(LeptrisSaxRecorder rec, std::vector<Ev>* out) {
    size_t count = 0, alen = 0;
    const LeptrisSaxEventRecord* recs =
        leptris_sax_recorder_records(rec, &count);
    const char* arena = leptris_sax_recorder_arena(rec, &alen);
    auto view = [&](uint32_t off, uint32_t len) {
        if (len == 0 || !arena) return std::string();
        return std::string(arena + off, len);
    };
    for (size_t i = 0; i < count; i++) {
        const LeptrisSaxEventRecord& r = recs[i];
        switch (r.kind) {
            case LEPTRIS_SAX_EVENT_START_ELEMENT:
                cap_push(out, 'S', view(r.name_off, r.name_len), "");
                break;
            case LEPTRIS_SAX_EVENT_END_ELEMENT:
                cap_push(out, 'E', view(r.name_off, r.name_len), "");
                break;
            case LEPTRIS_SAX_EVENT_CHARACTERS:
                cap_push(out, 'T', "", view(r.text_off, r.text_len));
                break;
            case LEPTRIS_SAX_EVENT_COMMENT:
                cap_push(out, 'C', "", view(r.text_off, r.text_len));
                break;
            case LEPTRIS_SAX_EVENT_CDATA:
                cap_push(out, 'D', "", view(r.text_off, r.text_len));
                break;
            case LEPTRIS_SAX_EVENT_PI:
                cap_push(out, 'P', view(r.name_off, r.name_len),
                         view(r.text_off, r.text_len));
                break;
            case LEPTRIS_SAX_EVENT_ERROR:
                cap_push(out, 'X', "", view(r.text_off, r.text_len));
                break;
            default:
                break;
        }
    }
}

static std::vector<Ev> run_recorder(const std::string& xml, unsigned flags,
                                    size_t chunk) {
    std::vector<Ev> out;
    LeptrisSaxRecorder rec = leptris_sax_recorder_new_flags(flags);
    EXPECT_NE(rec, nullptr);
    if (!rec) return out;
    int rc = 0;
    if (chunk == 0 || xml.empty()) {
        rc = leptris_sax_recorder_feed(rec, xml.data(), xml.size(), 1);
        recorder_drain(rec, &out);
    } else {
        size_t off = 0;
        while (off < xml.size()) {
            size_t n = std::min(chunk, xml.size() - off);
            rc = leptris_sax_recorder_feed(rec, xml.data() + off, n,
                                           (off + n >= xml.size()) ? 1 : 0);
            recorder_drain(rec, &out);
            if (rc != 0) break;
            off += n;
        }
    }
    leptris_sax_recorder_free(rec);
    EXPECT_EQ(rc, 0) << "recorder rc for: " << xml;
    return out;
}

/* Assert DOM DROP_WS_TEXT parity across every SAX transport. */
static void expect_parity(const std::string& xml,
                          std::initializer_list<Ev> expected = {}) {
    std::string want;
    if (expected.size() > 0) {
        std::vector<Ev> exp(expected);
        EXPECT_EQ(render(dom_events(xml)), render(exp))
            << "DOM DROP_WS_TEXT baseline mismatch for: " << xml;
        want = render(exp);
    } else {
        std::vector<Ev> dom = dom_events(xml);
        ASSERT_FALSE(dom.empty()) << "DOM parse failed for: " << xml;
        want = render(dom);
    }
    EXPECT_EQ(render(run_callback(xml, LEPTRIS_PARSE_DROP_WS_TEXT, 0, 0)), want)
        << "callback whole: " << xml;
    EXPECT_EQ(render(run_callback(xml, LEPTRIS_PARSE_DROP_WS_TEXT, 1, 0)), want)
        << "callback one-shot: " << xml;
    for (size_t cs = 1; cs <= 9; cs++) {
        EXPECT_EQ(render(run_callback(xml, LEPTRIS_PARSE_DROP_WS_TEXT, 0, cs)),
                  want)
            << "callback chunk=" << cs << ": " << xml;
    }
    EXPECT_EQ(render(run_pull(xml, LEPTRIS_PARSE_DROP_WS_TEXT)), want)
        << "pull: " << xml;
    EXPECT_EQ(render(run_recorder(xml, LEPTRIS_PARSE_DROP_WS_TEXT, 0)), want)
        << "recorder whole: " << xml;
    EXPECT_EQ(render(run_recorder(xml, LEPTRIS_PARSE_DROP_WS_TEXT, 3)), want)
        << "recorder chunk=3: " << xml;
}

// ---------------------------------------------------------------------------
// The two #2593 shapes, pinned explicitly.
// ---------------------------------------------------------------------------

TEST(DropWsSax, CharacterRefWhitespaceSurvives) {
    /* The character reference is not a literal blank run: it attaches a
     * text node, so the reference run is character data and survives. */
    expect_parity("<a><b/>&#32;<c/></a>",
                  {{'S', "a", ""},
                   {'S', "b", ""},
                   {'E', "b", ""},
                   {'T', "", " "},
                   {'S', "c", ""},
                   {'E', "c", ""},
                   {'E', "a", ""}});
}

TEST(DropWsSax, ComposesWithDoorASkipFlags) {
    /* The Ruby binding forwards stream_flags as a mask alongside the
     * Door A skip bits; DROP_WS_TEXT must compose with them. */
    const unsigned flags = LEPTRIS_PARSE_DROP_WS_TEXT |
                           LEPTRIS_PARSE_SKIP_DUP_DETECTION |
                           LEPTRIS_PARSE_SKIP_SOURCE_POSITIONS;
    const char* shapes[] = {
        "<a><b/>&#32;<c/></a>",
        "<a>\n<![CDATA[]]>\n</a>",
    };
    for (const char* xml : shapes) {
        std::string want = render(dom_events(xml));
        EXPECT_EQ(render(run_callback(xml, flags, 0, 0)), want) << xml;
        EXPECT_EQ(render(run_callback(xml, flags, 0, 1)), want) << xml;
        EXPECT_EQ(render(run_callback(xml, flags, 0, 2)), want) << xml;
        EXPECT_EQ(render(run_pull(xml, flags)), want) << xml;
        EXPECT_EQ(render(run_recorder(xml, flags, 0)), want) << xml;
    }
}

TEST(DropWsSax, EmptyCdataEventAndDroppedSurroundingBlanks) {
    /* The empty CDATA section is a child: it emits cdata("") and both
     * surrounding newlines are dropped. */
    expect_parity("<a>\n<![CDATA[]]>\n</a>",
                  {{'S', "a", ""},
                   {'D', "", ""},
                   {'E', "a", ""}});
}

// ---------------------------------------------------------------------------
// #2605: libxml2 areBlanks heuristic rows — no sticky mixed-content state.
// ---------------------------------------------------------------------------

TEST(DropWsSax, AreBlanksHeuristicIssueRows) {
    /* `<a><b/>x<c/>\n</a>`: the trailing run is dropped (the last kept
     * child is <c>, the first kept child is <b>, both elements). */
    expect_parity("<a><b/>x<c/>\n</a>",
                  {{'S', "a", ""},
                   {'S', "b", ""},
                   {'E', "b", ""},
                   {'T', "", "x"},
                   {'S', "c", ""},
                   {'E', "c", ""},
                   {'E', "a", ""}});
    expect_parity("<a><b/>x<c>y</c>\n</a>",
                  {{'S', "a", ""},
                   {'S', "b", ""},
                   {'E', "b", ""},
                   {'T', "", "x"},
                   {'S', "c", ""},
                   {'T', "", "y"},
                   {'E', "c", ""},
                   {'E', "a", ""}});
    expect_parity("<a><b/>x<!--c-->\n</a>",
                  {{'S', "a", ""},
                   {'S', "b", ""},
                   {'E', "b", ""},
                   {'T', "", "x"},
                   {'C', "", "c"},
                   {'E', "a", ""}});
    expect_parity("<a><b/>x<c/>\n<d/>\n</a>",
                  {{'S', "a", ""},
                   {'S', "b", ""},
                   {'E', "b", ""},
                   {'T', "", "x"},
                   {'S', "c", ""},
                   {'E', "c", ""},
                   {'S', "d", ""},
                   {'E', "d", ""},
                   {'E', "a", ""}});
    /* Kept rows: first kept child text, last kept child text, only
     * content before the end tag. */
    expect_parity("<a>x<b/>\n<c/>\n</a>",
                  {{'S', "a", ""},
                   {'T', "", "x"},
                   {'S', "b", ""},
                   {'E', "b", ""},
                   {'T', "", "\n"},
                   {'S', "c", ""},
                   {'E', "c", ""},
                   {'T', "", "\n"},
                   {'E', "a", ""}});
    expect_parity("<a><b/>x\n</a>",
                  {{'S', "a", ""},
                   {'S', "b", ""},
                   {'E', "b", ""},
                   {'T', "", "x\n"},
                   {'E', "a", ""}});
    expect_parity("<a>\n</a>",
                  {{'S', "a", ""},
                   {'T', "", "\n"},
                   {'E', "a", ""}});
    /* CDATA and comments never count as text; dropped blanks are not
     * children. */
    const char* shapes[] = {
        "<a><b/><![CDATA[x]]>\n</a>",
        "<a><![CDATA[x]]><b/>\n</a>",
        "<a><![CDATA[x]]>\n</a>",
        "<a><!--c--><b/>\n</a>",
        "<a><b/><!--c-->\n</a>",
        "<a>  <b/>\n</a>",
        "<a><?pi?><b/>\n</a>",
    };
    for (const char* xml : shapes) {
        SCOPED_TRACE(xml);
        expect_parity(xml);
    }
    /* xml:space="preserve" keeps the run; "default" restores the
     * heuristic. */
    expect_parity("<a xml:space=\"preserve\"><b/>x<c/>\n</a>",
                  {{'S', "a", ""},
                   {'S', "b", ""},
                   {'E', "b", ""},
                   {'T', "", "x"},
                   {'S', "c", ""},
                   {'E', "c", ""},
                   {'T', "", "\n"},
                   {'E', "a", ""}});
    expect_parity("<a xml:space=\"default\"><b/>x<c/>\n</a>",
                  {{'S', "a", ""},
                   {'S', "b", ""},
                   {'E', "b", ""},
                   {'T', "", "x"},
                   {'S', "c", ""},
                   {'E', "c", ""},
                   {'E', "a", ""}});
}

// ---------------------------------------------------------------------------
// Per-element classification table (mirrors the DOM #2511 rules).
// ---------------------------------------------------------------------------

TEST(DropWsSax, BlankRunsMatchDomClassification) {
    const char* shapes[] = {
        "<a>\n<b/>\n</a>",
        "<a>  <b/></a>",
        "<a>  </a>",
        "<a> </a>",
        "<a>\r\n</a>",
        "<a> \r</a>",
        "<a> \r\n </a>",
        "<a>x<b/>\n</a>",
        "<a><b/>x\n</a>",
        "<a>text  <![CDATA[x]]>  </a>",
        "<a><![CDATA[x]]>  </a>",
        "<a><![CDATA[x]]>  text</a>",
        "<a> <![CDATA[x]]> </a>",
        "<a> <![CDATA[]]> </a>",
        "<a>\n<![CDATA[]]>  </a>",
        "<a>  <![CDATA[]]></a>",
        "<a><![CDATA[]]>\n</a>",
        "<a><!--c-->  </a>",
        "<a>  <!--c--></a>",
        "<a><?pi?>  </a>",
        "<a>  <?pi?></a>",
        "<a><!--c-->x\n</a>",
        "<r>\n<a/>\n</r>",
    };
    for (const char* xml : shapes) {
        SCOPED_TRACE(xml);
        expect_parity(xml);
    }
}

TEST(DropWsSax, CharacterReferenceAndEntityRunsStayData) {
    const char* shapes[] = {
        "<a>&#32;</a>",
        "<a> &#32;</a>",
        "<a>&#32;\n</a>",
        "<a>\n&#32;\n</a>",
        "<a>&#32;&#32;</a>",
        "<a>&#13;</a>",
        "<a>b &amp; c\n</a>",
        "<a>&amp;  <b/></a>",
        "<a>&#32;<![CDATA[]]>&#32;</a>",
        "<a>\n<b/>&#32;\n</a>",
        "<a><b/>\n&#32;\n</a>",
    };
    for (const char* xml : shapes) {
        SCOPED_TRACE(xml);
        expect_parity(xml);
    }
}

TEST(DropWsSax, NestedMixedContentPerElement) {
    expect_parity("<r>\n<a>t\n<b/>\n</a>\n</r>",
                  {{'S', "r", ""},
                   {'S', "a", ""},
                   {'T', "", "t\n"},
                   {'S', "b", ""},
                   {'E', "b", ""},
                   {'T', "", "\n"},
                   {'E', "a", ""},
                   {'E', "r", ""}});
}

TEST(DropWsSax, TokenCombinationParity) {
    /* Every ordered pair of representative content tokens inside one
     * element must match the DOM DROP_WS_TEXT event stream across all
     * SAX transports (including 1-byte chunks, which split CRLF pairs,
     * character references and CDATA terminators). */
    const char* tokens[] = {
        " ", "\t", "\n", "\r\n", "x", "y z",
        "&#32;", "&#10;", "&amp;",
        "<b/>", "<b>t</b>",
        "<![CDATA[]]>", "<![CDATA[y]]>",
        "<!--c-->", "<?pi?>",
    };
    const size_t n = sizeof(tokens) / sizeof(tokens[0]);
    for (size_t i = 0; i < n; i++) {
        for (size_t j = 0; j < n; j++) {
            std::string xml = std::string("<a>") + tokens[i] + tokens[j] +
                              "</a>";
            SCOPED_TRACE(xml);
            expect_parity(xml);
        }
    }
    /* A few three-token shapes exercising mixed/CDATA/blank chains. */
    const char* triples[] = {
        "<a><b/>&#32;<c/></a>",
        "<a> \n<![CDATA[]]>\n </a>",
        "<a>&#32; <![CDATA[]]> &#32;</a>",
        "<a>x <![CDATA[]]> y</a>",
        "<a><![CDATA[]]>&#32;</a>",
        "<a>&#32;<![CDATA[]]></a>",
    };
    for (const char* xml : triples) {
        SCOPED_TRACE(xml);
        expect_parity(xml);
    }
}

// ---------------------------------------------------------------------------
// xml:space="preserve" / "default" (#2591 parity on the SAX feed).
// ---------------------------------------------------------------------------

TEST(DropWsSax, XmlSpacePreserveIssueRepro) {
    /* SAX recorder with DROP_WS_TEXT must deliver the preserved blanks
     * around <b>, matching the DOM areBlanks result. */
    expect_parity("<a xml:space=\"preserve\">\n  <b>x</b>\n</a>",
                  {{'S', "a", ""},
                   {'T', "", "\n  "},
                   {'S', "b", ""},
                   {'T', "", "x"},
                   {'E', "b", ""},
                   {'T', "", "\n"},
                   {'E', "a", ""}});
}

TEST(DropWsSax, XmlSpacePreserveWithSelfClosingAndChildren) {
    expect_parity("<a xml:space=\"preserve\">  <b/>  </a>",
                  {{'S', "a", ""},
                   {'T', "", "  "},
                   {'S', "b", ""},
                   {'E', "b", ""},
                   {'T', "", "  "},
                   {'E', "a", ""}});
    const char* shapes[] = {
        "<a xml:space=\"preserve\"><b/>  </a>",
        "<a xml:space=\"preserve\">  </a>",
        "<a xml:space=\"preserve\">  <b>  </b>  </a>",
        "<a xml:space=\"preserve\"><b/>\n<c/>\n</a>",
        "<a xml:space=\"preserve\">\n<b>x</b>\n</a>",
        "<a xml:space=\"preserve\"/>",
        "<a xml:space=\"preserve\"><b xml:space=\"preserve\"/>  </a>",
        "<a xml:space=\"preserve\"><!--c-->  </a>",
        "<a xml:space=\"preserve\">\n<![CDATA[]]>\n</a>",
        "<a xml:space=\"preserve\">\r\n<b/>\n</a>",
        "<a xml:space=\"preserve\"> \r\n </a>",
        "<a xml:space=\"default\"><b xml:space=\"preserve\"/>  </a>",
    };
    for (const char* xml : shapes) {
        SCOPED_TRACE(xml);
        expect_parity(xml);
    }
}

TEST(DropWsSax, XmlSpaceNestedOverrideAndInheritance) {
    /* A child inherits the parent's state; its own xml:space overrides.
     * A child of a text-bearing parent starts on the heuristic. */
    expect_parity(
        "<a xml:space=\"preserve\"><b xml:space=\"default\"><c/>  </b>  </a>",
        {{'S', "a", ""},
         {'S', "b", ""},
         {'S', "c", ""},
         {'E', "c", ""},
         {'E', "b", ""},
         {'T', "", "  "},
         {'E', "a", ""}});
    const char* shapes[] = {
        "<a xml:space=\"preserve\"><b xml:space=\"default\"><c/>  </b>  </a>",
        "<a xml:space=\"default\"><b xml:space=\"preserve\">  <c/>  </b>  </a>",
        "<a xml:space=\"preserve\"><b>  <c/>  </b>  </a>",
        "<a xml:space=\"default\"><b><c/>  </b>  </a>",
        "<a xml:space=\"preserve\"><b xml:space=\"default\">  </b>  </a>",
        "<a xml:space=\"preserve\"><b>  <c/>  </b>  </a>",
        "<a xml:space=\"preserve\"><b xml:space=\"default\"><c>  </c>  </b></a>",
        "<a xml:space=\"default\"><b xml:space=\"preserve\"><c>  </c>  </b></a>",
    };
    for (const char* xml : shapes) {
        SCOPED_TRACE(xml);
        expect_parity(xml);
    }
}

TEST(DropWsSax, XmlSpacePreserveCharacterReferences) {
    const char* shapes[] = {
        "<a xml:space=\"preserve\">&#32;<b/>  </a>",
        "<a xml:space=\"preserve\">&#32;  </a>",
        "<a xml:space=\"preserve\">\n&#32;\n</a>",
        "<a xml:space=\"preserve\">&#13;<b/>  </a>",
        /* Character references in the attribute value decode before
         * the exact "preserve"/"default" comparison. */
        "<a xml:space=\"pre&#115;erve\">  <b/>  </a>",
        "<a xml:space=\"&#112;reserve\"><b/>  </a>",
        "<a xml:space=\"default\">&#32;<b/>  </a>",
    };
    for (const char* xml : shapes) {
        SCOPED_TRACE(xml);
        expect_parity(xml);
    }
}

TEST(DropWsSax, XmlSpaceInvalidValueInherits) {
    const char* shapes[] = {
        "<a xml:space=\"preserve\"><b xml:space=\"bogus\"><c/>  </b></a>",
        "<a xml:space=\"default\"><b xml:space=\"bogus\"><c/>  </b></a>",
        "<a xml:space=\"bogus\">  <b/>  </a>",
        "<a xml:space=\"preserve\"><b xml:space=\"Preserve\"><c/>  </b></a>",
        "<a xml:space=\"default\"><b xml:space=\"Preserve\"><c/>  </b></a>",
        "<a xml:space=\"default\"><b xml:space=\"preserve&#x20;\"><c/>  </b></a>",
        "<a xml:space=\"default\"><b xml:space=\"  preserve\"><c/>  </b></a>",
    };
    for (const char* xml : shapes) {
        SCOPED_TRACE(xml);
        expect_parity(xml);
    }
}

TEST(DropWsSax, XmlSpaceDefaultHeuristicAndFirstChildRule) {
    expect_parity("<a xml:space=\"default\">\n  <b/>\n</a>",
                  {{'S', "a", ""},
                   {'S', "b", ""},
                   {'E', "b", ""},
                   {'E', "a", ""}});
    const char* shapes[] = {
        "<a xml:space=\"default\">\n  <b/>\n</a>",
        "<a xml:space=\"default\">x<b/>  </a>",
        "<a xml:space=\"default\"><b/>x<c/>  </a>",
        "<a xml:space=\"default\"><b/>  </a>",
        "<a xml:space=\"default\">  </a>",
        "<a xml:space=\"default\">  <b/></a>",
        "<a xml:space=\"default\"><!--c-->x<b/>  </a>",
        "<a xml:space=\"default\">x<!--c--><b/>  </a>",
        "<a xml:space=\"default\"><b/><![CDATA[]]>  </a>",
        "<a xml:space=\"default\">x</a>",
        "<a xml:space=\"default\"><!--c-->  </a>",
        "<a xml:space=\"default\"><![CDATA[x]]>  </a>",
        "<a xml:space=\"default\"><b/>\n&#32;\n</a>",
        "<a xml:space=\"default\">\r\n  <b/>\r\n</a>",
    };
    for (const char* xml : shapes) {
        SCOPED_TRACE(xml);
        expect_parity(xml);
    }
}

TEST(DropWsSax, XmlSpaceTokenCombinationParity) {
    /* Token pairs inside elements carrying every space state, across all
     * transports (chunk sizes 1..9 split CRLF pairs, character
     * references, attributes and CDATA terminators). */
    const char* tokens[] = {
        " ", "\n", "\r\n", "x", "&#32;", "&amp;",
        "<b/>", "<b>  </b>",
        "<b xml:space=\"preserve\">  </b>",
        "<b xml:space=\"default\">  </b>",
        "<![CDATA[]]>", "<![CDATA[y]]>", "<!--c-->", "<?pi?>",
    };
    const char* wrappers[] = {
        "<a xml:space=\"preserve\">",
        "<a xml:space=\"default\">",
        "<a>",
    };
    const size_t nt = sizeof(tokens) / sizeof(tokens[0]);
    const size_t nw = sizeof(wrappers) / sizeof(wrappers[0]);
    for (size_t w = 0; w < nw; w++) {
        for (size_t i = 0; i < nt; i++) {
            for (size_t j = 0; j < nt; j++) {
                std::string xml = std::string(wrappers[w]) + tokens[i] +
                                  tokens[j] + "</a>";
                SCOPED_TRACE(xml);
                expect_parity(xml);
            }
        }
    }
}

TEST(DropWsSax, XmlSpaceParentStateInheritedByChild) {
    /* A child inherits the parent's space state; a parent that has
     * carried text leaves the child on the element-content heuristic
     * (there is no sticky mixed-content state to reset, #2605). */
    const char* shapes[] = {
        "<a>t<b>  <c/></b>  </a>",
        "<a>t<b><c/>  </b>  </a>",
        "<a>t<b xml:space=\"preserve\">  <c/></b>  </a>",
        "<a>t<b>  </b>  </a>",
        "<a>t<b xml:space=\"preserve\">  </b>  </a>",
    };
    for (const char* xml : shapes) {
        SCOPED_TRACE(xml);
        expect_parity(xml);
    }
}

// ---------------------------------------------------------------------------
// Opt-in: without DROP_WS_TEXT the SAX event stream is unchanged.
// ---------------------------------------------------------------------------

TEST(DropWsSax, WithoutFlagStreamIsUnchanged) {
    const unsigned skip_only = LEPTRIS_PARSE_SKIP_DUP_DETECTION |
                               LEPTRIS_PARSE_SKIP_SOURCE_POSITIONS;

    /* Empty CDATA produces no event; the blanks stay. */
    const std::string cdata_doc = "<a>\n<![CDATA[]]>\n</a>";
    std::vector<Ev> cdata_want = {
        {'S', "a", ""}, {'T', "", "\n\n"}, {'E', "a", ""}};
    EXPECT_EQ(render(run_callback(cdata_doc, 0, 0, 0)),
              render(cdata_want));
    EXPECT_EQ(render(run_callback(cdata_doc, 0, 1, 0)),
              render(cdata_want));
    for (size_t cs = 1; cs <= 9; cs++)
        EXPECT_EQ(render(run_callback(cdata_doc, 0, 0, cs)),
                  render(cdata_want))
            << "chunk=" << cs;
    EXPECT_EQ(render(run_pull(cdata_doc, 0)), render(cdata_want));
    EXPECT_EQ(render(run_recorder(cdata_doc, 0, 0)), render(cdata_want));
    /* The Ruby binding's current stream_flags mask must not enable the
     * new classification. */
    EXPECT_EQ(render(run_callback(cdata_doc, skip_only, 0, 0)),
              render(cdata_want));
    EXPECT_EQ(render(run_callback(cdata_doc, skip_only, 0, 1)),
              render(cdata_want));
    EXPECT_EQ(render(run_pull(cdata_doc, skip_only)), render(cdata_want));

    /* The one-shot convenience wrapper (no flags channel) is unchanged. */
    {
        Cap cap;
        LeptrisSAXHandler h = make_handler();
        EXPECT_EQ(leptris_sax_parse(cdata_doc.data(), cdata_doc.size(), &h,
                                    &cap),
                  0);
        EXPECT_EQ(render(cap.ev), render(cdata_want));
    }

    /* Element-only blanks stay in the event stream without the flag. */
    const std::string ws_doc = "<a>\n<b/>\n</a>";
    std::vector<Ev> ws_want = {{'S', "a", ""},
                               {'T', "", "\n"},
                               {'S', "b", ""},
                               {'E', "b", ""},
                               {'T', "", "\n"},
                               {'E', "a", ""}};
    EXPECT_EQ(render(run_callback(ws_doc, 0, 0, 0)), render(ws_want));
    EXPECT_EQ(render(run_callback(ws_doc, skip_only, 0, 0)),
              render(ws_want));
    EXPECT_EQ(render(run_pull(ws_doc, 0)), render(ws_want));

    /* Character-reference text was already delivered before the flag. */
    const std::string ref_doc = "<a><b/>&#32;<c/></a>";
    std::vector<Ev> ref_want = {{'S', "a", ""},
                                {'S', "b", ""},
                                {'E', "b", ""},
                                {'T', "", " "},
                                {'S', "c", ""},
                                {'E', "c", ""},
                                {'E', "a", ""}};
    EXPECT_EQ(render(run_callback(ref_doc, 0, 0, 0)), render(ref_want));

    /* xml:space does not alter the event stream without the flag. */
    const std::string space_doc =
        "<a xml:space=\"default\">\n  <b/>\n</a>";
    std::vector<Ev> space_want = {{'S', "a", ""},
                                  {'T', "", "\n  "},
                                  {'S', "b", ""},
                                  {'E', "b", ""},
                                  {'T', "", "\n"},
                                  {'E', "a", ""}};
    EXPECT_EQ(render(run_callback(space_doc, 0, 0, 0)),
              render(space_want));
    EXPECT_EQ(render(run_callback(space_doc, 0, 0, 1)),
              render(space_want));
    EXPECT_EQ(render(run_callback(space_doc, skip_only, 0, 0)),
              render(space_want));
    EXPECT_EQ(render(run_pull(space_doc, 0)), render(space_want));
    EXPECT_EQ(render(run_recorder(space_doc, 0, 0)), render(space_want));
    const std::string preserve_doc =
        "<a xml:space=\"preserve\">\n  <b>x</b>\n</a>";
    std::vector<Ev> preserve_want = {{'S', "a", ""},
                                     {'T', "", "\n  "},
                                     {'S', "b", ""},
                                     {'T', "", "x"},
                                     {'E', "b", ""},
                                     {'T', "", "\n"},
                                     {'E', "a", ""}};
    EXPECT_EQ(render(run_callback(preserve_doc, 0, 0, 0)),
              render(preserve_want));
    EXPECT_EQ(render(run_callback(preserve_doc, skip_only, 0, 0)),
              render(preserve_want));
}

}  // namespace
