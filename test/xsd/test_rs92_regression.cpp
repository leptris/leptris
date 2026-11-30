// leptris-rs#92 — the 1.9.448 → 1.9.449..456 regression: substitution
// group heads and union heads false-reject xsi:type substitutions the
// W3C XSD 1.0 suite admits. Consumer-found (the lutaml-xsd ride
// battery adopted 39/39 on 1.9.448.0; the same rows pin back to
// 37/39 on the 1.9.449..456 trains), engine-side, bisected to
// 4646b86f (xsd11: RecurseAsSum, the UPA follow-routing, dynamic EDC
// and xsi:type substitutability (#2184), shipped in v1.9.451).
//
// The suite rows (W3C XSD 1.0 msData/Element, expected validity=
// "valid" in msMeta/Element_w3c.xml, status accepted):
//
//   elemT058 — "several elements with different blocks and valid
//     instance" (§3.3.2): xsi:type substitutes where the derivation
//     method is NOT blocked by the element's block (extension under
//     block="restriction", restriction under block="extension"), and
//     xsi:type naming the SAME type is admitted under block="#all"
//     (§3.3.4 cl. 3.2.2 checks the identity arm before the block
//     gate). The schema also declares a substitution group (sa →
//     test1, member type defaulting to the head's) — the schema
//     itself must compile clean.
//
//   elemT071 — "Element type=Union-A, block=absent, and instant XML
//     has xsi:type=A type derived from a type in the Union" (§3.3.2):
//     a union member and a type derived from a member both
//     substitute for the declared union type.
//
// The engine's flip: the #2184 substitutability arm in
// xsi_type_override_fails_pos canonized an unprefixed xsi:type local
// name to the "xs:" builtin spelling unconditionally, so a LOCAL
// schema type (R-A) walked xsd_type_derives_from's builtin lane —
// "a builtin never derives from a local type" — and false-rejected;
// and the union substitutability arm only admitted DIRECT member
// name matches, never a type derived from a member.
#include <gtest/gtest.h>

#include <cstdio>
#include <string>

#include "leptris.h"

namespace {

#ifndef LEPTRIS_XSD_CASES_DIR
#define LEPTRIS_XSD_CASES_DIR "libxml2-cases"
#endif

std::string cases_path(const char* sub) {
    return std::string(LEPTRIS_XSD_CASES_DIR) + "/" + sub;
}

// Returns 1 (valid), 0 (invalid), -1 (other).
int validate_case(const std::string& base) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile_file(
        (base + ".xsd").c_str(), &st);
    if (!s) return -1;
    LeptrisDocument d = leptris_parse_file((base + ".xml").c_str(), &st);
    if (!d) {
        leptris_xsd_free(s);
        return -1;
    }
    int ok = leptris_xsd_validate(s, d);
    leptris_document_free(d);
    leptris_xsd_free(s);
    return ok;
}

// Returns 1 when the schema compiles, 0 otherwise.
int compiles_case(const std::string& base) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile_file(
        (base + ".xsd").c_str(), &st);
    if (!s) return 0;
    leptris_xsd_free(s);
    return 1;
}

} // namespace

/* msMeta: schemaTest elemT058 — expected validity="valid" (accepted
 * 2006-07-16). The substitution group (sa → test1) must compile. */
TEST(Rs92Regression, ElemT058SchemaCompiles) {
    EXPECT_EQ(compiles_case(cases_path("rs92_w3c/elemT058")), 1);
}

/* msMeta: instanceTest elemT058.v — expected validity="valid".
 * test1's xsi:type=E-A (extension under block="restriction"),
 * test2's xsi:type=A (the same type under block="#all"), test3's
 * xsi:type=R-A (restriction under block="extension"), test4's
 * xsi:type=R-CA (restriction under block="extension"), test5's
 * xsi:type=E-CA (extension under block="restriction"). */
TEST(Rs92Regression, ElemT058InstanceValid) {
    EXPECT_EQ(validate_case(cases_path("rs92_w3c/elemT058")), 1);
}

/* msMeta: schemaTest elemT071 — expected validity="valid". */
TEST(Rs92Regression, ElemT071SchemaCompiles) {
    EXPECT_EQ(compiles_case(cases_path("rs92_w3c/elemT071")), 1);
}

/* msMeta: instanceTest elemT071.v — expected validity="valid".
 * <test xsi:type="A"> (a direct member of Union-A) and <test
 * xsi:type="R-A"> (a type derived from the member A). */
TEST(Rs92Regression, ElemT071InstanceValid) {
    EXPECT_EQ(validate_case(cases_path("rs92_w3c/elemT071")), 1);
}
