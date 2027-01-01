// leptris#2692 — schema-aware XSLT 3.0: the xsl:validate instruction
// and chameleon xs:include/xs:import through the XSLT schema resolver.
//
// Note on xsl:validate: the W3C XSLT 3.0 Recommendation defines NO
// xsl:validate instruction (validation is requested with the
// [xsl:]validation / [xsl:]type attributes, §25.4). This engine
// exposes the §25.4 validation model as an xsl:validate instruction:
// @validation (strict|lax|preserve|strip) or @type, operand = @select
// or the sequence-constructor content, result = validated annotated
// copies; failure raises the §25.4.1.1/§25.4.1.2 dynamic errors
// XTTE1510 / XTTE1540.
#include <gtest/gtest.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

extern "C" {
#include "leptris.h"
#include <leptris/error.h>
}

namespace {

const char* KXSL3 =
    "xmlns:xsl='http://www.w3.org/1999/XSL/Transform' "
    "xmlns:xs='http://www.w3.org/2001/XMLSchema'";

struct DocResolver {
    std::map<std::string, std::string> docs;
    std::vector<std::string> locations;
    std::vector<std::string> base_uris;
    int ok = 1;
};

int doc_resolver(void* ud, const char* location, const char* base_uri,
                 char** out_bytes, size_t* out_len) {
    DocResolver* r = (DocResolver*)ud;
    std::string loc = location ? location : "";
    std::string base = base_uri ? base_uri : "";
    r->locations.push_back(loc);
    r->base_uris.push_back(base);
    if (!r->ok) return 0;
    auto it = r->docs.find(base + "|" + loc);
    if (it == r->docs.end()) it = r->docs.find(loc);
    if (it == r->docs.end()) return 0;
    const std::string& s = it->second;
    *out_bytes = (char*)malloc(s.size() + 1);
    if (!*out_bytes) return 0;
    memcpy(*out_bytes, s.data(), s.size());
    (*out_bytes)[s.size()] = '\0';
    *out_len = s.size();
    return 1;
}

std::string apply_sheet(LeptrisXslt x, const char* xml) {
    if (!x) return "(compile-failed)";
    LeptrisDocument d = leptris_parse_string(xml, strlen(xml), nullptr);
    if (!d) return "(parse-failed)";
    char* out = leptris_xslt_apply_string(x, d);
    std::string r = out ? out : "(null)";
    leptris_free_string(out);
    leptris_document_free(d);
    return r;
}

std::string compile_error_of(const std::string& sheet) {
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    if (x) leptris_xslt_free(x);
    return x ? "" : (leptris_last_error() ? leptris_last_error() : "");
}

// Inline schema: <doc> holds <n> (xs:integer); <r> is xs:integer.
std::string validate_sheet(const char* template_body) {
    return std::string("<xsl:stylesheet ") + KXSL3 +
        " exclude-result-prefixes='xs' version='3.0'>"
        "<xsl:output omit-xml-declaration='yes'/>"
        "<xsl:import-schema><xs:schema>"
        "<xs:element name='doc'><xs:complexType><xs:sequence>"
        "<xs:element name='n' type='xs:integer'/>"
        "</xs:sequence></xs:complexType></xs:element>"
        /* global declarations so strict validation of a detached
         * copy finds a top-level element declaration (§25.4.1.1) */
        "<xs:element name='n' type='xs:integer'/>"
        "<xs:element name='r' type='xs:integer'/>"
        "<xs:attribute name='ga' type='xs:integer'/>"
        "</xs:schema></xsl:import-schema>"
        "<xsl:template match='/'>" + template_body +
        "</xsl:template></xsl:stylesheet>";
}

// ---- xsl:validate: select operand --------------------------------

TEST(XsltSchemaValidate, ValidateSelectStrictSuccessAnnotates) {
    std::string s = validate_sheet(
        "<xsl:variable name='v'>"
        "<xsl:validate validation='strict' select='/doc/n'/>"
        "</xsl:variable>"
        "<out><ok><xsl:value-of select=\"data($v/n) instance of "
        "xs:integer\"/></ok></out>");
    LeptrisXslt x = leptris_xslt_parse(s.c_str(), s.size());
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(x, "<doc><n>7</n></doc>"),
              "<out><ok>true</ok></out>");
    leptris_xslt_free(x);

    // Direct in a sequence constructor: the validated copy is emitted.
    std::string c = validate_sheet(
        "<out><xsl:validate validation='strict' select='/doc/n'/></out>");
    LeptrisXslt y = leptris_xslt_parse(c.c_str(), c.size());
    ASSERT_NE(y, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(y, "<doc><n>7</n></doc>"), "<out><n>7</n></out>");
    leptris_xslt_free(y);
}

TEST(XsltSchemaValidate, ValidateSelectStrictFailure) {
    std::string s = validate_sheet(
        "<out><xsl:validate validation='strict' select='/doc/n'/></out>");
    LeptrisXslt x = leptris_xslt_parse(s.c_str(), s.size());
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(x, "<doc><n>oops</n></doc>"), "(null)");
    std::string err = leptris_last_error() ? leptris_last_error() : "";
    EXPECT_NE(err.find("XTTE1510"), std::string::npos) << err;
    leptris_xslt_free(x);
}

TEST(XsltSchemaValidate, ValidateSelectLaxAcceptsUndeclared) {
    std::string s = validate_sheet(
        "<out><xsl:validate validation='lax' select='/doc/zzz'/></out>");
    LeptrisXslt x = leptris_xslt_parse(s.c_str(), s.size());
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(x, "<doc><zzz>q</zzz></doc>"),
              "<out><zzz>q</zzz></out>");
    leptris_xslt_free(x);
}

// ---- xsl:validate: sequence-constructor operand ------------------

TEST(XsltSchemaValidate, ValidateContentStrictSuccess) {
    std::string s = validate_sheet(
        "<out><xsl:validate validation='strict'><r>12</r></xsl:validate>"
        "</out>");
    LeptrisXslt x = leptris_xslt_parse(s.c_str(), s.size());
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(x, "<in/>"), "<out><r>12</r></out>");
    leptris_xslt_free(x);
}

TEST(XsltSchemaValidate, ValidateContentStrictFailure) {
    std::string s = validate_sheet(
        "<out><xsl:validate validation='strict'><r>oops</r></xsl:validate>"
        "</out>");
    LeptrisXslt x = leptris_xslt_parse(s.c_str(), s.size());
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(x, "<in/>"), "(null)");
    std::string err = leptris_last_error() ? leptris_last_error() : "";
    EXPECT_NE(err.find("XTTE1510"), std::string::npos) << err;
    leptris_xslt_free(x);
}

TEST(XsltSchemaValidate, ValidateContentAnnotatesVariableFragment) {
    std::string s = validate_sheet(
        "<xsl:variable name='v'>"
        "<xsl:validate validation='strict'><r>12</r></xsl:validate>"
        "</xsl:variable>"
        "<out><ok><xsl:value-of select=\"data($v/r) instance of "
        "xs:integer\"/></ok></out>");
    LeptrisXslt x = leptris_xslt_parse(s.c_str(), s.size());
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(x, "<in/>"), "<out><ok>true</ok></out>");
    leptris_xslt_free(x);
}

// ---- xsl:validate: @type -----------------------------------------

TEST(XsltSchemaValidate, ValidateTypeAttribute) {
    std::string s = validate_sheet(
        "<xsl:variable name='v'>"
        "<xsl:validate type='xs:integer'><z>42</z></xsl:validate>"
        "</xsl:variable>"
        "<out><ok><xsl:value-of select=\"data($v/z) instance of "
        "xs:integer\"/></ok></out>");
    LeptrisXslt x = leptris_xslt_parse(s.c_str(), s.size());
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(x, "<in/>"), "<out><ok>true</ok></out>");
    leptris_xslt_free(x);

    std::string bad = validate_sheet(
        "<out><xsl:validate type='xs:integer'><z>1.5</z></xsl:validate>"
        "</out>");
    LeptrisXslt y = leptris_xslt_parse(bad.c_str(), bad.size());
    ASSERT_NE(y, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(y, "<in/>"), "(null)");
    std::string err = leptris_last_error() ? leptris_last_error() : "";
    EXPECT_NE(err.find("XTTE1540"), std::string::npos) << err;
    leptris_xslt_free(y);
}

// ---- xsl:validate: named templates + preserve/strip --------------

TEST(XsltSchemaValidate, ValidateInNamedTemplate) {
    std::string s = std::string("<xsl:stylesheet ") + KXSL3 +
        " exclude-result-prefixes='xs' version='3.0'>"
        "<xsl:output omit-xml-declaration='yes'/>"
        "<xsl:import-schema><xs:schema>"
        "<xs:element name='doc'><xs:complexType><xs:sequence>"
        "<xs:element name='n' type='xs:integer'/>"
        "</xs:sequence></xs:complexType></xs:element>"
        "<xs:element name='n' type='xs:integer'/>"
        "</xs:schema></xsl:import-schema>"
        "<xsl:template match='/'><out><xsl:call-template name='t'/>"
        "</out></xsl:template>"
        "<xsl:template name='t'>"
        "<xsl:validate validation='strict' select='/doc/n'/>"
        "</xsl:template></xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(s.c_str(), s.size());
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(x, "<doc><n>7</n></doc>"), "<out><n>7</n></out>")
        << (leptris_last_error() ? leptris_last_error() : "");
    leptris_xslt_free(x);
}

TEST(XsltSchemaValidate, ValidatePreserveAndStrip) {
    std::string pres = validate_sheet(
        "<xsl:variable name='v'>"
        "<xsl:validate validation='preserve' select='/doc/n'/>"
        "</xsl:variable>"
        "<out><ok><xsl:value-of select=\"data($v/n) instance of "
        "xs:integer\"/></ok></out>");
    LeptrisXslt x = leptris_xslt_parse(pres.c_str(), pres.size());
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(x, "<doc><n>7</n></doc>"),
              "<out><ok>true</ok></out>");
    leptris_xslt_free(x);

    std::string strip = validate_sheet(
        "<xsl:variable name='v'>"
        "<xsl:validate validation='strip' select='/doc/n'/>"
        "</xsl:variable>"
        "<out><ok><xsl:value-of select=\"data($v/n) instance of "
        "xs:integer\"/></ok></out>");
    LeptrisXslt y = leptris_xslt_parse(strip.c_str(), strip.size());
    ASSERT_NE(y, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(y, "<doc><n>7</n></doc>"),
              "<out><ok>false</ok></out>");
    leptris_xslt_free(y);
}

// ---- xsl:validate: default mode is strict -----------------------

TEST(XsltSchemaValidate, ValidateDefaultModeIsStrict) {
    std::string s = validate_sheet(
        "<out><xsl:validate><r>12</r></xsl:validate></out>");
    LeptrisXslt x = leptris_xslt_parse(s.c_str(), s.size());
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(x, "<in/>"), "<out><r>12</r></out>");
    leptris_xslt_free(x);

    std::string bad = validate_sheet(
        "<out><xsl:validate><r>oops</r></xsl:validate></out>");
    LeptrisXslt y = leptris_xslt_parse(bad.c_str(), bad.size());
    ASSERT_NE(y, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(y, "<in/>"), "(null)");
    std::string err = leptris_last_error() ? leptris_last_error() : "";
    EXPECT_NE(err.find("XTTE1510"), std::string::npos) << err;
    leptris_xslt_free(y);
}

// ---- xsl:validate: attribute operand -----------------------------

TEST(XsltSchemaValidate, ValidateAttributeSelect) {
    std::string s = validate_sheet(
        "<xsl:variable name='v'><el>"
        "<xsl:validate validation='strict' select='/doc/@ga'/>"
        "</el></xsl:variable>"
        "<out><ok><xsl:value-of select=\"data($v/el/@ga) instance of "
        "xs:integer\"/></ok></out>");
    LeptrisXslt x = leptris_xslt_parse(s.c_str(), s.size());
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(x, "<doc ga='7'/>"),
              "<out><ok>true</ok></out>");
    leptris_xslt_free(x);

    std::string bad = validate_sheet(
        "<out><el><xsl:validate validation='strict' select='/doc/@ga'/>"
        "</el></out>");
    LeptrisXslt y = leptris_xslt_parse(bad.c_str(), bad.size());
    ASSERT_NE(y, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(y, "<doc ga='oops'/>"), "(null)");
    std::string err = leptris_last_error() ? leptris_last_error() : "";
    EXPECT_NE(err.find("XTTE1510"), std::string::npos) << err;
    leptris_xslt_free(y);
}

// ---- xsl:validate: static errors ---------------------------------

TEST(XsltSchemaValidate, ValidateStaticErrors) {
    const char* head =
        "<xsl:stylesheet xmlns:xsl='http://www.w3.org/1999/XSL/Transform' "
        "xmlns:xs='http://www.w3.org/2001/XMLSchema' "
        "exclude-result-prefixes='xs' version='3.0'>"
        "<xsl:output omit-xml-declaration='yes'/>";
    auto fails_with = [head](const char* tmpl, const char* needle) {
        std::string s = std::string(head) + "<xsl:template match='/'>" +
                        tmpl + "</xsl:template></xsl:stylesheet>";
        std::string e = compile_error_of(s);
        EXPECT_NE(e.find(needle), std::string::npos) << e;
    };
    // Unknown validation mode -> XTSE0020.
    fails_with("<xsl:validate validation='bogus'/>", "XTSE0020");
    // validation + type together -> XTSE1505.
    fails_with("<xsl:validate validation='strict' type='xs:integer'/>",
               "XTSE1505");
    // validate (default strict) without an imported schema -> XTSE1660.
    fails_with("<xsl:validate select='.'/>", "XTSE1660");
    // validate strict without an imported schema -> XTSE1660.
    fails_with("<xsl:validate validation='strict' select='.'/>", "XTSE1660");
    // Unbound @type prefix -> XTSE0020.
    fails_with("<xsl:validate type='nope:T'/>", "XTSE0020");

    // validation='strip' alone needs no schema.
    std::string ok = std::string(head) +
        "<xsl:template match='/'><out>"
        "<xsl:validate validation='strip' select='/in/a'/>"
        "</out></xsl:template></xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(ok.c_str(), ok.size());
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(x, "<in><a>q</a></in>"), "<out><a>q</a></out>");
    leptris_xslt_free(x);
}

// ---- chameleon xs:include via the schema resolver ----------------

// Main schema (targetNamespace urn:t) includes a chameleon schema
// (types.xsd, no targetNamespace) that declares <doc> and <r>.
const char* kChamMain =
    "<xs:schema xmlns:xs='http://www.w3.org/2001/XMLSchema' "
    "targetNamespace='urn:t' xmlns:t='urn:t' elementFormDefault='qualified'>"
    "<xs:include schemaLocation='types.xsd'/>"
    "</xs:schema>";
const char* kChamTypes =
    "<xs:schema xmlns:xs='http://www.w3.org/2001/XMLSchema' "
    "xmlns:t='urn:t' elementFormDefault='qualified'>"
    "<xs:complexType name='DocType'><xs:sequence>"
    "<xs:element name='n' type='xs:integer'/>"
    "</xs:sequence></xs:complexType>"
    "<xs:element name='doc' type='t:DocType'/>"
    "<xs:element name='r' type='xs:integer'/>"
    "</xs:schema>";

std::string cham_resolver_sheet(const char* template_body,
                                const char* tail = "") {
    return std::string("<xsl:stylesheet ") + KXSL3 +
        " xmlns:t='urn:t' exclude-result-prefixes='xs t' version='3.0'>"
        "<xsl:output omit-xml-declaration='yes'/>"
        "<xsl:import-schema namespace='urn:t' schema-location='s/main.xsd'/>"
        "<xsl:template match='/'>" + template_body + "</xsl:template>" +
        tail + "</xsl:stylesheet>";
}

TEST(XsltSchemaValidate, ChameleonIncludeResolverTypedSource) {
    // The chameleon-included <doc>/<n> adopt urn:t: source validation
    // annotates /t:doc/t:n as xs:integer and schema-element(t:doc)
    // resolves the adopted component.
    std::string s = cham_resolver_sheet(
        "<out><a><xsl:value-of select=\"data(/t:doc/t:n) instance of "
        "xs:integer\"/></a>"
        "<b><xsl:value-of select=\"count(/schema-element(t:doc))\"/></b>"
        "</out>");
    DocResolver r;
    r.docs["s/main.xsd"] = kChamMain;
    r.docs["types.xsd"] = kChamTypes;
    LeptrisXsltCompileOptions opts = {};
    opts.struct_size = sizeof(opts);
    opts.base_uri = "file:///bundled/styles/main.xsl";
    opts.resolve_schema = doc_resolver;
    opts.schema_user_data = &r;
    LeptrisXslt x = leptris_xslt_parse_ex(s.c_str(), s.size(), &opts);
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(x, "<t:doc xmlns:t='urn:t'><t:n>7</t:n></t:doc>"),
              "<out><a>true</a><b>1</b></out>");
    // The nested include reached the resolver with the schema document
    // URI as its base.
    bool saw_nested = false;
    for (size_t i = 0; i < r.locations.size(); i++)
        if (r.locations[i] == "types.xsd" &&
            r.base_uris[i] == "file:///bundled/styles/s/main.xsd")
            saw_nested = true;
    EXPECT_TRUE(saw_nested);
    leptris_xslt_free(x);
}

TEST(XsltSchemaValidate, ChameleonIncludeResolverSchemaElementPattern) {
    std::string tail =
        "<xsl:template match='schema-element(t:r)'><hit/></xsl:template>";
    std::string s = cham_resolver_sheet(
        "<out><xsl:apply-templates select='/t:r'/></out>", tail.c_str());
    DocResolver r;
    r.docs["s/main.xsd"] = kChamMain;
    r.docs["types.xsd"] = kChamTypes;
    LeptrisXsltCompileOptions opts = {};
    opts.struct_size = sizeof(opts);
    opts.base_uri = "file:///bundled/styles/main.xsl";
    opts.resolve_schema = doc_resolver;
    opts.schema_user_data = &r;
    LeptrisXslt x = leptris_xslt_parse_ex(s.c_str(), s.size(), &opts);
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(x, "<t:r xmlns:t='urn:t'>5</t:r>"),
              "<out><hit/></out>");
    leptris_xslt_free(x);
}

TEST(XsltSchemaValidate, ChameleonIncludeResolverValidation) {
    // Validate a constructed element against the chameleon-captured
    // global declaration <t:r> (xs:integer) and observe the typed
    // annotation in the variable fragment.
    std::string s = cham_resolver_sheet(
        "<xsl:variable name='v'>"
        "<xsl:validate validation='strict'><t:r>7</t:r></xsl:validate>"
        "</xsl:variable>"
        "<out><ok><xsl:value-of select=\"data($v/t:r) instance of "
        "xs:integer\"/></ok></out>");
    DocResolver r;
    r.docs["s/main.xsd"] = kChamMain;
    r.docs["types.xsd"] = kChamTypes;
    LeptrisXsltCompileOptions opts = {};
    opts.struct_size = sizeof(opts);
    opts.base_uri = "file:///bundled/styles/main.xsl";
    opts.resolve_schema = doc_resolver;
    opts.schema_user_data = &r;
    LeptrisXslt x = leptris_xslt_parse_ex(s.c_str(), s.size(), &opts);
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(x, "<in/>"), "<out><ok>true</ok></out>");
    leptris_xslt_free(x);

    // Invalid content for the chameleon component fails XTTE1510.
    std::string bad = cham_resolver_sheet(
        "<out><xsl:validate validation='strict'><t:r>oops</t:r>"
        "</xsl:validate></out>");
    LeptrisXslt y =
        leptris_xslt_parse_ex(bad.c_str(), bad.size(), &opts);
    ASSERT_NE(y, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(y, "<in/>"), "(null)");
    std::string err = leptris_last_error() ? leptris_last_error() : "";
    EXPECT_NE(err.find("XTTE1510"), std::string::npos) << err;
    leptris_xslt_free(y);
}

TEST(XsltSchemaValidate, ChameleonIncludeInlineSchemaViaResolver) {
    // Inline xsl:import-schema whose xs:schema includes a chameleon
    // sub-schema through the resolver callback.
    std::string s = std::string("<xsl:stylesheet ") + KXSL3 +
        " xmlns:t='urn:t' exclude-result-prefixes='xs t' version='3.0'>"
        "<xsl:output omit-xml-declaration='yes'/>"
        "<xsl:import-schema namespace='urn:t'>"
        "<xs:schema targetNamespace='urn:t' xmlns:t='urn:t' "
        "elementFormDefault='qualified'>"
        "<xs:include schemaLocation='types.xsd'/>"
        "</xs:schema>"
        "</xsl:import-schema>"
        "<xsl:template match='/'>"
        "<xsl:variable name='v'>"
        "<xsl:validate validation='strict'><t:r>9</t:r></xsl:validate>"
        "</xsl:variable>"
        "<out><ok><xsl:value-of select=\"data($v/t:r) instance of "
        "xs:integer\"/></ok></out>"
        "</xsl:template></xsl:stylesheet>";
    DocResolver r;
    r.docs["types.xsd"] = kChamTypes;
    LeptrisXsltCompileOptions opts = {};
    opts.struct_size = sizeof(opts);
    opts.base_uri = "file:///bundled/styles/main.xsl";
    opts.resolve_schema = doc_resolver;
    opts.schema_user_data = &r;
    LeptrisXslt x = leptris_xslt_parse_ex(s.c_str(), s.size(), &opts);
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(x, "<in/>"), "<out><ok>true</ok></out>");
    leptris_xslt_free(x);
}

TEST(XsltSchemaValidate, ChameleonIncludeDiskFixture) {
    // No resolver: the base URI is a filesystem path and the chameleon
    // include resolves relative to the schema document on disk.
    const char* main_xsd =
        "<xs:schema xmlns:xs='http://www.w3.org/2001/XMLSchema' "
        "targetNamespace='urn:t' xmlns:t='urn:t' "
        "elementFormDefault='qualified'>"
        "<xs:include schemaLocation='leptris_cham_types.xsd'/>"
        "</xs:schema>";
    FILE* fp = fopen("leptris_cham_main.xsd", "wb");
    ASSERT_NE(fp, nullptr);
    fwrite(main_xsd, 1, strlen(main_xsd), fp);
    fclose(fp);
    fp = fopen("leptris_cham_types.xsd", "wb");
    ASSERT_NE(fp, nullptr);
    fwrite(kChamTypes, 1, strlen(kChamTypes), fp);
    fclose(fp);
    std::string s = std::string("<xsl:stylesheet ") + KXSL3 +
        " xmlns:t='urn:t' exclude-result-prefixes='xs t' version='3.0'>"
        "<xsl:output omit-xml-declaration='yes'/>"
        "<xsl:import-schema namespace='urn:t' "
        "schema-location='leptris_cham_main.xsd'/>"
        "<xsl:template match='/'>"
        "<out><a><xsl:value-of select=\"data(/t:doc/t:n) instance of "
        "xs:integer\"/></a></out>"
        "</xsl:template></xsl:stylesheet>";
    LeptrisXsltCompileOptions opts = {};
    opts.struct_size = sizeof(opts);
    opts.base_uri = "./sheet.xsl";
    LeptrisXslt x = leptris_xslt_parse_ex(s.c_str(), s.size(), &opts);
    std::remove("leptris_cham_main.xsd");
    std::remove("leptris_cham_types.xsd");
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(x, "<t:doc xmlns:t='urn:t'><t:n>7</t:n></t:doc>"),
              "<out><a>true</a></out>");
    leptris_xslt_free(x);
}

// ---- XSD 1.0 §4.2.3 import rules through the resolver -------------

namespace {
// targetNamespace urn:t imports urn:u; urn:u declares <u:x> xs:string.
const char* kImpMain =
    "<xs:schema xmlns:xs='http://www.w3.org/2001/XMLSchema' "
    "targetNamespace='urn:t' xmlns:t='urn:t' "
    "xmlns:u='urn:u' elementFormDefault='qualified'>"
    "<xs:import namespace='urn:u' schemaLocation='imp.xsd'/>"
    "<xs:element name='doc' type='t:DocType'/>"
    "<xs:complexType name='DocType'><xs:sequence>"
    "<xs:element ref='u:x'/>"
    "</xs:sequence></xs:complexType>"
    "</xs:schema>";
const char* kImpForeign =
    "<xs:schema xmlns:xs='http://www.w3.org/2001/XMLSchema' "
    "targetNamespace='urn:u' xmlns:u='urn:u' elementFormDefault='qualified'>"
    "<xs:element name='x' type='xs:string'/></xs:schema>";
const char* kImpForeignMismatch =
    "<xs:schema xmlns:xs='http://www.w3.org/2001/XMLSchema' "
    "targetNamespace='urn:v' xmlns:v='urn:v'>"
    "<xs:element name='x' type='xs:string'/></xs:schema>";
}  // namespace

TEST(XsltSchemaValidate, ResolverImportForeignNamespaceComponent) {
    std::string s = std::string("<xsl:stylesheet ") + KXSL3 +
        " xmlns:t='urn:t' xmlns:u='urn:u' "
        "exclude-result-prefixes='xs t u' version='3.0'>"
        "<xsl:output omit-xml-declaration='yes'/>"
        "<xsl:import-schema namespace='urn:t' schema-location='main.xsd'/>"
        "<xsl:template match='/'>"
        "<out><a><xsl:value-of select=\"data(/t:doc/u:x) instance of "
        "xs:string\"/></a>"
        "<b><xsl:value-of select=\"count(/schema-element(t:doc))\"/></b>"
        "</out></xsl:template></xsl:stylesheet>";
    DocResolver r;
    r.docs["main.xsd"] = kImpMain;
    r.docs["imp.xsd"] = kImpForeign;
    LeptrisXsltCompileOptions opts = {};
    opts.struct_size = sizeof(opts);
    opts.resolve_schema = doc_resolver;
    opts.schema_user_data = &r;
    LeptrisXslt x = leptris_xslt_parse_ex(s.c_str(), s.size(), &opts);
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(x,
        "<t:doc xmlns:t='urn:t' xmlns:u='urn:u'><u:x>hi</u:x></t:doc>"),
        "<out><a>true</a><b>1</b></out>");
    leptris_xslt_free(x);
}

TEST(XsltSchemaValidate, ResolverImportNamespaceRules) {
    // src-import.2: @namespace disagrees with the imported tns.
    std::string bad = std::string("<xsl:stylesheet ") + KXSL3 +
        " xmlns:t='urn:t' exclude-result-prefixes='xs t' version='3.0'>"
        "<xsl:import-schema namespace='urn:t' schema-location='main.xsd'/>"
        "<xsl:template match='/'><out/></xsl:template></xsl:stylesheet>";
    DocResolver r;
    r.docs["main.xsd"] = kImpMain;
    r.docs["imp.xsd"] = kImpForeignMismatch;
    LeptrisXsltCompileOptions opts = {};
    opts.struct_size = sizeof(opts);
    opts.resolve_schema = doc_resolver;
    opts.schema_user_data = &r;
    EXPECT_EQ(leptris_xslt_parse_ex(bad.c_str(), bad.size(), &opts),
              nullptr);
    std::string err = leptris_last_error() ? leptris_last_error() : "";
    EXPECT_NE(err.find("XTSE0215"), std::string::npos) << err;

    // src-import.1: an import without @namespace naming a document
    // that carries a targetNamespace is an error.
    const char* main_no_ns =
        "<xs:schema xmlns:xs='http://www.w3.org/2001/XMLSchema' "
        "xmlns:t='urn:t'>"
        "<xs:import schemaLocation='imp.xsd'/>"
        "<xs:element name='doc' type='xs:string'/>"
        "</xs:schema>";
    r.docs["main.xsd"] = main_no_ns;
    r.docs["imp.xsd"] = kImpForeign;
    EXPECT_EQ(leptris_xslt_parse_ex(bad.c_str(), bad.size(), &opts),
              nullptr);
    err = leptris_last_error() ? leptris_last_error() : "";
    EXPECT_NE(err.find("XTSE0215"), std::string::npos) << err;
}

TEST(XsltSchemaValidate, ResolverIncludeForeignNamespaceRejected) {
    // src-include.1: an xs:include of a schema with a DIFFERENT
    // targetNamespace is a schema error (not a chameleon include).
    const char* main_xsd =
        "<xs:schema xmlns:xs='http://www.w3.org/2001/XMLSchema' "
        "targetNamespace='urn:t' xmlns:t='urn:t' "
        "elementFormDefault='qualified'>"
        "<xs:include schemaLocation='types.xsd'/>"
        "</xs:schema>";
    const char* types_xsd =
        "<xs:schema xmlns:xs='http://www.w3.org/2001/XMLSchema' "
        "targetNamespace='urn:other' xmlns:o='urn:other'>"
        "<xs:element name='r' type='xs:integer'/></xs:schema>";
    std::string s = std::string("<xsl:stylesheet ") + KXSL3 +
        " xmlns:t='urn:t' exclude-result-prefixes='xs t' version='3.0'>"
        "<xsl:import-schema namespace='urn:t' schema-location='main.xsd'/>"
        "<xsl:template match='/'><out/></xsl:template></xsl:stylesheet>";
    DocResolver r;
    r.docs["main.xsd"] = main_xsd;
    r.docs["types.xsd"] = types_xsd;
    LeptrisXsltCompileOptions opts = {};
    opts.struct_size = sizeof(opts);
    opts.resolve_schema = doc_resolver;
    opts.schema_user_data = &r;
    EXPECT_EQ(leptris_xslt_parse_ex(s.c_str(), s.size(), &opts), nullptr);
    std::string err = leptris_last_error() ? leptris_last_error() : "";
    EXPECT_NE(err.find("XTSE0215"), std::string::npos) << err;
}

}  // namespace
