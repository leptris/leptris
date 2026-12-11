// leptris#2344 — the include/import chase registered each sub-document
// as a unit through a broken array-growth idiom: the realloc sized the
// array (cap * 2, or 16 after the first growth) but never updated
// unit_cap, so at the 17th unit the realloc re-requested the SAME
// 16-slot size, "succeeded", and units[unit_count++] wrote one pointer
// past the 128-byte heap block. The corruption presented as
// "realloc(): invalid next size" / [BUG] Aborted at an arbitrary later
// frame — metanorma/sts-ruby's ISOSTS.xsd compile (18+ units once its
// MathML 2 and tbx imports walked) aborted natively on 1.9.466+,
// because #2336 let the compile REACH the chase where it used to
// soft-fail at the declaration cap.
//
// 20 imports (unit 0 = main, units 1..20 = members) push well past
// both the 8-slot initial cap and the 16-slot second allocation. Each
// member's declaration must resolve from the main document, and an
// instance using an imported element validates.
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

TEST(Xsd2344UnitGrowth, TwentyImportsAllUnitsRegisteredAndResolve) {
    const int kModules = 20;

    std::string main =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\"";
    for (int i = 1; i <= kModules; i++) {
        main += " xmlns:m" + std::to_string(i) + "=\"urn:t2344m" +
                std::to_string(i) + "\"";
    }
    main += ">";
    for (int i = 1; i <= kModules; i++) {
        main += "<xs:import namespace=\"urn:t2344m" + std::to_string(i) +
                "\" schemaLocation=\"t2344m" + std::to_string(i) +
                ".xsd\"/>";
    }
    main += "<xs:complexType name=\"wrapper\"><xs:sequence>";
    for (int i = 1; i <= kModules; i++) {
        main += "<xs:element ref=\"m" + std::to_string(i) + ":e" +
                std::to_string(i) + "\"/>";
    }
    main += "</xs:sequence></xs:complexType>"
            "<xs:element name=\"r\" type=\"wrapper\"/></xs:schema>";
    std::string main_path = temp_schema("t2344main.xsd", main);
    ASSERT_FALSE(main_path.empty());

    for (int i = 1; i <= kModules; i++) {
        std::string mod =
            "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
            " targetNamespace=\"urn:t2344m" + std::to_string(i) + "\">"
            "<xs:element name=\"e" + std::to_string(i) +
            "\" type=\"xs:token\"/>"
            "</xs:schema>";
        std::string p = temp_schema(
            ("t2344m" + std::to_string(i) + ".xsd").c_str(), mod);
        ASSERT_FALSE(p.empty());
    }

    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s =
        leptris_xsd_compile_file(main_path.c_str(), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0) << "compile status " << (int)st;
    EXPECT_EQ(st, LEPTRIS_OK);
    ASSERT_EQ(leptris_xsd_error_count(s), (size_t)0)
        << leptris_xsd_error(s);

    // every imported element resolves — the LAST import's too
    std::string good = "<r>";
    for (int i = 1; i <= kModules; i++) {
        good += "<m" + std::to_string(i) + ":e" + std::to_string(i) +
                " xmlns:m" + std::to_string(i) + "=\"urn:t2344m" +
                std::to_string(i) + "\">v</m" + std::to_string(i) +
                ":e" + std::to_string(i) + ">";
    }
    good += "</r>";
    LeptrisDocument d = leptris_parse_string(good.data(), good.size(), &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, d), 1);
    EXPECT_EQ(leptris_xsd_error_count(s), (size_t)0);

    leptris_document_free(d);
    leptris_xsd_free(s);
}
