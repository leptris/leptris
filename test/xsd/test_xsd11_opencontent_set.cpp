// test/xsd/test_xsd11_opencontent_set.cpp — #2267 (from
// lutaml/moxml#625): openContent mode="suffix" through the SCHEMA
// SET face. The consumer's xsd_set(...) compiles a repository
// through leptris_xsd_compile_set — a face that never ran the
// single-document compile's per-document version + 1.1-syntax-
// evidence preamble, so the openContent capture gate (version_11 ||
// saw_open_content) never fired: the wildcard — suffix, interleave,
// or defaultOpenContent — was silently absent from every compiled
// set, and wildcard-matched trailing elements read as sequence
// violations ("children do not match the content model") on the
// saxon Open family (open001's suffix shapes, 44 cases).
//
// The set preamble now arms the evidence, registers each member as
// its own unit (the chase's first push used to collide with unit 0,
// fusing the per-unit defaultAttributes/defaultOpenContent scoping),
// and runs the semantic post-capture passes (openContent derivation,
// default attribute groups) the single-document compile always ran.
// The pinned corpus rows must hold verdict-identical through BOTH
// faces — suffix admits wildcard-matched elements AFTER the content
// model's extent (§3.9.4.2), interleaved admits them anywhere, and
// the derivation lanes inherit the wildcard across extension.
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
 * 0 invalid, -1 setup failure. */
int set_verdict_of(const char* const* schemas, size_t n,
                   const char* instance) {
    LeptrisStatus st = (LeptrisStatus)0;
    LeptrisXsdSchema s =
        leptris_xsd_compile_set(schemas, n, &st);
    EXPECT_NE(s, (LeptrisXsdSchema)0) << "set must compile";
    EXPECT_EQ(st, LEPTRIS_OK) << "set compile status";
    if (!s) return -1;
    LeptrisStatus pst = (LeptrisStatus)0;
    LeptrisDocument d = leptris_parse_file(path(instance).c_str(), &pst);
    EXPECT_NE(d, (LeptrisDocument)0) << instance << " must parse";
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
 * consumer's xsd_set(schema) rides. */
int set1_verdict_of(const char* schema, const char* instance) {
    std::string member = path(schema); /* outlives the call */
    const char* members[1] = {member.c_str()};
    return set_verdict_of(members, 1, instance);
}

}  // namespace

/* ---- open001: openContent mode="suffix" — the issue's exact
 * shape ------------------------------------------------------------ */

/* v1: <a/><b/><c/> then TWO http://open.com/ extras — the suffix
 * lane admits wildcard-matched elements after the content model's
 * matched run. The set face used to reject this exact instance
 * ("children do not match the content model (at 'extra')"). */
TEST(Xsd11OpenContentSet, Open001SuffixAdmitsTrailingExtras) {
    EXPECT_EQ(set1_verdict_of("saxonData/Open/open001.xsd",
                              "saxonData/Open/open001.v1.xml"),
              1);
    /* v2: b matched, c absent, then one open.com extra. */
    EXPECT_EQ(set1_verdict_of("saxonData/Open/open001.xsd",
                              "saxonData/Open/open001.v2.xml"),
              1);
    /* v3: no extras at all — the plain sequence. */
    EXPECT_EQ(set1_verdict_of("saxonData/Open/open001.xsd",
                              "saxonData/Open/open001.v3.xml"),
              1);
}

/* The suffix lane is strictly AFTER the model's extent: an extra
 * interleaved mid-sequence (n1), an extra before the required
 * first particle (n2), and a foreign-namespace extra after the
 * matched run (n3/n4) must all fail. */
TEST(Xsd11OpenContentSet, Open001SuffixLaneIsSuffixOnly) {
    EXPECT_EQ(set1_verdict_of("saxonData/Open/open001.xsd",
                              "saxonData/Open/open001.n1.xml"),
              0);
    EXPECT_EQ(set1_verdict_of("saxonData/Open/open001.xsd",
                              "saxonData/Open/open001.n2.xml"),
              0);
    EXPECT_EQ(set1_verdict_of("saxonData/Open/open001.xsd",
                              "saxonData/Open/open001.n3.xml"),
              0);
    EXPECT_EQ(set1_verdict_of("saxonData/Open/open001.xsd",
                              "saxonData/Open/open001.n4.xml"),
              0);
}

/* ---- open002: the SUFFIX default via xs:defaultOpenContent -------
 *
 * mode="suffix" is also the default when xs:openContent is present
 * without an explicit mode; open002 spells the same wildcard as the
 * schema default. The default capture gates on the same evidence. */
TEST(Xsd11OpenContentSet, Open002DefaultSuffixThroughSet) {
    EXPECT_EQ(set1_verdict_of("saxonData/Open/open002.xsd",
                              "saxonData/Open/open001.v1.xml"),
              1);
    EXPECT_EQ(set1_verdict_of("saxonData/Open/open002.xsd",
                              "saxonData/Open/open001.v2.xml"),
              1);
    EXPECT_EQ(set1_verdict_of("saxonData/Open/open002.xsd",
                              "saxonData/Open/open001.v3.xml"),
              1);
    EXPECT_EQ(set1_verdict_of("saxonData/Open/open002.xsd",
                              "saxonData/Open/open001.n1.xml"),
              0);
    EXPECT_EQ(set1_verdict_of("saxonData/Open/open002.xsd",
                              "saxonData/Open/open001.n2.xml"),
              0);
    EXPECT_EQ(set1_verdict_of("saxonData/Open/open002.xsd",
                              "saxonData/Open/open001.n3.xml"),
              0);
    EXPECT_EQ(set1_verdict_of("saxonData/Open/open002.xsd",
                              "saxonData/Open/open001.n4.xml"),
              0);
}

/* ---- open003: explicit openContent overrides the schema default -- */

TEST(Xsd11OpenContentSet, Open003ExplicitOverridesDefault) {
    EXPECT_EQ(set1_verdict_of("saxonData/Open/open003.xsd",
                              "saxonData/Open/open003.v1.xml"),
              1);
    EXPECT_EQ(set1_verdict_of("saxonData/Open/open003.xsd",
                              "saxonData/Open/open003.n1.xml"),
              0);
}

/* ---- the derivation lanes: the open content rides the extension --
 * (the set face skipped the openContent derivation pass) ---------- */

/* open027: base B carries suffix open content, R extends it — the
 * derived type inherits the wildcard (v2/v3 ride the extras past
 * the extended sequence's d?). */
TEST(Xsd11OpenContentSet, Open027ExtensionInheritsWildcard) {
    EXPECT_EQ(set1_verdict_of("saxonData/Open/open027.xsd",
                              "saxonData/Open/open027.v2.xml"),
              1);
    EXPECT_EQ(set1_verdict_of("saxonData/Open/open027.xsd",
                              "saxonData/Open/open027.v3.xml"),
              1);
}

/* open047: extension with its own interleave wildcard — the two
 * wildcards UNION (everything except disallowed.com); v1's
 * open.com extra rides the inherited arm. */
TEST(Xsd11OpenContentSet, Open047WildcardUnionAcrossExtension) {
    EXPECT_EQ(set1_verdict_of("saxonData/Open/open047.xsd",
                              "saxonData/Open/open047.v1.xml"),
              1);
    EXPECT_EQ(set1_verdict_of("saxonData/Open/open047.xsd",
                              "saxonData/Open/open047.n1.xml"),
              0);
}

/* ---- per-unit scoping + the default attribute groups ------------
 * (the set face's unit ids collided at 0 and the
 * xsd_apply_default_attrs pass never ran) -------------------------- */

/* open044/045: a default attribute group scoped to its own
 * document — the override/redefine body's and the other document's
 * types must NOT inherit it: xml:lang rides dag only where the
 * unit scoping admits it. */
TEST(Xsd11OpenContentSet, DefaultAttributesUnitScoping) {
    EXPECT_EQ(set1_verdict_of("saxonData/Open/open044.xsd",
                              "saxonData/Open/open044.v1.xml"),
              1);
    EXPECT_EQ(set1_verdict_of("saxonData/Open/open044.xsd",
                              "saxonData/Open/open044.n1.xml"),
              0);
    EXPECT_EQ(set1_verdict_of("saxonData/Open/open044.xsd",
                              "saxonData/Open/open044.n2.xml"),
              0);
    EXPECT_EQ(set1_verdict_of("saxonData/Open/open045.xsd",
                              "saxonData/Open/open045.v1.xml"),
              1);
    EXPECT_EQ(set1_verdict_of("saxonData/Open/open045.xsd",
                              "saxonData/Open/open045.n1.xml"),
              0);
    EXPECT_EQ(set1_verdict_of("saxonData/Open/open045.xsd",
                              "saxonData/Open/open045.n2.xml"),
              0);
}

/* open201/202/205: the default attribute group's typed optional
 * uses admitted alongside the open content wildcard. */
TEST(Xsd11OpenContentSet, DefaultAttributesApplyInSet) {
    EXPECT_EQ(set1_verdict_of("saxonData/Open/open201.xsd",
                              "saxonData/Open/open201.v1.xml"),
              1);
    EXPECT_EQ(set1_verdict_of("saxonData/Open/open202.xsd",
                              "saxonData/Open/open202.v1.xml"),
              1);
    EXPECT_EQ(set1_verdict_of("saxonData/Open/open202.xsd",
                              "saxonData/Open/open202.n1.xml"),
              0);
    EXPECT_EQ(set1_verdict_of("saxonData/Open/open205.xsd",
                              "saxonData/Open/open205.v1.xml"),
              1);
    EXPECT_EQ(set1_verdict_of("saxonData/Open/open205.xsd",
                              "saxonData/Open/open205.n1.xml"),
              0);
}

/* ---- the consumer compiles whole repositories: a multi-member set
 * must keep every member's openContent verdicts -------------------- */

TEST(Xsd11OpenContentSet, MultiMemberSetKeepsOpenContentVerdicts) {
    std::string m1 = path("saxonData/Open/open001.xsd");
    std::string m2 = path("saxonData/Open/open002.xsd");
    const char* members[2] = {m1.c_str(), m2.c_str()};
    EXPECT_EQ(set_verdict_of(members, 2,
                             "saxonData/Open/open001.v1.xml"),
              1);
    EXPECT_EQ(set_verdict_of(members, 2,
                             "saxonData/Open/open001.n1.xml"),
              0);
    EXPECT_EQ(set_verdict_of(members, 2,
                             "saxonData/Open/open001.n3.xml"),
              0);
}
