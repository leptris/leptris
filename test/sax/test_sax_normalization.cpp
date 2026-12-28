// test/sax/test_sax_normalization.cpp — SAX input normalization specs
// (leptris-ruby#801, engine side).
//
// Covers the XML 1.0 input-normalization gaps between the one-shot
// `leptris_sax_parse` lane and the chunked `create`/`feed` lane:
//   1. §2.11 line-end normalization (CRLF / lone CR -> LF) in
//      character data, CDATA, comments and PI data; character
//      references (&#13;) stay CR.
//   2. §3.3.3 attribute-value normalization: literal tab/LF/CR ->
//      space, CRLF -> ONE space; character references stay literal.
//   3. Non-ASCII (UTF-8 multibyte) element/attribute names on the
//      streaming feed, including a sequence split across chunks.
//   4. Internal DTD subsets (ATTLIST/ENTITY declarations) parsed
//      without error, with simple internal general entity expansion.
//   5. A leading UTF-8 BOM is skipped.
//
// Every case runs through the one-shot lane AND the chunked lane at
// awkward chunk sizes (1, 2, 3, ... bytes) so CRLF pairs and UTF-8
// sequences straddle feed boundaries.

#include <gtest/gtest.h>

#include "leptris.h"
#include "leptris/sax/sax.h"

#include <cstring>
#include <string>
#include <vector>

namespace {

struct Capture {
    std::vector<std::string> events;
    std::string text;
    std::string cdata;
    std::string comment;
    std::string pi_data;
    bool errored = false;
};

static void cap_start_document(void*) {}
static void cap_end_document(void*) {}
static void cap_start_element(void* ud, const char* name, const char** attrs) {
    Capture* c = static_cast<Capture*>(ud);
    std::string e = "S:";
    e += name ? name : "";
    if (attrs) {
        for (size_t i = 0; attrs[i]; i += 2) {
            e += " ";
            e += attrs[i];
            e += "=";
            e += attrs[i + 1] ? attrs[i + 1] : "";
            e += ";";
        }
    }
    c->events.push_back(e);
}
static void cap_end_element(void* ud, const char* name) {
    Capture* c = static_cast<Capture*>(ud);
    c->events.push_back(std::string("E:") + (name ? name : ""));
}
static void cap_characters(void* ud, const char* text, size_t len) {
    Capture* c = static_cast<Capture*>(ud);
    c->text.append(text ? text : "", len);
}
static void cap_comment(void* ud, const char* text) {
    Capture* c = static_cast<Capture*>(ud);
    c->comment += text ? text : "";
}
static void cap_cdata(void* ud, const char* text) {
    Capture* c = static_cast<Capture*>(ud);
    c->cdata += text ? text : "";
}
static void cap_pi(void* ud, const char*, const char* data) {
    Capture* c = static_cast<Capture*>(ud);
    c->pi_data += data ? data : "";
}
static void cap_error(void* ud, const char* msg, int, int) {
    Capture* c = static_cast<Capture*>(ud);
    c->errored = true;
    c->events.push_back(std::string("ERR:") + (msg ? msg : ""));
}

static LeptrisSAXHandler make_handler() {
    LeptrisSAXHandler h;
    std::memset(&h, 0, sizeof h);
    h.start_document = &cap_start_document;
    h.end_document = &cap_end_document;
    h.start_element = &cap_start_element;
    h.end_element = &cap_end_element;
    h.characters = &cap_characters;
    h.comment = &cap_comment;
    h.cdata = &cap_cdata;
    h.processing_instruction = &cap_pi;
    h.error = &cap_error;
    return h;
}

static Capture run_one_shot(const std::string& xml) {
    Capture c;
    LeptrisSAXHandler h = make_handler();
    int rc = leptris_sax_parse(xml.data(), xml.size(), &h, &c);
    EXPECT_EQ(rc, 0) << "one-shot parse failed: " << xml;
    return c;
}

/* one_shot == 1 lane (leptris_sax_parser_set_one_shot consumers:
 * recorders/pull). */
static Capture run_one_shot_flag(const std::string& xml) {
    Capture c;
    LeptrisSAXHandler h = make_handler();
    LeptrisSAXParser* p = leptris_sax_parser_create(&h, &c);
    EXPECT_NE(p, nullptr);
    leptris_sax_parser_set_one_shot(p, 1);
    int rc = leptris_sax_parser_feed(p, xml.data(), xml.size(), 1);
    leptris_sax_parser_free(p);
    EXPECT_EQ(rc, 0) << "one-shot-flag parse failed: " << xml;
    return c;
}

static Capture run_chunked(const std::string& xml, size_t chunk) {
    Capture c;
    LeptrisSAXHandler h = make_handler();
    LeptrisSAXParser* p = leptris_sax_parser_create(&h, &c);
    EXPECT_NE(p, nullptr);
    size_t total = xml.size();
    size_t off = 0;
    int rc = 0;
    if (total == 0) {
        rc = leptris_sax_parser_feed(p, "", 0, 1);
    } else {
        while (off < total) {
            size_t n = (total - off < chunk) ? (total - off) : chunk;
            int is_final = (off + n >= total) ? 1 : 0;
            rc = leptris_sax_parser_feed(p, xml.data() + off, n, is_final);
            if (rc != 0) break;
            off += n;
        }
    }
    leptris_sax_parser_free(p);
    EXPECT_EQ(rc, 0) << "chunked parse failed (chunk=" << chunk
                     << "): " << xml;
    return c;
}

/* All three transports: one-shot (one_shot == 2), one-shot flag
 * (one_shot == 1), and chunked feeds at sizes 1..9. */
template <typename Fn>
static void for_all_transports(const std::string& xml, Fn fn) {
    fn("one-shot", run_one_shot(xml));
    fn("one-shot-flag", run_one_shot_flag(xml));
    for (size_t chunk = 1; chunk <= 9; chunk++)
        fn("chunked-" + std::to_string(chunk), run_chunked(xml, chunk));
}

// ---------------------------------------------------------------------------
// 1. §2.11 line-end normalization
// ---------------------------------------------------------------------------

TEST(SaxNormalization, LineEndsCrlfToOneShot) {
    Capture c = run_one_shot("<r>a\r\nb</r>");
    EXPECT_EQ(c.text, "a\nb");
    EXPECT_FALSE(c.errored);
}

TEST(SaxNormalization, LineEndsLoneCrToOneShot) {
    Capture c = run_one_shot("<r>a\rb</r>");
    EXPECT_EQ(c.text, "a\nb");
    EXPECT_FALSE(c.errored);
}

TEST(SaxNormalization, CharacterRefCrPreservedOneShot) {
    /* Character references sit outside §2.11: &#13; is a CR. */
    Capture c = run_one_shot("<r>a&#13;b</r>");
    EXPECT_EQ(c.text, std::string("a\rb"));
    EXPECT_FALSE(c.errored);
}

TEST(SaxNormalization, LineEndsBothTransports) {
    for_all_transports("<r>a\r\nb</r>", [](const std::string& lane, const Capture& c) {
        EXPECT_EQ(c.text, "a\nb") << lane;
        EXPECT_FALSE(c.errored) << lane;
    });
    for_all_transports("<r>a\rb</r>", [](const std::string& lane, const Capture& c) {
        EXPECT_EQ(c.text, "a\nb") << lane;
        EXPECT_FALSE(c.errored) << lane;
    });
    for_all_transports("<r>a&#13;b</r>", [](const std::string& lane, const Capture& c) {
        EXPECT_EQ(c.text, std::string("a\rb")) << lane;
        EXPECT_FALSE(c.errored) << lane;
    });
}

TEST(SaxNormalization, LineEndsMixedWithRefsBothTransports) {
    /* a CRLF, &#13; stays CR, lone CR, a literal LF after a char-ref
     * CR (NOT part of a CRLF pair), and a CRLF at the end. */
    const std::string xml = "<r>x\r\ny&#13;z\rw&#10;\r\n&amp;\r\n</r>";
    const std::string expect = "x\ny\rz\nw\n\n&\n";
    for_all_transports(xml, [&](const std::string& lane, const Capture& c) {
        EXPECT_EQ(c.text, expect) << lane;
        EXPECT_FALSE(c.errored) << lane;
    });
}

TEST(SaxNormalization, LineEndsCdataCommentPiBothTransports) {
    const std::string xml =
        "<r><![CDATA[a\r\nb\rc]]><!--c\r\nd--><?pi e\r\nf?></r>";
    for_all_transports(xml, [](const std::string& lane, const Capture& c) {
        EXPECT_EQ(c.cdata, "a\nb\nc") << lane;
        EXPECT_EQ(c.comment, "c\nd") << lane;
        EXPECT_EQ(c.pi_data, "e\nf") << lane;
        EXPECT_FALSE(c.errored) << lane;
    });
}

TEST(SaxNormalization, LineEndsBeforeRootCommentAndPi) {
    for_all_transports("<?xml version=\"1.0\"?><!--p\r\nq--><?pi r\r\ns?><r/>",
                       [](const std::string& lane, const Capture& c) {
        EXPECT_EQ(c.comment, "p\nq") << lane;
        EXPECT_EQ(c.pi_data, "r\ns") << lane;
        EXPECT_FALSE(c.errored) << lane;
    });
}

// ---------------------------------------------------------------------------
// 2. §3.3.3 attribute-value normalization
// ---------------------------------------------------------------------------

TEST(SaxNormalization, AttributeWhitespaceOneShot) {
    /* literal LF/TAB/CRLF collapse to spaces; CRLF is ONE space. */
    Capture c = run_one_shot("<r a=\"x\ny\tz\r\nw\"/>");
    ASSERT_FALSE(c.events.empty());
    EXPECT_EQ(c.events[0], "S:r a=x y z w;");
    EXPECT_FALSE(c.errored);
}

TEST(SaxNormalization, AttributeCharRefsPreservedOneShot) {
    /* &#10; &#9; &#13; expand AFTER normalization: literal chars. */
    Capture c = run_one_shot("<r a=\"x&#10;y&#9;z&#13;w\"/>");
    ASSERT_FALSE(c.events.empty());
    EXPECT_EQ(c.events[0], "S:r a=x\ny\tz\rw;");
    EXPECT_FALSE(c.errored);
}

TEST(SaxNormalization, AttributeWhitespaceBothTransports) {
    for_all_transports("<r a=\"x\ny\tz\r\nw\"/>",
                       [](const std::string& lane, const Capture& c) {
        ASSERT_FALSE(c.events.empty()) << lane;
        EXPECT_EQ(c.events[0], "S:r a=x y z w;") << lane;
        EXPECT_FALSE(c.errored) << lane;
    });
    std::string mixed = std::string("<r a=\"x&#10;y&#9;z&#13;w\"/>");
    for_all_transports(mixed, [](const std::string& lane, const Capture& c) {
        ASSERT_FALSE(c.events.empty()) << lane;
        EXPECT_EQ(c.events[0], "S:r a=x\ny\tz\rw;") << lane;
        EXPECT_FALSE(c.errored) << lane;
    });
}

TEST(SaxNormalization, AttributeLoneCrAndCrlfBothTransports) {
    /* CRLF -> one space (not two), lone CR -> one space. */
    for_all_transports("<r a=\"1\r\n2\" b=\"3\r4\" c=\"5\t6\"/>",
                       [](const std::string& lane, const Capture& c) {
        ASSERT_FALSE(c.events.empty()) << lane;
        EXPECT_EQ(c.events[0], "S:r a=1 2; b=3 4; c=5 6;") << lane;
        EXPECT_FALSE(c.errored) << lane;
    });
}

// ---------------------------------------------------------------------------
// 3. Non-ASCII names on the streaming transport
// ---------------------------------------------------------------------------

TEST(SaxNormalization, NonAsciiElementNameBothTransports) {
    for_all_transports("<入力/>", [](const std::string& lane, const Capture& c) {
        ASSERT_GE(c.events.size(), 2u) << lane;
        EXPECT_EQ(c.events[0], "S:入力") << lane;
        EXPECT_EQ(c.events[1], "E:入力") << lane;
        EXPECT_FALSE(c.errored) << lane;
    });
}

TEST(SaxNormalization, NonAsciiElementContentAndAttrNames) {
    for_all_transports("<入力 属性=\"値\"><子/></入力>",
                       [](const std::string& lane, const Capture& c) {
        ASSERT_GE(c.events.size(), 4u) << lane;
        EXPECT_EQ(c.events[0], "S:入力 属性=値;") << lane;
        EXPECT_EQ(c.events[1], "S:子") << lane;
        EXPECT_EQ(c.events[2], "E:子") << lane;
        EXPECT_EQ(c.events[3], "E:入力") << lane;
        EXPECT_FALSE(c.errored) << lane;
    });
}

// ---------------------------------------------------------------------------
// 4. Internal DTD subsets
// ---------------------------------------------------------------------------

TEST(SaxNormalization, InternalSubsetAttlistBothTransports) {
    const std::string xml =
        "<!DOCTYPE doc [<!ATTLIST e9 attr CDATA \"default\">]>"
        "<doc><e9/></doc>";
    for_all_transports(xml, [](const std::string& lane, const Capture& c) {
        EXPECT_FALSE(c.errored) << lane;
        ASSERT_GE(c.events.size(), 4u) << lane;
        EXPECT_EQ(c.events[0], "S:doc") << lane;
        EXPECT_EQ(c.events[1], "S:e9") << lane;
        EXPECT_EQ(c.events[2], "E:e9") << lane;
        EXPECT_EQ(c.events[3], "E:doc") << lane;
    });
}

TEST(SaxNormalization, InternalSubsetEntityBothTransports) {
    const std::string xml =
        "<!DOCTYPE doc [<!ENTITY e \"hello\">]><doc>&e;</doc>";
    for_all_transports(xml, [](const std::string& lane, const Capture& c) {
        EXPECT_FALSE(c.errored) << lane;
        ASSERT_GE(c.events.size(), 2u) << lane;
        EXPECT_EQ(c.events[0], "S:doc") << lane;
        EXPECT_EQ(c.text, "hello") << lane;
        EXPECT_EQ(c.events[1], "E:doc") << lane;
    });
}

TEST(SaxNormalization, InternalSubsetComplexQuotesCommentsPiBothTransports) {
    /* Internal subset with '>' inside a quoted value, a comment
     * containing '>' and brackets, a PI containing '>', plus an
     * ATTLIST and an ENTITY.  The DOCTYPE must not end early. */
    const std::string xml =
        "<!DOCTYPE doc ["
        "<!ENTITY e \"a>b [c]\">"
        "<!-- a > comment with ] and [ -->"
        "<?pi x>y?>"
        "<!ATTLIST doc attr CDATA \"d>e\">"
        "]><doc>&e;</doc>";
    for_all_transports(xml, [](const std::string& lane, const Capture& c) {
        EXPECT_FALSE(c.errored) << lane;
        ASSERT_GE(c.events.size(), 2u) << lane;
        EXPECT_EQ(c.events[0], "S:doc") << lane;
        EXPECT_EQ(c.text, "a>b [c]") << lane;
        EXPECT_EQ(c.events[1], "E:doc") << lane;
    });
}

TEST(SaxNormalization, PlainDoctypeAndSystemIdStillParse) {
    for_all_transports("<!DOCTYPE doc><doc/>",
                       [](const std::string& lane, const Capture& c) {
        EXPECT_FALSE(c.errored) << lane;
        ASSERT_FALSE(c.events.empty()) << lane;
        EXPECT_EQ(c.events[0], "S:doc") << lane;
    });
    for_all_transports("<!DOCTYPE doc SYSTEM \"doc.dtd\"><doc/>",
                       [](const std::string& lane, const Capture& c) {
        EXPECT_FALSE(c.errored) << lane;
        ASSERT_FALSE(c.events.empty()) << lane;
        EXPECT_EQ(c.events[0], "S:doc") << lane;
    });
}

// ---------------------------------------------------------------------------
// 5. Leading UTF-8 BOM
// ---------------------------------------------------------------------------

TEST(SaxNormalization, LeadingUtf8BomBothTransports) {
    const std::string xml = "\xEF\xBB\xBF<r>ok</r>";
    for_all_transports(xml, [](const std::string& lane, const Capture& c) {
        EXPECT_FALSE(c.errored) << lane;
        ASSERT_FALSE(c.events.empty()) << lane;
        EXPECT_EQ(c.events[0], "S:r") << lane;
        EXPECT_EQ(c.text, "ok") << lane;
    });
}

}  // namespace
