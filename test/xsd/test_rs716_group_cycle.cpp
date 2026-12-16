// leptris/leptris-ruby#716 — cyclic model-group references made the
// content-model graph walk (xsd_check_substitution_groups) spin
// forever: an xs:redefine'd group whose body references its own name
// must bind that reference to the ORIGINAL definition (Structures
// §4.2.2), and a genuinely circular group definition is a schema
// error that must be rejected, never hung on.
#include <gtest/gtest.h>

#include <cstring>
#include <string>

#include "leptris.h"

namespace {

#ifndef LEPTRIS_RS716_DIR
#define LEPTRIS_RS716_DIR "rs716"
#endif

std::string fixture(const char* name) {
    return std::string(LEPTRIS_RS716_DIR) + "/" + name;
}

int validate_doc(LeptrisXsdSchema s, const char* xml) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument d = leptris_parse_string(xml, strlen(xml), &st);
    if (!d) return -1;
    int ok = leptris_xsd_validate(s, d);
    leptris_document_free(d);
    return ok;
}

}  // namespace

/* The W3C XSD 1.1 schL3 shape: xs:redefine a group whose body is an
 * all holding a reference to the redefined name + one new element.
 * The reference binds to the ORIGINAL group (all c11/c12/c13), so the
 * redefined group is all(c11,c12,c13,c14) — not a self-loop. */
TEST(Rs716GroupCycle, RedefineGroupSelfReferenceBindsOriginal) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s =
        leptris_xsd_compile_file(fixture("schL3_a.xsd").c_str(), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    EXPECT_EQ(st, LEPTRIS_OK)
        << (leptris_xsd_error(s) ? leptris_xsd_error(s) : "");
    EXPECT_EQ(validate_doc(s,
                           "<e1 xmlns='ns-a'><c11>a</c11><c12>b</c12>"
                           "<c13>c</c13><c14>d</c14></e1>"),
              1);
    leptris_xsd_free(s);
}

/* A group whose content model reaches itself through xs:group refs
 * is invalid (Structures §3.8.6) — the compile must return a schema
 * error instead of looping. */
TEST(Rs716GroupCycle, CircularGroupDefinitionIsASchemaError) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s =
        leptris_xsd_compile_file(fixture("cyclic_group.xsd").c_str(), &st);
    EXPECT_TRUE(s == (LeptrisXsdSchema)0 || st != LEPTRIS_OK);
    if (s) leptris_xsd_free(s);
}
