/* test/xpath/test_seq_vars.cpp — sequence-valued external variables
 * (#136): leptris_xpath_seq_* builder + variable_set_sequence, typed
 * atoms, booleans, numbers, node items, raw map carriers, empty
 * sequences and replacement of an existing variable binding. */
#include <gtest/gtest.h>

#include "leptris.h"
#include <leptris/error.h>

#include <cstring>
#include <string>

namespace {

constexpr const char* kXml = "<r><a>1</a><a>2</a></r>";

LeptrisDocument parse_doc() {
    LeptrisStatus st = LEPTRIS_OK;
    return leptris_parse_string(kXml, std::strlen(kXml), &st);
}

LeptrisXPathResult eval_vars(LeptrisDocument doc, const char* expr,
                             LeptrisXPathVariableSet vars) {
    return leptris_xpath_eval_with_vars_context(doc, nullptr, expr, vars);
}

std::string item_str(LeptrisXPathResult r, size_t i) {
    char* s = leptris_xpath_result_item_string(r, i);
    std::string out = s ? s : "(null)";
    leptris_free_string(s);
    return out;
}

std::string result_str(LeptrisXPathResult r) {
    if (!r) return "(null)";
    char* s = leptris_xpath_result_string(r);
    std::string out = s ? s : "(null)";
    leptris_free_string(s);
    return out;
}

TEST(XPathSeqVars, IntegerSequence) {
    LeptrisDocument doc = parse_doc();
    ASSERT_NE(doc, nullptr);
    LeptrisXPathVariableSet vars = leptris_xpath_variable_set_new();
    ASSERT_NE(vars, nullptr);
    LeptrisXPathSeq seq = leptris_xpath_seq_new();
    ASSERT_NE(seq, nullptr);
    ASSERT_EQ(leptris_xpath_seq_add_int(seq, 1), LEPTRIS_OK);
    ASSERT_EQ(leptris_xpath_seq_add_int(seq, 2), LEPTRIS_OK);
    EXPECT_EQ(leptris_xpath_seq_count(seq), 2u);
    ASSERT_EQ(leptris_xpath_variable_set_sequence(vars, "x", seq),
              LEPTRIS_OK);
    leptris_xpath_seq_free(seq);

    LeptrisXPathResult r = eval_vars(doc, "$x", vars);
    ASSERT_NE(r, nullptr);
    ASSERT_EQ(leptris_xpath_result_item_count(r), 2u);
    for (size_t i = 0; i < 2; i++) {
        EXPECT_EQ(leptris_xpath_result_item_kind(r, i),
                  LEPTRIS_XPATH_ITEM_ATOMIC);
        EXPECT_STREQ(leptris_xpath_result_item_atomic_type(r, i),
                     "xs:integer");
    }
    EXPECT_EQ(item_str(r, 0), "1");
    EXPECT_EQ(item_str(r, 1), "2");
    leptris_xpath_result_free(r);

    /* A single-item sequence still behaves as a number. */
    seq = leptris_xpath_seq_new();
    ASSERT_EQ(leptris_xpath_seq_add_int(seq, 41), LEPTRIS_OK);
    ASSERT_EQ(leptris_xpath_variable_set_sequence(vars, "one", seq),
              LEPTRIS_OK);
    leptris_xpath_seq_free(seq);
    r = eval_vars(doc, "$one + 1", vars);
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(result_str(r), "42");
    leptris_xpath_result_free(r);
    leptris_xpath_variable_set_free(vars);
    leptris_document_free(doc);
}

TEST(XPathSeqVars, MixedTypedSequence) {
    LeptrisDocument doc = parse_doc();
    ASSERT_NE(doc, nullptr);
    LeptrisXPathVariableSet vars = leptris_xpath_variable_set_new();
    LeptrisXPathSeq seq = leptris_xpath_seq_new();
    ASSERT_EQ(leptris_xpath_seq_add_string(seq, "a"), LEPTRIS_OK);
    ASSERT_EQ(leptris_xpath_seq_add_boolean(seq, 1), LEPTRIS_OK);
    ASSERT_EQ(leptris_xpath_seq_add_boolean(seq, 0), LEPTRIS_OK);
    ASSERT_EQ(leptris_xpath_seq_add_typed_string(seq, "xs:date",
                                                 "2020-03-15"), LEPTRIS_OK);
    ASSERT_EQ(leptris_xpath_seq_add_typed_string(seq, "xs:decimal", "2.5"),
              LEPTRIS_OK);
    ASSERT_EQ(leptris_xpath_seq_add_number(seq, 1.5), LEPTRIS_OK);
    ASSERT_EQ(leptris_xpath_seq_add_typed_string(seq, "xs:QName", "foo"),
              LEPTRIS_OK);
    ASSERT_EQ(leptris_xpath_variable_set_sequence(vars, "m", seq), LEPTRIS_OK);
    leptris_xpath_seq_free(seq);

    LeptrisXPathResult r = eval_vars(doc, "$m", vars);
    ASSERT_NE(r, nullptr);
    ASSERT_EQ(leptris_xpath_result_item_count(r), 7u);
    const char* types[] = {"xs:string", "xs:boolean", "xs:boolean",
                           "xs:date", "xs:decimal", "xs:double", "xs:QName"};
    const char* vals[] = {"a", "true", "false", "2020-03-15", "2.5", "1.5",
                          "foo"};
    for (size_t i = 0; i < 7; i++) {
        EXPECT_EQ(leptris_xpath_result_item_kind(r, i),
                  LEPTRIS_XPATH_ITEM_ATOMIC) << i;
        EXPECT_STREQ(leptris_xpath_result_item_atomic_type(r, i), types[i])
            << i;
        EXPECT_EQ(item_str(r, i), vals[i]) << i;
    }
    leptris_xpath_result_free(r);
    leptris_xpath_variable_set_free(vars);
    leptris_document_free(doc);
}

TEST(XPathSeqVars, RawMapCarrierRoundTrip) {
    LeptrisDocument doc = parse_doc();
    ASSERT_NE(doc, nullptr);
    LeptrisXPathResult map =
        leptris_xpath_eval(doc, nullptr, "map { 'a': 1 }");
    ASSERT_NE(map, nullptr);
    const char* raw = leptris_xpath_result_item_raw(map, 0);
    ASSERT_NE(raw, nullptr);
    std::string carrier(raw);

    LeptrisXPathVariableSet vars = leptris_xpath_variable_set_new();
    LeptrisXPathSeq seq = leptris_xpath_seq_new();
    ASSERT_EQ(leptris_xpath_seq_add_raw(seq, carrier.c_str()), LEPTRIS_OK);
    ASSERT_EQ(leptris_xpath_variable_set_sequence(vars, "mapvar", seq),
              LEPTRIS_OK);
    leptris_xpath_seq_free(seq);
    leptris_xpath_result_free(map);

    LeptrisXPathResult r = eval_vars(doc, "$mapvar?a", vars);
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(result_str(r), "1");
    leptris_xpath_result_free(r);
    r = eval_vars(doc, "$mapvar", vars);
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(leptris_xpath_result_item_kind(r, 0), LEPTRIS_XPATH_ITEM_MAP);
    leptris_xpath_result_free(r);
    leptris_xpath_variable_set_free(vars);
    leptris_document_free(doc);
}

TEST(XPathSeqVars, NodeItems) {
    LeptrisDocument doc = parse_doc();
    ASSERT_NE(doc, nullptr);
    LeptrisXPathResult sel = leptris_xpath_eval(doc, nullptr, "/r/a");
    ASSERT_NE(sel, nullptr);
    LeptrisNodeRef nodes[2] = {nullptr, nullptr};
    ASSERT_EQ(leptris_xpath_result_get_nodes_ex(sel, nodes, nullptr, 2), 2u);
    leptris_xpath_result_free(sel);

    LeptrisXPathVariableSet vars = leptris_xpath_variable_set_new();
    LeptrisXPathSeq seq = leptris_xpath_seq_new();
    ASSERT_EQ(leptris_xpath_seq_add_node(seq, nodes[0]), LEPTRIS_OK);
    ASSERT_EQ(leptris_xpath_seq_add_node(seq, nodes[1]), LEPTRIS_OK);
    ASSERT_EQ(leptris_xpath_variable_set_sequence(vars, "ns", seq),
              LEPTRIS_OK);
    leptris_xpath_seq_free(seq);

    LeptrisXPathResult r = eval_vars(doc, "count($ns)", vars);
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(result_str(r), "2");
    leptris_xpath_result_free(r);
    r = eval_vars(doc, "string-join($ns, ',')", vars);
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(result_str(r), "1,2");
    leptris_xpath_result_free(r);
    r = eval_vars(doc, "$ns", vars);
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(leptris_xpath_result_item_kind(r, 0), LEPTRIS_XPATH_ITEM_NODE);
    leptris_xpath_result_free(r);
    leptris_xpath_variable_set_free(vars);
    leptris_document_free(doc);
}

TEST(XPathSeqVars, EmptySequenceAndReplacement) {
    LeptrisDocument doc = parse_doc();
    ASSERT_NE(doc, nullptr);
    LeptrisXPathVariableSet vars = leptris_xpath_variable_set_new();
    ASSERT_EQ(leptris_xpath_variable_set_number(vars, "x", 5), LEPTRIS_OK);
    /* Sequence replaces an existing variable of another type. */
    LeptrisXPathSeq seq = leptris_xpath_seq_new();
    ASSERT_EQ(leptris_xpath_seq_add_int(seq, 1), LEPTRIS_OK);
    ASSERT_EQ(leptris_xpath_seq_add_int(seq, 2), LEPTRIS_OK);
    ASSERT_EQ(leptris_xpath_variable_set_sequence(vars, "x", seq),
              LEPTRIS_OK);
    leptris_xpath_seq_free(seq);
    LeptrisXPathResult r = eval_vars(doc, "$x[1] + $x[2]", vars);
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(result_str(r), "3");
    leptris_xpath_result_free(r);

    seq = leptris_xpath_seq_new();
    ASSERT_NE(seq, nullptr);
    ASSERT_EQ(leptris_xpath_variable_set_sequence(vars, "e", seq), LEPTRIS_OK);
    leptris_xpath_seq_free(seq);
    r = eval_vars(doc, "empty($e)", vars);
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(result_str(r), "true");
    leptris_xpath_result_free(r);
    r = eval_vars(doc, "boolean($e)", vars);
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(result_str(r), "false");
    leptris_xpath_result_free(r);
    leptris_xpath_variable_set_free(vars);
    leptris_document_free(doc);
}

TEST(XPathSeqVars, NullArgsRejected) {
    EXPECT_EQ(leptris_xpath_seq_add_string(nullptr, "x"),
              LEPTRIS_ERROR_NULL_ARG);
    LeptrisXPathSeq seq = leptris_xpath_seq_new();
    EXPECT_EQ(leptris_xpath_seq_add_string(seq, nullptr),
              LEPTRIS_ERROR_NULL_ARG);
    EXPECT_EQ(leptris_xpath_seq_add_typed_string(seq, "xs:date", nullptr),
              LEPTRIS_ERROR_NULL_ARG);
    EXPECT_EQ(leptris_xpath_seq_add_node(seq, nullptr),
              LEPTRIS_ERROR_NULL_ARG);
    EXPECT_EQ(leptris_xpath_variable_set_sequence(nullptr, "x", seq),
              LEPTRIS_ERROR_NULL_ARG);
    leptris_xpath_seq_free(seq);
}

}  // namespace
