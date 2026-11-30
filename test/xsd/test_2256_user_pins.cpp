// #2256 — the users-fixture verdict pins (the perf-lever guard).
//
// The XSD validator's per-schema type cache (#2256 lever) must not
// change a single verdict. These cases pin the users-shaped fixture
// from the issue (1000 records; id@xs:integer + 4 scalar children +
// a nested profile) in its valid form and the failure shapes an
// occurrence-cache could plausibly break: lexical rejects, required
// attributes, child order, nested content, and undeclared children —
// each validated FIRST occurrence and after the schema's caches are
// warm (the same schema validates several documents in sequence, the
// libxml2-style reuse pattern).
//
// RED-FIRST: this file lands BEFORE the cache; every case pins the
// pre-cache verdict and must stay green across the lever commits.
#include <gtest/gtest.h>

#include <cstring>
#include <string>

#include "leptris.h"

namespace {

const char* kUsersXsd = R"(<?xml version="1.0" encoding="UTF-8"?>
<xs:schema xmlns:xs="http://www.w3.org/2001/XMLSchema"
           elementFormDefault="unqualified">
  <xs:element name="users" type="UsersType"/>
  <xs:complexType name="UsersType">
    <xs:sequence>
      <xs:element name="user" type="UserType" maxOccurs="unbounded"/>
    </xs:sequence>
  </xs:complexType>
  <xs:complexType name="UserType">
    <xs:sequence>
      <xs:element name="name" type="xs:string"/>
      <xs:element name="email" type="xs:string"/>
      <xs:element name="age" type="xs:integer"/>
      <xs:element name="active" type="xs:boolean"/>
      <xs:element name="profile" type="ProfileType"/>
    </xs:sequence>
    <xs:attribute name="id" type="xs:integer" use="required"/>
  </xs:complexType>
  <xs:complexType name="ProfileType">
    <xs:sequence>
      <xs:element name="level" type="xs:integer"/>
      <xs:element name="bio" type="xs:string"/>
    </xs:sequence>
  </xs:complexType>
</xs:schema>
)";

std::string user_record(int i, const char* id, const char* age,
                        const char* active) {
    std::string s = "<user id=\"";
    s += id ? id : std::to_string(i);
    s += "\"><name>User ";
    s += std::to_string(i);
    s += "</name><email>user";
    s += std::to_string(i);
    s += "@example.com</email><age>";
    s += age ? age : std::to_string(20 + i % 50);
    s += "</age><active>";
    s += active ? active : ((i % 2 == 0) ? "true" : "false");
    s += "</active><profile><level>";
    s += std::to_string(1 + i % 10);
    s += "</level><bio>Bio text for user ";
    s += std::to_string(i);
    s += " with some longer content.</bio></profile></user>";
    return s;
}

std::string users_doc(const std::string& inner) {
    return "<?xml version=\"1.0\" encoding=\"UTF-8\"?><users>" + inner +
           "</users>";
}

// Compile the shared schema once per case (fresh = the cold path) —
// the callers that want the WARM path reuse the returned handle.
LeptrisXsdSchema compile_users() {
    LeptrisStatus st = LEPTRIS_OK;
    return leptris_xsd_compile(kUsersXsd, strlen(kUsersXsd), &st);
}

// Validate one document against a schema; frees the document.
int verdict(LeptrisXsdSchema s, const std::string& xml) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument d =
        leptris_parse_string(xml.c_str(), xml.size(), &st);
    if (!d) return -1;
    int ok = leptris_xsd_validate(s, d);
    leptris_document_free(d);
    return ok;
}

// The full 1000-record fixture (the issue's shape) as a string.
std::string full_users() {
    std::string inner;
    for (int i = 0; i < 1000; i++) inner += user_record(i, NULL, NULL, NULL);
    return users_doc(inner);
}

} // namespace

// ---- cold path: a fresh schema per case -----------------------------

TEST(Xsd2256UserPins, FullFixtureIsValid) {
    LeptrisXsdSchema s = compile_users();
    ASSERT_NE(s, nullptr);
    EXPECT_EQ(verdict(s, full_users()), 1);
    EXPECT_EQ(leptris_xsd_error_count(s), 0u);
    leptris_xsd_free(s);
}

TEST(Xsd2256UserPins, BadIdAttributeLexicalFails) {
    LeptrisXsdSchema s = compile_users();
    ASSERT_NE(s, nullptr);
    EXPECT_EQ(verdict(s, users_doc(user_record(0, "abc", NULL, NULL))),
              0);
    EXPECT_GE(leptris_xsd_error_count(s), 1u);
    leptris_xsd_free(s);
}

TEST(Xsd2256UserPins, BadAgeLexicalFails) {
    LeptrisXsdSchema s = compile_users();
    ASSERT_NE(s, nullptr);
    EXPECT_EQ(verdict(s, users_doc(user_record(0, NULL, "abc", NULL))),
              0);
    EXPECT_GE(leptris_xsd_error_count(s), 1u);
    leptris_xsd_free(s);
}

TEST(Xsd2256UserPins, BadActiveLexicalFails) {
    LeptrisXsdSchema s = compile_users();
    ASSERT_NE(s, nullptr);
    EXPECT_EQ(verdict(s, users_doc(user_record(0, NULL, NULL, "maybe"))),
              0);
    EXPECT_GE(leptris_xsd_error_count(s), 1u);
    leptris_xsd_free(s);
}

TEST(Xsd2256UserPins, WrongChildOrderFails) {
    LeptrisXsdSchema s = compile_users();
    ASSERT_NE(s, nullptr);
    std::string rec =
        "<user id=\"0\"><name>n</name><email>e</email>"
        "<active>true</active><age>3</age><profile>"
        "<level>1</level><bio>b</bio></profile></user>";
    EXPECT_EQ(verdict(s, users_doc(rec)), 0);
    EXPECT_GE(leptris_xsd_error_count(s), 1u);
    leptris_xsd_free(s);
}

TEST(Xsd2256UserPins, MissingRequiredIdFails) {
    LeptrisXsdSchema s = compile_users();
    ASSERT_NE(s, nullptr);
    std::string rec =
        "<user><name>n</name><email>e</email><age>3</age>"
        "<active>true</active><profile><level>1</level>"
        "<bio>b</bio></profile></user>";
    EXPECT_EQ(verdict(s, users_doc(rec)), 0);
    EXPECT_GE(leptris_xsd_error_count(s), 1u);
    leptris_xsd_free(s);
}

TEST(Xsd2256UserPins, ProfileMissingChildFails) {
    LeptrisXsdSchema s = compile_users();
    ASSERT_NE(s, nullptr);
    std::string rec =
        "<user id=\"0\"><name>n</name><email>e</email><age>3</age>"
        "<active>true</active><profile><level>1</level></profile>"
        "</user>";
    EXPECT_EQ(verdict(s, users_doc(rec)), 0);
    EXPECT_GE(leptris_xsd_error_count(s), 1u);
    leptris_xsd_free(s);
}

TEST(Xsd2256UserPins, UndeclaredChildFails) {
    LeptrisXsdSchema s = compile_users();
    ASSERT_NE(s, nullptr);
    std::string rec =
        "<user id=\"0\"><name>n</name><email>e</email><age>3</age>"
        "<active>true</active><extra>x</extra><profile>"
        "<level>1</level><bio>b</bio></profile></user>";
    EXPECT_EQ(verdict(s, users_doc(rec)), 0);
    EXPECT_GE(leptris_xsd_error_count(s), 1u);
    leptris_xsd_free(s);
}

// ---- warm path: ONE schema validates several documents in sequence
// (the reuse pattern the cache must hold verdict-stable across) ------

TEST(Xsd2256UserPins, WarmSchemaSequenceKeepsEveryVerdict) {
    LeptrisXsdSchema s = compile_users();
    ASSERT_NE(s, nullptr);
    // valid, invalid, valid, invalid ... the SAME schema handle
    EXPECT_EQ(verdict(s, full_users()), 1);
    EXPECT_EQ(verdict(s, users_doc(user_record(0, "abc", NULL, NULL))),
              0);
    EXPECT_EQ(verdict(s, full_users()), 1);
    EXPECT_EQ(verdict(s, users_doc(user_record(1, NULL, "12x", NULL))),
              0);
    EXPECT_EQ(verdict(s, full_users()), 1);
    EXPECT_EQ(verdict(
                  s,
                  users_doc("<user id=\"0\"><name>n</name>"
                            "<email>e</email><active>true</active>"
                            "<age>3</age><profile><level>1</level>"
                            "<bio>b</bio></profile></user>")),
              0);
    EXPECT_EQ(verdict(s, full_users()), 1);
    // the last run (valid) must leave no errors parked on the schema
    EXPECT_EQ(leptris_xsd_error_count(s), 0u);
    leptris_xsd_free(s);
}

// Repeated validation of the SAME document against the SAME schema —
// the benchmark's own loop shape; verdicts must be run-stable.
TEST(Xsd2256UserPins, RepeatedRunsStable) {
    LeptrisXsdSchema s = compile_users();
    ASSERT_NE(s, nullptr);
    std::string doc = full_users();
    for (int i = 0; i < 20; i++) EXPECT_EQ(verdict(s, doc), 1);
    // and the invalid doc repeats the failure every run
    std::string bad =
        users_doc(user_record(0, "not-an-integer", NULL, NULL));
    for (int i = 0; i < 20; i++) EXPECT_EQ(verdict(s, bad), 0);
    leptris_xsd_free(s);
}
