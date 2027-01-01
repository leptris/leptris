// test/parser/test_strict_ns.cpp — leptris#2607: strict XML 1.0
// well-formedness + Namespaces in XML 1.0 pre-validation
// (LEPTRIS_PARSE_STRICT_WF).
//
// The flag turns the lenient admission of the default parse lanes into
// a strict verdict with the normal error channel: status
// LEPTRIS_ERROR_PARSE, leptris_last_error() naming the violation, and
// leptris_last_error_position() at the offending byte. Positive specs
// pin the legal shapes the strict pass must not reject.

#include <gtest/gtest.h>

#include "leptris.h"
#include "leptris/error.h"

#include <cstring>
#include <string>

namespace {

struct StrictResult {
    bool parsed = false;
    LeptrisStatus status = LEPTRIS_OK;
    std::string message;
    int line = -1;
    int column = -1;
};

StrictResult parse_with_flags(const std::string& xml, LeptrisParseFlags flags) {
    StrictResult r;
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string_flags(xml.data(), xml.size(),
                                                     flags, &st);
    r.status = st;
    if (doc) {
        r.parsed = true;
        leptris_document_free(doc);
        return r;
    }
    const char* msg = leptris_last_error();
    r.message = msg ? msg : "";
    leptris_last_error_position(&r.line, &r.column);
    return r;
}

/* 1-based line/byte-column of the first occurrence of needle. */
void position_of(const std::string& xml, const std::string& needle,
                 int* line, int* column) {
    size_t off = xml.find(needle);
    ASSERT_NE(off, std::string::npos) << "anchor not found: " << needle;
    int ln = 1;
    int col = 1;
    for (size_t i = 0; i < off; i++) {
        if (xml[i] == '\n') {
            ln++;
            col = 1;
        } else {
            col++;
        }
    }
    *line = ln;
    *column = col;
}

void expect_strict_ok(const std::string& xml) {
    SCOPED_TRACE(xml);
    StrictResult r = parse_with_flags(xml, LEPTRIS_PARSE_STRICT_WF);
    EXPECT_TRUE(r.parsed) << r.message;
    EXPECT_EQ(r.status, LEPTRIS_OK);
}

/* The error must be reported at `anchor` — the offending name or
 * reference — with a message containing msg_part. */
void expect_strict_fail(const std::string& xml, const std::string& anchor,
                        const std::string& msg_part) {
    SCOPED_TRACE(xml);
    StrictResult r = parse_with_flags(xml, LEPTRIS_PARSE_STRICT_WF);
    EXPECT_FALSE(r.parsed);
    EXPECT_EQ(r.status, LEPTRIS_ERROR_PARSE);
    EXPECT_NE(r.message.find(msg_part), std::string::npos)
        << "message: " << r.message;
    int line = 0;
    int col = 0;
    position_of(xml, anchor, &line, &col);
    EXPECT_EQ(r.line, line) << "message: " << r.message;
    EXPECT_EQ(r.column, col) << "message: " << r.message;
}

TEST(StrictWf, FlagValueIsAppendOnlyBit) {
    EXPECT_EQ(static_cast<unsigned>(LEPTRIS_PARSE_STRICT_WF), 512u);
}

/* ------------------------------------------------------------------ */
/* Positive: legal documents the strict pass must accept               */
/* ------------------------------------------------------------------ */

TEST(StrictWf, AcceptsWellFormedDocuments) {
    const char* docs[] = {
        "<root><child>hello</child></root>",
        "<r/>",
        "<r xmlns=\"urn:x\"><c/></r>",
        "<r xmlns:p=\"urn:x\"><p:c p:a=\"1\"/></r>",
        "<p:r xmlns:p=\"urn:x\"/>",
        "<r xml:lang=\"en\" xml:space=\"preserve\"/>",
        "<r xmlns:xml=\"http://www.w3.org/XML/1998/namespace\"/>",
        "<r xmlns=\"urn:x\"><c xmlns=\"\"/></r>",
        "<r xmlns=\"\"/>",
        "<r xmlns:p=\"urn:a\"><p:c xmlns:p=\"urn:b\"><p:d/></p:c></r>",
        "<r xmlns:p=\"urn:x\" xmlns:q=\"urn:x\" p:a=\"1\" q:b=\"2\"/>",
        "<r xmlns:p=\"urn:x\" p:a=\"1\" a=\"2\"/>",
        "<r>&amp;&lt;&gt;&quot;&apos;&#65;&#x42;</r>",
        "<r a=\"&amp;&#65;&#x42;\"/>",
        "<!DOCTYPE r [<!ENTITY e \"x\">]><r>&e;</r>",
        "<!DOCTYPE r [<!ENTITY e \"v\">]><r a=\"&e;\"/>",
        "<!DOCTYPE r SYSTEM \"foo.dtd\"><r>&ext;</r>",
        "<r><!-- <p:a/> &foo; --><![CDATA[<p:a/> &foo; ]]><?pi <x>?></r>",
        "<a><b/><c/></a>",
        "<r><a xmlns:p=\"urn:x\"><p:x/></a></r>",
        "<r>\x7F&#x7F;</r>",
        "<\xC3\xA9l\xC3\xA9ment/>",
        "<r \xC3\xA9=\"1\" a.b=\"2\"/>",
        "<r xmlns:p=\"urn:x\"><p:\xC3\xA9/></r>",
        "<r xmlns:xml=\"http://www.w3.org/XML/1998/&#110;amespace\"/>",
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!-- c -->\n<r/>",
        "<r><![CDATA[ ]]> </r>",
    };
    for (const char* xml : docs) expect_strict_ok(xml);
}

TEST(StrictWf, AcceptsParameterEntityDeclarationAsOpaque) {
    /* A parameter entity can declare general entities the pass cannot
     * see statically — the undeclared-entity check stays out of the way. */
    expect_strict_ok(
        "<!DOCTYPE r [<!ENTITY % pe SYSTEM \"x.dtd\"> %pe;]><r>&e;</r>");
    expect_strict_ok("<!DOCTYPE r [<!ENTITY % pe \"<!ENTITY e 'x'>\"> %pe;]>"
                     "<r>&e;</r>");
}

TEST(StrictWf, AcceptsManyAttributesAndDeepNesting) {
    std::string xml = "<r xmlns:p=\"urn:x\" xmlns:q=\"urn:x\"";
    for (int i = 0; i < 600; i++)
        xml += " a" + std::to_string(i) + "=\"v\"";
    xml += " p:z=\"1\" q:w=\"2\"/>";
    expect_strict_ok(xml);

    /* 200 levels stays inside the parser's default 256 depth limit while
     * exercising the validator's dynamic element/binding stacks. */
    std::string deep;
    for (int i = 0; i < 200; i++) deep += "<a>";
    for (int i = 0; i < 200; i++) deep += "</a>";
    expect_strict_ok(deep);
}

TEST(StrictWf, AcceptsWithOtherFlagsCombined) {
    StrictResult r = parse_with_flags(
        "<r xmlns=\"urn:x\"><c>t</c></r>",
        static_cast<LeptrisParseFlags>(LEPTRIS_PARSE_STRICT_WF |
                                       LEPTRIS_PARSE_DROP_WS_TEXT));
    EXPECT_TRUE(r.parsed) << r.message;
    EXPECT_EQ(r.status, LEPTRIS_OK);
}

/* ------------------------------------------------------------------ */
/* Default behavior unchanged: the flag is opt-in                      */
/* ------------------------------------------------------------------ */

TEST(StrictWf, DefaultLaneStillAcceptsWhatStrictRejects) {
    const char* docs[] = {
        "<p:a/>",
        "<:a/>",
        "<a:b:c/>",
        "<r xmlns:p=\"\"/>",
        "<r p:a=\"1\"/>",
    };
    for (const char* xml : docs) {
        StrictResult r = parse_with_flags(xml, LEPTRIS_PARSE_DEFAULT);
        EXPECT_TRUE(r.parsed) << xml << ": " << r.message;
        StrictResult s = parse_with_flags(xml, LEPTRIS_PARSE_STRICT_WF);
        EXPECT_FALSE(s.parsed) << xml;
    }
}

/* RECOVER must not soften the strict verdict. */
TEST(StrictWf, RecoverCannotSoftenStrictVerdict) {
    StrictResult r = parse_with_flags(
        "<r><p:a/></r>",
        static_cast<LeptrisParseFlags>(LEPTRIS_PARSE_STRICT_WF |
                                       LEPTRIS_PARSE_RECOVER));
    EXPECT_FALSE(r.parsed);
    EXPECT_EQ(r.status, LEPTRIS_ERROR_PARSE);
    EXPECT_NE(r.message.find("unbound namespace prefix"), std::string::npos)
        << r.message;
}

/* The options-struct carrier (leptris_parse_string_ex: recover field +
 * flags) must not soften it either — #547's empty-document fallback is
 * bypassed for STRICT_WF so the caller sees NULL + status + message. */
TEST(StrictWf, RecoverOptionStructCannotSoftenStrictVerdict) {
    const char xml[] = "<r><p:a/></r>";
    LeptrisParseOptions opts = {LEPTRIS_PARSE_STRICT_WF, -1, 0, 1, 0};
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc =
        leptris_parse_string_ex(xml, sizeof(xml) - 1, &opts, &st);
    EXPECT_EQ(doc, nullptr);
    EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);
    const char* msg = leptris_last_error();
    EXPECT_NE(std::string(msg ? msg : "").find("unbound namespace prefix"),
              std::string::npos)
        << (msg ? msg : "");
}

/* ------------------------------------------------------------------ */
/* Namespaces in XML 1.0: unbound prefixes                             */
/* ------------------------------------------------------------------ */

TEST(StrictWf, RejectsUnboundElementPrefix) {
    expect_strict_fail("<p:a/>", "p:a", "unbound namespace prefix 'p' on element");
    expect_strict_fail("<r><a><b:c/></a></r>", "b:c",
                       "unbound namespace prefix 'b' on element");
    expect_strict_fail("<r xmlns:p=\"urn:x\"><p:c><q:d/></p:c></r>", "q:d",
                       "unbound namespace prefix 'q' on element");
    /* Sibling scope: p's binding ends at </a>. */
    expect_strict_fail("<r><a xmlns:p=\"urn:x\"><p:x/></a><p:y/></r>", "p:y",
                       "unbound namespace prefix 'p' on element");
    /* Shadowing to a different URI in a child does not leak out. */
    expect_strict_fail(
        "<r xmlns=\"urn:x\"><c xmlns:p=\"urn:x\"><p:x/></c><p:y/></r>", "p:y",
        "unbound namespace prefix 'p' on element");
}

TEST(StrictWf, RejectsUnboundAttributePrefix) {
    expect_strict_fail("<r p:a=\"1\"/>", "p:a=",
                       "unbound namespace prefix 'p' on attribute");
    expect_strict_fail("<r xmlns:p=\"urn:x\"><c q:a=\"1\"/></r>", "q:a=",
                       "unbound namespace prefix 'q' on attribute");
    /* A binding declared on the element itself IS in scope for its own
     * attributes (covered positively), but a sibling/descendant
     * declaration is not in scope for an ancestor's attribute. */
    expect_strict_fail("<r p:a=\"1\"><c xmlns:p=\"urn:x\"/></r>", "p:a=",
                       "unbound namespace prefix 'p' on attribute");
}

TEST(StrictWf, RejectsUnboundPrefixDeeperInDocument) {
    std::string xml;
    for (int i = 0; i < 100; i++) xml += "<a>";
    xml += "<p:b/>";
    for (int i = 0; i < 100; i++) xml += "</a>";
    expect_strict_fail(xml, "p:b", "unbound namespace prefix 'p' on element");
}

/* ------------------------------------------------------------------ */
/* Namespaces: reserved xml / xmlns declarations                       */
/* ------------------------------------------------------------------ */

TEST(StrictWf, RejectsReservedXmlnsDeclarations) {
    expect_strict_fail("<r xmlns:xmlns=\"urn:x\"/>", "xmlns:xmlns",
                       "xmlns prefix cannot be declared");
    expect_strict_fail("<r xmlns:xml=\"urn:x\"/>", "xmlns:xml",
                       "xml prefix can only be bound to the XML namespace URI");
    expect_strict_fail("<r xmlns:x=\"http://www.w3.org/XML/1998/namespace\"/>",
                       "xmlns:x",
                       "XML namespace URI can only be bound to the xml prefix");
    expect_strict_fail("<r xmlns:x=\"http://www.w3.org/2000/xmlns/\"/>",
                       "xmlns:x", "xmlns namespace URI cannot be bound");
    expect_strict_fail("<r xmlns=\"http://www.w3.org/XML/1998/namespace\"/>",
                       "xmlns=", "default namespace cannot be the XML namespace");
    expect_strict_fail("<r xmlns=\"http://www.w3.org/2000/xmlns/\"/>",
                       "xmlns=", "default namespace cannot be the xmlns namespace");
    expect_strict_fail("<r xmlns:p=\"\"/>", "xmlns:p",
                       "cannot be bound to the empty URI");
    expect_strict_fail("<r xmlns=\"urn:x\"><c xmlns:p=\"\"/></r>", "xmlns:p",
                       "cannot be bound to the empty URI");
    /* Character references expand before the reserved-URI comparison. */
    expect_strict_fail(
        "<r xmlns=\"http://www.w3.org/XML/1998/&#110;amespace\"/>", "xmlns=",
        "default namespace cannot be the XML namespace");
    expect_strict_fail(
        "<r xmlns:x=\"http://www.w3.org/2000/&#120;mlns/\"/>", "xmlns:x",
        "xmlns namespace URI cannot be bound");
}

TEST(StrictWf, RejectsXmlnsPrefixOnElement) {
    expect_strict_fail("<xmlns:a/>", "xmlns:a",
                       "xmlns prefix cannot be used on an element");
    expect_strict_fail("<r><xmlns:a/></r>", "xmlns:a",
                       "xmlns prefix cannot be used on an element");
}

/* ------------------------------------------------------------------ */
/* Namespaces §6.3: duplicate expanded-name attributes                 */
/* ------------------------------------------------------------------ */

TEST(StrictWf, RejectsDuplicateExpandedNameAttributes) {
    expect_strict_fail(
        "<r xmlns:p=\"urn:x\" xmlns:q=\"urn:x\" p:a=\"1\" q:a=\"2\"/>",
        "q:a=\"2\"", "duplicate attribute: expanded name collides with 'p:a'");
    expect_strict_fail(
        "<r xmlns:a=\"urn:x\"><b xmlns:c=\"urn:x\" a:k=\"1\" c:k=\"2\"/></r>",
        "c:k=\"2\"", "duplicate attribute");
    /* Same prefix twice on the same element name — still duplicate. */
    expect_strict_fail("<r xmlns:p=\"urn:x\" p:a=\"1\" p:a=\"2\"/>",
                       "p:a=\"2\"", "duplicate attribute");
    /* xmlns declaration duplicated under different prefixes collides
     * too: both bind to the same expanded name ... but namespace decl
     * attributes are excluded from §6.3 (they are not normal attrs). */
    expect_strict_ok(
        "<r xmlns:p=\"urn:x\" xmlns:q=\"urn:x\"/>");
}

TEST(StrictWf, DuplicateCheckUsesFinalScopeUri) {
    /* Rebinding q to another URI makes the second q:a a different
     * expanded name. */
    expect_strict_ok(
        "<r xmlns:p=\"urn:x\" xmlns:q=\"urn:x\"><c xmlns:q=\"urn:y\" "
        "p:a=\"1\" q:a=\"2\"/></r>");
    /* Rebinding q to p's URI inside a child collides with p:a there. */
    expect_strict_fail(
        "<r xmlns:p=\"urn:x\" xmlns:q=\"urn:y\"><c xmlns:q=\"urn:x\" "
        "p:a=\"1\" q:a=\"2\"/></r>",
        "q:a=\"2\"", "duplicate attribute");
}

TEST(StrictWf, DuplicateCheckInLargeAttributeSet) {
    std::string xml = "<r xmlns:p=\"urn:x\" xmlns:q=\"urn:x\"";
    for (int i = 0; i < 400; i++)
        xml += " a" + std::to_string(i) + "=\"v\"";
    xml += " p:z=\"1\" q:z=\"2\"/>";
    expect_strict_fail(xml, "q:z=\"2\"", "duplicate attribute");
}

/* ------------------------------------------------------------------ */
/* QName / NCName lexical rules                                        */
/* ------------------------------------------------------------------ */

TEST(StrictWf, RejectsInvalidQNames) {
    expect_strict_fail("<:a/>", ":a", "element name ':a' is not a valid QName");
    expect_strict_fail("<a:/>", "a:", "element name 'a:' is not a valid QName");
    expect_strict_fail("<a:b:c/>", "a:b:c",
                       "element name 'a:b:c' is not a valid QName");
    expect_strict_fail("<r :a=\"1\"/>", ":a=",
                       "attribute name ':a' is not a valid QName");
    expect_strict_fail("<r a:=\"1\"/>", "a:=",
                       "attribute name 'a:' is not a valid QName");
    expect_strict_fail("<r a:b:c=\"1\"/>", "a:b:c",
                       "attribute name 'a:b:c' is not a valid QName");
    expect_strict_fail("<1a/>", "1a", "element name '1a' is not a valid QName");
    expect_strict_fail("<r -a=\"1\"/>", "-a=",
                       "attribute name '-a' is not a valid QName");
    /* U+00D7 MULTIPLICATION SIGN is outside NameStartChar. */
    expect_strict_fail(std::string("<") + "\xC3\x97" + "x/>", "\xC3\x97",
                       "is not a valid QName");
    /* U+00B7 MIDDLE DOT is a NameChar, not a NameStartChar. */
    expect_strict_fail(std::string("<") + "\xC2\xB7" + "x/>", "\xC2\xB7",
                       "is not a valid QName");
}

TEST(StrictWf, RejectsLeadingColonAttributeAfterDeclarations) {
    expect_strict_fail(
        "<r xmlns=\"urn:x\" xmlns:p=\"urn:y\" :bad=\"1\"/>", ":bad=",
        "attribute name ':bad' is not a valid QName");
}

/* ------------------------------------------------------------------ */
/* XML 1.0 §2.2 Char: illegal characters                               */
/* ------------------------------------------------------------------ */

TEST(StrictWf, RejectsIllegalLiteralCharacters) {
    expect_strict_fail(std::string("<r>") + "\x01" + "</r>", "\x01",
                       "invalid XML character U+0001");
    expect_strict_fail(std::string("<r a=\"") + "\x01" + "\"/>", "\x01",
                       "invalid XML character U+0001");
    expect_strict_fail(std::string("<r><!-- ") + "\x0B" + " --></r>", "\x0B",
                       "invalid XML character U+000B");
    expect_strict_fail(std::string("<r><![CDATA[") + "\x08" + "]]></r>",
                       "\x08", "invalid XML character U+0008");
    expect_strict_fail(std::string("<r>") + "\x1F" + "</r>", "\x1F",
                       "invalid XML character U+001F");
    expect_strict_fail(std::string("<r/>") + "\x0C", "\x0C",
                       "invalid XML character U+000C");
    /* Surrogate encoded in UTF-8 (CESU-8 ED A0 80) is not valid UTF-8. */
    expect_strict_fail(std::string("<r>") + "\xED\xA0\x80" + "</r>",
                       "\xED\xA0\x80", "invalid UTF-8 byte sequence");
    /* Invalid UTF-8 byte. */
    expect_strict_fail(std::string("<r>") + "\xFF" + "</r>", "\xFF",
                       "invalid UTF-8 byte sequence");
    /* U+FFFE encoded as EF BF BE. */
    expect_strict_fail(std::string("<r>") + "\xEF\xBF\xBE" + "</r>",
                       "\xEF\xBF\xBE", "invalid XML character U+FFFE");
    /* U+FFFF encoded as EF BF BF. */
    expect_strict_fail(std::string("<r>") + "\xEF\xBF\xBF" + "</r>",
                       "\xEF\xBF\xBF", "invalid XML character U+FFFF");
}

/* ------------------------------------------------------------------ */
/* XML 1.0 §4.1: character and entity references                       */
/* ------------------------------------------------------------------ */

TEST(StrictWf, RejectsIllegalCharacterReferences) {
    expect_strict_fail("<r>&#1;</r>", "&#1;",
                       "character reference to an illegal XML character "
                       "U+0001");
    expect_strict_fail("<r>&#0;</r>", "&#0;",
                       "character reference to an illegal XML character "
                       "U+0000");
    expect_strict_fail("<r>&#8;</r>", "&#8;",
                       "character reference to an illegal XML character "
                       "U+0008");
    expect_strict_fail("<r>&#xB;</r>", "&#xB;",
                       "character reference to an illegal XML character "
                       "U+000B");
    expect_strict_fail("<r>&#xD800;</r>", "&#xD800;",
                       "character reference to an illegal XML character "
                       "U+D800");
    expect_strict_fail("<r>&#xDFFF;</r>", "&#xDFFF;",
                       "character reference to an illegal XML character "
                       "U+DFFF");
    expect_strict_fail("<r>&#xFFFE;</r>", "&#xFFFE;",
                       "character reference to an illegal XML character "
                       "U+FFFE");
    expect_strict_fail("<r>&#xFFFF;</r>", "&#xFFFF;",
                       "character reference to an illegal XML character "
                       "U+FFFF");
    expect_strict_fail("<r>&#x110000;</r>", "&#x110000;",
                       "character reference to an out-of-range code point");
    expect_strict_fail("<r>&#1114112;</r>", "&#1114112;",
                       "character reference to an out-of-range code point");
    expect_strict_fail("<r a=\"&#8;\"/>", "&#8;",
                       "character reference to an illegal XML character "
                       "U+0008");
    expect_strict_fail("<r xmlns:p=\"urn:x\" p:a=\"&#1;\"/>", "&#1;",
                       "character reference to an illegal XML character "
                       "U+0001");
}

TEST(StrictWf, RejectsUndeclaredEntityReferences) {
    expect_strict_fail("<r>&foo;</r>", "&foo;",
                       "entity reference to undeclared entity 'foo'");
    expect_strict_fail("<r a=\"&foo;\"/>", "&foo;",
                       "entity reference to undeclared entity 'foo'");
    expect_strict_fail("<r a=\"x &amp; &bar; y\"/>", "&bar;",
                       "entity reference to undeclared entity 'bar'");
    expect_strict_fail("<!DOCTYPE r [<!ENTITY e \"x\">]><r>&f;</r>", "&f;",
                       "entity reference to undeclared entity 'f'");
    /* Declared in the internal subset is fine; the same name outside the
     * DTD's reach is not special-cased per element. */
    expect_strict_ok("<!DOCTYPE r [<!ENTITY f \"x\">]><r>&f;</r>");
}

/* ------------------------------------------------------------------ */
/* Error position across lines                                         */
/* ------------------------------------------------------------------ */

TEST(StrictWf, ErrorPositionIsLineAndColumn) {
    expect_strict_fail("<r>\n  <p:a/>\n</r>", "p:a",
                       "unbound namespace prefix 'p' on element");
    expect_strict_fail("<r>\n  <c>\n    <p:a/>\n  </c>\n</r>", "p:a",
                       "unbound namespace prefix 'p' on element");
    expect_strict_fail("<r\n  p:a=\"1\">\n</r>", "p:a=",
                       "unbound namespace prefix 'p' on attribute");
    expect_strict_fail("<r>\n  <c a=\"1\" a=\"2\"/>\n</r>", "a=\"2\"",
                       "duplicate attribute");
    expect_strict_fail("<r>\n  &#8;\n</r>", "&#8;",
                       "character reference to an illegal XML character "
                       "U+0008");
}

/* ------------------------------------------------------------------ */
/* XML 1.1 (§2.2 Char / RestrictedChar) — leptris#2607 slice 2          */
/* ------------------------------------------------------------------ */

TEST(StrictWf, Xml11LiteralRestrictedCharactersRejected) {
    const std::string decl = "<?xml version=\"1.1\"?>";
    /* Restricted chars may only appear as character references. */
    expect_strict_fail(decl + std::string("<r>") + "\x01" + "</r>", "\x01",
                       "restricted XML 1.1 character U+0001 must be a "
                       "character reference");
    expect_strict_fail(decl + std::string("<r>") + "\x0B" + "</r>", "\x0B",
                       "restricted XML 1.1 character U+000B must be a "
                       "character reference");
    expect_strict_fail(decl + std::string("<r>") + "\x1F" + "</r>", "\x1F",
                       "restricted XML 1.1 character U+001F must be a "
                       "character reference");
    /* U+007F DEL and U+0086 (C2 86) are restricted in XML 1.1. */
    expect_strict_fail(decl + std::string("<r>") + "\x7F" + "</r>", "\x7F",
                       "restricted XML 1.1 character U+007F must be a "
                       "character reference");
    expect_strict_fail(decl + std::string("<r>") + "\xC2\x86" + "</r>",
                       "\xC2\x86",
                       "restricted XML 1.1 character U+0086 must be a "
                       "character reference");
    /* The same holds inside attribute values. */
    expect_strict_fail(decl + std::string("<r a=\"") + "\x01" + "\"/>", "\x01",
                       "restricted XML 1.1 character U+0001 must be a "
                       "character reference");
    /* NUL stays illegal in XML 1.1 (not a Char at all). */
    const std::string nul("\x00", 1);
    expect_strict_fail(decl + std::string("<r>") + nul + "</r>", nul,
                       "invalid XML character U+0000");
}

TEST(StrictWf, Xml11CharacterReferencesAccepted) {
    const std::string decl = "<?xml version=\"1.1\"?>";
    expect_strict_ok(decl + "<r>&#x1;</r>");
    expect_strict_ok(decl + "<r a=\"&#x1;&#xB;&#x1F;&#x7F;&#x86;\"/>");
    expect_strict_ok(decl + "<r>&#1;&#8;&#12;&#31;</r>");
    /* NEL (U+0085) is not restricted and is an ordinary Char in 1.1. */
    expect_strict_ok(decl + std::string("<r>") + "\xC2\x85" + "</r>");
    /* XML 1.1 still rejects #x0, surrogates and out-of-range refs. */
    expect_strict_fail(decl + "<r>&#0;</r>", "&#0;",
                       "character reference to an illegal XML character "
                       "U+0000");
    expect_strict_fail(decl + "<r>&#xD800;</r>", "&#xD800;",
                       "character reference to an illegal XML character "
                       "U+D800");
    expect_strict_fail(decl + "<r>&#xFFFE;</r>", "&#xFFFE;",
                       "character reference to an illegal XML character "
                       "U+FFFE");
    expect_strict_fail(decl + "<r>&#x110000;</r>", "&#x110000;",
                       "character reference to an out-of-range code point");
}

TEST(StrictWf, Xml10StillRejectsRestrictedCharacterReferences) {
    /* No declaration / version="1.0": &#x1; stays illegal. */
    expect_strict_fail("<r>&#x1;</r>", "&#x1;",
                       "character reference to an illegal XML character "
                       "U+0001");
    expect_strict_fail("<?xml version=\"1.0\"?><r>&#x1;</r>", "&#x1;",
                       "character reference to an illegal XML character "
                       "U+0001");
    /* A version="1.1" declaration that does not open the document does
     * not unlock the XML 1.1 production. */
    expect_strict_fail(" <!-- c --><?xml version=\"1.1\"?><r>&#x1;</r>",
                       "&#x1;",
                       "character reference to an illegal XML character "
                       "U+0001");
}

/* ------------------------------------------------------------------ */
/* Attribute-value normalization of namespace declarations              */
/* ------------------------------------------------------------------ */

TEST(StrictWf, NamespaceValueCharacterReferenceCollidesDuplicate) {
    /* xmlns:q="&#117;rn:x" binds the same namespace URI as urn:x. */
    expect_strict_fail(
        "<r xmlns:p=\"urn:x\" xmlns:q=\"&#117;rn:x\" p:a=\"1\" q:a=\"2\"/>",
        "q:a=", "duplicate attribute");
    expect_strict_fail(
        "<r xmlns:p=\"urn:x\" xmlns:q=\"urn:x\" p:a=\"1\" q:a=\"2\"/>",
        "q:a=", "duplicate attribute");
    /* &#32; is a space: xmlns:q="a&#32;b" == xmlns:p="a b". */
    expect_strict_fail(
        "<r xmlns:p=\"a b\" xmlns:q=\"a&#32;b\" p:a=\"1\" q:a=\"2\"/>",
        "q:a=", "duplicate attribute");
    /* Distinct URIs stay distinct. */
    expect_strict_ok(
        "<r xmlns:p=\"urn:x\" xmlns:q=\"urn:y\" p:a=\"1\" q:a=\"2\"/>");
    /* A character reference to TAB stays a tab: "urn:x\t" does not
     * collide with "urn:x". */
    expect_strict_ok(
        "<r xmlns:p=\"urn:x\" xmlns:q=\"urn:x&#9;\" p:a=\"1\" q:a=\"2\"/>");
}

TEST(StrictWf, NamespaceValueReservedUriViaReference) {
    /* &#99; -> c: the XML NS is recognized under its escaped spelling. */
    expect_strict_ok(
        "<r xmlns:xml=\"http://www.w3.org/XML/1998/namespa&#99;e\"/>");
    /* Literal whitespace normalizes to a space, so this is not the XML
     * namespace URI. */
    expect_strict_fail(
        "<r xmlns:xml=\"http://www.w3.org/XML/1998/namespace \"/>",
        "xmlns:xml",
        "the xml prefix can only be bound to the XML namespace URI");
    expect_strict_fail(
        "<r xmlns:p=\"http://www.w3.org/XML/1998/&#110;amespace\"/>",
        "xmlns:p=",
        "the XML namespace URI can only be bound to the xml prefix");
}

TEST(StrictWf, NamespaceValueExpandsInternalEntities) {
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY ns \"urn:x\">]>"
        "<r xmlns:p=\"&ns;\" xmlns:q=\"urn:x\" p:a=\"1\" q:a=\"2\"/>",
        "q:a=", "duplicate attribute");
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY ns \"&#117;rn:x\">]>"
        "<r xmlns:p=\"urn:x\" xmlns:q=\"&ns;\" p:a=\"1\" q:a=\"2\"/>",
        "q:a=", "duplicate attribute");
}

/* ------------------------------------------------------------------ */
/* Namespaces in XML 1.1 §3: prefix undeclaration (xmlns:p="")          */
/* ------------------------------------------------------------------ */

TEST(StrictWf, Xml11PrefixUndeclarationAllowed) {
    const std::string decl = "<?xml version=\"1.1\"?>";
    /* Namespaces in XML 1.1 §3: xmlns:p="" undeclares p. */
    expect_strict_ok(decl + "<r xmlns:p=\"\"/>");
    expect_strict_ok(decl + "<r xmlns:p=\"urn:x\"><c xmlns:p=\"\"/></r>");
    /* The subtree under an undeclaration may not use p, but other
     * names, unprefixed names and the default namespace still work. */
    expect_strict_ok(decl +
                     "<r xmlns:p=\"urn:x\"><c xmlns:p=\"\"><d/></c></r>");
    expect_strict_ok(decl + "<r xmlns:p=\"urn:x\" xmlns=\"urn:d\">"
                            "<c xmlns:p=\"\"><d/></c></r>");
    /* p may be re-bound below the undeclaration. */
    expect_strict_ok(decl + "<r xmlns:p=\"urn:x\"><c xmlns:p=\"\">"
                            "<p:d xmlns:p=\"urn:y\"/></c></r>");
    /* An undeclared prefix no longer collides with an outer binding. */
    expect_strict_ok(decl + "<r xmlns:p=\"urn:x\"><c xmlns:p=\"\" "
                            "xmlns:q=\"urn:x\"/></r>");
    /* Undeclaration of a never-bound prefix is harmless. */
    expect_strict_ok(decl + "<r xmlns:q=\"\"><c/></r>");
    /* A character reference to a space is not an undeclaration. */
    expect_strict_ok(decl + "<r xmlns:p=\"&#32;\"/>");
}

TEST(StrictWf, Xml11UndeclaredPrefixRejectedWhenUsed) {
    const std::string decl = "<?xml version=\"1.1\"?>";
    /* Element QName using the undeclared prefix on the same element. */
    expect_strict_fail(decl + "<r xmlns:p=\"\"><p:d/></r>", "p:d",
                       "unbound namespace prefix 'p' on element");
    /* The undeclaration shadows the outer binding. */
    expect_strict_fail(
        decl + "<r xmlns:p=\"urn:x\"><c xmlns:p=\"\"><p:d/></c></r>",
        "p:d", "unbound namespace prefix 'p' on element");
    /* Descendants inherit the undeclared state. */
    expect_strict_fail(
        decl + "<r xmlns:p=\"urn:x\"><c xmlns:p=\"\"><d><p:e/></d></c></r>",
        "p:e", "unbound namespace prefix 'p' on element");
    /* Attribute QName using the undeclared prefix. */
    expect_strict_fail(
        decl + "<r xmlns:p=\"urn:x\"><c xmlns:p=\"\" p:a=\"1\"/></r>",
        "p:a=", "unbound namespace prefix 'p' on attribute");
    /* A sibling after the undeclared subtree gets the outer binding
     * back (the undeclaration is scoped to the declaring element). */
    expect_strict_ok(
        decl + "<r xmlns:p=\"urn:x\"><c xmlns:p=\"\"/><p:d/></r>");
}

TEST(StrictWf, Xml10EmptyPrefixStillRejected) {
    /* XML 1.0 forbids xmlns:p="" regardless of the declaration form. */
    expect_strict_fail("<?xml version=\"1.0\"?><r xmlns:p=\"\"/>", "xmlns:p",
                       "cannot be bound to the empty URI");
    expect_strict_fail(
        "<?xml version=\"1.0\"?><r xmlns:p=\"urn:x\"><c xmlns:p=\"\"/></r>",
        "xmlns:p=\"\"", "cannot be bound to the empty URI");
    /* Reserved declarations stay rejected under XML 1.1. */
    expect_strict_fail("<?xml version=\"1.1\"?><r xmlns:xmlns=\"\"/>",
                       "xmlns:xmlns", "xmlns prefix cannot be declared");
    expect_strict_fail("<?xml version=\"1.1\"?><r xmlns:xml=\"\"/>",
                       "xmlns:xml",
                       "xml prefix can only be bound to the XML namespace URI");
}

/* ------------------------------------------------------------------ */
/* XML 1.1 §2.11: literal NEL (U+0085) and LS (U+2028) are line ends  */
/* ------------------------------------------------------------------ */

TEST(StrictWf, Xml11NelLsNormalizeInNamespaceValues) {
    const std::string decl = "<?xml version=\"1.1\"?>";
    const std::string nel = "\xC2\x85";
    const std::string ls = "\xE2\x80\xA8";
    /* a<NEL>b normalizes to "a b", colliding with p="a b". */
    expect_strict_fail(
        decl + "<r xmlns:p=\"a b\" xmlns:q=\"a" + nel + "b\" "
               "p:k=\"1\" q:k=\"2\"/>",
        "q:k=", "duplicate attribute");
    expect_strict_fail(
        decl + "<r xmlns:p=\"a b\" xmlns:q=\"a" + ls + "b\" "
               "p:k=\"1\" q:k=\"2\"/>",
        "q:k=", "duplicate attribute");
    /* Character references are not line ends: &#x85; / &#x2028; stay
     * themselves and do not collide with "a b". */
    expect_strict_ok(
        decl + "<r xmlns:p=\"a b\" xmlns:q=\"a&#x85;b\" "
               "p:k=\"1\" q:k=\"2\"/>");
    expect_strict_ok(
        decl + "<r xmlns:p=\"a b\" xmlns:q=\"a&#x2028;b\" "
               "p:k=\"1\" q:k=\"2\"/>");
    /* Under XML 1.0 a literal NEL is an ordinary character. */
    expect_strict_ok(
        "<r xmlns:p=\"a b\" xmlns:q=\"a" + nel + "b\" "
        "p:k=\"1\" q:k=\"2\"/>");
}

/* ------------------------------------------------------------------ */
/* DTD/entity well-formedness constraints — #2607 slice 4              */
/* ------------------------------------------------------------------ */

TEST(StrictWf, RejectsReferenceToUnparsedEntity) {
    const std::string unparsed =
        "<!DOCTYPE r [<!NOTATION g SYSTEM \"gif\">"
        "<!ENTITY logo SYSTEM \"l.gif\" NDATA g>]>";
    /* WFC: Parsed Entity (XML 1.0 §4.1) — content and attribute values. */
    expect_strict_fail(unparsed + "<r>&logo;</r>", "&logo;",
                       "entity reference to unparsed entity 'logo'");
    expect_strict_fail(unparsed + "<r a=\"&logo;\"/>", "&logo;",
                       "entity reference to unparsed entity 'logo'");
    /* ATTLIST default value. */
    expect_strict_fail(
        "<!DOCTYPE r [<!NOTATION g SYSTEM \"gif\">"
        "<!ENTITY logo SYSTEM \"l.gif\" NDATA g>"
        "<!ATTLIST r a CDATA \"&logo;\">]><r/>",
        "&logo;", "entity reference to unparsed entity 'logo'");
    /* Entity value (the reference itself is forbidden). */
    expect_strict_fail(
        "<!DOCTYPE r [<!NOTATION g SYSTEM \"gif\">"
        "<!ENTITY u SYSTEM \"u.gif\" NDATA g>"
        "<!ENTITY a \"&u;\">]><r/>",
        "&u;", "entity reference to unparsed entity 'u'");
    /* Indirect through internal replacement text (content and attr). */
    expect_strict_fail(
        "<!DOCTYPE r [<!NOTATION g SYSTEM \"gif\">"
        "<!ENTITY u SYSTEM \"u.gif\" NDATA g>"
        "<!ENTITY a \"&u;\">]><r>&a;</r>",
        "&u;", "entity reference to unparsed entity 'u'");
    expect_strict_fail(
        "<!DOCTYPE r [<!NOTATION g SYSTEM \"gif\">"
        "<!ENTITY u SYSTEM \"u.gif\" NDATA g>"
        "<!ENTITY a \"&u;\">]><r x=\"&a;\"/>",
        "&u;", "entity reference to unparsed entity 'u'");
    /* Reference composed by a character reference in the entity value. */
    expect_strict_fail(
        "<!DOCTYPE r [<!NOTATION g SYSTEM \"gif\">"
        "<!ENTITY u SYSTEM \"u.gif\" NDATA g>"
        "<!ENTITY a \"&#38;u;\">]><r>&a;</r>",
        "&#38;u;", "entity reference to unparsed entity 'u'");
    /* Naming the unparsed entity literally (not as a reference) is legal. */
    expect_strict_ok(
        "<!DOCTYPE r [<!NOTATION g SYSTEM \"gif\">"
        "<!ENTITY logo SYSTEM \"l.gif\" NDATA g>"
        "<!ATTLIST r a ENTITY #IMPLIED>]><r a=\"logo\"/>");
    /* Unreferenced unparsed entity declaration is legal. */
    expect_strict_ok(unparsed + "<r/>");
}

TEST(StrictWf, RejectsExternalEntityReferenceInAttributeValue) {
    /* WFC: No External Entity References (XML 1.0 §3.1). */
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY ext SYSTEM \"x\">]><r a=\"&ext;\"/>",
        "&ext;", "attribute value references external entity 'ext'");
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY ext SYSTEM \"x\">"
        "<!ENTITY a \"&ext;\">]><r x=\"&a;\"/>",
        "&ext;", "attribute value references external entity 'ext'");
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY a \"&#38;ext;\">"
        "<!ENTITY ext SYSTEM \"x\">]><r x=\"&a;\"/>",
        "&#38;ext;", "attribute value references external entity 'ext'");
    /* Namespace declaration values are attribute values too. */
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY ext SYSTEM \"x\">]><r xmlns:p=\"&ext;\"/>",
        "&ext;", "attribute value references external entity 'ext'");
    /* ATTLIST default values (direct and indirect). */
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY ext SYSTEM \"x\">"
        "<!ATTLIST r a CDATA \"&ext;\">]><r/>",
        "&ext;", "attribute value references external entity 'ext'");
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY ext SYSTEM \"x\">"
        "<!ENTITY a \"y&ext;\"><!ATTLIST r a CDATA \"&a;\">]><r/>",
        "&ext;", "attribute value references external entity 'ext'");
    /* External entity references in content are allowed. */
    expect_strict_ok(
        "<!DOCTYPE r [<!ENTITY ext SYSTEM \"x\">]><r>&ext;</r>");
    /* Replacement text without '<' or external refs stays legal in attrs. */
    expect_strict_ok(
        "<!DOCTYPE r [<!ENTITY a \"&#38;#60;\">]><r x=\"&a;\"/>");
    expect_strict_ok(
        "<!DOCTYPE r [<!ENTITY e \"&lt;\">]><r a=\"&e;\"/>");
}

TEST(StrictWf, RejectsLtInEntityReplacementTextInAttributeValues) {
    /* WFC: No < in Attribute Values (XML 1.0 §3.1). */
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY e \"<b/>\">]><r a=\"&e;\"/>", "&e;",
        "entity 'e' referenced in an attribute value must not contain '<'");
    /* Character reference in the entity value decodes to '<' in the
     * replacement text (§4.5). */
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY e \"&#60;\">]><r a=\"&e;\"/>", "&e;",
        "entity 'e' referenced in an attribute value must not contain '<'");
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY a \"&b;\"><!ENTITY b \"&#60;\">]"
        "><r a=\"&a;\"/>",
        "&b;",
        "entity 'b' referenced in an attribute value must not contain '<'");
    /* ATTLIST default values. */
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY e \"<b/>\">"
        "<!ATTLIST r a CDATA \"&e;\">]><r/>",
        "&e;",
        "entity 'e' referenced in an attribute value must not contain '<'");
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY e \"&#60;\">"
        "<!ATTLIST r a CDATA \"&e;\">]><r/>",
        "&e;",
        "entity 'e' referenced in an attribute value must not contain '<'");
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY a \"&b;\"><!ENTITY b \"&#60;\">"
        "<!ATTLIST r a CDATA \"&a;\">]><r/>",
        "&b;",
        "entity 'b' referenced in an attribute value must not contain '<'");
    /* Double-escaped: replacement text is the five characters "&#60;",
     * which contains no '<' and is legal in an attribute value. */
    expect_strict_ok(
        "<!DOCTYPE r [<!ENTITY e \"&#38;#60;\">]><r a=\"&e;\"/>");
    /* A char reference directly in the attribute value is legal. */
    expect_strict_ok(
        "<!DOCTYPE r [<!ATTLIST r a CDATA \"&#60;\">]><r a=\"&#60;\"/>");
    /* < in replacement text is fine in content (it is markup there). */
    expect_strict_ok(
        "<!DOCTYPE r [<!ENTITY e \"<b/>\">]><r>&e;</r>");
}

TEST(StrictWf, RejectsUndeclaredEntityInEntityValue) {
    /* WFC: Entity Declared (XML 1.0 §4.1) on internal-subset EntityValue. */
    expect_strict_fail("<!DOCTYPE r [<!ENTITY e \"&foo;\">]><r/>", "&foo;",
                       "entity reference to undeclared entity 'foo'");
    expect_strict_fail(
        "<?xml version=\"1.0\" standalone=\"yes\"?>"
        "<!DOCTYPE r SYSTEM \"x.dtd\" [<!ENTITY e \"&foo;\">]><r/>",
        "&foo;", "entity reference to undeclared entity 'foo'");
    /* Forward references in entity values are allowed (only default
     * values have the declaration-precedes rule). */
    expect_strict_ok(
        "<!DOCTYPE r [<!ENTITY e \"&f;\"><!ENTITY f \"x\">]><r>&e;</r>");
    /* Predefined entities need no declaration. */
    expect_strict_ok("<!DOCTYPE r [<!ENTITY e \"&amp;&lt;&gt;&apos;&quot;\">"
                     "]> <r>&e;</r>");
    /* External subset present and not standalone: declarations may be
     * external, so the name stays opaque. */
    expect_strict_ok(
        "<!DOCTYPE r SYSTEM \"x.dtd\" [<!ENTITY e \"&foo;\">]><r/>");
    /* Character-reference-composed reference is checked at expansion. */
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY a \"&#38;foo;\">]><r>&a;</r>", "&#38;foo;",
        "entity reference to undeclared entity 'foo'");
}

TEST(StrictWf, RejectsStandaloneYesUndeclaredEntityWithExternalSubset) {
    /* WFC: Entity Declared — standalone="yes" requires internal-subset
     * declarations even when an external subset is declared. */
    expect_strict_fail(
        "<?xml version=\"1.0\" standalone=\"yes\"?>"
        "<!DOCTYPE r SYSTEM \"x.dtd\"><r>&ext;</r>",
        "&ext;", "entity reference to undeclared entity 'ext'");
    expect_strict_fail(
        "<?xml version=\"1.0\" standalone=\"yes\"?>"
        "<!DOCTYPE r SYSTEM \"x.dtd\"><r a=\"&ext;\"/>",
        "&ext;", "entity reference to undeclared entity 'ext'");
    expect_strict_fail(
        "<?xml version=\"1.0\" standalone=\"yes\"?>"
        "<!DOCTYPE r SYSTEM \"x.dtd\" [<!ATTLIST r a CDATA \"&e;\">]><r/>",
        "&e;", "entity reference to undeclared entity 'e'");
    /* Internal declaration satisfies standalone="yes". */
    expect_strict_ok(
        "<?xml version=\"1.0\" standalone=\"yes\"?>"
        "<!DOCTYPE r SYSTEM \"x.dtd\" [<!ENTITY e \"x\">]><r>&e;</r>");
    /* standalone="no" / omitted keeps the external subset opaque. */
    expect_strict_ok(
        "<?xml version=\"1.0\" standalone=\"no\"?>"
        "<!DOCTYPE r SYSTEM \"x.dtd\"><r>&ext;</r>");
    expect_strict_ok(
        "<!DOCTYPE r SYSTEM \"x.dtd\"><r a=\"&ext;\"/>");
    /* A PE reference keeps the declarations opaque even under
     * standalone="yes" (an internal PE may declare the entity). */
    expect_strict_ok(
        "<?xml version=\"1.0\" standalone=\"yes\"?>"
        "<!DOCTYPE r [<!ENTITY % pe \"<!ENTITY e 'x'>\"> %pe;]><r>&e;</r>");
}

TEST(StrictWf, RejectsAtlistDefaultEntityOrdering) {
    /* WFC: Entity Declared — the declaration of a general entity MUST
     * precede any reference to it in an attribute-list default value. */
    expect_strict_fail(
        "<!DOCTYPE r [<!ATTLIST r a CDATA \"&e;\"><!ENTITY e \"x\">]><r/>",
        "&e;",
        "entity 'e' must be declared before it is referenced in an "
        "attribute default value");
    expect_strict_fail(
        "<!DOCTYPE r [<!ATTLIST r a CDATA #FIXED \"&e;\">"
        "<!ENTITY e \"x\">]><r/>",
        "&e;",
        "entity 'e' must be declared before it is referenced in an "
        "attribute default value");
    expect_strict_fail(
        "<!DOCTYPE r [<!ATTLIST r a CDATA \"&foo;\">]><r/>", "&foo;",
        "entity reference to undeclared entity 'foo'");
    /* Declared before the ATTLIST is fine, as is a later duplicate. */
    expect_strict_ok(
        "<!DOCTYPE r [<!ENTITY e \"v\"><!ATTLIST r a CDATA \"&e;\">]><r/>");
    expect_strict_ok(
        "<!DOCTYPE r [<!ENTITY e \"v\"><!ATTLIST r a CDATA \"&e;\">"
        "<!ENTITY e \"w\">]><r/>");
    /* Predefined entities need no declaration. */
    expect_strict_ok(
        "<!DOCTYPE r [<!ATTLIST r a CDATA \"&amp;\">]><r/>");
    /* Indirect reference through an earlier entity: the direct reference
     * precedes, so the WFC is met (the indirect ordering rule is a
     * validity constraint, §4.1 VC: Entity Declared). */
    expect_strict_ok(
        "<!DOCTYPE r [<!ENTITY e \"&f;\"><!ATTLIST r a CDATA \"&e;\">"
        "<!ENTITY f \"x\">]><r/>");
}

TEST(StrictWf, RejectsParameterEntityReferenceWithoutPriorDeclaration) {
    /* WFC/VC Entity Declared and §2.8: a PE reference in the internal
     * subset must resolve to a declaration (which must precede it) when
     * no external subset can supply it. */
    expect_strict_fail("<!DOCTYPE r [%pe;]><r/>", "%pe;",
                       "reference to undeclared parameter entity 'pe'");
    expect_strict_fail("<!DOCTYPE r [%pe; <!ENTITY % pe \"\">]><r/>", "%pe;",
                       "parameter entity 'pe' must be declared before it is "
                       "referenced");
    expect_strict_fail(
        "<?xml version=\"1.0\" standalone=\"yes\"?>"
        "<!DOCTYPE r SYSTEM \"x.dtd\" [%pe;]><r/>",
        "%pe;", "reference to undeclared parameter entity 'pe'");
    expect_strict_fail(
        "<?xml version=\"1.0\" standalone=\"yes\"?>"
        "<!DOCTYPE r SYSTEM \"x.dtd\" [%pe; <!ENTITY % pe \"\">]><r/>",
        "%pe;",
        "parameter entity 'pe' must be declared before it is referenced");
    /* An external subset may supply the PE declaration when not
     * standalone — accepted. */
    expect_strict_ok(
        "<!DOCTYPE r SYSTEM \"x.dtd\" [%pe;]><r/>");
    /* A PE declaration without any reference does not make content
     * entity references opaque. */
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY % pe SYSTEM \"x.dtd\">]><r>&e;</r>", "&e;",
        "entity reference to undeclared entity 'e'");
    /* Declared before use, with or without standalone. */
    expect_strict_ok(
        "<!DOCTYPE r [<!ENTITY % pe \"\"> %pe;]><r/>");
    expect_strict_ok(
        "<?xml version=\"1.0\" standalone=\"yes\"?>"
        "<!DOCTYPE r [<!ENTITY % pe \"\"> %pe;]><r/>");
}

TEST(StrictWf, RejectsRecursiveEntityDeclarations) {
    /* WFC: No Recursion (XML 1.0 §4.1). */
    expect_strict_fail("<!DOCTYPE r [<!ENTITY a \"&a;\">]><r/>", "&a;",
                       "entity 'a' contains a recursive reference to itself");
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY a \"&b;\"><!ENTITY b \"&a;\">]><r/>", "&a;",
        "entity 'a' contains a recursive reference to itself");
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY a \"&b;\"><!ENTITY b \"&c;\">"
        "<!ENTITY c \"&a;\">]><r/>",
        "&a;", "entity 'a' contains a recursive reference to itself");
    /* Character references in the entity value produce a reference in
     * the replacement text (§4.5). */
    expect_strict_fail("<!DOCTYPE r [<!ENTITY a \"&#38;a;\">]><r/>",
                       "&#38;a;",
                       "entity 'a' contains a recursive reference to itself");
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY a \"&#38;b;\"><!ENTITY b \"&a;\">]><r/>",
        "&a;", "entity 'a' contains a recursive reference to itself");
    /* First declaration is binding: a recursive first declaration stays
     * recursive despite a later duplicate. */
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY a \"&a;\"><!ENTITY a \"x\">]><r/>", "&a;",
        "entity 'a' contains a recursive reference to itself");
    /* A later duplicate cannot make the first (non-recursive) binding
     * recursive. */
    expect_strict_ok(
        "<!DOCTYPE r [<!ENTITY a \"x\"><!ENTITY a \"&a;\">]><r>&a;</r>");
    /* Non-recursive chains and external entities are fine. */
    expect_strict_ok(
        "<!DOCTYPE r [<!ENTITY a \"&b;\"><!ENTITY b \"x\">]><r>&a;</r>");
    expect_strict_ok(
        "<!DOCTYPE r [<!ENTITY a SYSTEM \"x\"><!ENTITY b \"&a;\">]><r/>");
    /* A character reference to '&' followed by literal text is a
     * character reference in the replacement text, not a new entity
     * reference. */
    expect_strict_ok("<!DOCTYPE r [<!ENTITY a \"&#38;#38;\">]><r/>");
}

TEST(StrictWf, RejectsInvalidPredefinedEntityRedeclarations) {
    /* XML 1.0 §4.6: redeclaring amp/lt must use a character reference
     * to the character; gt/apos/quot the character or a character
     * reference to it. */
    expect_strict_fail("<!DOCTYPE r [<!ENTITY amp \"x\">]><r/>",
                       "amp \"x\"",
                       "predefined entity 'amp' can only be declared as a "
                       "character reference to '&'");
    expect_strict_fail("<!DOCTYPE r [<!ENTITY lt \"&#60;\">]><r/>",
                       "lt \"&#60;\"",
                       "predefined entity 'lt' can only be declared as a "
                       "character reference to '<'");
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY amp SYSTEM \"x\">]><r/>", "amp SYSTEM",
        "predefined entity 'amp' can only be declared as a character "
        "reference to '&'");
    expect_strict_fail("<!DOCTYPE r [<!ENTITY gt \"ab\">]><r/>", "gt \"ab\"",
                       "predefined entity 'gt' can only be declared as its "
                       "character or a character reference to it");
    expect_strict_fail("<!DOCTYPE r [<!ENTITY quot \"x\">]><r/>",
                       "quot \"x\"",
                       "predefined entity 'quot' can only be declared as its "
                       "character or a character reference to it");
    /* Prescribed forms (decimal, hex, single character). */
    expect_strict_ok(
        "<!DOCTYPE r [<!ENTITY amp \"&#38;#38;\">]><r>&amp;</r>");
    expect_strict_ok(
        "<!DOCTYPE r [<!ENTITY lt \"&#38;#x3C;\">]><r>&lt;</r>");
    expect_strict_ok(
        "<!DOCTYPE r [<!ENTITY gt \">\">]><r>&gt;</r>");
    expect_strict_ok(
        "<!DOCTYPE r [<!ENTITY apos \"'\">]><r>&apos;</r>");
    expect_strict_ok(
        "<!DOCTYPE r [<!ENTITY quot \"&#34;\">]><r>&quot;</r>");
    /* A parameter entity named like a predefined entity is unrelated. */
    expect_strict_ok("<!DOCTYPE r [<!ENTITY % amp \"x\">]><r/>");
}

TEST(StrictWf, RejectsMisplacedOrDuplicateDoctype) {
    /* XML 1.0 §2.8 doctypedecl placement. */
    expect_strict_fail("<!DOCTYPE r><!DOCTYPE r><r/>", "<!DOCTYPE r><r/>",
                       "multiple DOCTYPE declarations are not allowed");
    expect_strict_fail(
        "<!DOCTYPE r><!--x--><!DOCTYPE r><r/>", "<!DOCTYPE r><r/>",
        "multiple DOCTYPE declarations are not allowed");
    expect_strict_fail("<r/><!DOCTYPE r>", "<!DOCTYPE r>",
                       "DOCTYPE declaration must precede the root element");
    expect_strict_fail("<r></r><!DOCTYPE r>", "<!DOCTYPE r>",
                       "DOCTYPE declaration must precede the root element");
    /* A DOCTYPE nested inside the internal subset is not a markup
     * declaration (deferred to the parser proper's DTD grammar). */
    expect_strict_fail("<!DOCTYPE r [<!DOCTYPE x>]><r/>", "<!DOCTYPE x",
                       "invalid markup declaration");
    /* Misc before the single DOCTYPE stays legal. */
    expect_strict_ok("<!-- c --><?pi x?><!DOCTYPE r><r/>");
}

TEST(StrictWf, DuplicateDeclarationFirstBindingWins) {
    /* XML 1.0 §4.2: the first declaration encountered is binding. */
    expect_strict_ok(
        "<!DOCTYPE r [<!ENTITY e \"a\"><!ENTITY e \"b\">]><r>&e;</r>");
    /* First declaration is unparsed: still an unparsed entity. */
    expect_strict_fail(
        "<!DOCTYPE r [<!NOTATION g SYSTEM \"gif\">"
        "<!ENTITY u SYSTEM \"u.gif\" NDATA g><!ENTITY u \"x\">]><r>&u;</r>",
        "&u;", "entity reference to unparsed entity 'u'");
    /* First declaration is parsed: the later NDATA duplicate is ignored. */
    expect_strict_ok(
        "<!DOCTYPE r [<!NOTATION g SYSTEM \"gif\">"
        "<!ENTITY u \"x\"><!ENTITY u SYSTEM \"u.gif\" NDATA g>]><r>&u;</r>");
    /* A duplicate's value is not validated as the binding declaration. */
    expect_strict_ok(
        "<!DOCTYPE r [<!ENTITY e \"a\"><!ENTITY e \"&undecl;\">]><r>&e;</r>");
}

TEST(StrictWf, PEsInInternalSubsetWithinMarkupDeclarationsRejected) {
    /* WFC: PEs in Internal Subset (XML 1.0 §2.8) — the parser proper
     * owns the DTD grammar diagnostics. */
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY % pe \"x\">"
        "<!ENTITY e \"a%pe;b\">]><r>&e;</r>",
        "%pe;", "PEReferences forbidden in internal subset");
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY % pe \"x\"> <!ELEMENT r (%pe;)>]><r/>",
        "%pe;", "ContentDecl");
}

TEST(StrictWf, Xml11DocumentWithDtdUsesSameEntityRules) {
    const std::string decl = "<?xml version=\"1.1\"?>";
    expect_strict_ok(decl +
                     "<!DOCTYPE r [<!ENTITY e \"x\">]><r>&e;</r>");
    expect_strict_fail(
        decl + "<!DOCTYPE r [<!ENTITY a \"&a;\">]><r/>", "&a;",
        "entity 'a' contains a recursive reference to itself");
    expect_strict_fail(
        decl + "<!DOCTYPE r [<!ENTITY ext SYSTEM \"x\">]><r a=\"&ext;\"/>",
        "&ext;", "attribute value references external entity 'ext'");
}

TEST(StrictWf, ValidityConstraintsAreNotWellFormednessErrors) {
    /* The strict-WF mode stays within well-formedness constraints; these
     * are validity constraints owned by the DTD validator. */
    /* VC: Root Element Type (§2.8). */
    expect_strict_ok("<!DOCTYPE a [<!ENTITY e \"x\">]><r>&e;</r>");
    /* VC: Notation Declared (§4.2.2) — NDATA notation undeclared. */
    expect_strict_ok(
        "<!DOCTYPE r [<!ENTITY logo SYSTEM \"l.gif\" NDATA g>]><r/>");
    /* VC: Notation Attributes (§3.3.1) — value not in the NOTATION
     * enumeration / notation undeclared. */
    expect_strict_ok(
        "<!DOCTYPE r [<!NOTATION g SYSTEM \"gif\">"
        "<!NOTATION h SYSTEM \"h\">"
        "<!ATTLIST r x NOTATION (g) #IMPLIED>]><r x=\"h\"/>");
    expect_strict_ok(
        "<!DOCTYPE r [<!ATTLIST r x NOTATION (g) #IMPLIED>]><r x=\"g\"/>");
}

/* ------------------------------------------------------------------ */
/* Entity replacement text: Namespaces / QName / duplicate rules — S5  */
/* ------------------------------------------------------------------ */

TEST(StrictWf, RejectsNamespaceViolationsInEntityReplacementText) {
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY e \"<p:x/>\">]><r>&e;</r>", "p:x",
        "unbound namespace prefix 'p' on element");
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY e \"<x p:a='1'/>\">]><r>&e;</r>", "p:a=",
        "unbound namespace prefix 'p' on attribute");
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY e \"<a:b:c/>\">]><r>&e;</r>", "a:b:c",
        "element name 'a:b:c' is not a valid QName");
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY e \"<x a:b:c='1'/>\">]><r>&e;</r>", "a:b:c",
        "attribute name 'a:b:c' is not a valid QName");
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY e \"<x xmlns:xmlns='urn:y'/>\">]><r>&e;</r>",
        "xmlns:xmlns", "xmlns prefix cannot be declared");
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY e \"<x xmlns:p=''/>\">]><r>&e;</r>", "xmlns:p",
        "cannot be bound to the empty URI");
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY e \"<x xmlns:xml='urn:y'/>\">]><r>&e;</r>",
        "xmlns:xml",
        "xml prefix can only be bound to the XML namespace URI");
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY e \"<xmlns:x/>\">]><r>&e;</r>", "xmlns:x",
        "xmlns prefix cannot be used on an element");
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY e \"<x xmlns:p='urn:x' xmlns:q='urn:x' "
        "p:a='1' q:a='2'/>\">]><r>&e;</r>",
        "q:a=", "duplicate attribute: expanded name collides with 'p:a'");
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY e \"<x p:a='1' q:a='2'/>\">]>"
        "<r xmlns:p=\"urn:x\" xmlns:q=\"urn:x\">&e;</r>",
        "q:a=", "duplicate attribute: expanded name collides with 'p:a'");
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY e \"<x xmlns:p='urn:x' "
        "xmlns:q='&#117;rn:x' p:a='1' q:a='2'/>\">]><r>&e;</r>",
        "q:a=", "duplicate attribute: expanded name collides with 'p:a'");
}

TEST(StrictWf, EntityReplacementNamespaceScopeAndIsolation) {
    /* Outer in-scope bindings apply inside replacement text. */
    expect_strict_ok(
        "<!DOCTYPE r [<!ENTITY e \"<p:x/>\">]><r xmlns:p=\"urn:x\">&e;</r>");
    /* Declarations inside replacement text supply its own prefixes. */
    expect_strict_ok(
        "<!DOCTYPE r [<!ENTITY e \"<p:x xmlns:p='urn:x'/>\">]><r>&e;</r>");
    /* A declaration inside replacement text does not leak to the document. */
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY e \"<x xmlns:p='urn:x'/>\">]>"
        "<r>&e;<p:y/></r>",
        "p:y", "unbound namespace prefix 'p' on element");
    /* Same entity validates per reference scope: bound here... */
    expect_strict_ok(
        "<!DOCTYPE r [<!ENTITY e \"<p:x/>\">]>"
        "<r><a xmlns:p=\"urn:x\">&e;</a></r>");
    /* ...and fails when referenced where its prefix is unbound. */
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY e \"<p:x/>\">]>"
        "<r><a xmlns:p=\"urn:x\">&e;</a><b>&e;</b></r>",
        "p:x", "unbound namespace prefix 'p' on element");
    /* Unused entity declarations are not namespace-validated. */
    expect_strict_ok(
        "<!DOCTYPE r [<!ENTITY e \"<p:x/>\"><!ENTITY f \"<a:b:c/>\">]><r/>");
}

TEST(StrictWf, EntityReplacementNestedAndComposedMarkup) {
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY i \"<p:y/>\"><!ENTITY o \"<x>&i;</x>\">]>"
        "<r>&o;</r>",
        "p:y", "unbound namespace prefix 'p' on element");
    expect_strict_ok(
        "<!DOCTYPE r [<!ENTITY i \"<p:y/>\"><!ENTITY o \"<x>&i;</x>\">]>"
        "<r xmlns:p=\"urn:x\">&o;</r>");
    expect_strict_ok(
        "<!DOCTYPE r [<!ENTITY i \"<p:y xmlns:p='urn:x'/>\">"
        "<!ENTITY o \"<x>&i;</x>\">]><r>&o;</r>");
    /* Character-reference-composed markup is content too. */
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY e \"&#60;p:x/>\">]><r>&e;</r>", "p:x",
        "unbound namespace prefix 'p' on element");
    expect_strict_ok(
        "<!DOCTYPE r [<!ENTITY e \"&#60;x xmlns:p='urn:x'/>\">]>"
        "<r>&e;</r>");
    /* Multiple top-level elements are a well-formed replacement chunk. */
    expect_strict_ok("<!DOCTYPE r [<!ENTITY e \"<a/><b/>\">]><r>&e;</r>");
}

TEST(StrictWf, EntityReplacementAttributeWellFormedness) {
    /* WFC: No External Entity References applies inside replacement markup. */
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY ext SYSTEM \"x\">"
        "<!ENTITY e \"<x b='&ext;'/>\">]><r>&e;</r>",
        "&ext;", "attribute value references external entity 'ext'");
    /* WFC: No < in Attribute Values reaches nested replacement text. */
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY b \"&#60;\">"
        "<!ENTITY e \"<x b='&b;'/>\">]><r>&e;</r>",
        "&b;",
        "entity 'b' referenced in an attribute value must not contain '<'");
    /* Attribute values inside replacement text keep resolving refs. */
    expect_strict_ok(
        "<!DOCTYPE r [<!ENTITY v \"ok\">"
        "<!ENTITY e \"<x b='&v;'/>\">]><r>&e;</r>");
}

TEST(StrictWf, EntityReplacementXml11PrefixUndeclaration) {
    const std::string d = "<?xml version=\"1.1\"?>";
    expect_strict_ok(
        d + "<!DOCTYPE r [<!ENTITY e \"<x xmlns:p=''><y/></x>\">]>"
            "<r xmlns:p=\"urn:x\">&e;</r>");
    expect_strict_fail(
        d + "<!DOCTYPE r [<!ENTITY e \"<x xmlns:p=''><p:y/></x>\">]>"
            "<r xmlns:p=\"urn:x\">&e;</r>",
        "p:y", "unbound namespace prefix 'p' on element");
    expect_strict_fail(
        d + "<!DOCTYPE r [<!ENTITY e \"<x xmlns:p=''/><p:y/>\">]>"
            "<r>&e;</r>",
        "p:y", "unbound namespace prefix 'p' on element");
    /* The undeclaration is scoped to <x>: a sibling inside the same
     * replacement chunk sees the outer binding again. */
    expect_strict_ok(
        d + "<!DOCTYPE r [<!ENTITY e \"<x xmlns:p=''/><p:y/>\">]>"
            "<r xmlns:p=\"urn:x\">&e;</r>");
    /* Under XML 1.0 the empty prefix declaration is illegal in a
     * replacement chunk too. */
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY e \"<x xmlns:p=''/>\">]><r>&e;</r>",
        "xmlns:p", "cannot be bound to the empty URI");
}

/* ------------------------------------------------------------------ */
/* Reference legality in decoded replacement text — slice 5            */
/* ------------------------------------------------------------------ */

TEST(StrictWf, RejectsIllegalCharRefsFormedInEntityReplacement) {
    /* &#38;#1; builds the character reference "&#1;" in the replacement
     * text; resolved at use it targets U+0001 — WFC: Legal Character. */
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY e \"&#38;#1;\">]><r>&e;</r>", "&#38;#1;",
        "character reference to an illegal XML character U+0001");
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY e \"&#38;#1;\">]><r a=\"&e;\"/>", "&#38;#1;",
        "character reference to an illegal XML character U+0001");
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY e \"&#38;#x0;\">]><r a=\"&e;\"/>", "&#38;#x0;",
        "character reference to an illegal XML character U+0000");
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY e \"&#38;#xD800;\">]><r>&e;</r>",
        "&#38;#xD800;",
        "character reference to an illegal XML character U+D800");
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY e \"&#38;#xFFFE;\">]><r a=\"&e;\"/>",
        "&#38;#xFFFE;",
        "character reference to an illegal XML character U+FFFE");
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY e \"&#38;#x110000;\">]><r a=\"&e;\"/>",
        "&#38;#x110000;",
        "character reference to an out-of-range code point");
    /* Nested entity: the malformed target is in the innermost value. */
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY b \"&#38;#1;\"><!ENTITY a \"&b;\">]>"
        "<r a=\"&a;\"/>",
        "&#38;#1;",
        "character reference to an illegal XML character U+0001");
    /* XML 1.1 restricted characters ARE legal character-reference
     * targets, including when the reference is composed this way. */
    expect_strict_ok(
        "<?xml version=\"1.1\"?><!DOCTYPE r [<!ENTITY e \"&#38;#x1;\">]>"
        "<r>&e;</r>");
    expect_strict_ok(
        "<?xml version=\"1.1\"?><!DOCTYPE r [<!ENTITY e \"&#38;#x1;\">]>"
        "<r a=\"&e;\"/>");
    /* XML 1.1 still rejects NUL. */
    expect_strict_fail(
        "<?xml version=\"1.1\"?><!DOCTYPE r [<!ENTITY e \"&#38;#0;\">]>"
        "<r a=\"&e;\"/>",
        "&#38;#0;",
        "character reference to an illegal XML character U+0000");
    /* An unreferenced declaration's composed ref is never resolved. */
    expect_strict_ok("<!DOCTYPE r [<!ENTITY e \"&#38;#1;\">]><r/>");
}

TEST(StrictWf, RejectsMalformedRefsFromEntityReplacement) {
    /* A malformed character reference composed by &#38; is resolved at
     * use in both content and attribute values. */
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY e \"&#38;#foo;\">]><r a=\"&e;\"/>",
        "&#38;#foo;", "malformed character reference");
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY e \"&#38;#foo;\">]><r>&e;</r>",
        "&#38;#foo;", "malformed character reference");
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY e \"&#38;#65\">]><r a=\"&e;\"/>",
        "&#38;#65", "malformed character reference");
    /* Uppercase X is not the hexadecimal prefix. */
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY e \"&#38;#X41;\">]><r a=\"&e;\"/>",
        "&#38;#X41;", "hexadecimal prefix must be lowercase 'x'");
    /* A bare ampersand or a non-Name reference formed in replacement
     * text is a malformed entity reference. */
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY e \"&#38; b\">]><r a=\"&e;\"/>",
        "&#38; b", "malformed entity reference");
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY e \"&#38; b\">]><r>&e;</r>",
        "&#38; b", "malformed entity reference");
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY e \"&#38;1;\">]><r a=\"&e;\"/>",
        "&#38;1;", "malformed entity reference");
    /* Double-escaping that stays legal: "&#60;" is a valid character
     * reference in the replacement text. */
    expect_strict_ok(
        "<!DOCTYPE r [<!ENTITY e \"&#38;#60;\">]><r a=\"&e;\"/>");
    expect_strict_ok(
        "<!DOCTYPE r [<!ENTITY e \"&#38;#60;\">]><r>&e;</r>");
    expect_strict_ok(
        "<!DOCTYPE r [<!ENTITY e \"&#38;amp;\">]><r a=\"&e;\"/>");
    expect_strict_ok(
        "<!DOCTYPE r [<!ENTITY e \"&#38;amp;\">]><r>&e;</r>");
}

TEST(StrictWf, RejectsUppercaseHexPrefixCharacterReferences) {
    expect_strict_fail("<r>&#X41;</r>", "&#X41;",
                       "hexadecimal prefix must be lowercase 'x'");
    expect_strict_fail("<r a=\"&#X41;\"/>", "&#X41;",
                       "hexadecimal prefix must be lowercase 'x'");
    expect_strict_fail("<r xmlns:p=\"urn:&#X78;\"/>", "&#X78;",
                       "hexadecimal prefix must be lowercase 'x'");
    /* Inside replacement text the reference is recognized when used. */
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY e \"&#38;#X41;\">]><r>&e;</r>",
        "&#38;#X41;", "hexadecimal prefix must be lowercase 'x'");
    /* Lowercase x remains accepted; uppercase hex digits are valid. */
    expect_strict_ok("<r>&#x41;&#xAB;</r>");
}

/* ------------------------------------------------------------------ */
/* WFC: Legal Character in DTD literals — slice 5                      */
/* ------------------------------------------------------------------ */

TEST(StrictWf, RejectsIllegalCharRefsInDtdLiterals) {
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY e \"&#1;\">]><r/>", "&#1;",
        "character reference to an illegal XML character U+0001");
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY e \"&#x0;\">]><r/>", "&#x0;",
        "character reference to an illegal XML character U+0000");
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY e \"&#xD800;\">]><r/>", "&#xD800;",
        "character reference to an illegal XML character U+D800");
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY e \"&#xFFFE;\">]><r/>", "&#xFFFE;",
        "character reference to an illegal XML character U+FFFE");
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY e \"&#x110000;\">]><r/>", "&#x110000;",
        "character reference to an out-of-range code point");
    /* Parameter entity value. */
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY % pe \"&#1;\">]><r/>", "&#1;",
        "character reference to an illegal XML character U+0001");
    /* Non-binding duplicate declaration still has an EntityValue literal. */
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY e \"x\"><!ENTITY e \"&#1;\">]><r/>", "&#1;",
        "character reference to an illegal XML character U+0001");
    /* ATTLIST default values (plain and #FIXED). */
    expect_strict_fail(
        "<!DOCTYPE r [<!ATTLIST r a CDATA \"&#8;\">]><r/>", "&#8;",
        "character reference to an illegal XML character U+0008");
    expect_strict_fail(
        "<!DOCTYPE r [<!ATTLIST r a CDATA #FIXED \"&#x1F;\">]><r/>",
        "&#x1F;", "character reference to an illegal XML character U+001F");
    /* XML 1.1: illegal targets stay rejected. */
    expect_strict_fail(
        "<?xml version=\"1.1\"?><!DOCTYPE r [<!ENTITY e \"&#x0;\">]><r/>",
        "&#x0;", "character reference to an illegal XML character U+0000");
    expect_strict_fail(
        "<?xml version=\"1.1\"?><!DOCTYPE r [<!ATTLIST r a CDATA "
        "\"&#xD800;\">]><r/>",
        "&#xD800;", "character reference to an illegal XML character U+D800");
    /* Malformed character references in DTD literals. */
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY e \"&#foo;\">]><r/>", "&#foo;",
        "malformed character reference");
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY e \"&#65\">]><r/>", "&#65",
        "malformed character reference");
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY e \"&#X41;\">]><r/>", "&#X41;",
        "hexadecimal prefix must be lowercase 'x'");
    expect_strict_fail(
        "<!DOCTYPE r [<!ATTLIST r a CDATA \"&#X41;\">]><r/>", "&#X41;",
        "hexadecimal prefix must be lowercase 'x'");
}

TEST(StrictWf, Xml11RestrictedCharRefsAllowedInDtdLiterals) {
    /* XML 1.1 §2.2: restricted characters may appear as character
     * references — in EntityValue and ATTLIST default literals. */
    expect_strict_ok(
        "<?xml version=\"1.1\"?><!DOCTYPE r [<!ENTITY e \"&#x1;\">]><r/>");
    expect_strict_ok(
        "<?xml version=\"1.1\"?><!DOCTYPE r [<!ENTITY e \"&#x1;\">]>"
        "<r>&e;</r>");
    expect_strict_ok(
        "<?xml version=\"1.1\"?><!DOCTYPE r [<!ENTITY e \"&#x9F;\">]>"
        "<r>&e;</r>");
    expect_strict_ok(
        "<?xml version=\"1.1\"?><!DOCTYPE r [<!ATTLIST r a CDATA \"&#x1;\">]>"
        "<r/>");
    expect_strict_ok(
        "<?xml version=\"1.1\"?><!DOCTYPE r [<!ATTLIST r a CDATA \"&#x1;\">]>"
        "<r a=\"v\"/>");
    /* XML 1.0 legal Char targets in DTD literals stay accepted. */
    expect_strict_ok("<!DOCTYPE r [<!ENTITY e \"&#x7F;\">]><r/>");
    expect_strict_ok("<!DOCTYPE r [<!ENTITY e \"&#x9F;\">]><r/>");
    expect_strict_ok(
        "<!DOCTYPE r [<!ATTLIST r a CDATA \"&#x7F;\">]><r/>");
    /* XML 1.1 restricted character reference in an entity used as an
     * attribute value and in content. */
    expect_strict_ok(
        "<?xml version=\"1.1\"?><!DOCTYPE r [<!ENTITY e \"&#x9F;\">]>"
        "<r a=\"&e;\">&e;</r>");
    /* A restricted character reference in an EntityValue with XML 1.0
     * still fails (pinned by the test above). */
}

TEST(StrictWf, Xml11LiteralRestrictedCharsRejectedInDtdLiterals) {
    const std::string decl = "<?xml version=\"1.1\"?>";
    expect_strict_fail(
        decl + std::string("<!DOCTYPE r [<!ENTITY e \"") + "\x01" + "\">]><r/>",
        "\x01",
        "restricted XML 1.1 character U+0001 must be a character reference");
    expect_strict_fail(
        decl + std::string("<!DOCTYPE r [<!ATTLIST r a CDATA \"") + "\x7F" +
            "\">]><r/>",
        "\x7F",
        "restricted XML 1.1 character U+007F must be a character reference");
    expect_strict_fail(
        decl + std::string("<!DOCTYPE r SYSTEM \"a") + "\x01" + "b\"><r/>",
        "\x01",
        "restricted XML 1.1 character U+0001 must be a character reference");
    /* XML 1.0 DTD literals reject C0 controls too. */
    expect_strict_fail(
        std::string("<!DOCTYPE r [<!ENTITY e \"") + "\x01" + "\">]><r/>",
        "\x01", "invalid XML character U+0001");
    /* SystemLiteral is not a reference context: "&#1;" is literal text. */
    expect_strict_ok("<!DOCTYPE r SYSTEM \"a&#1;b\"><r/>");
    expect_strict_ok(decl + "<!DOCTYPE r SYSTEM \"a&#1;b\"><r/>");
    /* XML 1.1 literal NEL is a legal (non-restricted) character. */
    expect_strict_ok(decl + std::string("<!DOCTYPE r [<!ENTITY e \"a") +
                     "\xC2\x85" + "b\">]><r/>");
}

/* ------------------------------------------------------------------ */
/* Namespace value normalization through replacement text — slice 5    */
/* ------------------------------------------------------------------ */

TEST(StrictWf, NamespaceValueNormalizesReplacementTextRecursively) {
    /* A reference composed by &#38; is expanded recursively (§3.3.3). */
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY ns \"urn:x\"><!ENTITY a \"&#38;ns;\">]>"
        "<r xmlns:p=\"urn:x\" xmlns:q=\"&a;\" p:k=\"1\" q:k=\"2\"/>",
        "q:k=", "duplicate attribute");
    expect_strict_ok(
        "<!DOCTYPE r [<!ENTITY ns \"urn:y\"><!ENTITY a \"&#38;ns;\">]>"
        "<r xmlns:p=\"urn:x\" xmlns:q=\"&a;\" p:k=\"1\" q:k=\"2\"/>");
    /* A character reference inside replacement text is recognized. */
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY a \"&#38;#117;rn:x\">]>"
        "<r xmlns:p=\"urn:x\" xmlns:q=\"&a;\" p:k=\"1\" q:k=\"2\"/>",
        "q:k=", "duplicate attribute");
    /* Reserved URI reached through a composed/nested entity chain. */
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY x \"&#38;#110;amespace\">"
        "<!ENTITY u \"http://www.w3.org/XML/1998/&x;\">]>"
        "<r xmlns:p=\"&u;\"/>",
        "xmlns:p",
        "the XML namespace URI can only be bound to the xml prefix");
    /* A character reference in an entity value becomes a replacement
     * text character, so literal whitespace rules apply to it... */
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY e \"a&#x9;b\">]>"
        "<r xmlns:p=\"a b\" xmlns:q=\"&e;\" p:k=\"1\" q:k=\"2\"/>",
        "q:k=", "duplicate attribute");
    /* ...while double-escaping keeps it a character reference appended
     * verbatim (TAB survives) — colliding with a direct &#x9; value. */
    expect_strict_fail(
        "<!DOCTYPE r [<!ENTITY e \"a&#38;#x9;b\">]>"
        "<r xmlns:p=\"a&#x9;b\" xmlns:q=\"&e;\" p:k=\"1\" q:k=\"2\"/>",
        "q:k=", "duplicate attribute");
    expect_strict_ok(
        "<!DOCTYPE r [<!ENTITY e \"a&#38;#x9;b\">]>"
        "<r xmlns:p=\"a b\" xmlns:q=\"&e;\" p:k=\"1\" q:k=\"2\"/>");
    /* XML 1.1: literal NEL in replacement text is a line end (SP) ... */
    const std::string d11 = "<?xml version=\"1.1\"?>";
    const std::string nel = "\xC2\x85";
    expect_strict_fail(
        d11 + "<!DOCTYPE r [<!ENTITY e \"a" + nel + "b\">]>"
        "<r xmlns:p=\"a b\" xmlns:q=\"&e;\" p:k=\"1\" q:k=\"2\"/>",
        "q:k=", "duplicate attribute");
    /* ...while a character reference to NEL stays U+0085, single or
     * double escaped. */
    expect_strict_ok(
        d11 + "<!DOCTYPE r [<!ENTITY e \"a&#x85;b\">]>"
        "<r xmlns:p=\"a b\" xmlns:q=\"&e;\" p:k=\"1\" q:k=\"2\"/>");
    expect_strict_ok(
        d11 + "<!DOCTYPE r [<!ENTITY e \"a&#38;#x85;b\">]>"
        "<r xmlns:p=\"a b\" xmlns:q=\"&e;\" p:k=\"1\" q:k=\"2\"/>");
}

/* ------------------------------------------------------------------ */
/* Character-range boundaries — XML 1.0 vs 1.1                         */
/* ------------------------------------------------------------------ */

TEST(StrictWf, Xml11RestrictedCharacterBoundaries) {
    const std::string decl = "<?xml version=\"1.1\"?>";
    /* Restricted literals across each range boundary. */
    expect_strict_fail(
        decl + std::string("<r>") + "\x08" + "</r>", "\x08",
        "restricted XML 1.1 character U+0008 must be a character reference");
    expect_strict_fail(
        decl + std::string("<r>") + "\x0C" + "</r>", "\x0C",
        "restricted XML 1.1 character U+000C must be a character reference");
    expect_strict_fail(
        decl + std::string("<r>") + "\x0E" + "</r>", "\x0E",
        "restricted XML 1.1 character U+000E must be a character reference");
    expect_strict_fail(
        decl + std::string("<r>") + "\xC2\x84" + "</r>", "\xC2\x84",
        "restricted XML 1.1 character U+0084 must be a character reference");
    expect_strict_fail(
        decl + std::string("<r>") + "\xC2\x9F" + "</r>", "\xC2\x9F",
        "restricted XML 1.1 character U+009F must be a character reference");
    /* Boundaries outside RestrictedChar are ordinary XML 1.1 chars:
     * TAB/LF/CR, NEL U+0085, LS U+2028, NBSP U+00A0. */
    expect_strict_ok(decl + "<r>\t\r\n</r>");
    expect_strict_ok(decl + std::string("<r>") + "\xC2\x85" + "</r>");
    expect_strict_ok(decl + std::string("<r>") + "\xE2\x80\xA8" + "</r>");
    expect_strict_ok(decl + std::string("<r>") + "\xC2\xA0" + "</r>");
    /* Every restricted code point is a legal character-reference target
     * in XML 1.1. */
    expect_strict_ok(decl + "<r>&#x1;&#x8;&#xB;&#xC;&#xE;&#x1F;"
                           "&#x7F;&#x84;&#x85;&#x86;&#x9F;</r>");
    expect_strict_ok(decl + "<r a=\"&#x1;&#x7F;&#x9F;\"/>");
    /* Not-a-Char targets stay illegal in XML 1.1. */
    expect_strict_fail(
        decl + "<r>&#x0;</r>", "&#x0;",
        "character reference to an illegal XML character U+0000");
    expect_strict_fail(
        decl + "<r>&#xDFFF;</r>", "&#xDFFF;",
        "character reference to an illegal XML character U+DFFF");
    expect_strict_fail(
        decl + "<r>&#xFFFF;</r>", "&#xFFFF;",
        "character reference to an illegal XML character U+FFFF");
}

TEST(StrictWf, Xml10AndXml11CharBoundaries) {
    /* XML 1.0 full Char range boundary checks. */
    expect_strict_ok("<r>\t\r\n</r>");
    expect_strict_ok(
        std::string("<r>") + "\x7F\xC2\x84\xC2\x85\xC2\x86\xC2\x9F" + "</r>");
    expect_strict_ok(std::string("<r>") + "\xC2\xA0" + "</r>");
    expect_strict_fail(std::string("<r>") + "\x0B" + "</r>", "\x0B",
                       "invalid XML character U+000B");
    expect_strict_fail(std::string("<r>") + "\x0C" + "</r>", "\x0C",
                       "invalid XML character U+000C");
    expect_strict_fail(std::string("<r>") + "\x1F" + "</r>", "\x1F",
                       "invalid XML character U+001F");
    /* U+0020 and U+FFFD are Char; U+FFFE/U+FFFF are not. */
    expect_strict_ok("<r> &#xFFFD;</r>");
    expect_strict_fail(std::string("<r>") + "\xEF\xBF\xBE" + "</r>",
                       "\xEF\xBF\xBE", "invalid XML character U+FFFE");
    expect_strict_fail(std::string("<r>") + "\xEF\xBF\xBF" + "</r>",
                       "\xEF\xBF\xBF", "invalid XML character U+FFFF");
    /* U+10FFFF is the top Char; U+110000 is out of range. */
    expect_strict_ok(std::string("<r>") + "\xF4\x8F\xBF\xBF" + "</r>");
    expect_strict_ok("<r>&#x10FFFF;</r>");
    expect_strict_fail("<r>&#x110000;</r>", "&#x110000;",
                       "character reference to an out-of-range code point");
    expect_strict_fail("<r>&#1114112;</r>", "&#1114112;",
                       "character reference to an out-of-range code point");
    /* XML 1.0 character references cover the full Char production. */
    expect_strict_ok("<r>&#x9;&#xA;&#xD;&#x20;&#x7F;&#x84;&#x85;"
                     "&#x86;&#x9F;&#xFFFD;&#x10FFFF;</r>");
    /* Surrogates are never Char (charref or encoded UTF-8). */
    expect_strict_fail(
        "<r>&#xD800;</r>", "&#xD800;",
        "character reference to an illegal XML character U+D800");
    expect_strict_fail(
        "<r>&#xDFFF;</r>", "&#xDFFF;",
        "character reference to an illegal XML character U+DFFF");
}

TEST(StrictWf, NameStartAndNameCharBoundaries) {
    /* U+00C0 and U+00D6 are NameStartChar; U+00D7 is not; U+00D8 is. */
    expect_strict_ok(std::string("<") + "\xC3\x80" + "/>");
    expect_strict_ok(std::string("<") + "\xC3\x96" + "/>");
    expect_strict_fail(std::string("<") + "\xC3\x97" + "x/>", "\xC3\x97",
                       "is not a valid QName");
    expect_strict_ok(std::string("<") + "\xC3\x98" + "/>");
    /* U+200C ZWNJ is NameStartChar; U+200B ZWSP is not. */
    expect_strict_ok(std::string("<") + "\xE2\x80\x8C" + "/>");
    expect_strict_fail(std::string("<") + "\xE2\x80\x8B" + "x/>",
                       "\xE2\x80\x8B", "is not a valid QName");
    /* U+00B7 MIDDLE DOT and U+0300 combining mark are NameChar only. */
    expect_strict_ok(std::string("<a") + "\xC2\xB7" + "/>");
    expect_strict_fail(std::string("<") + "\xC2\xB7" + "a/>", "\xC2\xB7",
                       "is not a valid QName");
    expect_strict_ok(std::string("<a") + "\xCC\x80" + "/>");
    expect_strict_fail(std::string("<") + "\xCC\x80" + "a/>", "\xCC\x80",
                       "is not a valid QName");
    /* Astral NameStartChar range ends at U+EFFFF. */
    expect_strict_ok(std::string("<") + "\xF3\xAF\xBF\xBF" + "/>");
    expect_strict_fail(std::string("<") + "\xF3\xB0\x80\x80" + "/>",
                       "\xF3\xB0\x80\x80", "is not a valid QName");
    /* A valid QName with colon and a trailing combining mark. */
    expect_strict_ok("<p:a\xCC\x80 xmlns:p=\"urn:x\"/>");
}

TEST(StrictWf, DefaultUndeclarationAndReservedPrefixRules) {
    /* Default xmlns="" is legal in both XML 1.0 and Namespaces 1.1. */
    expect_strict_ok("<r xmlns=\"urn:x\"><c xmlns=\"\"><d/></c></r>");
    expect_strict_ok(
        "<?xml version=\"1.0\"?><r xmlns=\"urn:x\"><c xmlns=\"\"/></r>");
    expect_strict_ok(
        "<?xml version=\"1.1\"?><r xmlns=\"urn:x\"><c xmlns=\"\"/></r>");
    expect_strict_ok("<?xml version=\"1.1\"?><r xmlns=\"\"/>");
    /* The xml prefix bound to its own namespace is legal in 1.0 and 1.1. */
    expect_strict_ok(
        "<r xmlns:xml=\"http://www.w3.org/XML/1998/namespace\"/>");
    expect_strict_ok(
        "<?xml version=\"1.1\"?>"
        "<r xmlns:xml=\"http://www.w3.org/XML/1998/namespace\"/>");
    /* Rebinding or undeclaring xml/xmlns stays forbidden under 1.1. */
    expect_strict_fail("<?xml version=\"1.1\"?><r xmlns:xml=\"urn:x\"/>",
                       "xmlns:xml",
                       "xml prefix can only be bound to the XML namespace URI");
    expect_strict_fail("<?xml version=\"1.1\"?><r xmlns:xml=\"\"/>",
                       "xmlns:xml",
                       "xml prefix can only be bound to the XML namespace URI");
    expect_strict_fail("<?xml version=\"1.1\"?><r xmlns:xmlns=\"\"/>",
                       "xmlns:xmlns", "xmlns prefix cannot be declared");
    expect_strict_fail(
        "<?xml version=\"1.1\"?>"
        "<r xmlns:xmlns=\"http://www.w3.org/2000/xmlns/\"/>",
        "xmlns:xmlns", "xmlns prefix cannot be declared");
    /* A non-xml prefix bound to the XML namespace stays forbidden. */
    expect_strict_fail(
        "<r xmlns:p=\"http://www.w3.org/XML/1998/namespace\"/>", "xmlns:p",
        "the XML namespace URI can only be bound to the xml prefix");
    expect_strict_fail(
        "<?xml version=\"1.1\"?>"
        "<r xmlns:p=\"http://www.w3.org/XML/1998/namespace\"/>",
        "xmlns:p",
        "the XML namespace URI can only be bound to the xml prefix");
    /* The xml prefix is implicitly bound on elements and attributes. */
    expect_strict_ok("<xml:r xml:lang=\"en\"/>");
}

}  // namespace
