// test/parser/test_error_channel.cpp — leptris#2293: a non-OK status
// is always paired with a POPULATED error channel (the TODO 98 law).
//
// Three parse paths used to return LEPTRIS_ERROR_PARSE with the channel
// EMPTY — leptris_last_error() yielded nothing, no position — so every
// consumer printing the engine diagnostic (the #2292 CLI work) had to
// fall back to the bare status string for them:
//
//   - empty input            (the len == 0 entry gate)
//   - the invalid-UTF-8 reject (the entry gate AND the bounded lane's
//                              fused-census gate — the default lane for
//                              documents under 1 MB)
//   - a NUL byte in the input (never an XML Char: the encoding entries
//                              name it at their detect stage, before any
//                              conversion — the failure used to depend on
//                              the encoding heuristic and on the iconv at
//                              hand, and the channel was empty on each)
//
// The thread-local channel is NOT cleared by a successful parse, so a
// spec can only prove a path POPULATED it by matching text that path
// alone writes, at a position that path alone records — never by
// "non-NULL" alone.

#include <gtest/gtest.h>

#include "leptris.h"
#include "leptris/error.h"

#include <cstring>
#include <string>

namespace {

struct Channel {
    std::string message;   /* "" when the channel is empty */
    int line;
    int column;
};

Channel read_channel() {
    Channel c;
    const char* err = leptris_last_error();
    if (err) c.message = err;
    c.line = -1;
    c.column = -1;
    leptris_last_error_position(&c.line, &c.column);
    return c;
}

/* Every public entry that funnels into the len == 0 gate owes the same
 * message: the fast string entry, the flagged entry, the in-place
 * entry, the options entry, and the UTF-16 BOM-only document (its
 * converted UTF-8 is empty — the UTF-16 funnel hands leptris_parse a
 * zero length). */
TEST(ParseErrorChannel, EmptyInputNamesTheEmptyInput) {
    {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument doc = leptris_parse_string("", 0, &st);
        ASSERT_EQ(doc, nullptr);
        EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);
        Channel c = read_channel();
        EXPECT_NE(c.message.find("input is empty"), std::string::npos)
            << c.message;
        if (doc) leptris_document_free(doc);
    }
    {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument doc = leptris_parse_string(nullptr, 0, &st);
        ASSERT_EQ(doc, nullptr);
        EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);
        Channel c = read_channel();
        EXPECT_NE(c.message.find("input is empty"), std::string::npos)
            << c.message;
    }
    {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument doc = leptris_parse_string_flags(
            "", 0, LEPTRIS_PARSE_DEFAULT, &st);
        ASSERT_EQ(doc, nullptr);
        EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);
        Channel c = read_channel();
        EXPECT_NE(c.message.find("input is empty"), std::string::npos)
            << c.message;
    }
    {
        char buf[1] = {'\0'};
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument doc = leptris_parse_string_inplace(buf, 0, &st);
        ASSERT_EQ(doc, nullptr);
        EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);
        Channel c = read_channel();
        EXPECT_NE(c.message.find("input is empty"), std::string::npos)
            << c.message;
    }
    {
        LeptrisParseOptions opts;
        memset(&opts, 0, sizeof(opts));
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument doc = leptris_parse_string_ex("", 0, &opts, &st);
        ASSERT_EQ(doc, nullptr);
        EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);
        Channel c = read_channel();
        EXPECT_NE(c.message.find("input is empty"), std::string::npos)
            << c.message;
    }
    {
        /* A lone UTF-16 BOM: the conversion yields zero code points. */
        const char bom[] = "\xFF\xFE";
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument doc =
            leptris_parse_string(bom, 2, &st);
        ASSERT_EQ(doc, nullptr);
        EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);
        Channel c = read_channel();
        EXPECT_NE(c.message.find("input is empty"), std::string::npos)
            << c.message;
    }
}

/* The invalid-UTF-8 reject: the bounded lane's census gate (the default
 * lane below 1 MB — leptris_parse_string / _flags), the in-place entry
 * gate (no bounded lane there), and the plain entry gate (a document
 * past the bounded lane's 1 MB ceiling). Each names the malformed
 * sequence and its byte: the message's "at byte N" segment plus the
 * 1-based line/column of that byte. */
TEST(ParseErrorChannel, InvalidUtf8NamesTheBadSequence) {
    const char xml[] = "<a>\xFF</a>";
    const size_t n = sizeof(xml) - 1;
    {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument doc = leptris_parse_string(xml, n, &st);
        ASSERT_EQ(doc, nullptr);
        EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);
        Channel c = read_channel();
        EXPECT_NE(c.message.find("invalid UTF-8 byte sequence"),
                  std::string::npos) << c.message;
        EXPECT_NE(c.message.find("at byte 3"), std::string::npos)
            << c.message;
        EXPECT_EQ(c.line, 1) << c.message;
        EXPECT_EQ(c.column, 4) << c.message;   /* offset 3, 1-based */
    }
    {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument doc = leptris_parse_string_flags(
            xml, n, LEPTRIS_PARSE_DEFAULT, &st);
        ASSERT_EQ(doc, nullptr);
        EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);
        Channel c = read_channel();
        EXPECT_NE(c.message.find("invalid UTF-8 byte sequence"),
                  std::string::npos) << c.message;
        EXPECT_NE(c.message.find("at byte 3"), std::string::npos)
            << c.message;
    }
    {
        char* buf = (char*)malloc(n);
        ASSERT_NE(buf, nullptr);
        memcpy(buf, xml, n);
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument doc = leptris_parse_string_inplace(buf, n, &st);
        free(buf);
        ASSERT_EQ(doc, nullptr);
        EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);
        Channel c = read_channel();
        EXPECT_NE(c.message.find("invalid UTF-8 byte sequence"),
                  std::string::npos) << c.message;
        EXPECT_NE(c.message.find("at byte 3"), std::string::npos)
            << c.message;
    }
}

/* The line/column follow the byte across newlines (issue #510 parity):
 * the bad byte sits on line 2. */
TEST(ParseErrorChannel, InvalidUtf8PositionFollowsNewlines) {
    const char xml[] = "<r>\n<a>\xFF</a>\n</r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc =
        leptris_parse_string(xml, sizeof(xml) - 1, &st);
    ASSERT_EQ(doc, nullptr);
    EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);
    Channel c = read_channel();
    EXPECT_NE(c.message.find("at byte 7"), std::string::npos) << c.message;
    EXPECT_EQ(c.line, 2) << c.message;
    EXPECT_EQ(c.column, 4) << c.message;
}

/* Past the bounded lane's ceiling (1 MB) the plain entry gate runs the
 * same check — same channel contract. The malformed byte is deep in
 * the document so the position is this path's alone. */
TEST(ParseErrorChannel, InvalidUtf8EntryGatePastTheBoundedLane) {
    std::string xml = "<r>";
    xml.append(1024u * 1024u, 'x');
    xml.append("\xFF</r>");
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc =
        leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_EQ(doc, nullptr);
    EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);
    Channel c = read_channel();
    EXPECT_NE(c.message.find("invalid UTF-8 byte sequence"),
              std::string::npos) << c.message;
    const size_t off = 3 + 1024u * 1024u;
    char at[64];
    snprintf(at, sizeof(at), "at byte %zu", off);
    EXPECT_NE(c.message.find(at), std::string::npos) << c.message;
    EXPECT_EQ(c.line, 1) << c.message;
}

/* A truncated sequence (the document ends mid-character) is the same
 * reject: the lead byte is the malformed sequence's position. */
TEST(ParseErrorChannel, InvalidUtf8TruncatedSequenceNamesTheLeadByte) {
    const char xml[] = "<a>\xE2\x82";   /* U+2014 cut after two bytes */
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc =
        leptris_parse_string(xml, sizeof(xml) - 1, &st);
    ASSERT_EQ(doc, nullptr);
    EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);
    Channel c = read_channel();
    EXPECT_NE(c.message.find("invalid UTF-8 byte sequence"),
              std::string::npos) << c.message;
    EXPECT_NE(c.message.find("at byte 3"), std::string::npos) << c.message;
    EXPECT_EQ(c.column, 4) << c.message;
}

/* A NUL byte in the input (#x0 is never an XML Char, §2.2): both
 * encoding entries route a NUL in the first 64 bytes away from the fast
 * path to their detect stage, which names the byte BEFORE any
 * conversion — so the diagnostic is the same on every platform and
 * iconv build (the failure used to be an accident of the encoding
 * heuristic and of the iconv at hand: rejected, garbage-converted, or
 * — without iconv — parsed as text, each with the channel empty). */
TEST(ParseErrorChannel, NulByteInInputIsNamed) {
    const char xml[] = "<a>\0</a>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc =
        leptris_parse_string(xml, sizeof(xml) - 1, &st);
    ASSERT_EQ(doc, nullptr);
    EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);
    Channel c = read_channel();
    EXPECT_NE(c.message.find("NUL byte in input"), std::string::npos)
        << c.message;
    EXPECT_NE(c.message.find("at byte 3"), std::string::npos) << c.message;
    EXPECT_EQ(c.line, 1) << c.message;
    EXPECT_EQ(c.column, 4) << c.message;
}

/* Line 2 this time — the position is the NUL's, not a stale one. */
TEST(ParseErrorChannel, NulBytePositionFollowsNewlines) {
    const char xml[] = "<r>\n<b>\0</b>\n</r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc =
        leptris_parse_string(xml, sizeof(xml) - 1, &st);
    ASSERT_EQ(doc, nullptr);
    EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);
    Channel c = read_channel();
    EXPECT_NE(c.message.find("NUL byte in input"), std::string::npos)
        << c.message;
    EXPECT_NE(c.message.find("at byte 7"), std::string::npos) << c.message;
    EXPECT_EQ(c.line, 2) << c.message;
    EXPECT_EQ(c.column, 4) << c.message;
}

/* The same two causes through the other public encoding entry —
 * leptris_parse_string_with_encoding, the one the CLI's `parse` command
 * reads through: its empty-input gate used to be silent on the iconv
 * build (the auto-convert refuses an empty input). Position 1:1 and
 * line 1 / column 5 here — each path's own. */
TEST(ParseErrorChannel, EncodingEntryNamesBothCauses) {
    {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument doc =
            leptris_parse_string_with_encoding("", 0, &st);
        ASSERT_EQ(doc, nullptr);
        EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);
        Channel c = read_channel();
        EXPECT_NE(c.message.find("input is empty"), std::string::npos)
            << c.message;
        EXPECT_EQ(c.line, 1) << c.message;
        EXPECT_EQ(c.column, 1) << c.message;
    }
    {
        const char xml[] = "<r>\0</r>";
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument doc = leptris_parse_string_with_encoding(
            xml, sizeof(xml) - 1, &st);
        ASSERT_EQ(doc, nullptr);
        EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);
        Channel c = read_channel();
        EXPECT_NE(c.message.find("NUL byte in input"), std::string::npos)
            << c.message;
        EXPECT_NE(c.message.find("at byte 3"), std::string::npos)
            << c.message;
        EXPECT_EQ(c.column, 4) << c.message;
    }
}

/* The NUL gate is for 8-bit documents only: a wide encoding's NULs are
 * its own. A short BOM-less UTF-16LE document (<a/> — too few ASCII
 * pairs for the native heuristic, so it reaches the detect stage) opens
 * with the NUL-bearing signature (3C 00 = '<') and still converts
 * through the iconv lane (iconv build only). */
TEST(ParseErrorChannel, WideEncodingNulsAreNotANulByteError) {
    if (!(leptris_capabilities().caps & LEPTRIS_CAP_ENCODING_ICONV)) {
        GTEST_SKIP() << "no iconv: the BOM-less UTF-16 lane is unavailable";
    }
    const char xml[] = "<\0a\0/\0>\0";   /* UTF-16LE, no BOM */
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc =
        leptris_parse_string(xml, sizeof(xml) - 1, &st);
    ASSERT_NE(doc, nullptr) << leptris_last_error();
    EXPECT_EQ(st, LEPTRIS_OK);
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    EXPECT_STREQ(leptris_element_name(root), "a");
    leptris_document_free(doc);
}

/* A conversion failure with NO NUL in the input (an undecodable
 * detected encoding) is named as a conversion failure — the branch is
 * not reachable deterministically on every iconv, so it carries no
 * spec here; the reachable causes above are pinned. */

}  // namespace
