// leptris#2633: fractionDigits was only checked inside the
// totalDigits-present branch of facet_check, so a restriction whose
// only numeric facet was fractionDigits accepted every decimal
// lexical (NIST atomic-decimal-fractionDigits-5..9). The facet must
// apply independently of totalDigits.
#include <gtest/gtest.h>

#include <cstring>

#include "leptris.h"

namespace {

int validate_xml(const char* schema, const char* xml) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(schema, strlen(schema), &st);
    if (!s || st != LEPTRIS_OK) {
        if (s) leptris_xsd_free(s);
        return -1;
    }
    LeptrisDocument d = leptris_parse_string(xml, strlen(xml), &st);
    if (!d) {
        leptris_xsd_free(s);
        return -1;
    }
    int r = leptris_xsd_validate(s, d);
    leptris_document_free(d);
    leptris_xsd_free(s);
    return r;
}

const char kSchema[] =
    "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
    " targetNamespace=\"urn:fd\" xmlns:t=\"urn:fd\">"
    "<xs:simpleType name=\"TwoFrac\">"
    "<xs:restriction base=\"xs:decimal\">"
    "<xs:fractionDigits value=\"2\"/>"
    "</xs:restriction></xs:simpleType>"
    "<xs:element name=\"v\" type=\"t:TwoFrac\"/>"
    "</xs:schema>";

}  // namespace

TEST(XsdFractionDigits2633, EnforcedWithoutTotalDigits) {
    EXPECT_EQ(validate_xml(kSchema, "<v xmlns=\"urn:fd\">12</v>"), 1);
    EXPECT_EQ(validate_xml(kSchema, "<v xmlns=\"urn:fd\">12.34</v>"), 1);
    EXPECT_EQ(validate_xml(kSchema, "<v xmlns=\"urn:fd\">12.345</v>"), 0);
    EXPECT_EQ(validate_xml(kSchema, "<v xmlns=\"urn:fd\">.123</v>"), 0);
    /* A long integer part does not consume fractionDigits (the facet
     * counts only the fractional digits: 12345678912345678.9 has 1 <= 2
     * and is valid); 3 fractional digits on the same magnitude is
     * invalid. */
    EXPECT_EQ(validate_xml(kSchema, "<v xmlns=\"urn:fd\">12345678912345678.9</v>"), 1);
    EXPECT_EQ(validate_xml(kSchema, "<v xmlns=\"urn:fd\">12345678912345678.901</v>"), 0);
}
