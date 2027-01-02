// leptris#2685 — schema-aware XSLT 3.0: xsl:import-schema, compile
// options (base URI + schema resolver), is_schema_aware, and source
// validation against imported schemas.
#include <gtest/gtest.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

extern "C" {
#include "leptris.h"
#include <leptris/error.h>
}

namespace {

const char* KXSL3 =
    "xmlns:xsl='http://www.w3.org/1999/XSL/Transform' "
    "xmlns:xs='http://www.w3.org/2001/XMLSchema'";

struct ResolverState {
    int calls = 0;
    std::string location;
    std::string base_uri;
    std::string schema;
    int ok = 1;
};

int test_resolver(void* ud, const char* location, const char* base_uri,
                  char** out_bytes, size_t* out_len) {
    ResolverState* st = (ResolverState*)ud;
    st->calls++;
    st->location = location ? location : "";
    st->base_uri = base_uri ? base_uri : "";
    if (!st->ok) return 0;
    *out_bytes = (char*)malloc(st->schema.size() + 1);
    if (!*out_bytes) return 0;
    memcpy(*out_bytes, st->schema.data(), st->schema.size());
    (*out_bytes)[st->schema.size()] = '\0';
    *out_len = st->schema.size();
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

// Simple stylesheet with an inline schema declaring <r> as xs:integer.
std::string inline_schema_sheet(const char* template_body) {
    return std::string("<xsl:stylesheet ") + KXSL3 +
           " exclude-result-prefixes='xs' version='3.0'>"
           "<xsl:output omit-xml-declaration='yes'/>"
           "<xsl:import-schema>"
           "<xs:schema><xs:element name='r' type='xs:integer'/></xs:schema>"
           "</xsl:import-schema>"
           "<xsl:template match='/'>" + template_body + "</xsl:template>"
           "</xsl:stylesheet>";
}

}  // namespace

TEST(XsltSchemaAware, PlainStylesheetIsNotSchemaAware) {
    const char* sheet = "<xsl:stylesheet "
        "xmlns:xsl='http://www.w3.org/1999/XSL/Transform' version='1.0'>"
        "<xsl:output omit-xml-declaration='yes'/>"
        "<xsl:template match='/'><out/></xsl:template></xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(sheet, strlen(sheet));
    ASSERT_NE(x, nullptr);
    EXPECT_EQ(leptris_xslt_is_schema_aware(x), 0);
    EXPECT_EQ(apply_sheet(x, "<a/>"), "<out/>");
    leptris_xslt_free(x);
}

TEST(XsltSchemaAware, InlineImportSchemaCompiles) {
    std::string sheet = inline_schema_sheet("<out/>");
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(leptris_xslt_is_schema_aware(x), 1);
    EXPECT_EQ(apply_sheet(x, "<r>7</r>"), "<out/>");
    leptris_xslt_free(x);
}

TEST(XsltSchemaAware, XslModeTypedIsSchemaAware) {
    const char* sheet = "<xsl:stylesheet "
        "xmlns:xsl='http://www.w3.org/1999/XSL/Transform' version='3.0'>"
        "<xsl:mode typed='yes'/>"
        "<xsl:template match='/'><out/></xsl:template></xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(sheet, strlen(sheet));
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(leptris_xslt_is_schema_aware(x), 1);
    leptris_xslt_free(x);
}

TEST(XsltSchemaAware, ImportSchemaLocationViaResolver) {
    std::string sheet =
        "<xsl:stylesheet xmlns:xsl='http://www.w3.org/1999/XSL/Transform' "
        "version='3.0'>"
        "<xsl:output omit-xml-declaration='yes'/>"
        "<xsl:import-schema namespace='urn:t' schema-location='s/core.xsd'/>"
        "<xsl:template match='/'><out/></xsl:template></xsl:stylesheet>";
    ResolverState st;
    st.schema =
        "<xs:schema xmlns:xs='http://www.w3.org/2001/XMLSchema' "
        "targetNamespace='urn:t' xmlns:t='urn:t' elementFormDefault='qualified'>"
        "<xs:element name='doc' type='xs:string'/></xs:schema>";
    LeptrisXsltCompileOptions opts = {};
    opts.struct_size = sizeof(opts);
    opts.base_uri = "file:///bundled/styles/main.xsl";
    opts.resolve_schema = test_resolver;
    opts.schema_user_data = &st;
    LeptrisXslt x = leptris_xslt_parse_ex(sheet.c_str(), sheet.size(), &opts);
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(st.calls, 1);
    EXPECT_EQ(st.location, "s/core.xsd");
    EXPECT_EQ(st.base_uri, "file:///bundled/styles/main.xsl");
    EXPECT_EQ(leptris_xslt_is_schema_aware(x), 1);
    EXPECT_EQ(apply_sheet(x, "<t:doc xmlns:t='urn:t'>hi</t:doc>"), "<out/>");
    leptris_xslt_free(x);
}

TEST(XsltSchemaAware, ImportSchemaLocationRelativeToBaseUri) {
    // Write a schema file next to a pretend stylesheet path.
    const char* xsd =
        "<xs:schema xmlns:xs='http://www.w3.org/2001/XMLSchema' "
        "targetNamespace='urn:rel' xmlns:t='urn:rel' "
        "elementFormDefault='qualified'>"
        "<xs:element name='doc' type='xs:string'/></xs:schema>";
    FILE* fp = fopen("leptris_xslt_schema_rel.xsd", "wb");
    ASSERT_NE(fp, nullptr);
    fwrite(xsd, 1, strlen(xsd), fp);
    fclose(fp);
    std::string sheet =
        "<xsl:stylesheet xmlns:xsl='http://www.w3.org/1999/XSL/Transform' "
        "version='3.0'>"
        "<xsl:import-schema namespace='urn:rel' "
        "schema-location='leptris_xslt_schema_rel.xsd'/>"
        "<xsl:template match='/'><out/></xsl:template></xsl:stylesheet>";
    LeptrisXsltCompileOptions opts = {};
    opts.struct_size = sizeof(opts);
    opts.base_uri = "./sheet.xsl";
    LeptrisXslt x = leptris_xslt_parse_ex(sheet.c_str(), sheet.size(), &opts);
    std::remove("leptris_xslt_schema_rel.xsd");
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(leptris_xslt_is_schema_aware(x), 1);
    leptris_xslt_free(x);
}

TEST(XsltSchemaAware, ImportSchemaStaticErrors) {
    // 1. both schema-location and inline xs:schema -> XTSE0215.
    std::string both =
        "<xsl:stylesheet xmlns:xsl='http://www.w3.org/1999/XSL/Transform' "
        "xmlns:xs='http://www.w3.org/2001/XMLSchema' version='3.0'>"
        "<xsl:import-schema schema-location='x.xsd'>"
        "<xs:schema><xs:element name='r' type='xs:integer'/></xs:schema>"
        "</xsl:import-schema>"
        "<xsl:template match='/'><out/></xsl:template></xsl:stylesheet>";
    EXPECT_EQ(leptris_xslt_parse(both.c_str(), both.size()), nullptr);
    EXPECT_NE(std::string(leptris_last_error() ? leptris_last_error() : "")
                  .find("XTSE0215"), std::string::npos);

    // 2. neither attribute nor inline -> XTSE0215.
    std::string neither =
        "<xsl:stylesheet xmlns:xsl='http://www.w3.org/1999/XSL/Transform' "
        "version='3.0'><xsl:import-schema/>"
        "<xsl:template match='/'><out/></xsl:template></xsl:stylesheet>";
    EXPECT_EQ(leptris_xslt_parse(neither.c_str(), neither.size()), nullptr);
    EXPECT_NE(std::string(leptris_last_error() ? leptris_last_error() : "")
                  .find("XTSE0215"), std::string::npos);

    // 3. resolver failure -> XTSE0215.
    std::string loc =
        "<xsl:stylesheet xmlns:xsl='http://www.w3.org/1999/XSL/Transform' "
        "version='3.0'>"
        "<xsl:import-schema schema-location='missing.xsd'/>"
        "<xsl:template match='/'><out/></xsl:template></xsl:stylesheet>";
    ResolverState st;
    st.ok = 0;
    LeptrisXsltCompileOptions opts = {};
    opts.struct_size = sizeof(opts);
    opts.resolve_schema = test_resolver;
    opts.schema_user_data = &st;
    EXPECT_EQ(leptris_xslt_parse_ex(loc.c_str(), loc.size(), &opts), nullptr);
    EXPECT_GE(st.calls, 1);
    EXPECT_NE(std::string(leptris_last_error() ? leptris_last_error() : "")
                  .find("XTSE0215"), std::string::npos);

    // 4. malformed schema text -> XTSE0215.
    ResolverState bad;
    bad.schema = "<not-a-schema/>";
    opts.schema_user_data = &bad;
    EXPECT_EQ(leptris_xslt_parse_ex(loc.c_str(), loc.size(), &opts), nullptr);
    EXPECT_NE(std::string(leptris_last_error() ? leptris_last_error() : "")
                  .find("XTSE0215"), std::string::npos);
}

TEST(XsltSchemaAware, ValidateSourceAgainstImportedSchema) {
    std::string sheet =
        "<xsl:stylesheet xmlns:xsl='http://www.w3.org/1999/XSL/Transform' "
        "version='3.0'>"
        "<xsl:import-schema namespace='urn:v' schema-location='v.xsd'/>"
        "<xsl:template match='/'><out/></xsl:template></xsl:stylesheet>";
    ResolverState st;
    st.schema =
        "<xs:schema xmlns:xs='http://www.w3.org/2001/XMLSchema' "
        "targetNamespace='urn:v' xmlns:t='urn:v' elementFormDefault='qualified'>"
        "<xs:element name='doc'><xs:complexType><xs:sequence>"
        "<xs:element name='n' type='xs:integer' maxOccurs='unbounded'/>"
        "</xs:sequence></xs:complexType></xs:element></xs:schema>";
    LeptrisXsltCompileOptions opts = {};
    opts.struct_size = sizeof(opts);
    opts.resolve_schema = test_resolver;
    opts.schema_user_data = &st;
    LeptrisXslt x = leptris_xslt_parse_ex(sheet.c_str(), sheet.size(), &opts);
    ASSERT_NE(x, nullptr) << leptris_last_error();

    const char* valid_doc =
        "<t:doc xmlns:t='urn:v'><t:n>5</t:n><t:n>6</t:n></t:doc>";
    LeptrisDocument d1 =
        leptris_parse_string(valid_doc, strlen(valid_doc), nullptr);
    ASSERT_NE(d1, nullptr);
    char err[256] = "";
    EXPECT_EQ(leptris_xslt_validate_source(x, d1, 0, err, sizeof(err)),
              LEPTRIS_OK) << err;
    leptris_document_free(d1);

    const char* bad_doc =
        "<t:doc xmlns:t='urn:v'><t:n>not-int</t:n></t:doc>";
    LeptrisDocument d2 = leptris_parse_string(bad_doc, strlen(bad_doc), nullptr);
    ASSERT_NE(d2, nullptr);
    err[0] = '\0';
    EXPECT_NE(leptris_xslt_validate_source(x, d2, 0, err, sizeof(err)),
              LEPTRIS_OK);
    EXPECT_NE(std::string(err).size(), 0u);
    leptris_document_free(d2);
    leptris_xslt_free(x);
}

TEST(XsltSchemaAware, ValidateSourceWithoutSchemaIsRejected) {
    const char* sheet = "<xsl:stylesheet "
        "xmlns:xsl='http://www.w3.org/1999/XSL/Transform' version='1.0'>"
        "<xsl:template match='/'><out/></xsl:template></xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(sheet, strlen(sheet));
    ASSERT_NE(x, nullptr);
    const char* xml = "<a/>";
    LeptrisDocument d = leptris_parse_string(xml, strlen(xml), nullptr);
    ASSERT_NE(d, nullptr);
    char err[128] = "";
    EXPECT_EQ(leptris_xslt_validate_source(x, d, 0, err, sizeof(err)),
              LEPTRIS_ERROR_NOT_SUPPORTED);
    leptris_document_free(d);
    leptris_xslt_free(x);
}

// ---- S1: typed annotations + typed atomization ---------------------

namespace {
// A schema-aware stylesheet whose inline schema types <n> as integer,
// <d> as date, <b> as boolean and <s> as string; the template prints
// typed-atomization verdicts from data().
std::string typed_data_sheet(bool with_schema) {
    const char* schema =
        "<xsl:import-schema><xs:schema>"
        "<xs:element name='doc'><xs:complexType><xs:sequence>"
        "<xs:element name='n' type='xs:integer'/>"
        "<xs:element name='d' type='xs:date'/>"
        "<xs:element name='b' type='xs:boolean'/>"
        "<xs:element name='s' type='xs:string'/>"
        "</xs:sequence></xs:complexType></xs:element>"
        "</xs:schema></xsl:import-schema>";
    std::string s = std::string("<xsl:stylesheet ") + KXSL3 +
        " exclude-result-prefixes='xs' version='3.0'>"
        "<xsl:output omit-xml-declaration='yes'/>";
    if (with_schema) s += schema;
    s +=
        "<xsl:template match='/'>"
        "<out>"
        "<int><xsl:value-of select=\"data(/doc/n) instance of "
        "xs:integer\"/></int>"
        "<date><xsl:value-of select=\"data(/doc/d) instance of "
        "xs:date\"/></date>"
        "<bool><xsl:value-of select=\"data(/doc/b) instance of "
        "xs:boolean\"/></bool>"
        "<str><xsl:value-of select=\"data(/doc/s) instance of "
        "xs:string\"/></str>"
        "<plus><xsl:value-of select=\"data(/doc/n) + 1\"/></plus>"
        "<eq><xsl:value-of select=\"data(/doc/n) = 7\"/></eq>"
        "</out></xsl:template></xsl:stylesheet>";
    return s;
}
const char* kTypedDoc =
    "<doc><n>7</n><d>2020-01-02</d><b>true</b><s>hi</s></doc>";
}  // namespace

TEST(XsltSchemaAware, TypedDataAtomization) {
    std::string sheet = typed_data_sheet(true);
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(leptris_xslt_is_schema_aware(x), 1);
    EXPECT_EQ(apply_sheet(x, kTypedDoc),
              "<out><int>true</int><date>true</date><bool>true</bool>"
              "<str>true</str><plus>8</plus><eq>true</eq></out>");
    leptris_xslt_free(x);
}

TEST(XsltSchemaAware, UntypedDataAtomizationUnchanged) {
    std::string sheet = typed_data_sheet(false);
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(leptris_xslt_is_schema_aware(x), 0);
    // Without a schema the node atomizes as untypedAtomic: not an
    // xs:integer (lexical heuristic would say nothing typed).
    std::string out = apply_sheet(x, kTypedDoc);
    EXPECT_NE(out.find("<int>false</int>"), std::string::npos) << out;
    leptris_xslt_free(x);
}

// ---- S2: schema-element() node tests + patterns ------------------

namespace {
std::string schema_elem_sheet(bool with_schema) {
    const char* schema =
        "<xsl:import-schema><xs:schema>"
        "<xs:element name='doc'><xs:complexType><xs:sequence>"
        "<xs:element name='n' type='xs:integer'/>"
        "</xs:sequence></xs:complexType></xs:element>"
        "</xs:schema></xsl:import-schema>";
    std::string s = std::string("<xsl:stylesheet ") + KXSL3 +
        " exclude-result-prefixes='xs' version='3.0'>"
        "<xsl:output omit-xml-declaration='yes'/>";
    if (with_schema) s += schema;
    s +=
        "<xsl:template match='/'>"
        "<out>"
        "<a><xsl:value-of select=\"count(/schema-element(doc))\"/></a>"
        "<b><xsl:value-of select=\"count(/schema-element(zzz))\"/></b>"
        "<c><xsl:value-of select=\"count(/doc/schema-element(n))\"/></c>"
        "</out></xsl:template></xsl:stylesheet>";
    return s;
}
}  // namespace

TEST(XsltSchemaAware, SchemaElementNodeTest) {
    const char* xml = "<doc><n>7</n></doc>";
    std::string sheet = schema_elem_sheet(true);
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(x, xml), "<out><a>1</a><b>0</b><c>1</c></out>");
    leptris_xslt_free(x);
    std::string plain = schema_elem_sheet(false);
    LeptrisXslt y = leptris_xslt_parse(plain.c_str(), plain.size());
    ASSERT_NE(y, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(y, xml), "<out><a>0</a><b>0</b><c>0</c></out>");
    leptris_xslt_free(y);
}

/* #2784: typed element(name, type) patterns are type-aware. */
TEST(XsltSchemaAware, TypedElementPattern) {
    const char* sheet =
        "<xsl:stylesheet version='3.0' "
        "xmlns:xsl='http://www.w3.org/1999/XSL/Transform' "
        "xmlns:xs='http://www.w3.org/2001/XMLSchema' "
        "xmlns:tns='urn:test' exclude-result-prefixes='xs tns'>"
        "<xsl:output omit-xml-declaration='yes'/>"
        "<xsl:import-schema><xs:schema targetNamespace='urn:test' "
        "xmlns:tns='urn:test' elementFormDefault='qualified'>"
        "<xs:complexType name='t1'><xs:sequence>"
        "<xs:element name='a' type='xs:string' minOccurs='0'/>"
        "</xs:sequence></xs:complexType>"
        "<xs:complexType name='t2'><xs:sequence>"
        "<xs:element name='b' type='xs:string' minOccurs='0'/>"
        "</xs:sequence></xs:complexType>"
        "<xs:element name='root' type='tns:t1'/>"
        "</xs:schema></xsl:import-schema>"
        "<xsl:template match='/'><out><xsl:apply-templates "
        "select='*'/></out></xsl:template>"
        "<xsl:template match='element(tns:root, tns:t2)'><wrong/>"
        "</xsl:template>"
        "<xsl:template match='element(tns:root, tns:t1)'><right/>"
        "</xsl:template>"
        "</xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(sheet, strlen(sheet));
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(x, "<root xmlns='urn:test'/>"),
              "<out><right/></out>");
    leptris_xslt_free(x);
}

/* #2784: unprefixed schema declaration name in a typed pattern (the
 * schema target namespace supplies the declaration namespace). */
TEST(XsltSchemaAware, TypedElementPatternUnprefixed) {
    const char* sheet =
        "<xsl:stylesheet version='3.0' "
        "xmlns:xsl='http://www.w3.org/1999/XSL/Transform' "
        "xmlns:xs='http://www.w3.org/2001/XMLSchema' "
        "xmlns:tns='urn:test' exclude-result-prefixes='xs tns'>"
        "<xsl:output omit-xml-declaration='yes'/>"
        "<xsl:import-schema><xs:schema targetNamespace='urn:test' "
        "xmlns:tns='urn:test' elementFormDefault='qualified'>"
        "<xs:complexType name='t1'><xs:sequence>"
        "<xs:element name='a' type='xs:string' minOccurs='0'/>"
        "</xs:sequence></xs:complexType>"
        "<xs:complexType name='t2'><xs:sequence>"
        "<xs:element name='b' type='xs:string' minOccurs='0'/>"
        "</xs:sequence></xs:complexType>"
        "<xs:element name='root' type='tns:t1'/>"
        "</xs:schema></xsl:import-schema>"
        "<xsl:template match='/'><out><xsl:apply-templates "
        "select='*'/></out></xsl:template>"
        "<xsl:template match='element(root, tns:t2)'><wrong/>"
        "</xsl:template>"
        "<xsl:template match='element(root, tns:t1)'><right/>"
        "</xsl:template>"
        "</xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(sheet, strlen(sheet));
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(x, "<root xmlns='urn:test'/>"),
              "<out><right/></out>");
    leptris_xslt_free(x);
}

/* #2784: typed attribute(name, type) patterns are type-aware. */
TEST(XsltSchemaAware, TypedAttributePattern) {
    const char* sheet =
        "<xsl:stylesheet version='3.0' "
        "xmlns:xsl='http://www.w3.org/1999/XSL/Transform' "
        "xmlns:xs='http://www.w3.org/2001/XMLSchema' "
        "exclude-result-prefixes='xs'>"
        "<xsl:output omit-xml-declaration='yes'/>"
        "<xsl:import-schema><xs:schema>"
        "<xs:element name='doc'><xs:complexType>"
        "<xs:attribute name='a' type='xs:integer'/>"
        "<xs:attribute name='b' type='xs:string'/>"
        "</xs:complexType></xs:element>"
        "</xs:schema></xsl:import-schema>"
        "<xsl:template match='/'><out><xsl:apply-templates "
        "select='/doc/@a | /doc/@b'/></out></xsl:template>"
        "<xsl:template match='@attribute(a, xs:integer)'><ia/></xsl:template>"
        "<xsl:template match='@attribute(b, xs:integer)'><wrong/>"
        "</xsl:template>"
        "<xsl:template match='@attribute(b, xs:string)'><sb/></xsl:template>"
        "</xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(sheet, strlen(sheet));
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(x, "<doc a='7' b='s'/>"),
              "<out><ia/><sb/></out>");
    leptris_xslt_free(x);
}

TEST(XsltSchemaAware, SchemaElementPattern) {
    std::string sheet =
        "<xsl:stylesheet xmlns:xsl='http://www.w3.org/1999/XSL/Transform' "
        "xmlns:xs='http://www.w3.org/2001/XMLSchema' "
        "exclude-result-prefixes='xs' version='3.0'>"
        "<xsl:output omit-xml-declaration='yes'/>"
        "<xsl:import-schema><xs:schema>"
        "<xs:element name='doc'><xs:complexType><xs:sequence>"
        "<xs:element name='n' type='xs:integer'/>"
        "</xs:sequence></xs:complexType></xs:element>"
        "</xs:schema></xsl:import-schema>"
        "<xsl:template match='/'>"
        "<res><xsl:apply-templates select='/doc'/></res></xsl:template>"
        "<xsl:template match='schema-element(doc)'><matched/></xsl:template>"
        "</xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(x, "<doc><n>7</n></doc>"), "<res><matched/></res>");
    leptris_xslt_free(x);
}

// ---- S3: validation modes on result construction ------------------

namespace {
// Schema (no target namespace): <doc> holds <n> as xs:integer;
// <r> itself is an xs:integer (simple content).
std::string typed_mode_sheet(const char* mode_attrs,
                             const char* template_body) {
    std::string s = std::string("<xsl:stylesheet ") + KXSL3 +
        " exclude-result-prefixes='xs' version='3.0'>"
        "<xsl:output omit-xml-declaration='yes'/>";
    if (mode_attrs && *mode_attrs) {
        s += "<xsl:mode ";
        s += mode_attrs;
        s += "/>";
    }
    s +=
        "<xsl:import-schema><xs:schema>"
        "<xs:element name='doc'><xs:complexType><xs:sequence>"
        "<xs:element name='n' type='xs:integer'/>"
        "</xs:sequence></xs:complexType></xs:element>"
        "<xs:element name='r' type='xs:integer'/>"
        "</xs:schema></xsl:import-schema>";
    s += "<xsl:template match='/'>";
    s += template_body;
    s += "</xsl:template></xsl:stylesheet>";
    return s;
}

std::string compile_error_of(const std::string& sheet) {
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    if (x) leptris_xslt_free(x);
    return x ? "" : (leptris_last_error() ? leptris_last_error() : "");
}

// Inline schema for urn:c: <doc> holds <n> (xs:integer)*.
const char* kUrnCSchema =
    "<xs:schema xmlns:xs='http://www.w3.org/2001/XMLSchema' "
    "targetNamespace='urn:c' xmlns:t='urn:c' elementFormDefault='qualified'>"
    "<xs:element name='doc'><xs:complexType><xs:sequence>"
    "<xs:element name='n' type='xs:integer' maxOccurs='unbounded'/>"
    "</xs:sequence></xs:complexType></xs:element></xs:schema>";
}  // namespace

TEST(XsltSchemaAware, ModeTypedNoKeepsSourceUntyped) {
    // xsl:mode typed="no": the imported schema is ignored for source
    // annotation — nodes atomize as untypedAtomic, not xs:integer.
    std::string s = typed_mode_sheet(
        "typed='no'",
        "<out><a><xsl:value-of select=\"data(/doc/n) instance of "
        "xs:integer\"/></a></out>");
    LeptrisXslt x = leptris_xslt_parse(s.c_str(), s.size());
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(x, "<doc><n>7</n></doc>"),
              "<out><a>false</a></out>");
    leptris_xslt_free(x);
    // The same stylesheet with typed="yes" annotates the source.
    std::string y = typed_mode_sheet(
        "typed='yes'",
        "<out><a><xsl:value-of select=\"data(/doc/n) instance of "
        "xs:integer\"/></a></out>");
    LeptrisXslt xy = leptris_xslt_parse(y.c_str(), y.size());
    ASSERT_NE(xy, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(xy, "<doc><n>7</n></doc>"),
              "<out><a>true</a></out>");
    leptris_xslt_free(xy);
}

TEST(XsltSchemaAware, ModeTypedStrictFailsOnInvalidSource) {
    std::string s = typed_mode_sheet("typed='strict'", "<out/>");
    LeptrisXslt x = leptris_xslt_parse(s.c_str(), s.size());
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(x, "<doc><n>7</n></doc>"), "<out/>");
    EXPECT_EQ(apply_sheet(x, "<doc><n>oops</n></doc>"), "(null)");
    std::string err = leptris_last_error() ? leptris_last_error() : "";
    EXPECT_NE(err.find("XTTE0590"), std::string::npos) << err;
    leptris_xslt_free(x);
}

TEST(XsltSchemaAware, ValidateSourceLaxMode) {
    std::string sheet =
        "<xsl:stylesheet xmlns:xsl='http://www.w3.org/1999/XSL/Transform' "
        "version='3.0'>"
        "<xsl:import-schema namespace='urn:v' schema-location='v.xsd'/>"
        "<xsl:template match='/'><out/></xsl:template></xsl:stylesheet>";
    ResolverState st;
    st.schema =
        "<xs:schema xmlns:xs='http://www.w3.org/2001/XMLSchema' "
        "targetNamespace='urn:v' xmlns:t='urn:v' elementFormDefault='qualified'>"
        "<xs:element name='doc'><xs:complexType><xs:sequence>"
        "<xs:element name='n' type='xs:integer' maxOccurs='unbounded'/>"
        "</xs:sequence></xs:complexType></xs:element></xs:schema>";
    LeptrisXsltCompileOptions opts = {};
    opts.struct_size = sizeof(opts);
    opts.resolve_schema = test_resolver;
    opts.schema_user_data = &st;
    LeptrisXslt x = leptris_xslt_parse_ex(sheet.c_str(), sheet.size(), &opts);
    ASSERT_NE(x, nullptr) << leptris_last_error();
    char err[256] = "";
    const char* valid_doc = "<t:doc xmlns:t='urn:v'><t:n>5</t:n></t:doc>";
    const char* bad_doc = "<t:doc xmlns:t='urn:v'><t:n>x</t:n></t:doc>";
    const char* other_doc = "<other><x/></other>";
    for (const char* xml : {valid_doc, bad_doc, other_doc}) {
        LeptrisDocument d = leptris_parse_string(xml, strlen(xml), nullptr);
        ASSERT_NE(d, nullptr);
        err[0] = '\0';
        LeptrisStatus s0 =
            leptris_xslt_validate_source(x, d, 0, err, sizeof(err));
        err[0] = '\0';
        LeptrisStatus s1 =
            leptris_xslt_validate_source(x, d, 1, err, sizeof(err));
        if (xml == valid_doc) {
            EXPECT_EQ(s0, LEPTRIS_OK);
            EXPECT_EQ(s1, LEPTRIS_OK);
        } else if (xml == bad_doc) {
            EXPECT_NE(s0, LEPTRIS_OK);
            EXPECT_NE(s1, LEPTRIS_OK);
        } else {
            // strict rejects an unmatched root; lax accepts it untyped
            EXPECT_EQ(s0, LEPTRIS_ERROR_NOT_FOUND);
            EXPECT_EQ(s1, LEPTRIS_OK);
        }
        leptris_document_free(d);
    }
    {
        LeptrisDocument d =
            leptris_parse_string(valid_doc, strlen(valid_doc), nullptr);
        ASSERT_NE(d, nullptr);
        EXPECT_EQ(leptris_xslt_validate_source(x, d, 2, err, sizeof(err)),
                  LEPTRIS_ERROR_INVALID_ARG);
        leptris_document_free(d);
    }
    leptris_xslt_free(x);
}

TEST(XsltSchemaAware, ResultValidationStaticErrors) {
    const char* head =
        "<xsl:stylesheet xmlns:xsl='http://www.w3.org/1999/XSL/Transform' "
        "xmlns:xs='http://www.w3.org/2001/XMLSchema' version='3.0'>"
        "<xsl:output omit-xml-declaration='yes'/>";
    auto fails_with = [head](const char* tmpl, const char* needle) {
        std::string s = std::string(head) + "<xsl:template match='/'>" +
                        tmpl + "</xsl:template></xsl:stylesheet>";
        std::string e = compile_error_of(s);
        EXPECT_NE(e.find(needle), std::string::npos) << e;
    };
    // Bad @validation value -> XTSE0020.
    fails_with("<xsl:element name='a' validation='bogus'/>", "XTSE0020");
    // validation=strict without an imported schema -> XTSE1660.
    fails_with("<xsl:element name='a' validation='strict'>x</xsl:element>",
               "XTSE1660");
    // xsl:validation on a literal result element without a schema.
    fails_with("<a xsl:validation='strict'>x</a>", "XTSE1660");
    // @type without an imported schema -> XTSE1660.
    fails_with("<a xsl:type='xs:integer'>1</a>", "XTSE1660");
    // Unbound type prefix -> XTSE0020.
    fails_with("<xsl:element name='a' type='nope:T'/>", "XTSE0020");
    // validation="strip" alone needs no schema.
    std::string ok = std::string(head) +
        "<xsl:template match='/'><xsl:element name='a' validation='strip'>"
        "x</xsl:element></xsl:template></xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(ok.c_str(), ok.size());
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(x, "<in/>"), "<a>x</a>");
    leptris_xslt_free(x);
}

TEST(XsltSchemaAware, ResultElementValidationStrictLax) {
    // strict + valid content
    std::string good = typed_mode_sheet(
        NULL,
        "<out><xsl:element name='r' validation='strict'>7</xsl:element>"
        "</out>");
    LeptrisXslt x = leptris_xslt_parse(good.c_str(), good.size());
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(x, "<in/>"), "<out><r>7</r></out>");
    leptris_xslt_free(x);

    // strict + invalid content -> XTTE1510
    std::string bad = typed_mode_sheet(
        NULL,
        "<out><xsl:element name='r' validation='strict'>oops</xsl:element>"
        "</out>");
    LeptrisXslt y = leptris_xslt_parse(bad.c_str(), bad.size());
    ASSERT_NE(y, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(y, "<in/>"), "(null)");
    std::string err = leptris_last_error() ? leptris_last_error() : "";
    EXPECT_NE(err.find("XTTE1510"), std::string::npos) << err;
    leptris_xslt_free(y);

    // lax: an undeclared element stays untyped and is accepted
    std::string lax = typed_mode_sheet(
        NULL,
        "<out><xsl:element name='zzz' validation='lax'>q</xsl:element>"
        "</out>");
    LeptrisXslt z = leptris_xslt_parse(lax.c_str(), lax.size());
    ASSERT_NE(z, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(z, "<in/>"), "<out><zzz>q</zzz></out>");
    leptris_xslt_free(z);

    // strict: the same undeclared element is rejected
    std::string strict = typed_mode_sheet(
        NULL,
        "<out><xsl:element name='zzz' validation='strict'>q</xsl:element>"
        "</out>");
    LeptrisXslt w = leptris_xslt_parse(strict.c_str(), strict.size());
    ASSERT_NE(w, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(w, "<in/>"), "(null)");
    leptris_xslt_free(w);
}

TEST(XsltSchemaAware, ResultValidationAnnotatesTypedResultTree) {
    std::string s = typed_mode_sheet(
        NULL,
        "<xsl:variable name='v'>"
        "<xsl:element name='r' validation='strict'>7</xsl:element>"
        "</xsl:variable>"
        "<out><a><xsl:value-of select=\"data($v/r) instance of "
        "xs:integer\"/></a></out>");
    LeptrisXslt x = leptris_xslt_parse(s.c_str(), s.size());
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(x, "<in/>"), "<out><a>true</a></out>");
    leptris_xslt_free(x);
}

TEST(XsltSchemaAware, LiteralResultXslValidationAndType) {
    // xsl:validation="strict" on a literal result element; the
    // directive attribute never reaches the output.
    std::string s = typed_mode_sheet(
        NULL,
        "<out><r xsl:validation='strict'>7</r></out>");
    LeptrisXslt x = leptris_xslt_parse(s.c_str(), s.size());
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(x, "<in/>"), "<out><r>7</r></out>");
    leptris_xslt_free(x);

    std::string bad = typed_mode_sheet(
        NULL,
        "<out><r xsl:validation='strict'>zz</r></out>");
    LeptrisXslt y = leptris_xslt_parse(bad.c_str(), bad.size());
    ASSERT_NE(y, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(y, "<in/>"), "(null)");
    leptris_xslt_free(y);

    // xsl:type: valid content is annotated (typed result tree),
    // invalid content fails XTTE1540.
    std::string typed = typed_mode_sheet(
        NULL,
        "<xsl:variable name='v'><z xsl:type='xs:integer'>12</z>"
        "</xsl:variable>"
        "<out><ok><xsl:value-of select=\"data($v/z) instance of "
        "xs:integer\"/></ok></out>");
    LeptrisXslt z = leptris_xslt_parse(typed.c_str(), typed.size());
    ASSERT_NE(z, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(z, "<in/>"), "<out><ok>true</ok></out>")
        << (leptris_last_error() ? leptris_last_error() : "");
    leptris_xslt_free(z);

    std::string badint = typed_mode_sheet(
        NULL, "<out><z xsl:type='xs:integer'>1.5</z></out>");
    LeptrisXslt b = leptris_xslt_parse(badint.c_str(), badint.size());
    ASSERT_NE(b, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(b, "<in/>"), "(null)");
    std::string err = leptris_last_error() ? leptris_last_error() : "";
    EXPECT_NE(err.find("XTTE1540"), std::string::npos) << err;
    leptris_xslt_free(b);

    // xs:untypedAtomic on an element with element children -> XTTE1540
    std::string untyped_atomic = typed_mode_sheet(
        NULL, "<out><z xsl:type='xs:untypedAtomic'>ab<a/>cd</z></out>");
    LeptrisXslt ua = leptris_xslt_parse(untyped_atomic.c_str(),
                                        untyped_atomic.size());
    ASSERT_NE(ua, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(ua, "<in/>"), "(null)");
    leptris_xslt_free(ua);

    // xs:untyped allows mixed content and adds no type
    std::string untyped = typed_mode_sheet(
        NULL, "<out><z xsl:type='xs:untyped'>ab<a/>cd</z></out>");
    LeptrisXslt u = leptris_xslt_parse(untyped.c_str(), untyped.size());
    ASSERT_NE(u, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(u, "<in/>"), "<out><z>ab<a/>cd</z></out>")
        << (leptris_last_error() ? leptris_last_error() : "");
    leptris_xslt_free(u);
}

TEST(XsltSchemaAware, AttributeTypeValidation) {
    std::string good = typed_mode_sheet(
        NULL,
        "<out><xsl:attribute name='a' type='xs:integer'>42</xsl:attribute>"
        "</out>");
    LeptrisXslt x = leptris_xslt_parse(good.c_str(), good.size());
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(x, "<in/>"), "<out a=\"42\"/>")
        << (leptris_last_error() ? leptris_last_error() : "");
    leptris_xslt_free(x);

    std::string bad = typed_mode_sheet(
        NULL,
        "<out><xsl:attribute name='a' type='xs:integer'>fred</xsl:attribute>"
        "</out>");
    LeptrisXslt y = leptris_xslt_parse(bad.c_str(), bad.size());
    ASSERT_NE(y, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(y, "<in/>"), "(null)");
    std::string err = leptris_last_error() ? leptris_last_error() : "";
    EXPECT_NE(err.find("XTTE1540"), std::string::npos) << err;
    leptris_xslt_free(y);
}

namespace {
std::string urn_c_sheet(const char* template_body) {
    return std::string("<xsl:stylesheet ") + KXSL3 +
        " xmlns:t='urn:c' exclude-result-prefixes='xs t' version='3.0'>"
        "<xsl:output omit-xml-declaration='yes'/>"
        "<xsl:import-schema namespace='urn:c' schema-location='c.xsd'/>"
        "<xsl:template match='/'>" + template_body +
        "</xsl:template></xsl:stylesheet>";
}
LeptrisXslt compile_urn_c(const std::string& sheet) {
    ResolverState st;
    st.schema = kUrnCSchema;
    LeptrisXsltCompileOptions opts = {};
    opts.struct_size = sizeof(opts);
    opts.resolve_schema = test_resolver;
    opts.schema_user_data = &st;
    return leptris_xslt_parse_ex(sheet.c_str(), sheet.size(), &opts);
}
}  // namespace

TEST(XsltSchemaAware, CopyOfValidationPreserveStripStrict) {
    const char* xml = "<t:doc xmlns:t='urn:c'><t:n>5</t:n></t:doc>";
    // preserve (also the xsl:copy-of default): the copied node keeps
    // its schema type — data() atomizes as xs:integer.
    std::string pres = urn_c_sheet(
        "<xsl:variable name='v'>"
        "<xsl:copy-of select='/t:doc/t:n' validation='preserve'/>"
        "</xsl:variable>"
        "<out><a><xsl:value-of select=\"data($v/t:n) instance of "
        "xs:integer\"/></a></out>");
    LeptrisXslt x = compile_urn_c(pres);
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(x, xml), "<out><a>true</a></out>");
    leptris_xslt_free(x);

    // strip: the copied node is untyped.
    std::string strip = urn_c_sheet(
        "<xsl:variable name='v'>"
        "<xsl:copy-of select='/t:doc/t:n' validation='strip'/>"
        "</xsl:variable>"
        "<out><a><xsl:value-of select=\"data($v/t:n) instance of "
        "xs:integer\"/></a></out>");
    LeptrisXslt y = compile_urn_c(strip);
    ASSERT_NE(y, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(y, xml), "<out><a>false</a></out>");
    leptris_xslt_free(y);

    // strict over an invalid source node -> XTTE1510
    const char* bad_xml = "<t:doc xmlns:t='urn:c'><t:n>oops</t:n></t:doc>";
    std::string strict = urn_c_sheet(
        "<out><xsl:copy-of select='/t:doc/t:n' validation='strict'/></out>");
    LeptrisXslt z = compile_urn_c(strict);
    ASSERT_NE(z, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(z, bad_xml), "(null)");
    std::string err = leptris_last_error() ? leptris_last_error() : "";
    EXPECT_NE(err.find("XTTE1510"), std::string::npos) << err;
    leptris_xslt_free(z);
}

TEST(XsltSchemaAware, CopyValidationPreserveStrip) {
    const char* xml = "<t:doc xmlns:t='urn:c'><t:n>5</t:n></t:doc>";
    std::string pres = urn_c_sheet(
        "<xsl:variable name='v'><xsl:for-each select='/t:doc/t:n'>"
        "<xsl:copy validation='preserve'><xsl:value-of select='.'/>"
        "</xsl:copy></xsl:for-each></xsl:variable>"
        "<out><a><xsl:value-of select=\"data($v/t:n) instance of "
        "xs:integer\"/></a></out>");
    LeptrisXslt x = compile_urn_c(pres);
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(x, xml), "<out><a>true</a></out>");
    leptris_xslt_free(x);

    std::string strip = urn_c_sheet(
        "<xsl:variable name='v'><xsl:for-each select='/t:doc/t:n'>"
        "<xsl:copy validation='strip'><xsl:value-of select='.'/>"
        "</xsl:copy></xsl:for-each></xsl:variable>"
        "<out><a><xsl:value-of select=\"data($v/t:n) instance of "
        "xs:integer\"/></a></out>");
    LeptrisXslt y = compile_urn_c(strip);
    ASSERT_NE(y, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(y, xml), "<out><a>false</a></out>");
    leptris_xslt_free(y);
}



// ---- S4: attribute type annotations + schema-attribute() ----------

namespace {
// Inline schema for S4: <doc> carries attributes a (xs:integer),
// b (xs:boolean), d (xs:date), s (xs:string); top-level global
// attribute ga (xs:integer).
const char* kAttrSchema =
    "<xsl:import-schema><xs:schema>"
    "<xs:element name='doc'><xs:complexType><xs:sequence>"
    "<xs:element name='n' type='xs:integer' minOccurs='0'/>"
    "</xs:sequence>"
    "<xs:attribute name='a' type='xs:integer'/>"
    "<xs:attribute name='b' type='xs:boolean'/>"
    "<xs:attribute name='d' type='xs:date'/>"
    "<xs:attribute name='s' type='xs:string'/>"
    "</xs:complexType></xs:element>"
    "<xs:attribute name='ga' type='xs:integer'/>"
    "</xs:schema></xsl:import-schema>";

std::string attr_schema_sheet(bool with_schema,
                              const char* template_body) {
    std::string s = std::string("<xsl:stylesheet ") + KXSL3 +
        " exclude-result-prefixes='xs' version='3.0'>"
        "<xsl:output omit-xml-declaration='yes'/>";
    if (with_schema) s += kAttrSchema;
    s += std::string("<xsl:template match='/'>") + template_body +
         "</xsl:template></xsl:stylesheet>";
    return s;
}

const char* kAttrDoc = "<doc a='7' b='1' d='2020-01-02' s='hi'/>";
}  // namespace

TEST(XsltSchemaAware, AttributeTypedDataAtomization) {
    const char* body =
        "<out>"
        "<int><xsl:value-of select=\"data(/doc/@a) instance of "
        "xs:integer\"/></int>"
        "<plus><xsl:value-of select=\"data(/doc/@a) + 1\"/></plus>"
        "<eq><xsl:value-of select=\"data(/doc/@a) = 7\"/></eq>"
        "<bool><xsl:value-of select=\"data(/doc/@b) instance of "
        "xs:boolean\"/></bool>"
        "<date><xsl:value-of select=\"data(/doc/@d) instance of "
        "xs:date\"/></date>"
        "</out>";
    std::string sheet = attr_schema_sheet(true, body);
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(x, kAttrDoc),
              "<out><int>true</int><plus>8</plus><eq>true</eq>"
              "<bool>true</bool><date>true</date></out>");
    leptris_xslt_free(x);

    // Without a schema the attributes atomize untyped: not xs:integer
    // / xs:boolean. (xs:date still matches by the engine's lexical
    // date heuristic for untyped atoms — unchanged from S1.)
    std::string plain = attr_schema_sheet(false, body);
    LeptrisXslt y = leptris_xslt_parse(plain.c_str(), plain.size());
    ASSERT_NE(y, nullptr) << leptris_last_error();
    std::string out = apply_sheet(y, kAttrDoc);
    EXPECT_NE(out.find("<int>false</int>"), std::string::npos) << out;
    EXPECT_NE(out.find("<bool>false</bool>"), std::string::npos) << out;
    leptris_xslt_free(y);
}

TEST(XsltSchemaAware, SchemaAttributeNodeTest) {
    const char* body =
        "<out>"
        "<a><xsl:value-of select=\"count(/doc/@schema-attribute(a))\"/></a>"
        "<b><xsl:value-of select=\"count(/doc/@schema-attribute(zzz))\"/></b>"
        "<c><xsl:value-of select=\"count(/doc/@schema-attribute(n))\"/></c>"
        "<d><xsl:value-of select=\"count(/doc/attribute::schema-attribute(a))\"/></d>"
        "<e><xsl:value-of select=\"count(/doc/@*[self::schema-attribute(a)])\"/></e>"
        "<f><xsl:value-of select=\"count(/doc/schema-attribute(a))\"/></f>"
        "</out>";
    std::string sheet = attr_schema_sheet(true, body);
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(x, kAttrDoc),
              "<out><a>1</a><b>0</b><c>0</c><d>1</d><e>1</e><f>0</f></out>");
    leptris_xslt_free(x);

    std::string plain = attr_schema_sheet(false, body);
    LeptrisXslt y = leptris_xslt_parse(plain.c_str(), plain.size());
    ASSERT_NE(y, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(y, kAttrDoc),
              "<out><a>0</a><b>0</b><c>0</c><d>0</d><e>0</e><f>0</f></out>");
    leptris_xslt_free(y);
}

TEST(XsltSchemaAware, SchemaAttributePattern) {
    std::string sheet = std::string("<xsl:stylesheet ") + KXSL3 +
        " exclude-result-prefixes='xs' version='3.0'>"
        "<xsl:output omit-xml-declaration='yes'/>" + kAttrSchema +
        "<xsl:template match='/'>"
        "<res><xsl:apply-templates select='/doc/@a | /doc/@s'/></res>"
        "</xsl:template>"
        "<xsl:template match='@schema-attribute(a)'><hit/></xsl:template>"
        "<xsl:template match='@schema-attribute(s)'><miss/></xsl:template>"
        "</xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(x, kAttrDoc), "<res><hit/><miss/></res>");
    leptris_xslt_free(x);
}

namespace {
// Schema for result-construction attribute annotations: <doc> has
// attribute a (xs:integer); global attribute ga (xs:integer).
const char* kResAttrSchema =
    "<xsl:import-schema><xs:schema>"
    "<xs:element name='doc'><xs:complexType><xs:sequence>"
    "<xs:element name='n' type='xs:integer' minOccurs='0'/>"
    "</xs:sequence>"
    "<xs:attribute name='a' type='xs:integer'/>"
    "</xs:complexType></xs:element>"
    "<xs:attribute name='ga' type='xs:integer'/>"
    "</xs:schema></xsl:import-schema>";

std::string result_attr_sheet(const char* template_body) {
    return std::string("<xsl:stylesheet ") + KXSL3 +
        " exclude-result-prefixes='xs' version='3.0'>"
        "<xsl:output omit-xml-declaration='yes'/>" + kResAttrSchema +
        "<xsl:template match='/'>" + template_body +
        "</xsl:template></xsl:stylesheet>";
}
}  // namespace

TEST(XsltSchemaAware, ResultValidationAnnotatesAttributes) {
    std::string sheet = result_attr_sheet(
        "<xsl:variable name='v'>"
        "<xsl:element name='doc' validation='strict'>"
        "<xsl:attribute name='a'>7</xsl:attribute>"
        "</xsl:element>"
        "</xsl:variable>"
        "<out>"
        "<int><xsl:value-of select=\"data($v/doc/@a) instance of "
        "xs:integer\"/></int>"
        "<plus><xsl:value-of select=\"data($v/doc/@a) + 1\"/></plus>"
        "<sa><xsl:value-of select=\"count($v/doc/@schema-attribute(a))\"/></sa>"
        "</out>");
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(x, "<in/>"),
              "<out><int>true</int><plus>8</plus><sa>1</sa></out>")
        << (leptris_last_error() ? leptris_last_error() : "");
    leptris_xslt_free(x);

    // validation="strict" on an xsl:attribute without @type: the
    // global attribute declaration's type annotates it.
    std::string ws = result_attr_sheet(
        "<xsl:variable name='w'>"
        "<xsl:element name='wrap'>"
        "<xsl:attribute name='ga' validation='strict'>42</xsl:attribute>"
        "</xsl:element>"
        "</xsl:variable>"
        "<out><i><xsl:value-of select=\"data($w/wrap/@ga) instance of "
        "xs:integer\"/></i></out>");
    LeptrisXslt y = leptris_xslt_parse(ws.c_str(), ws.size());
    ASSERT_NE(y, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(y, "<in/>"), "<out><i>true</i></out>")
        << (leptris_last_error() ? leptris_last_error() : "");
    leptris_xslt_free(y);

    // Invalid value against the declared global attribute type ->
    // XTTE1510.
    std::string bad = result_attr_sheet(
        "<xsl:variable name='w'>"
        "<xsl:element name='wrap'>"
        "<xsl:attribute name='ga' validation='strict'>oops</xsl:attribute>"
        "</xsl:element>"
        "</xsl:variable>"
        "<out/>");
    LeptrisXslt z = leptris_xslt_parse(bad.c_str(), bad.size());
    ASSERT_NE(z, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(z, "<in/>"), "(null)");
    std::string err = leptris_last_error() ? leptris_last_error() : "";
    EXPECT_NE(err.find("XTTE1510"), std::string::npos) << err;
    leptris_xslt_free(z);
}

TEST(XsltSchemaAware, CopyOfPreservesAttributeAnnotations) {
    std::string pres = attr_schema_sheet(true,
        "<xsl:variable name='v'>"
        "<xsl:copy-of select='/doc' validation='preserve'/>"
        "</xsl:variable>"
        "<out>"
        "<a><xsl:value-of select=\"data($v/doc/@a) instance of "
        "xs:integer\"/></a>"
        "<b><xsl:value-of select=\"count($v/doc/@schema-attribute(a))\"/></b>"
        "</out>");
    LeptrisXslt x = leptris_xslt_parse(pres.c_str(), pres.size());
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(x, kAttrDoc), "<out><a>true</a><b>1</b></out>")
        << (leptris_last_error() ? leptris_last_error() : "");
    leptris_xslt_free(x);

    std::string strip = attr_schema_sheet(true,
        "<xsl:variable name='v'>"
        "<xsl:copy-of select='/doc' validation='strip'/>"
        "</xsl:variable>"
        "<out>"
        "<a><xsl:value-of select=\"data($v/doc/@a) instance of "
        "xs:integer\"/></a>"
        "<b><xsl:value-of select=\"count($v/doc/@schema-attribute(a))\"/></b>"
        "</out>");
    LeptrisXslt y = leptris_xslt_parse(strip.c_str(), strip.size());
    ASSERT_NE(y, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(y, kAttrDoc), "<out><a>false</a><b>0</b></out>")
        << (leptris_last_error() ? leptris_last_error() : "");
    leptris_xslt_free(y);
}

TEST(XsltSchemaAware, SchemaAttributeNamespacedQName) {
    const char* sheet =
        "<xsl:stylesheet xmlns:xsl='http://www.w3.org/1999/XSL/Transform' "
        "xmlns:xs='http://www.w3.org/2001/XMLSchema' xmlns:t='urn:a' "
        "exclude-result-prefixes='xs t' version='3.0'>"
        "<xsl:output omit-xml-declaration='yes'/>"
        "<xsl:import-schema namespace='urn:a' schema-location='a.xsd'/>"
        "<xsl:template match='/'>"
        "<out>"
        "<n><xsl:value-of select=\"count(/t:doc/@schema-attribute(t:a))\"/></n>"
        "<z><xsl:value-of select=\"count(/t:doc/@schema-attribute(t:zzz))\"/></z>"
        "<i><xsl:value-of select=\"data(/t:doc/@t:a) instance of xs:integer\"/></i>"
        "</out></xsl:template></xsl:stylesheet>";
    ResolverState st;
    st.schema =
        "<xs:schema xmlns:xs='http://www.w3.org/2001/XMLSchema' "
        "targetNamespace='urn:a' xmlns:t='urn:a' "
        "elementFormDefault='qualified'>"
        "<xs:element name='doc'><xs:complexType>"
        "<xs:attribute name='a' type='xs:integer' form='qualified'/>"
        "</xs:complexType></xs:element></xs:schema>";
    LeptrisXsltCompileOptions opts = {};
    opts.struct_size = sizeof(opts);
    opts.resolve_schema = test_resolver;
    opts.schema_user_data = &st;
    LeptrisXslt x = leptris_xslt_parse_ex(sheet, strlen(sheet), &opts);
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(x, "<t:doc xmlns:t='urn:a' t:a='7'/>"),
              "<out><n>1</n><z>0</z><i>true</i></out>");
    leptris_xslt_free(x);
}

TEST(XsltSchemaAware, SchemaElementSubstitutionGroup) {
    // schema-element(head) also matches the substitution-group member
    // <sub> (abstract head declaration; sub substitutes head).
    std::string sheet = std::string("<xsl:stylesheet ") + KXSL3 +
        " exclude-result-prefixes='xs' version='3.0'>"
        "<xsl:output omit-xml-declaration='yes'/>"
        "<xsl:import-schema><xs:schema>"
        "<xs:element name='head' type='xs:integer' abstract='true'/>"
        "<xs:element name='sub' type='xs:integer' substitutionGroup='head'/>"
        "<xs:element name='doc'><xs:complexType><xs:sequence>"
        "<xs:element ref='head' maxOccurs='unbounded'/>"
        "</xs:sequence></xs:complexType></xs:element>"
        "</xs:schema></xsl:import-schema>"
        "<xsl:template match='/'>"
        "<out>"
        "<h><xsl:value-of select=\"count(/doc/schema-element(head))\"/></h>"
        "<s><xsl:value-of select=\"count(/doc/schema-element(sub))\"/></s>"
        "<z><xsl:value-of select=\"count(/doc/schema-element(zzz))\"/></z>"
        "</out></xsl:template></xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(x, "<doc><sub>7</sub></doc>"),
              "<out><h>1</h><s>1</s><z>0</z></out>")
        << (leptris_last_error() ? leptris_last_error() : "");
    leptris_xslt_free(x);
}

// ---- S5: schema kind tests in instance-of + element-scoped
// attribute validation ---------------------------------------------

TEST(XsltSchemaAware, SchemaElementInstanceOf) {
    // schema-element(QName) as an `instance of` item type: the node
    // carries an assessed type annotation and names the declaration
    // (or a substitution-group member).
    std::string sheet = std::string("<xsl:stylesheet ") + KXSL3 +
        " exclude-result-prefixes='xs' version='3.0'>"
        "<xsl:output omit-xml-declaration='yes'/>"
        "<xsl:import-schema><xs:schema>"
        "<xs:element name='head' type='xs:integer' abstract='true'/>"
        "<xs:element name='sub' type='xs:integer' substitutionGroup='head'/>"
        "<xs:element name='doc'><xs:complexType><xs:sequence>"
        "<xs:element ref='head' maxOccurs='unbounded'/>"
        "</xs:sequence></xs:complexType></xs:element>"
        "</xs:schema></xsl:import-schema>"
        "<xsl:template match='/'>"
        "<out>"
        "<a><xsl:value-of select=\"/doc/sub instance of schema-element(sub)\"/></a>"
        "<b><xsl:value-of select=\"/doc/sub instance of schema-element(head)\"/></b>"
        "<c><xsl:value-of select=\"/doc/zzz instance of schema-element(sub)\"/></c>"
        "<d><xsl:value-of select=\"/doc/sub instance of schema-element(zzz)\"/></d>"
        "<e><xsl:value-of select=\"/doc/sub instance of schema-element(doc)\"/></e>"
        "<f><xsl:value-of select=\"/doc instance of schema-element(doc)\"/></f>"
        "<g><xsl:value-of select=\"/doc/* instance of schema-element(head)+\"/></g>"
        "<h><xsl:value-of select=\"/doc/sub instance of schema-element(sub)?\"/></h>"
        "<i><xsl:value-of select=\"/doc/* instance of schema-element(sub)*\"/></i>"
        "<j><xsl:value-of select=\"(/doc | /doc/sub) instance of schema-element(sub)*\"/></j>"
        "<k><xsl:value-of select=\"/doc/zzz instance of schema-element(sub)*\"/></k>"
        "</out></xsl:template></xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(x, "<doc><sub>7</sub></doc>"),
              "<out><a>true</a><b>true</b><c>false</c><d>false</d>"
              "<e>false</e><f>true</f><g>true</g><h>true</h><i>true</i>"
              "<j>false</j><k>true</k></out>")
        << (leptris_last_error() ? leptris_last_error() : "");
    leptris_xslt_free(x);

    // Without an imported schema nothing is annotated: every
    // schema-element test is false.
    std::string plain = std::string("<xsl:stylesheet ") + KXSL3 +
        " exclude-result-prefixes='xs' version='3.0'>"
        "<xsl:output omit-xml-declaration='yes'/>"
        "<xsl:template match='/'>"
        "<out>"
        "<a><xsl:value-of select=\"/doc/sub instance of schema-element(sub)\"/></a>"
        "<b><xsl:value-of select=\"/doc instance of schema-element(doc)\"/></b>"
        "</out></xsl:template></xsl:stylesheet>";
    LeptrisXslt y = leptris_xslt_parse(plain.c_str(), plain.size());
    ASSERT_NE(y, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(y, "<doc><sub>7</sub></doc>"),
              "<out><a>false</a><b>false</b></out>");
    leptris_xslt_free(y);
}

TEST(XsltSchemaAware, SchemaAttributeInstanceOf) {
    const char* body =
        "<out>"
        "<a><xsl:value-of select=\"/doc/@a instance of schema-attribute(a)\"/></a>"
        "<b><xsl:value-of select=\"/doc/@a instance of schema-attribute(b)\"/></b>"
        "<c><xsl:value-of select=\"/doc/@b instance of schema-attribute(b)\"/></c>"
        "<d><xsl:value-of select=\"/doc/@a instance of schema-attribute(n)\"/></d>"
        "<e><xsl:value-of select=\"/doc/@d instance of schema-attribute(d)\"/></e>"
        "<f><xsl:value-of select=\"/doc/@* instance of schema-attribute(a)*\"/></f>"
        "<g><xsl:value-of select=\"/doc/@a instance of schema-attribute(a)?\"/></g>"
        "<h><xsl:value-of select=\"/doc/@zz instance of schema-attribute(a)\"/></h>"
        "<i><xsl:value-of select=\"/doc/@b instance of schema-attribute(a)*\"/></i>"
        "</out>";
    std::string sheet = attr_schema_sheet(true, body);
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(x, kAttrDoc),
              "<out><a>true</a><b>false</b><c>true</c><d>false</d>"
              "<e>true</e><f>false</f><g>true</g><h>false</h><i>false</i>"
              "</out>")
        << (leptris_last_error() ? leptris_last_error() : "");
    leptris_xslt_free(x);

    // Unannotated attributes (no imported schema) never match.
    std::string plain = attr_schema_sheet(false, body);
    LeptrisXslt y = leptris_xslt_parse(plain.c_str(), plain.size());
    ASSERT_NE(y, nullptr) << leptris_last_error();
    std::string out = apply_sheet(y, kAttrDoc);
    EXPECT_NE(out.find("<a>false</a>"), std::string::npos) << out;
    EXPECT_NE(out.find("<c>false</c>"), std::string::npos) << out;
    EXPECT_NE(out.find("<e>false</e>"), std::string::npos) << out;
    leptris_xslt_free(y);
}

TEST(XsltSchemaAware, SchemaKindInstanceOfNamespaced) {
    const char* sheet =
        "<xsl:stylesheet xmlns:xsl='http://www.w3.org/1999/XSL/Transform' "
        "xmlns:xs='http://www.w3.org/2001/XMLSchema' xmlns:t='urn:a' "
        "exclude-result-prefixes='xs t' version='3.0'>"
        "<xsl:output omit-xml-declaration='yes'/>"
        "<xsl:import-schema namespace='urn:a' schema-location='a.xsd'/>"
        "<xsl:template match='/'>"
        "<out>"
        "<e><xsl:value-of select=\"/t:doc instance of schema-element(t:doc)\"/></e>"
        "<u><xsl:value-of select=\"/t:doc instance of schema-element(doc)\"/></u>"
        "<a><xsl:value-of select=\"/t:doc/@* instance of schema-attribute(t:a)\"/></a>"
        "<b><xsl:value-of select=\"/t:doc/@* instance of schema-attribute(a)\"/></b>"
        "<c><xsl:value-of select=\"/t:doc/@* instance of schema-attribute(t:zzz)\"/></c>"
        "</out></xsl:template></xsl:stylesheet>";
    ResolverState st;
    st.schema =
        "<xs:schema xmlns:xs='http://www.w3.org/2001/XMLSchema' "
        "targetNamespace='urn:a' xmlns:t='urn:a' "
        "elementFormDefault='qualified'>"
        "<xs:element name='doc'><xs:complexType>"
        "<xs:attribute name='a' type='xs:integer' form='qualified'/>"
        "</xs:complexType></xs:element></xs:schema>";
    LeptrisXsltCompileOptions opts = {};
    opts.struct_size = sizeof(opts);
    opts.resolve_schema = test_resolver;
    opts.schema_user_data = &st;
    LeptrisXslt x = leptris_xslt_parse_ex(sheet, strlen(sheet), &opts);
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(x, "<t:doc xmlns:t='urn:a' t:a='7'/>"),
              "<out><e>true</e><u>false</u><a>true</a><b>false</b>"
              "<c>false</c></out>")
        << (leptris_last_error() ? leptris_last_error() : "");
    leptris_xslt_free(x);
}

TEST(XsltSchemaAware, ElementScopedAttributeValidation) {
    // xsl:attribute validation="strict" without @type: the attribute
    // declaration is resolved among the attribute uses of the parent
    // element's complex type, not only global declarations.
    std::string sheet = result_attr_sheet(
        "<xsl:variable name='v'>"
        "<xsl:element name='doc'>"
        "<xsl:attribute name='a' validation='strict'>7</xsl:attribute>"
        "</xsl:element>"
        "</xsl:variable>"
        "<out>"
        "<int><xsl:value-of select=\"data($v/doc/@a) instance of xs:integer\"/></int>"
        "<plus><xsl:value-of select=\"data($v/doc/@a) + 1\"/></plus>"
        "<sa><xsl:value-of select=\"$v/doc/@a instance of schema-attribute(a)\"/></sa>"
        "</out>");
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(x, "<in/>"),
              "<out><int>true</int><plus>8</plus><sa>true</sa></out>")
        << (leptris_last_error() ? leptris_last_error() : "");
    leptris_xslt_free(x);

    // Invalid value against the element-scoped attribute type ->
    // XTTE1510.
    std::string bad = result_attr_sheet(
        "<xsl:variable name='v'>"
        "<xsl:element name='doc'>"
        "<xsl:attribute name='a' validation='strict'>oops</xsl:attribute>"
        "</xsl:element>"
        "</xsl:variable>"
        "<out/>");
    LeptrisXslt y = leptris_xslt_parse(bad.c_str(), bad.size());
    ASSERT_NE(y, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(y, "<in/>"), "(null)");
    std::string err = leptris_last_error() ? leptris_last_error() : "";
    EXPECT_NE(err.find("XTTE1510"), std::string::npos) << err;
    leptris_xslt_free(y);

    // validation="lax" on an attribute not declared by the parent's
    // type (or globally) passes untyped.
    std::string lax = result_attr_sheet(
        "<xsl:variable name='v'>"
        "<xsl:element name='doc'>"
        "<xsl:attribute name='zz' validation='lax'>x</xsl:attribute>"
        "</xsl:element>"
        "</xsl:variable>"
        "<out><z><xsl:value-of select=\"$v/doc/@zz\"/></z></out>");
    LeptrisXslt l = leptris_xslt_parse(lax.c_str(), lax.size());
    ASSERT_NE(l, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(l, "<in/>"), "<out><z>x</z></out>")
        << (leptris_last_error() ? leptris_last_error() : "");
    leptris_xslt_free(l);

    // Global attribute declarations remain the fallback when the
    // parent's type has no matching use.
    std::string glob = result_attr_sheet(
        "<xsl:variable name='v'>"
        "<xsl:element name='doc'>"
        "<xsl:attribute name='ga' validation='strict'>42</xsl:attribute>"
        "</xsl:element>"
        "</xsl:variable>"
        "<out><g><xsl:value-of select=\"data($v/doc/@ga) instance of xs:integer\"/></g></out>");
    LeptrisXslt g = leptris_xslt_parse(glob.c_str(), glob.size());
    ASSERT_NE(g, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(g, "<in/>"), "<out><g>true</g></out>")
        << (leptris_last_error() ? leptris_last_error() : "");
    leptris_xslt_free(g);
}

TEST(XsltSchemaAware, ElementScopedAttributeWinsOverGlobal) {
    // The parent type's attribute use takes precedence over a
    // same-named global attribute declaration: local use b is
    // xs:integer (7 valid), global b is xs:boolean (7 invalid).
    std::string sheet = std::string("<xsl:stylesheet ") + KXSL3 +
        " exclude-result-prefixes='xs' version='3.0'>"
        "<xsl:output omit-xml-declaration='yes'/>"
        "<xsl:import-schema><xs:schema>"
        "<xs:element name='doc'><xs:complexType>"
        "<xs:attribute name='b' type='xs:integer'/>"
        "</xs:complexType></xs:element>"
        "<xs:attribute name='b' type='xs:boolean'/>"
        "</xs:schema></xsl:import-schema>"
        "<xsl:template match='/'>"
        "<xsl:variable name='v'>"
        "<xsl:element name='doc'>"
        "<xsl:attribute name='b' validation='strict'>7</xsl:attribute>"
        "</xsl:element>"
        "</xsl:variable>"
        "<out>"
        "<t><xsl:value-of select=\"data($v/doc/@b) instance of xs:integer\"/></t>"
        "<s><xsl:value-of select=\"count($v/doc/@schema-attribute(b))\"/></s>"
        "</out></xsl:template></xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    ASSERT_NE(x, nullptr) << leptris_last_error();
    EXPECT_EQ(apply_sheet(x, "<in/>"), "<out><t>true</t><s>1</s></out>")
        << (leptris_last_error() ? leptris_last_error() : "");
    leptris_xslt_free(x);
}
