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


