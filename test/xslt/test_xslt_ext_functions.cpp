/* test/xslt/test_xslt_ext_functions.cpp — XSLT-scoped extension
 * function registration (leptris#2686).
 *
 * Each spec compiles a stylesheet, registers one or more per-stylesheet
 * extension functions (leptris_xslt_register_function*), applies the
 * sheet and asserts the callback contract: namespace-aware resolution,
 * typed arguments, focus/context, per-transform state, isolation and
 * error handling. */
#include <gtest/gtest.h>
extern "C" {
#include "leptris.h"
}
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>
#include <atomic>

namespace {

const char* KXSL = "xmlns:xsl='http://www.w3.org/1999/XSL/Transform'";
const char* EXT = "urn:leptris:test:ext";

std::string strip_decl(const std::string& s) {
    const char* decl = "<?xml version=\"1.0\"?>";
    if (s.compare(0, strlen(decl), decl) == 0) {
        size_t rest = strlen(decl);
        if (rest < s.size() && s[rest] == '\n') rest++;
        return s.substr(rest);
    }
    return s;
}

LeptrisDocument parse_xml(const char* xml) {
    LeptrisStatus st = LEPTRIS_OK;
    return leptris_parse_string(xml, std::strlen(xml), &st);
}

std::string apply_str(LeptrisXslt x, const char* xml) {
    LeptrisDocument d = parse_xml(xml);
    if (!d) return "(parse-failed)";
    char* out = leptris_xslt_apply_string(x, d);
    std::string r = out ? strip_decl(out) : "(null)";
    leptris_free_string(out);
    leptris_document_free(d);
    return r;
}

LeptrisXslt compile_sheet(const std::string& body) {
    std::string sheet = std::string("<xsl:stylesheet ") + KXSL +
                        " xmlns:my='" + EXT + "' exclude-result-prefixes='my'"
                        " version='1.0'>" + body +
                        "</xsl:stylesheet>";
    return leptris_xslt_parse(sheet.c_str(), sheet.size());
}

/* ---- Callbacks ---- */

int cb_double(LeptrisXsltFnCall call, void* ud) {
    (void)ud;
    double n = 0;
    if (!leptris_xslt_fn_arg_number(call, 0, &n)) return 1;
    leptris_xslt_fn_return_number(call, n * 2);
    return 0;
}

int cb_upper(LeptrisXsltFnCall call, void* ud) {
    (void)ud;
    const char* s = leptris_xslt_fn_arg_string(call, 0);
    std::string v = s ? s : "";
    for (size_t i = 0; i < v.size(); i++)
        if (v[i] >= 'a' && v[i] <= 'z') v[i] = (char)(v[i] - 'a' + 'A');
    leptris_xslt_fn_return_string(call, v.c_str());
    return 0;
}

/* user_data is the prefix string; append the arg. */
int cb_ud_prefix(LeptrisXsltFnCall call, void* ud) {
    const char* pfx = (const char*)ud;
    const char* s = leptris_xslt_fn_arg_string(call, 0);
    std::string out = std::string(pfx ? pfx : "") + ":" + (s ? s : "");
    leptris_xslt_fn_return_string(call, out.c_str());
    return 0;
}

/* Stash the first arg node handle; recall returns it as a node-set
 * on a later call. Used to verify node handles exposed to a host
 * callback remain valid for the transform even after the binding's
 * lexical scope ends. */
struct StashNode {
    LeptrisNodeRef node;
};

int cb_stash_first_node(LeptrisXsltFnCall call, void* ud) {
    StashNode* s = (StashNode*)ud;
    if (leptris_xslt_fn_arg_kind(call, 0) != LEPTRIS_XSLT_FN_ARG_NODESET)
        return 1;
    if (leptris_xslt_fn_arg_node_count(call, 0) >= 1)
        s->node = leptris_xslt_fn_arg_node(call, 0, 0);
    return 0;
}

int cb_recall_stashed_node(LeptrisXsltFnCall call, void* ud) {
    StashNode* s = (StashNode*)ud;
    if (!s->node) {
        leptris_xslt_fn_fail(call, "FOER0000", "no stashed node");
        return 1;
    }
    leptris_xslt_fn_return_nodes(call, &s->node, 1);
    return 0;
}

/* Returns true when the first arg's string value is "yes". */
int cb_is_yes(LeptrisXsltFnCall call, void* ud) {
    (void)ud;
    const char* s = leptris_xslt_fn_arg_string(call, 0);
    leptris_xslt_fn_return_boolean(call, s && std::strcmp(s, "yes") == 0);
    return 0;
}

/* arg0: node-set; true when its first element's text is "keep". */
int cb_keep_node(LeptrisXsltFnCall call, void* ud) {
    (void)ud;
    if (leptris_xslt_fn_arg_kind(call, 0) != LEPTRIS_XSLT_FN_ARG_NODESET)
        return 1;
    if (leptris_xslt_fn_arg_node_count(call, 0) < 1) {
        leptris_xslt_fn_return_boolean(call, 0);
        return 0;
    }
    LeptrisNodeRef nd = leptris_xslt_fn_arg_node(call, 0, 0);
    const char* text = NULL;
    if (nd && leptris_node_get_type(nd) == LEPTRIS_NODE_TYPE_ELEMENT)
        text = leptris_element_text((LeptrisElement)nd);
    leptris_xslt_fn_return_boolean(call, text && std::strcmp(text, "keep") == 0);
    return 0;
}

/* Returns "num=%.2f bool=%d str=%s nodes=%zu" over the four typed args. */
int cb_summary(LeptrisXsltFnCall call, void* ud) {
    (void)ud;
    double num = 0;
    int b = 0;
    const char* s = NULL;
    leptris_xslt_fn_arg_number(call, 0, &num);
    leptris_xslt_fn_arg_boolean(call, 1, &b);
    s = leptris_xslt_fn_arg_string(call, 2);
    char buf[160];
    std::snprintf(buf, sizeof(buf), "num=%.2f bool=%d str=%s nodes=%zu",
                  num, b, s ? s : "(nil)",
                  leptris_xslt_fn_arg_node_count(call, 3));
    leptris_xslt_fn_return_string(call, buf);
    return 0;
}

/* Returns the kind names of the arguments: "number,boolean,..." */
int cb_kinds(LeptrisXsltFnCall call, void* ud) {
    (void)ud;
    static const char* names[] = {"string", "number", "boolean", "nodeset",
                                  "sequence", "other"};
    std::string out;
    size_t n = leptris_xslt_fn_arg_count(call);
    for (size_t i = 0; i < n; i++) {
        if (i) out += ",";
        out += names[(int)leptris_xslt_fn_arg_kind(call, i)];
    }
    leptris_xslt_fn_return_string(call, out.c_str());
    return 0;
}

/* Focus check: true when position == 2 and size == 3 and the context
 * node is an element named "item". */
int cb_ctx_ok(LeptrisXsltFnCall call, void* ud) {
    (void)ud;
    double pos = leptris_xslt_fn_context_position(call);
    double size = leptris_xslt_fn_context_size(call);
    LeptrisNodeRef nd = leptris_xslt_fn_context_node(call);
    int ok = pos == 2.0 && size == 3.0 && nd &&
             leptris_node_get_type(nd) == LEPTRIS_NODE_TYPE_ELEMENT &&
             std::strcmp(leptris_element_name((LeptrisElement)nd), "item") == 0;
    leptris_xslt_fn_return_boolean(call, ok);
    return 0;
}

/* Returns the namespace URI bound to the prefix passed as arg 0. */
int cb_ns_uri(LeptrisXsltFnCall call, void* ud) {
    (void)ud;
    const char* pfx = leptris_xslt_fn_arg_string(call, 0);
    const char* uri = leptris_xslt_fn_namespace_uri(call, pfx ? pfx : "");
    leptris_xslt_fn_return_string(call, uri ? uri : "(unbound)");
    return 0;
}

/* Returns the nodeset argument unchanged (identity). */
int cb_identity_nodes(LeptrisXsltFnCall call, void* ud) {
    (void)ud;
    size_t n = leptris_xslt_fn_arg_node_count(call, 0);
    std::vector<LeptrisNodeRef> nodes;
    for (size_t i = 0; i < n; i++)
        nodes.push_back(leptris_xslt_fn_arg_node(call, 0, i));
    leptris_xslt_fn_return_nodes(call, nodes.empty() ? NULL : nodes.data(),
                                 nodes.size());
    return 0;
}

/* Returns the registration's user_data as a string when no result set. */
int cb_no_result(LeptrisXsltFnCall call, void* ud) {
    (void)call; (void)ud;
    return 0;   /* no return call -> empty string */
}

int cb_fail(LeptrisXsltFnCall call, void* ud) {
    (void)ud;
    leptris_xslt_fn_fail(call, "FOER0000", "host function exploded");
    return 1;
}

/* Per-transform state: increments a long counter and returns it. */
int cb_tick(LeptrisXsltFnCall call, void* ud) {
    (void)ud;
    long* counter = (long*)leptris_xslt_fn_state(call);
    if (!counter) return 1;
    (*counter)++;
    leptris_xslt_fn_return_number(call, (double)(*counter));
    return 0;
}

void* state_init_counter(void* user_data) {
    long* c = (long*)std::malloc(sizeof(long));
    if (c) *c = (long)(intptr_t)user_data;
    return c;
}

std::atomic<int> g_free_state_calls(0);
void state_free_counter(void* state, void* user_data) {
    (void)user_data;
    std::free(state);
    g_free_state_calls++;
}

std::atomic<int> g_free_ud_calls(0);
void free_ud_counter(void* user_data) {
    (void)user_data;
    g_free_ud_calls++;
}

/* ---- Tests ---- */

TEST(XsltExtFunctions, RegisterErrors) {
    LeptrisXslt x = compile_sheet(
        "<xsl:template match='/'><out/></xsl:template>");
    ASSERT_NE(x, nullptr);
    EXPECT_EQ(leptris_xslt_register_function(nullptr, EXT, "f", 0, 1,
                                             cb_double, nullptr),
              LEPTRIS_ERROR_NULL_ARG);
    EXPECT_EQ(leptris_xslt_register_function(x, EXT, nullptr, 0, 1,
                                             cb_double, nullptr),
              LEPTRIS_ERROR_NULL_ARG);
    EXPECT_EQ(leptris_xslt_register_function(x, EXT, "", 0, 1,
                                             cb_double, nullptr),
              LEPTRIS_ERROR_NULL_ARG);
    EXPECT_EQ(leptris_xslt_register_function(x, EXT, "f", 0, 1, nullptr,
                                             nullptr),
              LEPTRIS_ERROR_NULL_ARG);
    EXPECT_EQ(leptris_xslt_register_function(x, EXT, "f", -1, 1, cb_double,
                                             nullptr),
              LEPTRIS_ERROR_INVALID_ARG);
    EXPECT_EQ(leptris_xslt_register_function(x, EXT, "f", 2, 1, cb_double,
                                             nullptr),
              LEPTRIS_ERROR_INVALID_ARG);
    EXPECT_EQ(leptris_xslt_register_function(x, EXT, "f", 0, 1, cb_double,
                                             nullptr),
              LEPTRIS_OK);
    EXPECT_EQ(leptris_xslt_unregister_function(x, EXT, "missing"),
              LEPTRIS_ERROR_NOT_FOUND);
    EXPECT_EQ(leptris_xslt_unregister_function(x, EXT, "f"), LEPTRIS_OK);
    EXPECT_EQ(leptris_xslt_unregister_function(x, EXT, "f"),
              LEPTRIS_ERROR_NOT_FOUND);
    leptris_xslt_free(x);
}

TEST(XsltExtFunctions, CallFromValueOfAndNamespaceAware) {
    LeptrisXslt x = compile_sheet(
        "<xsl:template match='/'><out>"
        "<xsl:value-of select='my:double-it(21)'/>"
        "</out></xsl:template>");
    ASSERT_NE(x, nullptr);
    ASSERT_EQ(leptris_xslt_register_function(x, EXT, "double-it", 1, 1,
                                             cb_double, nullptr),
              LEPTRIS_OK);
    EXPECT_EQ(apply_str(x, "<r/>"), "<out>42</out>");
    /* Same namespace bound to a DIFFERENT prefix resolves too. */
    {
        std::string sheet = std::string("<xsl:stylesheet ") + KXSL +
            " xmlns:zz='urn:leptris:test:ext' exclude-result-prefixes='zz'"
            " version='1.0'>"
            "<xsl:template match='/'><out><xsl:value-of "
            "select='zz:double-it(5)'/></out></xsl:template></xsl:stylesheet>";
        LeptrisXslt y = leptris_xslt_parse(sheet.c_str(), sheet.size());
        ASSERT_NE(y, nullptr);
        ASSERT_EQ(leptris_xslt_register_function(y, EXT, "double-it", 1, 1,
                                                 cb_double, nullptr),
                  LEPTRIS_OK);
        EXPECT_EQ(apply_str(y, "<r/>"), "<out>10</out>");
        leptris_xslt_free(y);
    }
    /* Unregistered stylesheet: name resolves to nothing. */
    {
        LeptrisXslt z = compile_sheet(
            "<xsl:template match='/'><out><xsl:value-of "
            "select='my:double-it(21)'/></out></xsl:template>");
        ASSERT_NE(z, nullptr);
        EXPECT_EQ(apply_str(z, "<r/>"), "(null)");
        leptris_xslt_free(z);
    }
    EXPECT_EQ(apply_str(x, "<r/>"), "<out>42</out>");
    leptris_xslt_free(x);
}

TEST(XsltExtFunctions, CallFromPredicateIfAndForEach) {
    LeptrisXslt x = compile_sheet(
        "<xsl:template match='/'><out>"
        "<xsl:value-of select='count(//item[my:keep(.)])'/>|"
        "<xsl:if test='my:is-yes(\"yes\")'>Y</xsl:if>|"
        "<xsl:for-each select='//item[my:is-yes(string(@k))]'>"
        "<xsl:value-of select='@k'/>"
        "</xsl:for-each>"
        "</out></xsl:template>");
    ASSERT_NE(x, nullptr);
    ASSERT_EQ(leptris_xslt_register_function(x, EXT, "keep", 1, 1,
                                             cb_keep_node, nullptr),
              LEPTRIS_OK);
    ASSERT_EQ(leptris_xslt_register_function(x, EXT, "is-yes", 1, 1,
                                             cb_is_yes, nullptr),
              LEPTRIS_OK);
    EXPECT_EQ(apply_str(x, "<r><item>keep</item><item>drop</item>"
                           "<item k='yes'>a</item><item k='no'>b</item></r>"),
              "<out>1|Y|yes</out>");
    leptris_xslt_free(x);
}

TEST(XsltExtFunctions, CallFromAvtAndMatchPatternPredicate) {
    LeptrisXslt x = compile_sheet(
        "<xsl:template match='/'>"
        "<out tag=\"{my:upper('abc')}\">"
        "<xsl:apply-templates select='//item'/>"
        "</out></xsl:template>"
        "<xsl:template match=\"item[my:is-yes(string(@k))]\">X</xsl:template>"
        "<xsl:template match='item'>_</xsl:template>");
    ASSERT_NE(x, nullptr);
    ASSERT_EQ(leptris_xslt_register_function(x, EXT, "upper", 1, 1,
                                             cb_upper, nullptr),
              LEPTRIS_OK);
    ASSERT_EQ(leptris_xslt_register_function(x, EXT, "is-yes", 1, 1,
                                             cb_is_yes, nullptr),
              LEPTRIS_OK);
    std::string out = apply_str(x, "<r><item k='yes'>a</item>"
                                   "<item k='no'>b</item>"
                                   "<item k='yes'>c</item></r>");
    EXPECT_NE(out.find("tag=\"ABC\""), std::string::npos) << out;
    EXPECT_NE(out.find(">X_X</out>"), std::string::npos) << out;
    leptris_xslt_free(x);
}

TEST(XsltExtFunctions, TypedArguments) {
    LeptrisXslt x = compile_sheet(
        "<xsl:template match='/'><out>"
        "<xsl:value-of select=\"my:summary(1.5, true(), 'hi', //item)\"/>"
        "</out></xsl:template>");
    ASSERT_NE(x, nullptr);
    ASSERT_EQ(leptris_xslt_register_function(x, EXT, "summary", 4, 4,
                                             cb_summary, nullptr),
              LEPTRIS_OK);
    EXPECT_EQ(apply_str(x, "<r><item>a</item><item>b</item></r>"),
              "<out>num=1.50 bool=1 str=hi nodes=2</out>");
    leptris_xslt_free(x);
}

TEST(XsltExtFunctions, ArgumentKinds) {
    LeptrisXslt x = compile_sheet(
        "<xsl:template match='/'><out>"
        "<xsl:value-of select=\"my:kinds('s', 3, false(), //item)\"/>"
        "</out></xsl:template>");
    ASSERT_NE(x, nullptr);
    ASSERT_EQ(leptris_xslt_register_function(x, EXT, "kinds", 0, -1,
                                             cb_kinds, nullptr),
              LEPTRIS_OK);
    EXPECT_EQ(apply_str(x, "<r><item>a</item></r>"),
              "<out>string,number,boolean,nodeset</out>");
    leptris_xslt_free(x);
}

TEST(XsltExtFunctions, FocusContextPositionSizeNode) {
    LeptrisXslt x = compile_sheet(
        "<xsl:template match='/'><out>"
        "<xsl:value-of select='count(//item[my:ctx-ok()])'/>"
        "</out></xsl:template>");
    ASSERT_NE(x, nullptr);
    ASSERT_EQ(leptris_xslt_register_function(x, EXT, "ctx-ok", 0, 0,
                                             cb_ctx_ok, nullptr),
              LEPTRIS_OK);
    EXPECT_EQ(apply_str(x, "<r><item>a</item><item>b</item><item>c</item></r>"),
              "<out>1</out>");
    leptris_xslt_free(x);
}

TEST(XsltExtFunctions, NamespaceUriAccessor) {
    std::string sheet = std::string("<xsl:stylesheet ") + KXSL +
        " xmlns:my='" + EXT + "' xmlns:p='urn:foo'"
        " exclude-result-prefixes='my p' version='1.0'>"
        "<xsl:template match='/'><out>"
        "<xsl:value-of select=\"my:ns('p')\"/>|"
        "<wrap xmlns:q='urn:bar'>"
        "<xsl:value-of select=\"my:ns('q')\"/>"
        "</wrap>"
        "</out></xsl:template></xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    ASSERT_NE(x, nullptr);
    ASSERT_EQ(leptris_xslt_register_function(x, EXT, "ns", 1, 1, cb_ns_uri,
                                             nullptr),
              LEPTRIS_OK);
    std::string out = apply_str(x, "<r/>");
    EXPECT_NE(out.find("urn:foo|"), std::string::npos) << out;
    EXPECT_NE(out.find("<wrap"), std::string::npos) << out;
    EXPECT_NE(out.find(">urn:bar</wrap>"), std::string::npos) << out;
    EXPECT_EQ(out.find("(unbound)"), std::string::npos) << out;
    leptris_xslt_free(x);
}

TEST(XsltExtFunctions, ReturnNodesAndEmptyResult) {
    LeptrisXslt x = compile_sheet(
        "<xsl:template match='/'><out>"
        "<xsl:copy-of select='my:identity(//item)'/>"
        "<xsl:value-of select='my:empty()'/>"
        "</out></xsl:template>");
    ASSERT_NE(x, nullptr);
    ASSERT_EQ(leptris_xslt_register_function(x, EXT, "identity", 1, 1,
                                             cb_identity_nodes, nullptr),
              LEPTRIS_OK);
    ASSERT_EQ(leptris_xslt_register_function(x, EXT, "empty", 0, 0,
                                             cb_no_result, nullptr),
              LEPTRIS_OK);
    EXPECT_EQ(apply_str(x, "<r><item>a</item><item>b</item></r>"),
              "<out><item>a</item><item>b</item></out>");
    leptris_xslt_free(x);
}

TEST(XsltExtFunctions, HostStashedNodeSurvivesLocalRtfScope) {
    StashNode stash = {nullptr};
    LeptrisXslt x = compile_sheet(
        "<xsl:template match='/'><out>"
        "<xsl:for-each select='//item[1]'>"
        "<xsl:variable name='v'>"
        "<x><xsl:value-of select='.'/></x>"
        "</xsl:variable>"
        "<xsl:value-of select='my:stash($v/x)'/>"
        "</xsl:for-each>"
        "<xsl:for-each select='//item'>"
        "<xsl:variable name='f'>"
        "<y><xsl:value-of select='.'/></y>"
        "</xsl:variable>"
        "</xsl:for-each>"
        "<recalled><xsl:copy-of select='my:recall()'/></recalled>"
        "</out></xsl:template>");
    ASSERT_NE(x, nullptr);
    ASSERT_EQ(leptris_xslt_register_function(x, EXT, "stash", 1, 1,
                                             cb_stash_first_node, &stash),
              LEPTRIS_OK);
    ASSERT_EQ(leptris_xslt_register_function(x, EXT, "recall", 0, 0,
                                             cb_recall_stashed_node, &stash),
              LEPTRIS_OK);
    EXPECT_EQ(apply_str(x, "<r><item>kept</item><item>filler</item></r>"),
              "<out><recalled><x>kept</x></recalled></out>");
    leptris_xslt_free(x);
}

TEST(XsltExtFunctions, ErrorPropagationAndArity) {
    LeptrisXslt x = compile_sheet(
        "<xsl:template match='/'><out>"
        "<xsl:value-of select='my:fail()'/>"
        "</out></xsl:template>");
    ASSERT_NE(x, nullptr);
    ASSERT_EQ(leptris_xslt_register_function(x, EXT, "fail", 0, 0, cb_fail,
                                             nullptr),
              LEPTRIS_OK);
    EXPECT_EQ(apply_str(x, "<r/>"), "(null)");
    leptris_xslt_free(x);

    /* Arity mismatch aborts the transform. */
    LeptrisXslt y = compile_sheet(
        "<xsl:template match='/'><out>"
        "<xsl:value-of select='my:double-it(1, 2)'/>"
        "</out></xsl:template>");
    ASSERT_NE(y, nullptr);
    ASSERT_EQ(leptris_xslt_register_function(y, EXT, "double-it", 1, 1,
                                             cb_double, nullptr),
              LEPTRIS_OK);
    EXPECT_EQ(apply_str(y, "<r/>"), "(null)");
    leptris_xslt_free(y);

    /* Unregister removes the function. */
    LeptrisXslt z = compile_sheet(
        "<xsl:template match='/'><out>"
        "<xsl:value-of select='my:double-it(1)'/>"
        "</out></xsl:template>");
    ASSERT_NE(z, nullptr);
    ASSERT_EQ(leptris_xslt_register_function(z, EXT, "double-it", 1, 1,
                                             cb_double, nullptr),
              LEPTRIS_OK);
    EXPECT_EQ(apply_str(z, "<r/>"), "<out>2</out>");
    ASSERT_EQ(leptris_xslt_unregister_function(z, EXT, "double-it"),
              LEPTRIS_OK);
    EXPECT_EQ(apply_str(z, "<r/>"), "(null)");
    leptris_xslt_free(z);
}

TEST(XsltExtFunctions, FunctionAvailableAndReplace) {
    LeptrisXslt x = compile_sheet(
        "<xsl:template match='/'><out>"
        "<xsl:value-of select=\"function-available('my:double-it')\"/>|"
        "<xsl:value-of select='my:double-it(4)'/>"
        "</out></xsl:template>");
    ASSERT_NE(x, nullptr);
    EXPECT_EQ(apply_str(x, "<r/>"), "(null)");
    ASSERT_EQ(leptris_xslt_register_function(x, EXT, "double-it", 1, 1,
                                             cb_double, nullptr),
              LEPTRIS_OK);
    EXPECT_EQ(apply_str(x, "<r/>"), "<out>true|8</out>");
    /* Re-registration replaces the handler for the same QName. */
    ASSERT_EQ(leptris_xslt_register_function(x, EXT, "double-it", 1, 1,
                                             cb_ud_prefix, (void*)"R"),
              LEPTRIS_OK);
    EXPECT_EQ(apply_str(x, "<r/>"), "<out>true|R:4</out>");
    leptris_xslt_free(x);
}

TEST(XsltExtFunctions, TwoStylesheetsIsolated) {
    LeptrisXslt a = compile_sheet(
        "<xsl:template match='/'><out><xsl:value-of "
        "select=\"my:tag('x')\"/></out></xsl:template>");
    LeptrisXslt b = compile_sheet(
        "<xsl:template match='/'><out><xsl:value-of "
        "select=\"my:tag('x')\"/></out></xsl:template>");
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);
    ASSERT_EQ(leptris_xslt_register_function(a, EXT, "tag", 1, 1,
                                             cb_ud_prefix, (void*)"A"),
              LEPTRIS_OK);
    ASSERT_EQ(leptris_xslt_register_function(b, EXT, "tag", 1, 1,
                                             cb_ud_prefix, (void*)"B"),
              LEPTRIS_OK);
    EXPECT_EQ(apply_str(a, "<r/>"), "<out>A:x</out>");
    EXPECT_EQ(apply_str(b, "<r/>"), "<out>B:x</out>");
    EXPECT_EQ(apply_str(a, "<r/>"), "<out>A:x</out>");
    /* The registration is invisible to plain XPath on the document. */
    {
        LeptrisDocument d = parse_xml("<r/>");
        LeptrisXPathResult r = leptris_xpath_eval(
            d, leptris_document_root(d), "my:tag('x')");
        EXPECT_EQ(r, nullptr);
        leptris_xpath_result_free(r);
        leptris_document_free(d);
    }
    leptris_xslt_free(a);
    leptris_xslt_free(b);
}

TEST(XsltExtFunctions, NoNamespaceFunction) {
    std::string sheet = std::string("<xsl:stylesheet ") + KXSL +
        " version='1.0'><xsl:template match='/'><out>"
        "<xsl:value-of select='hostinc(5)'/>"
        "</out></xsl:template></xsl:stylesheet>";
    LeptrisXslt x = leptris_xslt_parse(sheet.c_str(), sheet.size());
    ASSERT_NE(x, nullptr);
    ASSERT_EQ(leptris_xslt_register_function(x, NULL, "hostinc", 1, 1,
                                             cb_double, nullptr),
              LEPTRIS_OK);
    EXPECT_EQ(apply_str(x, "<r/>"), "<out>10</out>");
    ASSERT_EQ(leptris_xslt_unregister_function(x, "", "hostinc"), LEPTRIS_OK);
    leptris_xslt_free(x);
}

TEST(XsltExtFunctions, PerTransformStateAndHooks) {
    g_free_state_calls = 0;
    g_free_ud_calls = 0;
    LeptrisXslt x = compile_sheet(
        "<xsl:template match='/'><out>"
        "<xsl:for-each select='//item'>"
        "<xsl:value-of select='my:tick()'/>"
        "</xsl:for-each>"
        "</out></xsl:template>");
    ASSERT_NE(x, nullptr);
    LeptrisXsltFnHooks hooks = {0};
    hooks.struct_size = sizeof(hooks);
    hooks.free_user_data = free_ud_counter;
    hooks.init_state = state_init_counter;
    hooks.free_state = state_free_counter;
    /* user_data = 0 -> each apply's state starts at 0 and the counter
     * yields 1,2,3 per item, independently per apply. */
    ASSERT_EQ(leptris_xslt_register_function_ex(
                  x, EXT, "tick", 0, 0, cb_tick, (void*)(intptr_t)0, &hooks),
              LEPTRIS_OK);
    EXPECT_EQ(apply_str(x, "<r><item>a</item><item>b</item><item>c</item></r>"),
              "<out>123</out>");
    EXPECT_EQ(apply_str(x, "<r><item>a</item><item>b</item><item>c</item></r>"),
              "<out>123</out>");
    EXPECT_EQ(g_free_state_calls.load(), 2);
    EXPECT_EQ(g_free_ud_calls.load(), 0);
    /* Unregister runs free_user_data exactly once. */
    ASSERT_EQ(leptris_xslt_unregister_function(x, EXT, "tick"), LEPTRIS_OK);
    EXPECT_EQ(g_free_ud_calls.load(), 1);
    leptris_xslt_free(x);
}

TEST(XsltExtFunctions, DefaultStateIsUserData) {
    g_free_ud_calls = 0;
    LeptrisXslt x = compile_sheet(
        "<xsl:template match='/'><out><xsl:value-of "
        "select=\"my:tag('q')\"/></out></xsl:template>");
    ASSERT_NE(x, nullptr);
    LeptrisXsltFnHooks hooks = {0};
    hooks.struct_size = sizeof(hooks);
    hooks.free_user_data = free_ud_counter;
    ASSERT_EQ(leptris_xslt_register_function_ex(
                  x, EXT, "tag", 1, 1, cb_ud_prefix, (void*)"U", &hooks),
              LEPTRIS_OK);
    EXPECT_EQ(apply_str(x, "<r/>"), "<out>U:q</out>");
    /* leptris_xslt_free runs the ownership hook. */
    leptris_xslt_free(x);
    EXPECT_EQ(g_free_ud_calls.load(), 1);
}

TEST(XsltExtFunctions, ConcurrentTransformsIsolatedState) {
    g_free_state_calls = 0;
    LeptrisXslt x = compile_sheet(
        "<xsl:template match='/'><out>"
        "<xsl:for-each select='//item'>"
        "<xsl:value-of select='my:tick()'/>"
        "</xsl:for-each>"
        "</out></xsl:template>");
    ASSERT_NE(x, nullptr);
    LeptrisXsltFnHooks hooks = {0};
    hooks.struct_size = sizeof(hooks);
    hooks.init_state = state_init_counter;
    hooks.free_state = state_free_counter;
    ASSERT_EQ(leptris_xslt_register_function_ex(
                  x, EXT, "tick", 0, 0, cb_tick, (void*)(intptr_t)0, &hooks),
              LEPTRIS_OK);
    const char* xml = "<r><item>a</item><item>b</item><item>c</item>"
                      "<item>d</item><item>e</item></r>";
    std::atomic<int> failures(0);
    std::vector<std::thread> threads;
    for (int t = 0; t < 6; t++) {
        threads.emplace_back([&]() {
            for (int i = 0; i < 10; i++) {
                std::string out = apply_str(x, xml);
                if (out != "<out>12345</out>") failures++;
            }
            leptris_thread_cleanup();
        });
    }
    for (auto& th : threads) th.join();
    EXPECT_EQ(failures.load(), 0);
    EXPECT_EQ(g_free_state_calls.load(), 60);
    leptris_xslt_free(x);
}

}  // namespace
