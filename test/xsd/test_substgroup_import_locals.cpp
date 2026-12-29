/* test/xsd/test_substgroup_import_locals.cpp — leptris#2509.
 *
 * Two schemas (a.xsd targetNamespace urn:a, b.xsd urn:b) each declare
 * an element with the SAME local name (`local`), both members of the
 * shared abstract head a:head. The content model of a:root references
 * `<element ref="a:head"/>`. An instance child `<local xmlns="urn:b">`
 * substitutes for a:head — lxml accepts it.
 *
 * The substitution-member lookup selected the member declaration by
 * LOCAL NAME ONLY (`xsd_find_element_decl` returns the first decl in
 * the merged list — here a:local, urn:a) and then gated the child on
 * THAT member's namespace, so the urn:b child was rejected. The
 * lookup is now namespace-qualified: the member declaration is chosen
 * by the instance child's (namespace, local name) and the head chain
 * compares head namespaces when the capture recorded them. */

#include <gtest/gtest.h>

#include <cstring>
#include <string>

#include "leptris.h"

namespace {

#ifndef LEPTRIS_SUBST_IMPORT_DIR
#define LEPTRIS_SUBST_IMPORT_DIR "subst-import"
#endif

std::string fixture(const char* name) {
    return std::string(LEPTRIS_SUBST_IMPORT_DIR) + "/" + name;
}

int validate_doc(LeptrisXsdSchema s, const char* xml, std::string* errs) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument d = leptris_parse_string(xml, strlen(xml), &st);
    if (!d) return -1;
    int ok = leptris_xsd_validate(s, d);
    if (errs) {
        for (size_t i = 0; i < leptris_xsd_error_count(s); i++) {
            if (i) *errs += "; ";
            *errs += leptris_xsd_error_at(s, i);
        }
    }
    leptris_document_free(d);
    return ok;
}

} // namespace

TEST(SubstImportLocals, ImportedMemberOfSharedLocalNameIsAccepted) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s =
        leptris_xsd_compile_file(fixture("a.xsd").c_str(), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0) << "compile status " << (int)st;
    ASSERT_EQ(st, LEPTRIS_OK)
        << (leptris_xsd_error(s) ? leptris_xsd_error(s) : "");
    std::string errs;

    /* the issue's exact instance: the urn:b member substitutes the
     * urn:a head despite sharing the local name with urn:a's own
     * member */
    EXPECT_EQ(validate_doc(s,
                           "<root xmlns=\"urn:a\">"
                           "<local xmlns=\"urn:b\">x</local>"
                           "</root>",
                           &errs),
              1) << errs;

    /* the local urn:a member still substitutes */
    errs.clear();
    EXPECT_EQ(validate_doc(s,
                           "<root xmlns=\"urn:a\"><local>x</local>"
                           "</root>",
                           &errs),
              1) << errs;

    /* no child is fine (minOccurs=0) */
    errs.clear();
    EXPECT_EQ(validate_doc(s, "<root xmlns=\"urn:a\"/>", &errs), 1)
        << errs;

    /* a third namespace's same-local-name element is not a member */
    EXPECT_EQ(validate_doc(s,
                           "<root xmlns=\"urn:a\">"
                           "<local xmlns=\"urn:c\">x</local>"
                           "</root>",
                           nullptr),
              0);

    leptris_xsd_free(s);
}
