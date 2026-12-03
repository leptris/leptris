// test/xsd/test_xsd11_base_uri.cpp — #2278: the two saxonData/CTA
// testGroups (version="full-xpath-in-CTA") whose verdicts hinge on
// the base/document URI. Both were false-invalid on main, where
// fn:base-uri()/fn:static-base-uri() were "" constants; both ride
// the conformance manifest now (test_xsd11_conformance.cpp) and this
// file pins the mechanism behind each flip.
//
// cta0021 ("XPath expression sees base URI of element node"):
//   <xs:alternative test="ends-with(base-uri(.), 'cta0021.v01.xml')" .../>
//   The suite ships two BYTE-IDENTICAL instances; the verdict is decided
//   purely by the path each loads from — so the runner must load them
//   from their real paths (leptris_parse_file records the resolved
//   path as the document URI; a string parse legitimately carries
//   none and answers "").
//
// cta0024 ("Static context of XPath expression"):
//   <xs:alternative test="ends-with(static-base-uri(), 'cta0024.xsd')" .../>
//   XSD 1.1 §3.13.4.1 maps the {test}'s base URI to "the [base URI] of
//   the host element" — the SCHEMA document's own location, not the
//   instance's. The compile stamps each schema document with its URI
//   and the captured prolog carries it as the static base URI.
//   cta0024.v01's instanceDocument is the suite's own cta0023.v01.xml.
//
// Red-first on main: Cta0021.V01IsValid and Cta0024.InstanceIsValid
// failed (both selected xs:error); the two negative pins held.
#include <gtest/gtest.h>

#include <cstdio>
#include <string>

#include "leptris.h"

namespace {

std::string cases(const char* rel) {
    return std::string(LEPTRIS_XSD11_CASES_DIR) + "/" + rel;
}

/* Compile the schema from its FILE (the URI-stamping entry) and
 * validate the instance loaded from its FILE; 1 valid, 0 invalid,
 * -1 schema/instance could not be loaded. Same 1.1 processor dial as
 * the conformance harness. */
int validate_files(const char* schema, const char* instance) {
    LeptrisXsdSchema s =
        leptris_xsd_compile_file(cases(schema).c_str(), nullptr);
    if (!s) return -1;
    leptris_xsd_set_processor_dialect(s, 1);
    LeptrisDocument d =
        leptris_parse_file(cases(instance).c_str(), nullptr);
    int v = d ? leptris_xsd_validate(s, d) : -1;
    if (d) leptris_document_free(d);
    leptris_xsd_free(s);
    return v;
}

/* The file's bytes as a string (for the string-parse postures). */
std::string read_file(const char* rel) {
    FILE* f = fopen(cases(rel).c_str(), "rb");
    EXPECT_NE(f, nullptr);
    if (!f) return "";
    std::string out;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) out.append(buf, n);
    fclose(f);
    return out;
}

/* ---- cta0021: the document URI decides -------------------------------- */

TEST(Xsd11BaseUri, Cta0021ValidInstanceIsValid) {
    EXPECT_EQ(validate_files("saxonData/CTA/cta0021.xsd",
                             "saxonData/CTA/cta0021.v01.xml"),
              1);
}

TEST(Xsd11BaseUri, Cta0021InvalidInstanceIsInvalid) {
    EXPECT_EQ(validate_files("saxonData/CTA/cta0021.xsd",
                             "saxonData/CTA/cta0021.n01.xml"),
              0);
}

TEST(Xsd11BaseUri, Cta0021InstancesAreByteIdentical) {
    /* The pin that makes the pair a pure base-URI test: nothing in
     * the bytes distinguishes them. */
    EXPECT_EQ(read_file("saxonData/CTA/cta0021.v01.xml"),
              read_file("saxonData/CTA/cta0021.n01.xml"));
}

TEST(Xsd11BaseUri, AStringParsedInstanceCarriesNoBaseUri) {
    /* The same bytes parsed from a string have no document URI, so
     * base-uri(.) is "" and the test selects xs:error — spec-correct
     * for a document with no base URI (the runner must load from the
     * real path for the verdict to be decided). */
    LeptrisXsdSchema s = leptris_xsd_compile_file(
        cases("saxonData/CTA/cta0021.xsd").c_str(), nullptr);
    ASSERT_NE(s, nullptr);
    leptris_xsd_set_processor_dialect(s, 1);
    std::string xml = read_file("saxonData/CTA/cta0021.v01.xml");
    LeptrisDocument d =
        leptris_parse_string(xml.data(), xml.size(), nullptr);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_document_uri(d), nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, d), 0);
    /* supplying the URL (the xmlReadMemory/Nokogiri shape) flips it
     * back: the test sees the loaded-from name */
    ASSERT_EQ(leptris_document_set_uri(
                  d, cases("saxonData/CTA/cta0021.v01.xml").c_str()),
              LEPTRIS_OK);
    EXPECT_EQ(leptris_xsd_validate(s, d), 1);
    leptris_document_free(d);
    leptris_xsd_free(s);
}

/* ---- cta0024: the static base URI is the SCHEMA document's ----------- */

TEST(Xsd11BaseUri, Cta0024InstanceIsValid) {
    EXPECT_EQ(validate_files("saxonData/CTA/cta0024.xsd",
                             "saxonData/CTA/cta0023.v01.xml"),
              1);
}

TEST(Xsd11BaseUri, AStringCompiledSchemaHasNoStaticBaseUri) {
    /* Compiled from memory with no URL, the schema document carries
     * no URI, static-base-uri() is "", and the chain has no true arm
     * — xs:error. The caller's URL (set on the document is not the
     * schema lane's channel; a file compile is) is what the file
     * face supplies. */
    std::string xsd = read_file("saxonData/CTA/cta0024.xsd");
    LeptrisXsdSchema s =
        leptris_xsd_compile(xsd.data(), xsd.size(), nullptr);
    ASSERT_NE(s, nullptr);
    leptris_xsd_set_processor_dialect(s, 1);
    LeptrisDocument d =
        leptris_parse_file(cases("saxonData/CTA/cta0023.v01.xml").c_str(),
                           nullptr);
    ASSERT_NE(d, nullptr);
    /* the INSTANCE's URI is not the static base: the schema's is */
    ASSERT_NE(leptris_document_uri(d), nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, d), 0);
    leptris_document_free(d);
    leptris_xsd_free(s);
}

} // namespace
