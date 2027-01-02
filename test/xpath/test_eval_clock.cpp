/* test/xpath/test_eval_clock.cpp — injected evaluation clock and
 * implicit timezone via leptris_xpath_eval_with_options (#136):
 * current-dateTime()/current-date()/current-time() and
 * fn:implicit-timezone() read the supplied instant and offset. */
#include <gtest/gtest.h>

#include "leptris.h"
#include <leptris/error.h>

#include <cstring>
#include <string>

namespace {

constexpr const char* kXml = "<r><a>1</a><a>2</a></r>";
/* 2021-03-04T05:06:07Z */
constexpr long long kEpoch = 1614834367LL;

LeptrisDocument parse_doc() {
    LeptrisStatus st = LEPTRIS_OK;
    return leptris_parse_string(kXml, std::strlen(kXml), &st);
}

std::string eval_opt(LeptrisDocument doc, const char* expr,
                     const LeptrisXPathEvalOptions* opts,
                     LeptrisStatus* status = nullptr) {
    LeptrisXPathResult r = leptris_xpath_eval_with_options(
        doc, nullptr, expr, nullptr, nullptr, LEPTRIS_XPATH_31, opts,
        status);
    if (!r) return "(null)";
    char* s = leptris_xpath_result_string(r);
    std::string out = s ? s : "";
    leptris_free_string(s);
    leptris_xpath_result_free(r);
    return out;
}

LeptrisXPathEvalOptions clock_opts(int tz_min) {
    LeptrisXPathEvalOptions o;
    std::memset(&o, 0, sizeof o);
    o.struct_size = sizeof o;
    o.has_clock = 1;
    o.current_time = kEpoch;
    if (tz_min != 0) {
        o.has_timezone = 1;
        o.tz_offset_minutes = tz_min;
    }
    return o;
}

TEST(XPathEvalClock, InjectedUtcInstant) {
    LeptrisDocument doc = parse_doc();
    ASSERT_NE(doc, nullptr);
    LeptrisXPathEvalOptions o = clock_opts(0);
    EXPECT_EQ(eval_opt(doc, "current-dateTime()", &o),
              "2021-03-04T05:06:07Z");
    EXPECT_EQ(eval_opt(doc, "current-date()", &o), "2021-03-04Z");
    EXPECT_EQ(eval_opt(doc, "current-time()", &o), "05:06:07Z");
    EXPECT_EQ(eval_opt(doc, "string(fn:implicit-timezone())", &o), "PT0S");
    leptris_document_free(doc);
}

TEST(XPathEvalClock, PositiveTimezoneOffset) {
    LeptrisDocument doc = parse_doc();
    ASSERT_NE(doc, nullptr);
    LeptrisXPathEvalOptions o = clock_opts(120);   /* +02:00 */
    o.has_timezone = 1;
    EXPECT_EQ(eval_opt(doc, "current-dateTime()", &o),
              "2021-03-04T07:06:07+02:00");
    EXPECT_EQ(eval_opt(doc, "current-date()", &o), "2021-03-04+02:00");
    EXPECT_EQ(eval_opt(doc, "current-time()", &o), "07:06:07+02:00");
    EXPECT_EQ(eval_opt(doc, "string(fn:implicit-timezone())", &o), "PT2H");
    leptris_document_free(doc);
}

TEST(XPathEvalClock, NegativeHalfHourTimezoneWrapsDay) {
    LeptrisDocument doc = parse_doc();
    ASSERT_NE(doc, nullptr);
    LeptrisXPathEvalOptions o = clock_opts(-330);   /* -05:30 */
    o.has_timezone = 1;
    EXPECT_EQ(eval_opt(doc, "current-dateTime()", &o),
              "2021-03-03T23:36:07-05:30");
    EXPECT_EQ(eval_opt(doc, "current-date()", &o), "2021-03-03-05:30");
    EXPECT_EQ(eval_opt(doc, "current-time()", &o), "23:36:07-05:30");
    EXPECT_EQ(eval_opt(doc, "string(fn:implicit-timezone())", &o),
              "-PT5H30M");
    leptris_document_free(doc);
}

TEST(XPathEvalClock, ClockAtomTypeCarried) {
    LeptrisDocument doc = parse_doc();
    ASSERT_NE(doc, nullptr);
    LeptrisXPathEvalOptions o = clock_opts(0);
    LeptrisXPathResult r = leptris_xpath_eval_with_options(
        doc, nullptr, "current-date()", nullptr, nullptr, LEPTRIS_XPATH_31,
        &o, nullptr);
    ASSERT_NE(r, nullptr);
    EXPECT_STREQ(leptris_xpath_result_atomic_type(r), "xs:date");
    leptris_xpath_result_free(r);
    leptris_document_free(doc);
}

TEST(XPathEvalClock, NoClockUsesSystemUtc) {
    LeptrisDocument doc = parse_doc();
    ASSERT_NE(doc, nullptr);
    std::string dt = eval_opt(doc, "current-dateTime()", nullptr);
    EXPECT_EQ(dt.size(), 20u) << dt;
    EXPECT_EQ(dt.back(), 'Z') << dt;
    EXPECT_EQ(eval_opt(doc, "current-dateTime()", nullptr), dt)
        << "one instant per evaluation";
    leptris_document_free(doc);
}

TEST(XPathEvalClock, OptionsCombineWithVariablesAndVersionGate) {
    LeptrisDocument doc = parse_doc();
    ASSERT_NE(doc, nullptr);
    LeptrisXPathEvalOptions o = clock_opts(0);
    LeptrisXPathVariableSet vars = leptris_xpath_variable_set_new();
    ASSERT_NE(vars, nullptr);
    ASSERT_EQ(leptris_xpath_variable_set_number(vars, "x", 5),
              LEPTRIS_OK);
    LeptrisXPathResult r = leptris_xpath_eval_with_options(
        doc, nullptr, "$x + 1", vars, nullptr, LEPTRIS_XPATH_31, &o, nullptr);
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(leptris_xpath_result_number(r), 6.0);
    leptris_xpath_result_free(r);
    leptris_xpath_variable_set_free(vars);

    LeptrisStatus st = LEPTRIS_OK;
    r = leptris_xpath_eval_with_options(
        doc, nullptr, "map { 'a': 1 }", nullptr, nullptr, LEPTRIS_XPATH_10,
        &o, &st);
    EXPECT_EQ(r, nullptr);
    EXPECT_EQ(st, LEPTRIS_ERROR_INVALID_ARG);
    leptris_document_free(doc);
}

}  // namespace
