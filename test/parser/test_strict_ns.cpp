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

}  // namespace
