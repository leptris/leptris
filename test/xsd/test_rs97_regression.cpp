// leptris-rs#97 — the 1.9.449..457 regression: attribute-prohibition
// false-rejects the W3C XSD 1.0 suite's addB034.v/addB136.v family
// (msData/additional test71818 / test84188, expected validity="valid"
// in msMeta/Additional_w3c.xml, status accepted 2006-07-16): a local
// <xs:attribute use="prohibited"/> beside <xs:anyAttribute
// namespace="##local" processContents="lax"/>, the instance carries
// the attribute — VALID.
//
// Root cause: 58724b79 (#2185, shipped v1.9.449) taught
// validate_attributes to REJECT an instance attribute a governing
// prohibited row names. XSD 1.0 §3.2.2 says a prohibited local
// <attribute> "corresponds to nothing at all" (§3.4.2 Note: no
// component, "no interaction with either explicit or inherited
// wildcards") — the attribute is not declared by it and falls to the
// wildcard, which ##local lax admits; with no wildcard it fails the
// strict walk as undeclared (attruse_0_2 keeps its pinned invalid
// verdict through that route). The rs#97 issue report bisected to
// 1.9.457 because its ledger only sampled 448 and 457; the prohibition
// change itself landed in 449 and leptris/leptris#2262 (the xsi:type
// substitutability canonization) is unrelated — its gates live in
// xsi_type_override_fails_pos and the addB034 instance carries no
// xsi:type at all.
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

} // namespace

/* msMeta: schemaTest addB034 — expected validity="valid" (accepted
 * 2006-07-16). test71818.xsd: root's complexType carries
 * <xs:attribute name="attr" use="prohibited"/> and <xs:anyAttribute
 * namespace="##local" processContents="lax"/>. */
TEST(Rs97Regression, AddB034SchemaCompiles) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile_file(
        cases_path("rs97_w3c/addB034.xsd").c_str(), &st);
    EXPECT_EQ(st, LEPTRIS_OK);
    leptris_xsd_free(s);
}

/* msMeta: instanceTest addB034.v — expected validity="valid".
 * <root attr="123" .../> — the prohibited row contributes no
 * attribute use, the wildcard admits the unqualified attribute. */
TEST(Rs97Regression, AddB034InstanceValid) {
    EXPECT_EQ(validate_case(cases_path("rs97_w3c/addB034")), 1);
}

/* msMeta: schemaTest addB136 — expected validity="valid".
 * test84188.xsd: the same prohibited+wildcard shape. */
TEST(Rs97Regression, AddB136SchemaCompiles) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile_file(
        cases_path("rs97_w3c/addB136.xsd").c_str(), &st);
    EXPECT_EQ(st, LEPTRIS_OK);
    leptris_xsd_free(s);
}

/* msMeta: instanceTest addB136.v — expected validity="valid". */
TEST(Rs97Regression, AddB136InstanceValid) {
    EXPECT_EQ(validate_case(cases_path("rs97_w3c/addB136")), 1);
}

/* The corrected semantics must keep the opposite pinned verdicts:
 * attruse_0_0's barC shape (prohibited, NO wildcard, attribute
 * present) stays INVALID through the undeclared route, and the
 * derivation-ok-extension twin (prohibited co-row over a folded base
 * use, attribute present) stays VALID through the base row. */
TEST(Rs97Regression, ProhibitedWithoutWildcardStillInvalid) {
    LeptrisStatus st = LEPTRIS_OK;
    std::string sp =
        std::string(LEPTRIS_XSD_CASES_DIR) + "/attruse_0_0.xsd";
    LeptrisXsdSchema s = leptris_xsd_compile_file(sp.c_str(), &st);
    ASSERT_EQ(st, LEPTRIS_OK);
    std::string ip =
        std::string(LEPTRIS_XSD_CASES_DIR) + "/attruse_0_2.xml";
    LeptrisDocument d = leptris_parse_file(ip.c_str(), &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, d), 0)
        << "attruse_0_2 (prohibited, no wildcard, present) stays "
           "invalid — undeclared under the strict walk";
    leptris_document_free(d);
    leptris_xsd_free(s);
}

TEST(Rs97Regression, ExtensionProhibitedTwinKeepsBaseUse) {
    /* the libxml2 corpus pins derivation-ok-extension_0.xml against
     * derivation-ok-extension_0.xsd valid: the derived type's
     * prohibited barA_1 co-row sits beside the folded base required
     * use (from_base=1), which still governs the present attribute. */
    LeptrisStatus st = LEPTRIS_OK;
    std::string sp = std::string(LEPTRIS_XSD_CASES_DIR) +
                     "/derivation-ok-extension_0.xsd";
    LeptrisXsdSchema s = leptris_xsd_compile_file(sp.c_str(), &st);
    ASSERT_EQ(st, LEPTRIS_OK);
    std::string ip = std::string(LEPTRIS_XSD_CASES_DIR) +
                     "/derivation-ok-extension_0.xml";
    LeptrisDocument d = leptris_parse_file(ip.c_str(), &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, d), 1);
    leptris_document_free(d);
    leptris_xsd_free(s);
}
