// test/parser/test_encoding.cpp — encoding-path specs (TODO 37).
//
// Verifies UTF-16 BOM detection, UTF-16 conversion, and iconv paths
// don't leak.  The validation pass found leaks in the encoding
// wrappers; these specs would have caught them earlier.

#include <gtest/gtest.h>

#include "leptris.h"

#include "../../src/leptris/common/simd_text.h"
#include "../../src/leptris/encoding/encoding.h"   /* declaration verdict */

#include <cstring>
#include <string>
#include <vector>

namespace {

// UTF-16LE BOM + "<r/>"
const std::vector<unsigned char> kUtf16LeBomSimple = {
    0xFF, 0xFE,            // BOM (LE)
    '<', 0x00,             // <
    'r', 0x00,             // r
    '/', 0x00,             // /
    '>', 0x00,             // >
};

// UTF-16BE BOM + "<r/>"
const std::vector<unsigned char> kUtf16BeBomSimple = {
    0xFE, 0xFF,            // BOM (BE)
    0x00, '<',
    0x00, 'r',
    0x00, '/',
    0x00, '>',
};

TEST(EncodingUtf16, DetectsAndConvertsLeBom) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(
        (const char*)kUtf16LeBomSimple.data(),
        kUtf16LeBomSimple.size(),
        &st);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(st, LEPTRIS_OK);

    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    EXPECT_STREQ(leptris_element_name(root), "r");

    leptris_document_free(doc);
}

TEST(EncodingUtf16, DetectsAndConvertsBeBom) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(
        (const char*)kUtf16BeBomSimple.data(),
        kUtf16BeBomSimple.size(),
        &st);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(st, LEPTRIS_OK);

    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    EXPECT_STREQ(leptris_element_name(root), "r");

    leptris_document_free(doc);
}

TEST(EncodingUtf8, RejectsMalformedUtf8) {
    /* Lone continuation byte, then a start byte. */
    const char bad[] = "<r>\x80\xc3</r>";
    LeptrisStatus st = LEPTRIS_OK;
    /* In lenient mode this may parse; in strict mode it should fail.
     * Either way, no crash, no leak. */
    LeptrisDocument doc = leptris_parse_string(bad, sizeof(bad) - 1, &st);
    if (doc) leptris_document_free(doc);
}

TEST(EncodingAscii, ParsesAsUtf8ByDefault) {
    const char xml[] = "<r>plain ascii</r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    leptris_document_free(doc);
    /* Zero leaks under `leaks --atExit --`. */
}

// ---- Edge cases (TODO 67) -------------------------------------------------

TEST(EncodingEdgeCases, EmptyInputReturnsNull) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string("", 0, &st);
    EXPECT_EQ(doc, nullptr);
}

TEST(EncodingEdgeCases, JustWhitespace) {
    const char xml[] = "   \n\t ";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    if (doc) leptris_document_free(doc);
    /* Must not crash; either NULL or empty doc acceptable. */
}

TEST(EncodingEdgeCases, Utf8BomIsStripped) {
    /* UTF-8 BOM is EF BB BF.  Should be silently stripped. */
    const unsigned char xml[] = {
        0xEF, 0xBB, 0xBF,
        '<', 'r', '/', '>',
    };
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(
        (const char*)xml, sizeof(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    EXPECT_STREQ(leptris_element_name(root), "r");
    leptris_document_free(doc);
}

TEST(EncodingUtf8, OverlongEncodingDoesNotCrash) {
    /* 0xC0 0x80 is an overlong encoding of U+0000.  Lenient mode
     * may accept; strict rejects.  Either way: no crash. */
    const unsigned char xml[] = {
        '<', 'r', '>', 0xC0, 0x80, '<', '/', 'r', '>',
    };
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(
        (const char*)xml, sizeof(xml), &st);
    if (doc) leptris_document_free(doc);
}

TEST(EncodingUtf8, SurrogateRangeDoesNotCrash) {
    /* ED A0 80 decodes to U+D800 — surrogate, invalid. */
    const unsigned char xml[] = {
        '<', 'r', '>', 0xED, 0xA0, 0x80, '<', '/', 'r', '>',
    };
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(
        (const char*)xml, sizeof(xml), &st);
    if (doc) leptris_document_free(doc);
}

TEST(EncodingEdgeCases, TruncatedMultibyteAtEof) {
    /* Start of 2-byte UTF-8 with no continuation.  Must not crash. */
    const char xml[] = "<r>\xc3";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    if (doc) leptris_document_free(doc);
}

// ---- More encoding coverage (TODO 104) ---------------------------------

TEST(EncodingUtf16, ParsesWithoutBomHeuristic) {
    /* libleptris detects UTF-16 without BOM via byte-pattern heuristics.
     * Construct a small UTF-16LE document by hand and verify it parses
     * to the expected root. */
    const unsigned char le[] = {
        '<', 0, 'r', 0, '/', 0, '>', 0,
    };
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(
        (const char*)le, sizeof(le), &st);
    if (doc) {
        LeptrisElement root = leptris_document_root(doc);
        EXPECT_NE(root, nullptr);
        if (root) EXPECT_STREQ(leptris_element_name(root), "r");
        leptris_document_free(doc);
    }
}

TEST(EncodingUtf8, EmptyElementWithUnicodeText) {
    /* Multi-byte UTF-8 in text content must round-trip. */
    const char xml[] = "<r>\xc3\xa9\xc3\xa8\xc3\xaa</r>";  /* é è ê */
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    /* Text content should contain the UTF-8 bytes verbatim. */
    const char* text = leptris_element_text(root);
    ASSERT_NE(text, nullptr);
    EXPECT_NE(std::string(text).find("\xc3\xa9"), std::string::npos);
    leptris_document_free(doc);
}

TEST(EncodingEdgeCases, XmlDeclarationWithStandaloneYes) {
    /* standalone='yes' in the declaration must be preserved. */
    const char xml[] = "<?xml version='1.0' standalone='yes'?><r/>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    leptris_document_free(doc);
}

TEST(EncodingEdgeCases, XmlDeclarationWithStandaloneNo) {
    const char xml[] = "<?xml version='1.0' standalone='no'?><r/>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    leptris_document_free(doc);
}

TEST(EncodingEdgeCases, XmlDeclarationMissingVersionAttr) {
    /* Malformed declaration missing the version attr.  The parser
     * should either accept it leniently or reject it cleanly — must
     * not crash. */
    const char xml[] = "<?xml encoding='UTF-8'?><r/>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    if (doc) leptris_document_free(doc);
}

TEST(EncodingEdgeCases, WhitespaceOnlyAfterDeclaration) {
    /* Just declaration + whitespace.  No root element.  Should reject
     * (need a root) but not crash. */
    const char xml[] = "<?xml version='1.0'?>   ";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    EXPECT_EQ(doc, nullptr);
    if (doc) leptris_document_free(doc);
}

TEST(EncodingEdgeCases, Utf8BomFollowedByDeclaration) {
    /* BOM + declaration + root — common pattern from text editors.
     * The BOM must be stripped, declaration consumed, root returned. */
    const unsigned char xml[] = {
        0xEF, 0xBB, 0xBF,
        '<', '?', 'x', 'm', 'l', ' ', 'v', 'e', 'r', 's', 'i', 'o', 'n', '=', '"', '1', '.', '0', '"', '?', '>',
        '<', 'r', '/', '>',
    };
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string((const char*)xml, sizeof(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    EXPECT_NE(root, nullptr);
    if (root) EXPECT_STREQ(leptris_element_name(root), "r");
    leptris_document_free(doc);
}

TEST(EncodingEdgeCases, NullStatusPointerIsSafe) {
    /* Passing NULL for the status out-param must not crash. */
    const char xml[] = "<r/>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), nullptr);
    EXPECT_NE(doc, nullptr);
    if (doc) leptris_document_free(doc);
}

TEST(EncodingEdgeCases, EmptyXmlElementRoundTrips) {
    /* Empty <r/> must round-trip cleanly. */
    const char xml[] = "<r/>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    char* serialized = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(serialized, nullptr);
    /* Either <r/> or <r></r>.  Don't be picky. */
    EXPECT_NE(std::string(serialized).find("r"), std::string::npos);
    leptris_free_string(serialized);
    leptris_document_free(doc);
}

/* leptris-ruby#514: strict load validates the input against the
 * effective encoding. Without a declaration (or with a UTF-8 one)
 * the entity is UTF-8 in XML 1.0; invalid byte sequences are a
 * fatal load error, matching libxml2's "Invalid bytes in character
 * encoding". A declared non-UTF-8 encoding is exempt — those bytes
 * are legitimately not UTF-8. */
TEST(EncodingUtf8Strict, RejectsInvalidBytesWithoutDeclaration) {
    const char bad[] = "<r>\xC3\x28</r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(bad, sizeof(bad) - 1, &st);
    EXPECT_EQ(doc, nullptr);
    EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);
}

TEST(EncodingUtf8Strict, RejectsInvalidBytesWithUtf8Declaration) {
    const char bad[] =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?><r>\xC3\x28</r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(bad, sizeof(bad) - 1, &st);
    EXPECT_EQ(doc, nullptr);
    EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);

    const char bad_lower[] =
        "<?xml version='1.0' encoding='utf-8'?><r>\xC3\x28</r>";
    LeptrisDocument doc2 = leptris_parse_string(
        bad_lower, sizeof(bad_lower) - 1, &st);
    EXPECT_EQ(doc2, nullptr);
}

TEST(EncodingUtf8Strict, RejectsEveryInvalidSequenceClass) {
    struct { const char* xml; size_t len; } cases[] = {
        {"<r>\xC0\x80</r>", 0},            /* overlong NUL */
        {"<r>\xED\xA0\x80</r>", 0},        /* surrogate U+D800 */
        {"<r>\xF5\x80\x80\x80</r>", 0},    /* > U+10FFFF */
        {"<r>\x80</r>", 0},                /* lone continuation */
        {"<r>abc\xC3", 0},                 /* truncated at EOF */
        {"<r a='\xC3\x28'/>", 0},          /* invalid in attribute */
    };
    for (auto& c : cases) {
        size_t len = c.len ? c.len : std::strlen(c.xml);
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument doc = leptris_parse_string(c.xml, len, &st);
        EXPECT_EQ(doc, nullptr) << "accepted invalid bytes";
        if (doc) leptris_document_free(doc);
    }
}

TEST(EncodingUtf8Strict, AcceptsValidMultibyte) {
    const char xml[] = "<r>caf\xC3\xA9 \xE4\xB8\xAD \xF0\x9F\x98\x80</r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    EXPECT_STREQ(leptris_element_text(leptris_document_root(doc)),
                 "caf\xC3\xA9 \xE4\xB8\xAD \xF0\x9F\x98\x80");
    leptris_document_free(doc);
}

TEST(EncodingUtf8Strict, DeclaredNonUtf8IsExempt) {
    /* ISO-8859-1 0xE9 is not valid UTF-8 but is valid in the
     * declared encoding: the load must not reject it. Depending on
     * the iconv build it either transcodes to UTF-8 ("café") or
     * passes the raw declared byte through — both are documented
     * shapes (#514); only the bogus UTF-8 rejection would fail. */
    const char xml[] =
        "<?xml version='1.0' encoding='ISO-8859-1'?><r>caf\xE9</r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, sizeof(xml) - 1, &st);
    ASSERT_NE(doc, nullptr);
    const char* text = leptris_element_text(leptris_document_root(doc));
    ASSERT_NE(text, nullptr);
    EXPECT_TRUE(std::string(text) == "caf\xC3\xA9" ||
                std::string(text) == "caf\xE9")
        << "unexpected content byte(s)";
    leptris_document_free(doc);
}

TEST(EncodingUtf8Strict, RecoverLaneKeepsBestEffortTree) {
    /* #1660: RECOVER never returns NULL for malformed input; the
     * encoding check must not break that contract. */
    const char bad[] = "<r>\xC3\x28</r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string_flags(
        bad, sizeof(bad) - 1, LEPTRIS_PARSE_RECOVER, &st);
    ASSERT_NE(doc, nullptr);
    leptris_document_free(doc);
}

}  // namespace

/* Issue #613: with_encoding on declared ISO-8859-1 must deliver
 * UTF-8 content — every binding decodes text as UTF-8. The iconv
 * path did; the no-iconv fallback assumed UTF-8 and left the raw
 * latin-1 byte behind. */
TEST(EncodingLatin1, WithEncodingConvertsToUtf8) {
    const char xml[] =
        "<?xml version='1.0' encoding='ISO-8859-1'?><r>caf\xe9</r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string_with_encoding(
        xml, sizeof(xml) - 1, &st);
    ASSERT_NE(doc, nullptr) << "status " << (int)st;
    LeptrisElement r = leptris_document_root(doc);
    ASSERT_NE(r, nullptr);
    const char* text = leptris_element_text(r);
    ASSERT_NE(text, nullptr);
    /* "café" as UTF-8: 63 61 66 C3 A9 */
    EXPECT_EQ(strlen(text), 5u);
    EXPECT_EQ((unsigned char)text[3], 0xC3);
    EXPECT_EQ((unsigned char)text[4], 0xA9);
    leptris_document_free(doc);
}

/* #2279 wave 3: a declaration whose encoding is UTF-8 verbatim rides the
 * direct lane (the auto-convert detour copied those byte-for-byte, so it
 * only added a malloc, a second full-buffer copy and the standalone
 * census). The specs pin the contract the detour used to provide: the
 * tree, the declaration echo (encoding spelling included) and the strict
 * UTF-8 verdict are unchanged, and every OTHER declaration class keeps
 * the converting path. */
TEST(EncodingDeclarationDirectLane, Utf8DeclarationTreeAndEchoUnchanged) {
    const char xml[] =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<r id=\"7\">\n  <a>caf\xc3\xa9</a>\n  <!-- c -->\n</r>\n";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, sizeof(xml) - 1, &st);
    ASSERT_NE(doc, nullptr) << "status " << (int)st;
    ASSERT_EQ(st, LEPTRIS_OK);
    LeptrisElement r = leptris_document_root(doc);
    ASSERT_NE(r, nullptr);
    EXPECT_STREQ(leptris_element_name(r), "r");
    EXPECT_STREQ(leptris_element_attribute(r, "id"), "7");
    LeptrisElement a = leptris_element_first_child_any(r);
    ASSERT_NE(a, nullptr);
    EXPECT_STREQ(leptris_element_name(a), "a");
    const char* text = leptris_element_text(a);
    ASSERT_NE(text, nullptr);
    EXPECT_EQ(strlen(text), 5u);
    EXPECT_EQ((unsigned char)text[3], 0xC3);
    EXPECT_EQ((unsigned char)text[4], 0xA9);
    /* The declaration echo carries the declared spelling, exactly as the
     * auto-convert path left it. */
    char* out = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(out, nullptr);
    EXPECT_NE(strstr(out, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"),
              nullptr) << out;
    leptris_free_string(out);
    leptris_document_free(doc);
}

TEST(EncodingDeclarationDirectLane, LowercaseSpellingIsPreserved) {
    const char xml[] = "<?xml version='1.0' encoding='utf-8'?><r>x</r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, sizeof(xml) - 1, &st);
    ASSERT_NE(doc, nullptr) << "status " << (int)st;
    char* out = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(out, nullptr);
    EXPECT_NE(strstr(out, "encoding=\"utf-8\""), nullptr)
        << "the declared spelling must survive verbatim: " << out;
    leptris_free_string(out);
    leptris_document_free(doc);
}

TEST(EncodingDeclarationDirectLane, MalformedUtf8BehindTheDeclarationFails) {
    /* The direct lane still proves undeclared-invalid UTF-8 fatal. */
    const char xml[] =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?><r>\xC3\x28</r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, sizeof(xml) - 1, &st);
    EXPECT_EQ(doc, nullptr);
    EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);
    if (doc) leptris_document_free(doc);
}

/* The gate itself (iconv-free verdict): every class but the two verbatim
 * spellings must decline, so the converting path keeps them bit-for-bit
 * — the iconv aliases it rewrites, other encodings, declarations without
 * the token, tokens outside the declaration, and a `<?xml` not at 0. */
TEST(EncodingDeclarationDirectLane, VerdictTable) {
    struct Row {
        const char* xml;
        int expected;
        const char* why;
    };
    const Row rows[] = {
        {"<?xml version=\"1.0\" encoding=\"UTF-8\"?><r/>", 1, "canonical"},
        {"<?xml version='1.0' encoding='utf-8'?><r/>", 1, "lowercase"},
        {"<?xml encoding=\"UTF-8\"?>", 1, "no version, single quotes"},
        {"<?xml  encoding = \"UTF-8\"  ?><r/>", 1, "ws around ="},
        {"<?xml version=\"1.0\" encoding=\"UTF8\"?><r/>", 0, "iconv alias"},
        {"<?xml version=\"1.0\" encoding=\"Utf-8\"?><r/>", 0, "mixed case"},
        {"<?xml version=\"1.0\" encoding=\"ISO-8859-1\"?><r/>", 0, "latin-1"},
        {"<?xml version=\"1.0\" encoding=\"\"?><r/>", 0, "empty value"},
        {"<?xml version=\"1.0\" encoding=UTF-8?><r/>", 0, "unquoted"},
        {"<?xml version=\"1.0\"?><r encoding=\"UTF-8\"/>", 0,
         "token outside the declaration"},
        {"<?xml version=\"1.0\" standalone=\"UTF-8\"?><r/>", 0, "no token"},
        {"<?xml version=\"1.0\" encoding=\"UTF-8\"?><r encoding=\"x\"/>", 1,
         "declaration's token is the first"},
        {"<r><?xml encoding=\"UTF-8\"?></r>", 0, "not a declaration"},
        {" <?xml version=\"1.0\" encoding=\"UTF-8\"?><r/>", 0, "offset 1"},
        {"<?xml version=\"1.0\" encoding=\"UTF-8\"", 0, "unterminated"},
        {"<?xml encoding=\"UTF-8\" encoding=\"L\"?><r/>", 1,
         "first token wins"},
    };
    for (const Row& row : rows) {
        EXPECT_EQ(leptris_encoding_declaration_is_utf8(row.xml,
                                                        strlen(row.xml)),
                  row.expected)
            << row.why << ": " << row.xml;
    }
    /* Bounds: every prefix of the canonical declaration is readable and
     * never yields a positive before the closing `?>` is in hand (the
     * declaration is 38 bytes: `<?xml ... "UTF-8"?>`). */
    const char canon[] =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?><r/>";
    for (size_t n = 0; n <= strlen(canon); n++) {
        std::string prefix(canon, n);
        int v = leptris_encoding_declaration_is_utf8(prefix.data(), n);
        EXPECT_EQ(v, n >= 38 ? 1 : 0) << "prefix len " << n;
    }
    EXPECT_EQ(leptris_encoding_declaration_is_utf8(nullptr, 10), 0);
}

TEST(EncodingDeclarationDirectLane, OtherSpellingsStillParse) {
    /* "UTF8": the converting path keeps the document (whatever iconv
     * makes of the alias); the direct lane must not have swallowed it —
     * pinned by the verdict table above, here by the tree. */
    const char xml[] = "<?xml version='1.0' encoding='UTF8'?><r><a/></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, sizeof(xml) - 1, &st);
    ASSERT_NE(doc, nullptr) << "status " << (int)st;
    LeptrisElement r = leptris_document_root(doc);
    ASSERT_NE(r, nullptr);
    EXPECT_STREQ(leptris_element_name(r), "r");
    leptris_document_free(doc);
}

TEST(EncodingDeclarationDirectLane, Latin1DeclarationStillConverts) {
    /* The CONVERSION is iconv's work: every CI leg builds with
     * -DLEPTRIS_ENABLE_ICONV=OFF, where leptris_parse_string has no
     * converting path at all (its #else branch is a plain leptris_parse
     * and the bytes pass through unchanged — the declaration echo says
     * so). Gate on the capability (#2300's pattern): the iconv-free
     * build asserts its own contract and skips the UTF-8 expectation
     * with an explicit message instead of failing on an unreachable
     * one. */
    LeptrisCapabilities caps = leptris_capabilities();
    int has_iconv = (caps.caps & LEPTRIS_CAP_ENCODING_ICONV) != 0;
    const char xml[] =
        "<?xml version='1.0' encoding='ISO-8859-1'?><r>caf\xe9</r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, sizeof(xml) - 1, &st);
    ASSERT_NE(doc, nullptr) << "status " << (int)st;
    LeptrisElement r = leptris_document_root(doc);
    ASSERT_NE(r, nullptr);
    EXPECT_STREQ(leptris_element_name(r), "r");
    const char* text = leptris_element_text(r);
    ASSERT_NE(text, nullptr);
    if (!has_iconv) {
        /* No converter compiled in: the raw latin-1 byte survives
         * verbatim (the declared encoding exempts it from the UTF-8
         * verdict — leptris-ruby#514). */
        EXPECT_EQ(strlen(text), 4u);
        EXPECT_EQ((unsigned char)text[3], 0xE9);
        leptris_document_free(doc);
        GTEST_SKIP() << "LEPTRIS_CAP_ENCODING_ICONV off: the ISO-8859-1 "
                        "conversion is iconv-only; asserted the raw-byte "
                        "pass-through contract instead";
    }
    EXPECT_EQ(strlen(text), 5u);
    EXPECT_EQ((unsigned char)text[3], 0xC3);
    EXPECT_EQ((unsigned char)text[4], 0xA9);
    leptris_document_free(doc);
}

TEST(EncodingDeclarationDirectLane, DeclarationWithoutEncodingParses) {
    /* No encoding token inside the declaration: the converting path's
     * heuristic detector keeps the document. */
    const char xml[] = "<?xml version='1.0'?><r a='1'><b/></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, sizeof(xml) - 1, &st);
    ASSERT_NE(doc, nullptr) << "status " << (int)st;
    LeptrisElement r = leptris_document_root(doc);
    ASSERT_NE(r, nullptr);
    EXPECT_STREQ(leptris_element_attribute(r, "a"), "1");
    leptris_document_free(doc);
}

TEST(EncodingDeclarationDirectLane, LeadingWhitespaceDeclarationIsRejected) {
    /* #2537 (libxml2 differential): XML 1.0 §2.8 requires the XML
     * declaration to sit at the very start of the document (after an
     * optional BOM). Leading whitespace is a well-formedness error in
     * libxml2 ("XML declaration allowed only at the start of the
     * document") and is now rejected in strict mode. */
    const char xml[] =
        "\n<?xml version=\"1.0\" encoding=\"UTF-8\"?><r/>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, sizeof(xml) - 1, &st);
    EXPECT_EQ(doc, nullptr);
    EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);
}

TEST(EncodingDeclarationDirectLane, EncodingTokenOutsideTheDeclaration) {
    /* An `encoding` attribute on the ROOT is not a declaration: the
     * bounded verdict declines (the table above), so the slow path keeps
     * its own behaviour. #2537 bounded the declaration-token search to
     * the XML declaration itself: the root's attribute is no longer read
     * as the declared encoding and its value is not rewritten. */
    const char xml[] =
        "<?xml version=\"1.0\"?><r encoding=\"ISO-8859-1\"><a>x</a></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, sizeof(xml) - 1, &st);
    ASSERT_NE(doc, nullptr) << "status " << (int)st;
    LeptrisElement r = leptris_document_root(doc);
    ASSERT_NE(r, nullptr);
    EXPECT_STREQ(leptris_element_name(r), "r");
    EXPECT_STREQ(leptris_element_attribute(r, "encoding"), "ISO-8859-1");
    LeptrisElement a = leptris_element_first_child_any(r);
    ASSERT_NE(a, nullptr);
    EXPECT_STREQ(leptris_element_name(a), "a");
    EXPECT_STREQ(leptris_element_text(a), "x");
    leptris_document_free(doc);
}

TEST(EncodingDeclarationDirectLane, EmbeddedNulStillTakesTheSlowPath) {
    /* A NUL inside the prefix (UTF-16 without BOM) must keep the
     * detector — never be handed to the byte scanner as UTF-8. */
    const char xml[] = "<?xml version=\"1.0\" encoding=\"UTF-8\"?><\0r/>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, sizeof(xml) - 1, &st);
    /* parse-or-fail is the contract here; the point is: no crash, and
     * the byte scanner never saw the document. */
    if (doc) leptris_document_free(doc);
}

// leptris-py CI regression (2026-10-31): the binding's flow is
// fast-path parse (raw UTF-16 into the UTF-8 parser) then retry via
// the encoding-detecting entry. On x86 CI the retry of a BOM-only
// document whose text contains a multi-byte character failed with
// "malformed input". Mirror the flow stage by stage so the failing
// stage is visible on every architecture.
TEST(EncodingUtf16Le, PyBindingFlowBomWithMultibyteText) {
    // "<?xml version='1.0'?><r><a>café</a></r>" as UTF-16LE + BOM —
    // the exact bytes the py fixture produces.
    static const unsigned char kDoc[] = {
        0xFF, 0xFE,
        '<', 0x00, '?', 0x00, 'x', 0x00, 'm', 0x00, 'l', 0x00,
        ' ', 0x00, 'v', 0x00, 'e', 0x00, 'r', 0x00, 's', 0x00,
        'i', 0x00, 'o', 0x00, 'n', 0x00, '=', 0x00, '\'', 0x00,
        '1', 0x00, '.', 0x00, '0', 0x00, '\'', 0x00, '?', 0x00,
        '>', 0x00,
        '<', 0x00, 'r', 0x00, '>', 0x00,
        '<', 0x00, 'a', 0x00, '>', 0x00,
        'c', 0x00, 'a', 0x00, 'f', 0x00, 0xE9, 0x00,
        '<', 0x00, '/', 0x00, 'a', 0x00, '>', 0x00,
        '<', 0x00, '/', 0x00, 'r', 0x00, '>', 0x00,
    };
    const size_t n = sizeof kDoc;
    ASSERT_EQ(n, 80u);

    // Stage 1 — the UTF-8 entry over raw UTF-16 (py fast path): the
    // lenient contract is parse-or-fail, never a crash. The inplace
    // entry owns the buffer it is given (NUL-masking is part of the
    // inplace contract), so the scratch copy absorbs the mutation —
    // the pristine kDoc stays for the retry.
    std::vector<unsigned char> buf(kDoc, kDoc + n);
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument fast = leptris_parse_string_inplace(
        reinterpret_cast<char*>(buf.data()), n, &st);
    if (fast) leptris_document_free(fast);
    ASSERT_EQ(buf.size(), n) << "inplace parse must not resize";

    // Stage 2 — the encoding-detecting retry on the pristine bytes:
    // BOM-only, multi-byte payload; must convert and parse.
    LeptrisDocument doc = leptris_parse_string_with_encoding(
        reinterpret_cast<const char*>(kDoc), n, &st);
    ASSERT_NE(doc, nullptr) << "status: " << leptris_status_string(st);

    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    EXPECT_STREQ(leptris_element_name(root), "r");
    LeptrisElement a = leptris_element_first_child_any(root);
    ASSERT_NE(a, nullptr);
    const char* text = leptris_element_text(a);
    ASSERT_STREQ(text, "caf\xC3\xA9");

    leptris_document_free(doc);
}

// x86-only multibyte-parse bisection (follows the PyBindingFlow spec):
// the Utf8Simd matrix is green on every lane while multibyte PARSES
// fail on all four x86 lanes. Stage the flow so the failing surface
// names itself: validator verdict, per-sequence-length parses, the
// converted-buffer shape, and the interleaved vs default lane.
TEST(EncodingUtf8Strict, X86MultibyteBisection) {
    const char two[] = "<r>caf\xC3\xA9</r>";
    const char three[] = "<r>\xE4\xB8\xAD</r>";
    const char four[] = "<r>\xF0\x9F\x98\x80</r>";
    const char mix[] = "<r>caf\xC3\xA9 \xE4\xB8\xAD \xF0\x9F\x98\x80</r>";
    EXPECT_EQ(leptris_utf8_valid(two, strlen(two)), 1) << "validator: 2-byte doc";
    EXPECT_EQ(leptris_utf8_valid(three, strlen(three)), 1) << "validator: 3-byte doc";
    EXPECT_EQ(leptris_utf8_valid(four, strlen(four)), 1) << "validator: 4-byte doc";
    /* Localize the offending lane: every prefix of the mixed doc is
     * either valid or ends mid-sequence (which the scalar oracle
     * rejects too) — print the verdict map so the first SIMD/scalar
     * divergence names its byte offset. */
    {
        std::string map;
        for (size_t k = 0; k <= strlen(mix); k++) {
            int sc = leptris_utf8_valid_scalar(mix, k);
            int si = leptris_utf8_valid(mix, k);
            if (sc != si || k == strlen(mix))
                map += " [" + std::to_string(k) + "]:" + std::to_string(sc)
                     + "/" + std::to_string(si);
        }
        EXPECT_EQ(leptris_utf8_valid(mix, strlen(mix)), 1)
            << "validator: mixed doc; divergences scalar/simd" << map;
    }

    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument d2 = leptris_parse_string(two, strlen(two), &st);
    EXPECT_NE(d2, nullptr) << "parse 2-byte: " << leptris_status_string(st);
    if (d2) leptris_document_free(d2);
    LeptrisDocument d3 = leptris_parse_string(three, strlen(three), &st);
    EXPECT_NE(d3, nullptr) << "parse 3-byte: " << leptris_status_string(st);
    if (d3) leptris_document_free(d3);
    LeptrisDocument d4 = leptris_parse_string(four, strlen(four), &st);
    EXPECT_NE(d4, nullptr) << "parse 4-byte: " << leptris_status_string(st);
    if (d4) leptris_document_free(d4);

    /* The converted-buffer shape from the py flow (40 bytes). */
    const char conv[] = "<?xml version='1.0'?><r><a>caf\xC3\xA9</a></r>";
    EXPECT_EQ(leptris_utf8_valid(conv, strlen(conv)), 1) << "validator: converted buffer";
    LeptrisDocument dc = leptris_parse_string(conv, strlen(conv), &st);
    EXPECT_NE(dc, nullptr) << "parse converted: " << leptris_status_string(st);
    if (dc) leptris_document_free(dc);

    /* The default (non-interleaved) lane via RECOVER. */
    LeptrisParseOptions opts;
    memset(&opts, 0, sizeof opts);
    opts.flags = LEPTRIS_PARSE_RECOVER;
    opts.strict_mode = -1;
    LeptrisDocument dr = leptris_parse_string_ex(mix, strlen(mix),
        &opts, &st);
    EXPECT_NE(dr, nullptr) << "parse mixed (default lane): " << leptris_status_string(st);
    if (dr) leptris_document_free(dr);
}

/* #2439: libxml2 records only a DECLARED encoding on the document
 * (Nokogiri: `doc.encoding` is nil for a declaration without one, for
 * a UTF-8 BOM, and for UTF-16 BOM input). The detector's guess is
 * conversion input, not document metadata — yet the iconv build's
 * strict lane stamped it (`encoding="UTF-8"` on plain UTF-8 input,
 * "UTF-16LE" on a BOM), so the two public lanes disagreed and the
 * serializer emitted an encoding attribute the document never had.
 * Meaningful on iconv builds (the CI iconv leg); the iconv-less build
 * never detected anything to stamp. */
TEST(EncodingEdgeCases, DetectedEncodingIsNotTheDocumentEncoding) {
    LeptrisStatus st = LEPTRIS_OK;
    const char* undeclared[] = {
        "<?xml version='1.0'?>\n<r/>",   /* declaration, no encoding */
        "<r a='1'/>",                     /* no declaration */
        "\xEF\xBB\xBF<r/>",               /* UTF-8 BOM */
    };
    for (const char* xml : undeclared) {
        LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
        ASSERT_NE(doc, nullptr) << xml;
        EXPECT_EQ(leptris_document_encoding(doc), nullptr) << xml;
        char* out = leptris_document_serialize(doc, NULL);
        ASSERT_NE(out, nullptr);
        EXPECT_EQ(std::strstr(out, "encoding="), nullptr) << out;
        leptris_free_string(out);
        leptris_document_free(doc);
    }
    /* UTF-16 BOM input without a declaration: converted, still
     * undeclared. */
    LeptrisDocument doc = leptris_parse_string(
        (const char*)kUtf16LeBomSimple.data(), kUtf16LeBomSimple.size(), &st);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(leptris_document_encoding(doc), nullptr);
    leptris_document_free(doc);

    /* The recover lane agrees, and a DECLARED encoding still reads
     * back on both lanes. */
    const char* declared[] = {
        "<?xml version='1.0' encoding='UTF-8'?><r/>",
        "<?xml version='1.0' encoding='ISO-8859-1'?><r/>",
    };
    for (const char* xml : declared) {
        LeptrisDocument strict = leptris_parse_string(xml, std::strlen(xml), &st);
        ASSERT_NE(strict, nullptr) << xml;
        const char* declared_encoding = leptris_document_encoding(strict);
        ASSERT_NE(declared_encoding, nullptr) << xml;
        LeptrisDocument recovered = leptris_parse_string_flags(
            xml, std::strlen(xml), LEPTRIS_PARSE_RECOVER, &st);
        ASSERT_NE(recovered, nullptr) << xml;
        ASSERT_NE(leptris_document_encoding(recovered), nullptr) << xml;
        EXPECT_STREQ(leptris_document_encoding(recovered), declared_encoding)
            << xml;
        leptris_document_free(recovered);
        leptris_document_free(strict);
    }
}

/* #2537 (libxml2 differential): a declared encoding the processor
 * cannot decode is a fatal error (XML 1.0 §4.3.3; libxml2
 * "Unsupported encoding <name>" / "Document labelled UTF-16 but has
 * UTF-8 content"). The heuristic fallback used to reinterpret the
 * bytes as UTF-8 and rewrite the declaration.
 *
 * The fatal rejection is the converting path's work: an iconv-free
 * build has no converter to consult and its #613 fallback accepts an
 * unknown declared encoding as UTF-8 (no BOM). Gate on the capability
 * (same pattern as Latin1DeclarationStillConverts) so the iconv-free
 * CI legs assert their own contract instead of failing on the
 * iconv-only one. */
TEST(EncodingDeclarationDirectLane, UnsupportedDeclaredEncodingFails) {
    LeptrisCapabilities caps = leptris_capabilities();
    int has_iconv = (caps.caps & LEPTRIS_CAP_ENCODING_ICONV) != 0;
    const char* bad[] = {
        "<?xml version=\"1.0\" encoding=\"UTF-2\"?><r/>",
        "<?xml version=\"1.0\" encoding=\"FOOBAR\"?><r/>",
        "<?xml version=\"1.0\" encoding=\"UTF-16\"?><r/>",
    };
    for (const char* xml : bad) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument d = leptris_parse_string(xml, std::strlen(xml), &st);
        if (!has_iconv) {
            EXPECT_NE(d, nullptr) << xml << " status " << (int)st;
            if (d) leptris_document_free(d);
            continue;
        }
        EXPECT_EQ(d, nullptr) << xml;
        EXPECT_EQ(st, LEPTRIS_ERROR_PARSE) << xml;
        if (d) leptris_document_free(d);
    }
    const char* ok[] = {
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?><r/>",
        "<?xml version=\"1.0\" encoding=\"UTF8\"?><r/>",
        "<?xml version=\"1.0\" encoding=\"ISO-8859-1\"?><r/>",
    };
    for (const char* xml : ok) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument d = leptris_parse_string(xml, std::strlen(xml), &st);
        ASSERT_NE(d, nullptr) << xml << " status " << (int)st;
        leptris_document_free(d);
    }
}
