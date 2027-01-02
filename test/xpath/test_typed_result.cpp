/* test/xpath/test_typed_result.cpp — public typed result view and
 * function-item introspection (#136): single-atom metadata
 * (atomic_type / is_int / int_value / decimal_lex), per-item kinds and
 * atomic types over top-level sequences, raw carriers, and function
 * item classification/introspection (named, inline, partial, builtin). */
#include <gtest/gtest.h>

#include "leptris.h"

#include <cstdlib>
#include <cstring>
#include <string>

namespace {

constexpr const char* kXml = "<r><a>1</a><a>2</a></r>";

LeptrisDocument parse_doc() {
    LeptrisStatus st = LEPTRIS_OK;
    return leptris_parse_string(kXml, std::strlen(kXml), &st);
}

std::string item_string_at(LeptrisXPathResult r, size_t i) {
    char* s = leptris_xpath_result_item_string(r, i);
    std::string out = s ? s : "(null)";
    leptris_free_string(s);
    return out;
}

std::string fn_name(LeptrisXPathResult r) {
    char* s = leptris_xpath_function_name(r);
    std::string out = s ? s : "(null)";
    leptris_free_string(s);
    return out;
}

std::string fn_param_name(LeptrisXPathResult r, size_t i) {
    char* s = leptris_xpath_function_param_name(r, i);
    std::string out = s ? s : "(null)";
    leptris_free_string(s);
    return out;
}

std::string fn_param_type(LeptrisXPathResult r, size_t i) {
    char* s = leptris_xpath_function_param_type(r, i);
    std::string out = s ? s : "(null)";
    leptris_free_string(s);
    return out;
}

std::string fn_return_type(LeptrisXPathResult r) {
    char* s = leptris_xpath_function_return_type(r);
    std::string out = s ? s : "(null)";
    leptris_free_string(s);
    return out;
}

TEST(XPathTypedResult, SingleTypedAtomMetadata) {
    LeptrisDocument doc = parse_doc();
    ASSERT_NE(doc, nullptr);

    LeptrisXPathResult r =
        leptris_xpath_eval(doc, nullptr, "xs:date('2020-03-15')");
    ASSERT_NE(r, nullptr);
    EXPECT_STREQ(leptris_xpath_result_atomic_type(r), "xs:date");
    EXPECT_EQ(leptris_xpath_result_item_count(r), 1u);
    EXPECT_EQ(leptris_xpath_result_item_kind(r, 0),
              LEPTRIS_XPATH_ITEM_ATOMIC);
    EXPECT_STREQ(leptris_xpath_result_item_atomic_type(r, 0), "xs:date");
    EXPECT_EQ(item_string_at(r, 0), "2020-03-15");
    leptris_xpath_result_free(r);

    r = leptris_xpath_eval(doc, nullptr, "xs:decimal('1.50')");
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(leptris_xpath_result_type(r), LEPTRIS_XPATH_NUMBER);
    EXPECT_EQ(leptris_xpath_result_is_int(r), 0);
    EXPECT_STREQ(leptris_xpath_result_atomic_type(r), "xs:decimal");
    const char* dl = leptris_xpath_result_decimal_lex(r);
    ASSERT_NE(dl, nullptr);
    EXPECT_EQ(std::string(dl, 3), "1.5");
    EXPECT_STREQ(leptris_xpath_result_item_atomic_type(r, 0), "xs:decimal");
    leptris_xpath_result_free(r);

    r = leptris_xpath_eval(doc, nullptr, "xs:integer('42')");
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(leptris_xpath_result_is_int(r), 1);
    EXPECT_EQ(leptris_xpath_result_int_value(r), 42LL);
    EXPECT_STREQ(leptris_xpath_result_atomic_type(r), nullptr);
    EXPECT_STREQ(leptris_xpath_result_item_atomic_type(r, 0), "xs:integer");
    EXPECT_EQ(item_string_at(r, 0), "42");
    leptris_xpath_result_free(r);

    r = leptris_xpath_eval(doc, nullptr, "xs:double('1.25')");
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(leptris_xpath_result_is_int(r), 0);
    EXPECT_STREQ(leptris_xpath_result_item_atomic_type(r, 0), "xs:double");
    leptris_xpath_result_free(r);

    r = leptris_xpath_eval(doc, nullptr, "true()");
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(leptris_xpath_result_item_kind(r, 0),
              LEPTRIS_XPATH_ITEM_ATOMIC);
    EXPECT_STREQ(leptris_xpath_result_item_atomic_type(r, 0), "xs:boolean");
    EXPECT_EQ(item_string_at(r, 0), "true");
    leptris_xpath_result_free(r);

    r = leptris_xpath_eval(doc, nullptr, "'abc'");
    ASSERT_NE(r, nullptr);
    EXPECT_STREQ(leptris_xpath_result_atomic_type(r), nullptr);
    EXPECT_STREQ(leptris_xpath_result_item_atomic_type(r, 0), "xs:string");
    EXPECT_EQ(item_string_at(r, 0), "abc");
    leptris_xpath_result_free(r);

    r = leptris_xpath_eval(doc, nullptr, "xs:QName('foo')");
    ASSERT_NE(r, nullptr);
    EXPECT_STREQ(leptris_xpath_result_atomic_type(r), "xs:QName");
    EXPECT_STREQ(leptris_xpath_result_item_atomic_type(r, 0), "xs:QName");
    EXPECT_EQ(item_string_at(r, 0), "foo");
    leptris_xpath_result_free(r);

    r = leptris_xpath_eval(doc, nullptr, "/r/a");
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(leptris_xpath_result_item_count(r), 2u);
    EXPECT_EQ(leptris_xpath_result_item_kind(r, 0), LEPTRIS_XPATH_ITEM_NODE);
    EXPECT_STREQ(leptris_xpath_result_item_atomic_type(r, 0), nullptr);
    EXPECT_EQ(leptris_xpath_result_item_raw(r, 0), nullptr);
    leptris_xpath_result_free(r);

    leptris_document_free(doc);
}

TEST(XPathTypedResult, SequenceMemberTypesAndRawCarriers) {
    LeptrisDocument doc = parse_doc();
    ASSERT_NE(doc, nullptr);
    LeptrisXPathResult r = leptris_xpath_eval(doc, nullptr,
        "(1, 'a', true(), xs:date('2020-03-15'), xs:decimal('2.5'), "
        "xs:QName('foo'))");
    ASSERT_NE(r, nullptr);
    ASSERT_EQ(leptris_xpath_result_item_count(r), 6u);
    const char* types[] = {"xs:integer", "xs:string", "xs:boolean",
                           "xs:date", "xs:decimal", "xs:QName"};
    const char* values[] = {"1", "a", "true", "2020-03-15", "2.5", "foo"};
    for (size_t i = 0; i < 6; i++) {
        EXPECT_EQ(leptris_xpath_result_item_kind(r, i),
                  LEPTRIS_XPATH_ITEM_ATOMIC) << i;
        EXPECT_STREQ(leptris_xpath_result_item_atomic_type(r, i), types[i])
            << i;
        EXPECT_EQ(item_string_at(r, i), values[i]) << i;
    }
    const char* raw0 = leptris_xpath_result_item_raw(r, 0);
    ASSERT_NE(raw0, nullptr);
    EXPECT_EQ(std::string(raw0, 2), std::string("\x03""N", 2));
    const char* raw3 = leptris_xpath_result_item_raw(r, 3);
    ASSERT_NE(raw3, nullptr);
    EXPECT_EQ(std::string(raw3, 2), std::string("\x03""E", 2));
    leptris_xpath_result_free(r);
    leptris_document_free(doc);
}

TEST(XPathTypedResult, MapAndArrayItemKinds) {
    LeptrisDocument doc = parse_doc();
    ASSERT_NE(doc, nullptr);
    LeptrisXPathResult r =
        leptris_xpath_eval(doc, nullptr, "map { 'a': 1 }");
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(leptris_xpath_result_item_count(r), 1u);
    EXPECT_EQ(leptris_xpath_result_item_kind(r, 0), LEPTRIS_XPATH_ITEM_MAP);
    EXPECT_STREQ(leptris_xpath_result_item_atomic_type(r, 0), nullptr);
    EXPECT_EQ(item_string_at(r, 0), "(null)");
    const char* raw = leptris_xpath_result_item_raw(r, 0);
    ASSERT_NE(raw, nullptr);
    EXPECT_EQ(std::memcmp(raw, "\x03MAP", 4), 0);
    leptris_xpath_result_free(r);

    r = leptris_xpath_eval(doc, nullptr, "[1, 2]");
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(leptris_xpath_result_item_kind(r, 0),
              LEPTRIS_XPATH_ITEM_ARRAY);
    raw = leptris_xpath_result_item_raw(r, 0);
    ASSERT_NE(raw, nullptr);
    EXPECT_EQ(std::memcmp(raw, "\x03LST", 4), 0);
    leptris_xpath_result_free(r);
    leptris_document_free(doc);
}

TEST(XPathTypedResult, NamedFunctionItem) {
    LeptrisDocument doc = parse_doc();
    ASSERT_NE(doc, nullptr);
    LeptrisXPathResult r =
        leptris_xpath_eval(doc, nullptr, "upper-case#1");
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(leptris_xpath_result_type(r), LEPTRIS_XPATH_FUNCTION);
    EXPECT_EQ(leptris_xpath_result_item_kind(r, 0),
              LEPTRIS_XPATH_ITEM_FUNCTION);
    EXPECT_EQ(leptris_xpath_function_kind(r), LEPTRIS_XPATH_FN_NAMED);
    EXPECT_EQ(fn_name(r), "upper-case");
    EXPECT_EQ(leptris_xpath_function_arity(r), 1);
    EXPECT_EQ(leptris_xpath_function_param_count(r), 0u);
    EXPECT_EQ(leptris_xpath_function_bound_count(r), 0u);
    EXPECT_EQ(fn_return_type(r), "(null)");
    leptris_xpath_result_free(r);
    leptris_document_free(doc);
}

TEST(XPathTypedResult, InlineFunctionItemParamsAndTypes) {
    LeptrisDocument doc = parse_doc();
    ASSERT_NE(doc, nullptr);
    LeptrisXPathResult r = leptris_xpath_eval(doc, nullptr,
        "function($a, $b as xs:integer) as xs:string { string($a) }");
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(leptris_xpath_result_type(r), LEPTRIS_XPATH_FUNCTION);
    EXPECT_EQ(leptris_xpath_function_kind(r), LEPTRIS_XPATH_FN_INLINE);
    EXPECT_EQ(fn_name(r), "(null)");
    EXPECT_EQ(leptris_xpath_function_arity(r), 2);
    EXPECT_EQ(leptris_xpath_function_param_count(r), 2u);
    EXPECT_EQ(fn_param_name(r, 0), "a");
    EXPECT_EQ(fn_param_name(r, 1), "b");
    EXPECT_EQ(fn_param_type(r, 0), "(null)");
    EXPECT_EQ(fn_param_type(r, 1), "xs:integer");
    EXPECT_EQ(fn_return_type(r), "xs:string");
    EXPECT_EQ(fn_param_name(r, 2), "(null)");
    leptris_xpath_result_free(r);

    /* Focus function: one implicit parameter, no declared name. */
    r = leptris_xpath_eval(doc, nullptr, "fn { . }");
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(leptris_xpath_function_kind(r), LEPTRIS_XPATH_FN_INLINE);
    EXPECT_EQ(leptris_xpath_function_arity(r), 1);
    EXPECT_EQ(leptris_xpath_function_param_count(r), 1u);
    EXPECT_EQ(fn_param_name(r, 0), "(null)");
    leptris_xpath_result_free(r);
    leptris_document_free(doc);
}

TEST(XPathTypedResult, PartialApplicationKinds) {
    LeptrisDocument doc = parse_doc();
    ASSERT_NE(doc, nullptr);
    /* `?` hole wrapper: inline closure with %n placeholder params. */
    LeptrisXPathResult r =
        leptris_xpath_eval(doc, nullptr, "contains(?, 'x')");
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(leptris_xpath_result_type(r), LEPTRIS_XPATH_FUNCTION);
    EXPECT_EQ(leptris_xpath_function_kind(r), LEPTRIS_XPATH_FN_PARTIAL);
    EXPECT_EQ(leptris_xpath_function_arity(r), 1);
    EXPECT_EQ(leptris_xpath_function_param_count(r), 1u);
    EXPECT_EQ(fn_param_name(r, 0), "%1");
    leptris_xpath_result_free(r);

    /* fn:partial-apply: FP carrier with bound positions + values. */
    r = leptris_xpath_eval(doc, nullptr,
        "fn:partial-apply(fn:trim-space#2, map { 2: 'x' })");
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(leptris_xpath_function_kind(r), LEPTRIS_XPATH_FN_PARTIAL);
    EXPECT_EQ(leptris_xpath_function_arity(r), 1);
    EXPECT_EQ(leptris_xpath_function_bound_count(r), 1u);
    EXPECT_EQ(leptris_xpath_function_bound_position(r, 0), 2);
    char* bv = leptris_xpath_function_bound_value(r, 0);
    EXPECT_NE(bv, nullptr);
    leptris_free_string(bv);
    EXPECT_EQ(leptris_xpath_function_bound_position(r, 1), 0);
    leptris_xpath_result_free(r);
    leptris_document_free(doc);
}

TEST(XPathTypedResult, BuiltinClosureClassifiedAsFunction) {
    LeptrisDocument doc = parse_doc();
    ASSERT_NE(doc, nullptr);
    LeptrisXPathResult r =
        leptris_xpath_eval(doc, nullptr, "fn:parse-csv('a,b')?get");
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(leptris_xpath_result_type(r), LEPTRIS_XPATH_FUNCTION);
    EXPECT_EQ(leptris_xpath_result_item_kind(r, 0),
              LEPTRIS_XPATH_ITEM_FUNCTION);
    EXPECT_EQ(leptris_xpath_function_kind(r), LEPTRIS_XPATH_FN_BUILTIN);
    EXPECT_EQ(leptris_xpath_function_arity(r), 2);
    leptris_xpath_result_free(r);
    leptris_document_free(doc);
}

}  // namespace
