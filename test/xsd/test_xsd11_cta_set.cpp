// test/xsd/test_xsd11_cta_set.cpp — #2266 (from lutaml/moxml#622):
// the CTA family through the SCHEMA SET face. The consumer's
// xsd_set(...) compiles a repository through leptris_xsd_compile_set
// — a face that never ran the single-document compile's per-document
// version + 1.1-syntax-evidence preamble, so a compiled set behaved
// as a 1.0 processor regardless of the schema's own syntax: the
// alternative-carrying schemas' assert capture stayed disarmed (the
// ibm mixed/type-alternatives family — an inline alternative type
// lost its xs:assert and accepted the assertion's violation:
// test3_2), and the saxon cta0001 shapes (seven alternatives keyed
// on a UNION-typed selector attribute beside mixed content) ride the
// same face.
//
// The set preamble now arms the same evidence the entry-root scan
// arms (compile.c: @version dials from the first member; the
// saw_alternative / saw_assert / saw_open_content / saw_relaxed_all
// OR-re-arm per member, the include-chase posture), so every pinned
// corpus row must hold verdict-identical through BOTH faces. The
// union-typed selector exercises the §3.12.4 first-true-test table
// dispatch with the union member resolution the #2184 wave pinned
// ("union declared types substitute by MEMBER").
//
// Fixtures ride the pinned xsd11-cases corpus; oracle = the suite
// metadata (MANIFEST.tsv rows).
#include <gtest/gtest.h>

#include <string>

#include "leptris.h"

namespace {

const char* kCases = LEPTRIS_XSD11_CASES_DIR;

std::string path(const char* name) {
    return std::string(kCases) + "/" + name;
}

/* Instance verdict against a schema compiled with
 * leptris_xsd_compile_set (the consumer's xsd_set face): 1 valid,
 * 0 invalid, -1 setup failure. +schemas and instance_path must stay
 * alive for the duration of the call. */
int set_verdict_of(const char* const* schemas, size_t n,
                   const char* instance_path) {
    LeptrisStatus st = (LeptrisStatus)0;
    LeptrisXsdSchema s =
        leptris_xsd_compile_set(schemas, n, &st);
    EXPECT_NE(s, (LeptrisXsdSchema)0) << "set must compile";
    EXPECT_EQ(st, LEPTRIS_OK) << "set compile status";
    if (!s) return -1;
    LeptrisStatus pst = (LeptrisStatus)0;
    LeptrisDocument d = leptris_parse_file(instance_path, &pst);
    EXPECT_NE(d, (LeptrisDocument)0)
        << instance_path << " must parse (status " << (int)pst << ")";
    if (!d) {
        leptris_xsd_free(s);
        return -1;
    }
    int v = leptris_xsd_validate(s, d);
    leptris_document_free(d);
    leptris_xsd_free(s);
    return v;
}

/* One schema, one instance — the single-member set spelling the
 * consumer's xsd_set(schema) rides. Corpus-relative names. */
int set1_verdict_of(const char* schema, const char* instance) {
    std::string member = path(schema);     /* outlives the call */
    std::string ipath = path(instance);    /* outlives the call */
    const char* members[1] = {member.c_str()};
    return set_verdict_of(members, 1, ipath.c_str());
}

/* std::string flavor for composed corpus paths. */
int set1_verdict_of(const std::string& schema,
                    const std::string& instance) {
    const char* members[1] = {schema.c_str()};
    return set_verdict_of(members, 1, instance.c_str());
}

}  // namespace

/* ---- saxonData/CTA/cta0001: seven alternatives keyed on a
 * UNION-typed selector attribute, beside mixed content ------------- */

/* cta0001.n01: @kind='date' selects messageTypeDate; the content
 * 12:20:00 is a TIME, not a date — must fail. The zero-findings
 * shape of #2266 (the table not consulted at all). */
TEST(Xsd11CtaSet, Cta0001UnionSelectorRejectsWrongMember) {
    EXPECT_EQ(set1_verdict_of("saxonData/CTA/cta0001.xsd",
                              "saxonData/CTA/cta0001.n01.xml"),
              0);
}

/* cta0001.n02: the same shape nested under <messages> — every
 * level's dispatch must consult the table. */
TEST(Xsd11CtaSet, Cta0001UnionSelectorNestedLevel) {
    EXPECT_EQ(set1_verdict_of("saxonData/CTA/cta0001.xsd",
                              "saxonData/CTA/cta0001.n02.xml"),
              0);
}

/* cta0001.v01/v02: the matching member's type accepts its content. */
TEST(Xsd11CtaSet, Cta0001UnionSelectorAcceptsMatchingMember) {
    EXPECT_EQ(set1_verdict_of("saxonData/CTA/cta0001.xsd",
                              "saxonData/CTA/cta0001.v01.xml"),
              1);
    EXPECT_EQ(set1_verdict_of("saxonData/CTA/cta0001.xsd",
                              "saxonData/CTA/cta0001.v02.xml"),
              1);
}

/* cta0001.v03: the nested level again, positive. */
TEST(Xsd11CtaSet, Cta0001UnionSelectorNestedLevelPositive) {
    EXPECT_EQ(set1_verdict_of("saxonData/CTA/cta0001.xsd",
                              "saxonData/CTA/cta0001.v03.xml"),
              1);
}

/* ---- saxonData/CTA/cta0002: the §3.13.2 schema-side prolog ------- */

/* The test @c2:min=1 binds its prefix in the SCHEMA document; the
 * instance spells the same namespace with a different prefix (c:).
 * The table must still dispatch: the empty message with min="1"
 * violates the selected treq's minOccurs=1. */
TEST(Xsd11CtaSet, Cta0002SchemaPrologDispatches) {
    EXPECT_EQ(set1_verdict_of("saxonData/CTA/cta0002.xsd",
                              "saxonData/CTA/cta0002.n01.xml"),
              0);
    EXPECT_EQ(set1_verdict_of("saxonData/CTA/cta0002.xsd",
                              "saxonData/CTA/cta0002.v01.xml"),
              1);
}

/* ---- ibm mixed/type-alternatives: the inline alternative type's
 * assert — the row #2266 actually turned (the assert capture keys
 * on the evidence the set face never armed) ------------------------ */

/* test3_1: @a cast as xs:boolean yields false — EBV false, the
 * alternative is NOT selected, the base type accepts B=11. */
TEST(Xsd11CtaSet, InlineAlternativeAssertNotSelectedStaysValid) {
    EXPECT_EQ(set1_verdict_of(
                  path("ibmData/mixed/type-alternatives/test3.xsd"),
                  path("ibmData/mixed/type-alternatives/test3_1.xml")),
              1);
}

/* test3_2: @a='true' casts true — the alternative IS selected and
 * its inline complexType's assert (B mod 2 = 0) must run: B=11
 * fails it. The set face used to drop the assert (evidence never
 * armed) and accept the instance. */
TEST(Xsd11CtaSet, InlineAlternativeAssertRunsThroughSet) {
    EXPECT_EQ(set1_verdict_of(
                  path("ibmData/mixed/type-alternatives/test3.xsd"),
                  path("ibmData/mixed/type-alternatives/test3_2.xml")),
              0);
}

/* ---- the rest of the ibm mixed/type-alternatives family ---------- */

TEST(Xsd11CtaSet, TypeAlternativesFamilyPins) {
    const std::string dir = "ibmData/mixed/type-alternatives/";
    EXPECT_EQ(set1_verdict_of(path((dir + "test1.xsd").c_str()),
                              path((dir + "test1.xml").c_str())),
              1);
    EXPECT_EQ(set1_verdict_of(path((dir + "test2.xsd").c_str()),
                              path((dir + "test2.xml").c_str())),
              1);
    EXPECT_EQ(set1_verdict_of(path((dir + "test2_1.xsd").c_str()),
                              path((dir + "test2.xml").c_str())),
              1);
    EXPECT_EQ(set1_verdict_of(path((dir + "test4.xsd").c_str()),
                              path((dir + "test4_1.xml").c_str())),
              1);
    EXPECT_EQ(set1_verdict_of(path((dir + "test4.xsd").c_str()),
                              path((dir + "test4_2.xml").c_str())),
              0);
    EXPECT_EQ(set1_verdict_of(path((dir + "test5.xsd").c_str()),
                              path((dir + "test5_1.xml").c_str())),
              1);
    EXPECT_EQ(set1_verdict_of(path((dir + "test5.xsd").c_str()),
                              path((dir + "test5_2.xml").c_str())),
              1);
}

/* ---- the consumer compiles whole repositories: a multi-member set
 * must keep every member's CTA verdicts --------------------------- */

TEST(Xsd11CtaSet, MultiMemberSetKeepsCtaVerdicts) {
    std::string m1 = path("saxonData/CTA/cta0001.xsd");
    std::string m2 = path("saxonData/CTA/cta0002.xsd");
    const char* members[2] = {m1.c_str(), m2.c_str()};
    std::string n01 = path("saxonData/CTA/cta0001.n01.xml");
    std::string v01 = path("saxonData/CTA/cta0001.v01.xml");
    std::string n02 = path("saxonData/CTA/cta0002.n01.xml");
    std::string v02 = path("saxonData/CTA/cta0002.v01.xml");
    EXPECT_EQ(set_verdict_of(members, 2, n01.c_str()), 0);
    EXPECT_EQ(set_verdict_of(members, 2, v01.c_str()), 1);
    EXPECT_EQ(set_verdict_of(members, 2, n02.c_str()), 0);
    EXPECT_EQ(set_verdict_of(members, 2, v02.c_str()), 1);
}
