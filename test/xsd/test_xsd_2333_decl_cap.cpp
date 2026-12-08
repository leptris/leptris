// leptris#2333 — the pre-flight declaration collector dropped every
// declaration past its fixed 512-entry array. Large real-world schemas
// (NISO STS / ISOSTS.xsd: ~280 own globals + the imported MathML 2
// module's hundreds) fill the array before the LAST import is walked,
// so that namespace's declarations are silently dropped, every QName
// ref into it reports "src-element.2: does not resolve", and the
// compile fails softly with ZERO registered globals — "not declared"
// for every root. libxml2 compiles the same schema set.
//
// The collector must not have a declaration ceiling: the set grows
// with the schema, and declarations from every import — including the
// last one — participate in ref resolution.
#include <gtest/gtest.h>

#include <cstdio>
#include <cstring>
#include <string>

#include "leptris.h"

namespace {

std::string temp_schema(const char* name, const std::string& text) {
    std::string path = ::testing::TempDir() + name;
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return {};
    fwrite(text.data(), 1, text.size(), f);
    fclose(f);
    return path;
}

} // namespace

// 600 own globals (past the old 512 ceiling) plus a LAST import whose
// namespace is referenced from the main document — the exact shape
// that emptied ISOSTS.xsd.
TEST(Xsd2333, DeclarationsPastTheCeilingResolve) {
    std::string main =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
        " xmlns:t=\"urn:t2333\">";
    main += "<xs:import namespace=\"urn:t2333\""
            " schemaLocation=\"t2333mod.xsd\"/>";
    for (int i = 1; i <= 600; i++) {
        main += "<xs:element name=\"e" + std::to_string(i) + "\""
                " type=\"xs:token\"/>";
    }
    main += "<xs:element name=\"r\"><xs:complexType>"
            "<xs:sequence>"
            "<xs:element ref=\"e1\"/>"
            "<xs:element ref=\"e600\"/>"
            "<xs:element ref=\"t:anchor\"/>"
            "</xs:sequence></xs:complexType></xs:element>";
    main += "</xs:schema>";
    std::string mod =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
        " targetNamespace=\"urn:t2333\">"
        "<xs:element name=\"anchor\" type=\"xs:token\"/>"
        "</xs:schema>";
    std::string main_path = temp_schema("t2333main.xsd", main);
    std::string mod_path = temp_schema("t2333mod.xsd", mod);
    ASSERT_FALSE(main_path.empty());
    ASSERT_FALSE(mod_path.empty());

    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s =
        leptris_xsd_compile_file(main_path.c_str(), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0) << "compile status " << (int)st;
    EXPECT_EQ(st, LEPTRIS_OK);
    ASSERT_EQ(leptris_xsd_error_count(s), (size_t)0);

    // e600 is the main document's own 600th global — past the ceiling;
    // t:anchor is the last import's only declaration. Both must
    // participate, so a document using all three validates.
    const char* good =
        "<r><e1/><e600/><t:anchor xmlns:t=\"urn:t2333\"/></r>";
    LeptrisDocument d = leptris_parse_string(good, strlen(good), &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, d), 1);
    const char* bad = "<r><e1/><e600/><nope/></r>";
    LeptrisDocument bad_d = leptris_parse_string(bad, strlen(bad), &st);
    ASSERT_NE(bad_d, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, bad_d), 0);

    leptris_document_free(d);
    leptris_document_free(bad_d);
    leptris_xsd_free(s);
}
