/* test_xquery.cpp — XQuery 1.0 core (TODO.xslt-full/11, #684-A).
 *
 * Ground truth: Saxon-HE 12.7 net.sf.saxon.Query probes
 * (/tmp/probe9/xq/{t1,t2,t3}.xq). The engine reuses the XPath
 * evaluator (SSOT): FLWOR results are the synthetic-text sequence
 * the XPath 2.0+ forms established. */
#include "leptris.h"
#include "leptris/xquery/xquery.h"
#include <gtest/gtest.h>
#include <string.h>

/* carrier-by-pointer (fold-left-009/016): synth members may carry a
 * node pointer — decode for markup rendering. */
#include "../../src/leptris/xpath/xpath_carrier.h"

namespace {

const char* kBooks =
    "<books><book price='12'><title>AA</title></book>"
    "<book price='5'><title>BB</title></book>"
    "<book price='20'><title>CC</title></book></books>";

std::string seq_string(LeptrisDocument doc, const char* query) {
    LeptrisXQuery xq = leptris_xquery_parse(query, strlen(query));
    if (!xq) return "(parse-failed)";
    LeptrisXPathResult r = leptris_xquery_eval(xq, doc, NULL);
    if (!r) { leptris_xquery_free(xq); return "(eval-failed)"; }
    std::string out;
    if (leptris_xpath_result_type(r) == LEPTRIS_XPATH_NODESET) {
        /* FLWOR sequences join space-separated (value-of rule).
         * #181: materialized ctor ELEMENT members render as their
         * serialized markup (the QT3 assert-xml contract); other
         * members keep their string value. */
        size_t n = leptris_xpath_result_count(r);
        for (size_t i = 0; i < n; i++) {
            if (i) out += ' ';
            LeptrisElement el = leptris_xpath_result_get(r, i);
            if (!el) {
                const char* raw =
                    leptris_xpath_result_node_value(r, i);
                if (raw && (unsigned char)raw[0] == 0x03 &&
                    raw[1] == 'P')
                    el = (LeptrisElement)xpath_carrier_node_of(raw);
            }
            if (el) {
                char* s = leptris_element_serialize(el, NULL);
                if (s) { out += s; leptris_free_string(s); }
                continue;
            }
            const char* v = leptris_xpath_result_node_value(r, i);
            out += v ? v : "";
        }
    } else {
        char* s = leptris_xpath_result_string(r);
        out = s ? s : "";
        leptris_free_string(s);
    }
    leptris_xpath_result_free(r);
    leptris_xquery_free(xq);
    return out;
}

}  // namespace

// #181: element constructors yield REAL nodes — stable identity
// across references, fold callbacks, and axis steps (the
// fold-left-009/016 lever; ctors were serialized TEXT before).
TEST(XQueryNodeCtor, CtorSequenceHasStableIdentity) {
    LeptrisDocument doc;
    LeptrisStatus st = LEPTRIS_OK;
    doc = leptris_parse_string(kBooks, strlen(kBooks), &st);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(seq_string(doc,
        "let $n := (<a/>, <b/>) "
        "return count($n[. intersect $n[1]])"), "1");
    leptris_document_free(doc);
}

/* REMAINDER (task #181 follow-ups, in priority order):
 * 1. LET-PREDICATE STABILITY: $nodes[1] re-evaluates the ctor per
 *    reference — each indexing is a NEW node, so identity-based
 *    dedup over let-bound ctor sequences is impossible until the
 *    let binding is evaluated once (var cache seam).
 * 2. TYPED PARAMS: function($f as node()*, ...) closures take a
 *    string argv path that loses member identity (xq_fn_thunk).
 * 3. DESCENDANT AXIS: $h//p from a var-bound ctor node misses
 *    (descendant-or-self over materialized nodes). */

/* KNOWN REMAINDER (task #181 follow-up): user-function arguments
 * ride the string argv channel (xq_fn_thunk); a node sequence
 * bound through `declare function local:d($s as node()*)`
 * collapses. Pointer-carrying argv was probed and falsified
 * (P-ref UAF); the channel needs a node-identity encoding. */

TEST(XQueryNodeCtor, CtorNodeTakesAxisSteps) {
    LeptrisDocument doc;
    LeptrisStatus st = LEPTRIS_OK;
    doc = leptris_parse_string(kBooks, strlen(kBooks), &st);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(seq_string(doc,
        "count(<x><b/><b/></x>/b)"), "2");
    leptris_document_free(doc);
}

TEST(XQueryNodeCtor, DistinctCtorOccurrencesAreDistinctNodes) {
    LeptrisDocument doc;
    LeptrisStatus st = LEPTRIS_OK;
    doc = leptris_parse_string(kBooks, strlen(kBooks), &st);
    ASSERT_NE(doc, nullptr);
    /* Two occurrences are two nodes; the same reference is itself. */
    EXPECT_EQ(seq_string(doc,
        "let $n := (<a/>, <b/>) "
        "return ($n[1] is $n[1], $n[1] is $n[2])"), "true false");
    leptris_document_free(doc);
}

TEST(XQueryCore, PlainExpressionIsXPath) {
    LeptrisDocument doc = leptris_parse_string(kBooks, strlen(kBooks),
                                               nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(seq_string(doc, "1 + 2"), "3");
    EXPECT_EQ(seq_string(doc, "count(//book)"), "3");
    leptris_document_free(doc);
}

TEST(XQueryCore, PrologVariableAndFlwor) {
    /* Saxon: "Hello 4 Hello 9" */
    LeptrisDocument doc = leptris_parse_string(kBooks, strlen(kBooks),
                                               nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(seq_string(doc,
        "declare variable $greeting := \"Hello\";\n"
        "for $i in (1, 2, 3)\n"
        "let $square := $i * $i\n"
        "where $i > 1\n"
        "return concat($greeting, \" \", $square)"),
        "Hello 4 Hello 9");
    leptris_document_free(doc);
}

TEST(XQueryCore, BareFlworInitializer) {
    /* A binding expression may itself start a FLWOR without
     * parentheses; the OUTER clause words (let/order by/where/
     * return) must still terminate the inner scan. Regression
     * shape from QT3 K2-OrderbyExprWithout. */
    LeptrisDocument doc = leptris_parse_string("<r/>", 4, nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(seq_string(doc,
        "let $x := for $i in (1,2) return $i * 10 return $x"),
        "10 20");
    EXPECT_EQ(seq_string(doc,
        "for $a in (1, 4, 2) let $i := (1, 3, 2) "
        "order by $a return $i"),
        "1 3 2 1 3 2 1 3 2");
    EXPECT_EQ(seq_string(doc,
        "for $i in (1, 2, 3) let $s := $i * $i "
        "where $i > 1 return $s"),
        "4 9");
    leptris_document_free(doc);
}

TEST(XQueryCore, TypedAtomDistinctFamilies) {
    /* cbcl-distinct-values-002 semantics (Saxon-verified): typed
     * atoms dedup only within comparable families. Same-spelling
     * pairs of DIFFERENT families stay distinct; untyped merges
     * with the string family; numerics collapse by value. */
    LeptrisDocument doc = leptris_parse_string("<r/>", 4, nullptr);
    ASSERT_NE(doc, nullptr);
    /* gMonth vs untypedAtomic, same spelling: BOTH kept */
    EXPECT_EQ(seq_string(doc,
        "distinct-values((xs:gMonth('--06'), "
        "'--06' cast as xs:untypedAtomic))"),
        "--06 --06");
    /* hexBinary vs untypedAtomic, same spelling: BOTH kept */
    EXPECT_EQ(seq_string(doc,
        "distinct-values((xs:hexBinary('FF00'), "
        "'FF00' cast as xs:untypedAtomic))"),
        "FF00 FF00");
    /* float/double/decimal same value: float kept, double kept,
     * decimal merges (float32-exact promotion) */
    EXPECT_EQ(seq_string(doc,
        "distinct-values((xs:float(3.141), xs:double(3.141), "
        "xs:decimal(3.141)))"),
        "3.141 3.141");
    /* numeric NaN dedups with numeric NaN; untyped 'NaN' stays */
    EXPECT_EQ(seq_string(doc,
        "distinct-values((xs:float('NaN'), xs:double('NaN'), "
        "'NaN' cast as xs:untypedAtomic))"),
        "NaN NaN");
    /* identical typed atoms dedup within their family */
    EXPECT_EQ(seq_string(doc,
        "distinct-values((xs:gYear('2008'), xs:gYear('2008')))"),
        "2008");
    /* same family same spelling via time normalization */
    EXPECT_EQ(seq_string(doc,
        "distinct-values((xs:time('12:00:00'), "
        "xs:time('12:00:00')))"),
        "12:00:00");
    leptris_document_free(doc);
}

TEST(XQueryCore, FloatSpellingSurvivesNumericFunctions) {
    /* The typed-atom float tag must ride function results: the
     * value prints at float precision, not the widened double
     * (the fn-*-flt1args QT3 battery). */
    LeptrisDocument doc = leptris_parse_string("<r/>", 4, nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(seq_string(doc, "round(xs:float(\"3.4028235E38\"))"),
              "3.4028235E38");
    EXPECT_EQ(seq_string(doc, "fn:abs(xs:float(\"-3.4028235E38\"))"),
              "3.4028235E38");
    EXPECT_EQ(seq_string(doc, "fn:avg((xs:float(\"3.4028235E38\")))"),
              "3.4028235E38");
    EXPECT_EQ(seq_string(doc,
                         "fn:max((xs:float(\"3.4028235E38\"),"
                         " xs:float(\"1\")))"),
              "3.4028235E38");
    EXPECT_EQ(seq_string(doc, "fn:sum((xs:float(\"3.4028235E38\")))"),
              "3.4028235E38");
    EXPECT_EQ(seq_string(doc,
              "round-half-to-even(xs:float(\"3.4028235E38\"))"),
              "3.4028235E38");
    leptris_document_free(doc);
}

TEST(XQueryCore, SumOfIntegersIsExact) {
    /* int64 accumulation: the double carrier loses the 2^53+
     * digits of integer sums (fn-sumintg2args/lng2args). */
    LeptrisDocument doc = leptris_parse_string("<r/>", 4, nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(seq_string(doc,
        "fn:sum((xs:integer(\"830993497117024304\"),"
        "xs:integer(\"-999999999999999999\")))"),
        "-169006502882975695");
    EXPECT_EQ(seq_string(doc,
        "fn:sum((xs:long(\"-47175562203048468\"),"
        "xs:long(\"-45058158165499290\")))"),
        "-92233720368547758");
    leptris_document_free(doc);
}

TEST(XQueryCore, CarrierBooleansAreFalsyThroughFunctionParams) {
    /* A false() bound as a function parameter rides a synthetic
     * \x03B carrier; `and`/`if` must read its EBV, not string
     * truthiness (fold-left-004 family). */
    LeptrisDocument doc = leptris_parse_string("<r/>", 4, nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(seq_string(doc,
        "declare function local:g($a) { if ($a) then 1 else 2 };"
        " local:g(false())"), "2");
    EXPECT_EQ(seq_string(doc,
        "declare function local:g($a) { if ($a) then 1 else 2 };"
        " local:g(true())"), "1");
    EXPECT_EQ(seq_string(doc,
        "fold-left((true(), false(), false()), false(),"
        " function($a, $b) { $a and $b })"), "false");
    EXPECT_EQ(seq_string(doc,
        "fold-left((true(), true()), true(),"
        " function($a, $b) { $a and $b })"), "true");
    EXPECT_EQ(seq_string(doc,
        "fold-left((true(), true()), false(),"
        " function($a, $b) { $a and $b })"), "false");
    leptris_document_free(doc);
}

TEST(XQueryCore, AbsEmptyAndDurationAggregates) {
    LeptrisDocument doc = leptris_parse_string("<r/>", 4, nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(seq_string(doc, "empty(fn:abs(()))"), "true");
    EXPECT_EQ(seq_string(doc, "abs(()) instance of xs:integer"), "false");
    EXPECT_EQ(seq_string(doc, "fn:sum((), xs:dayTimeDuration(\"PT0S\"))"),
              "PT0S");
    EXPECT_EQ(seq_string(doc,
        "avg(for $x in 1 to 10 return"
        " xs:dayTimeDuration(concat(\"PT\", $x, \"H\")))"),
              "PT5H30M");
    leptris_document_free(doc);
}

/* fold-left-009/016: node IDENTITY survives the HOF callback
 * carrier — $foundSoFar intersect $this dedups by node, not by
 * serialized form, and the fold RESULT is the real node so path
 * steps and text() resolve on it (the \x03P pointer carrier). */
TEST(XQueryCore, FoldLeftCarriesNodeIdentity) {
    LeptrisDocument doc = leptris_parse_string("<r/>", 4, nullptr);
    ASSERT_NE(doc, nullptr);
    /* Distinct literal ctors are DISTINCT nodes (one evaluation per
     * occurrence) — the fold keeps all six, first-occurrence order. */
    EXPECT_EQ(seq_string(doc,
        "fold-left((<a/>, <b/>, <c/>, <d/>, <a/>, <b/>), (), "
        "function($f, $t){ if ($f intersect $t) then $f "
        "else ($f, $t) })/local-name()"),
        "a b c d a b");
    /* The declared-function shape of fold-left-009: distinct
     * -nodes-stable over a permutation, first-occurrence order. */
    EXPECT_EQ(seq_string(doc,
        "declare function local:dns($seq as node()*) { "
        "fold-left($seq, (), function($f as node()*, "
        "$t as node()) as node()* { "
        "if ($f intersect $t) then $f else ($f, $t) }) }; "
        "let $n := (<a/>, <b/>, <c/>, <d/>, <e/>, <f/>) "
        "let $p := ($n[1], $n[2], $n[4], $n[1], $n[2], "
        "$n[3], $n[2], $n[1]) "
        "return local:dns($p)/local-name()"),
        "a b d c");
    leptris_document_free(doc);
}

/* fold-left-016: the interpreter narrows the context through id
 * then class selectors; only the nested <p> matches both, so
 * $result/text() is its text — the Goodbye <p> sits outside the
 * narrowed node. */
TEST(XQueryCore, FoldLeftDynamicSelection) {
    LeptrisDocument doc = leptris_parse_string("<r/>", 4, nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(seq_string(doc,
        "let $html := <html><body><div id=\"main\">"
        "<p class=\"para\">Hello World!</p></div>"
        "<p class=\"para\">Goodbye!</p></body></html> "
        "let $css := <selectors><id>main</id>"
        "<class>para</class></selectors>/* "
        "let $interp := function($ctx, $sel) { "
        "typeswitch($sel) "
        "case $a as element(id) return $ctx//*[@id = $a/text()] "
        "case $a as element(class) "
        "return $ctx//*[@class = $a/text()] "
        "default return () } "
        "return fold-left($css, $html, $interp)/text()"),
        "Hello World!");
    leptris_document_free(doc);
}

TEST(XQueryCore, DeclaredFoldRecursionAndCarriers) {
    /* The spec'd fold via a DECLARED recursive function: the
     * function-test parameter type must parse (its commas broke
     * the parameter list), sequence arguments ride the member
     * carrier through tail(), and the shared param names of a
     * recursive closure must RESTORE the outer frame's bindings
     * (fold-left/right-101..104). */
    LeptrisDocument doc = leptris_parse_string("<r/>", 4, nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(seq_string(doc,
        "declare function local:fold-left("
        "$seq as item()*, $zero as item()*, "
        "$f as function(item()*, item()) as item()*) "
        "as item()* { "
        "if (empty($seq)) then $zero "
        "else local:fold-left(tail($seq), "
        "$f($zero, head($seq)), $f) };"
        "local:fold-left(1 to 5, 0, function($a,$b){$a+$b})"),
        "15");
    EXPECT_EQ(seq_string(doc,
        "declare function local:fold-right("
        "$seq as item()*, $zero as item()*, "
        "$f as function(item(), item()*) as item()*) "
        "as item()* { "
        "if (empty($seq)) then $zero "
        "else $f(head($seq), "
        "local:fold-right(tail($seq), $zero, $f)) };"
        "local:fold-right(1 to 5, 0, function($a,$b){$a+$b})"),
        "15");
    /* The boolean accumulator keeps falsiness through the
     * recursion (mark carriers survive the var round-trip). */
    EXPECT_EQ(seq_string(doc,
        "declare function local:fl($seq, $zero, $f) { "
        "if (empty($seq)) then $zero "
        "else local:fl(tail($seq), $f($zero, head($seq)), $f) };"
        "local:fl((true(), false(), false()), false(), "
        "function($a,$b){$a and $b})"),
        "false");
    /* Empty-sequence zero: empty($acc) must see the empty
     * sequence, not one empty item (fold-left-019). */
    EXPECT_EQ(seq_string(doc,
        "fold-left((13, 14, 9, 6), (), function($a, $b){ "
        "if(empty($a)) then $b else ($a + $b) div 2 })"),
        "8.625");
    /* Inline function literals accept `as TYPE` on params and the
     * return (fold-left-009's shape). */
    EXPECT_EQ(seq_string(doc,
        "let $f := function($a as node()*, $b as node()) as node()* "
        "{ ($a, $b) } return count($f((<x/>, <y/>), <z/>))"),
        "3");
    /* The million-item range fold admits full ranges
     * (fold-left-020). */
    EXPECT_EQ(seq_string(doc,
        "fold-left(1 to 1000000, 0, function($a, $b){ $a + 1})"),
        "1000000");
}

TEST(XQueryCore, InstanceOfIntegerRequiresIntegrality) {
    /* F&O: xs:integer admits only integral values; the subtype
     * hierarchy (byte <: integer) still holds (K2-ABSFunc-27..30). */
    LeptrisDocument doc = leptris_parse_string("<r/>", 4, nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(seq_string(doc, "1.1 instance of xs:integer"), "false");
    EXPECT_EQ(seq_string(doc, "1 instance of xs:integer"), "true");
    EXPECT_EQ(seq_string(doc, "fn:abs(1.1) instance of xs:integer"), "false");
    EXPECT_EQ(seq_string(doc, "fn:abs(-3) instance of xs:integer"), "true");
    EXPECT_EQ(seq_string(doc, "xs:byte(4) instance of xs:integer"), "true");
    /* XQuery literal typing (3.13.1): a '.' literal is xs:decimal
     * (K2-ABSFunc-31: fn:abs(1.1) instance of xs:decimal) — NOT
     * xs:double. */
    EXPECT_EQ(seq_string(doc, "1.1 instance of xs:double"), "false");
    EXPECT_EQ(seq_string(doc, "1.1e0 instance of xs:double"), "true");
    EXPECT_EQ(seq_string(doc, "1.5 instance of xs:decimal"), "true");
    leptris_document_free(doc);
}

TEST(XQueryCore, AvgEdgeShapes) {
    LeptrisDocument doc = leptris_parse_string("<r/>", 4, nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(seq_string(doc, "empty(avg(()))"), "true");
    EXPECT_EQ(seq_string(doc, "avg([1,2,3,4,5])"), "3");
    EXPECT_EQ(seq_string(doc,
        "fn:avg((xs:yearMonthDuration(\"P1Y1M\"),"
        " xs:yearMonthDuration(\"P11M\"),"
        " xs:yearMonthDuration(\"P1Y\")))"), "P1Y");
    leptris_document_free(doc);
}

TEST(XQueryCore, ArrayAtomizedAggregates) {
    LeptrisDocument doc = leptris_parse_string("<r/>", 4, nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(seq_string(doc, "avg([1,2,3,4,5])"), "3");
    EXPECT_EQ(seq_string(doc, "sum([1,2,3,4,5])"), "15");
    EXPECT_EQ(seq_string(doc, "min([3,1,2])"), "1");
    EXPECT_EQ(seq_string(doc, "max([1,5,3])"), "5");
    /* item()-typed args do NOT atomize: an array is one item */
    EXPECT_EQ(seq_string(doc, "count([1,2,3])"), "1");
    leptris_document_free(doc);
}

TEST(XQueryCore, MinMaxNaNCoercion) {
    LeptrisDocument doc = leptris_parse_string("<r/>", 4, nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(seq_string(doc, "string(max((1, xs:double(\"NaN\"))))"),
              "NaN");
    EXPECT_EQ(seq_string(doc, "string(max((3, xs:float(\"NaN\"))))"),
              "NaN");
    EXPECT_EQ(seq_string(doc,
        "string(max((xs:float(-3), xs:untypedAtomic(\"3\"),"
        " xs:double(\"NaN\"))))"), "NaN");
    EXPECT_EQ(seq_string(doc, "string(min((2, xs:double(\"NaN\"))))"),
              "NaN");
    leptris_document_free(doc);
}

TEST(XQueryCore, MinMaxDurationTyping) {
    LeptrisDocument doc = leptris_parse_string("<r/>", 4, nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(seq_string(doc,
        "max((xs:yearMonthDuration(\"P1Y\"),"
        " xs:yearMonthDuration(\"P1M\")))"
        " instance of xs:yearMonthDuration"), "true");
    EXPECT_EQ(seq_string(doc,
        "max(for $x in 1 to 10 return"
        " xs:yearMonthDuration(concat(\"P\",$x,\"M\")))"), "P10M");
    EXPECT_EQ(seq_string(doc,
        "min(for $x in 1 to 10 return"
        " xs:yearMonthDuration(concat(\"P\",$x,\"M\")))"), "P1M");
    EXPECT_EQ(seq_string(doc,
        "max((xs:dayTimeDuration(\"P1D\"),"
        " xs:dayTimeDuration(\"PT2H\"))) instance of xs:dayTimeDuration"),
        "true");
    EXPECT_EQ(seq_string(doc,
        "min((xs:dayTimeDuration(\"P1D\"),"
        " xs:dayTimeDuration(\"PT2H\"))) instance of xs:dayTimeDuration"),
        "true");
    EXPECT_EQ(seq_string(doc,
        "avg((xs:dayTimeDuration(\"P1D\"),"
        " xs:dayTimeDuration(\"PT2H\"))) instance of xs:dayTimeDuration"),
        "true");
    EXPECT_EQ(seq_string(doc,
        "avg((xs:yearMonthDuration(\"P1Y\"),"
        " xs:yearMonthDuration(\"P1M\"))) instance of xs:yearMonthDuration"),
        "true");
    leptris_document_free(doc);
}

TEST(XQueryCore, MinMaxBooleans) {
    LeptrisDocument doc = leptris_parse_string("<r/>", 4, nullptr);
    ASSERT_NE(doc, nullptr);
    /* the result is a BOOLEAN: assert-false EBVs it, and a string
     * "false" would EBV truthy (cbcl-max-001) */
    EXPECT_EQ(seq_string(doc,
        "max((false(), false(), false())) instance of xs:boolean"),
        "true");
    EXPECT_EQ(seq_string(doc, "max((false(), false(), false()))"),
              "false");
    EXPECT_EQ(seq_string(doc, "max((true(), false()))"), "true");
    EXPECT_EQ(seq_string(doc, "min((true(), false(), true()))"), "false");
    EXPECT_EQ(seq_string(doc, "min((true(), true()))"), "true");
    leptris_document_free(doc);
}

TEST(XQueryCore, SumZeroAndDurations) {
    LeptrisDocument doc = leptris_parse_string("<r/>", 4, nullptr);
    ASSERT_NE(doc, nullptr);
    /* fn:sum#2: the zero is the EMPTY-sequence answer only, never
     * an addend (fn-sum-12) */
    EXPECT_EQ(seq_string(doc, "sum((1 to 3), 17)"), "6");
    EXPECT_EQ(seq_string(doc, "sum((), 17)"), "17");
    /* an empty zero leaves the empty result empty (K-SeqSUMFunc-5) */
    EXPECT_EQ(seq_string(doc, "empty(sum((), ()))"), "true");
    EXPECT_EQ(seq_string(doc,
        "sum(for $x in 1 to 10 return"
        " xs:yearMonthDuration(concat(\"P\",$x,\"M\")))"), "P4Y7M");
    EXPECT_EQ(seq_string(doc,
        "sum(for $x in 1 to 10 return"
        " xs:dayTimeDuration(concat(\"PT\",$x,\"H\")))"), "P2DT7H");
    EXPECT_EQ(seq_string(doc,
        "sum((xs:yearMonthDuration(\"P20Y\"),"
        " xs:yearMonthDuration(\"P10M\")))"
        " eq xs:yearMonthDuration(\"P250M\")"), "true");
    leptris_document_free(doc);
}

TEST(XQueryCore, OrderByDescending) {
    LeptrisDocument doc = leptris_parse_string(kBooks, strlen(kBooks),
                                               nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(seq_string(doc,
        "for $n in 1 to 3 "
        "order by $n descending "
        "return $n * 2"),
        "6 4 2");
    leptris_document_free(doc);
}

TEST(XQueryCore, NodeTuplesWithWhere) {
    /* Saxon: "AA CC" — tuple variables carry nodes; paths in the
     * return clause navigate from them. */
    LeptrisDocument doc = leptris_parse_string(kBooks, strlen(kBooks),
                                               nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(seq_string(doc,
        "for $b in //book "
        "where $b/@price > 10 "
        "return string($b/title)"),
        "AA CC");
    leptris_document_free(doc);
}

TEST(XQueryCore, DeclareFunctionLocal) {
    LeptrisDocument doc = leptris_parse_string(kBooks, strlen(kBooks),
                                               nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(seq_string(doc,
        "declare function local:twice($x) { $x * 2 };\n"
        "for $i in 1 to 2 return local:twice($i)"),
        "2 4");
    leptris_document_free(doc);
}

TEST(XQueryCore, DeclareNamespaceAndStableOrderBy) {
    /* Multiple keys, mixed direction; stability on ties. */
    LeptrisDocument doc = leptris_parse_string(
        "<r><i g='1' v='b'>1</i><i g='2' v='a'>2</i>"
        "<i g='1' v='a'>3</i></r>", strlen("<r><i g='1' v='b'>1</i>"
        "<i g='2' v='a'>2</i><i g='1' v='a'>3</i></r>"), nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(seq_string(doc,
        "declare namespace p = \"http://example.com/p\";\n"
        "declare variable $p:weight := 0;\n"
        "for $i in //i "
        "order by $i/@g, $i/@v descending "
        "return $i + $p:weight"),
        "1 3 2");
    leptris_document_free(doc);
}

TEST(XQueryCore, RejectsUnsupportedProlog) {
    LeptrisDocument doc = leptris_parse_string(kBooks, strlen(kBooks),
                                               nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(seq_string(doc,
        "import module namespace m = 'http://m'; 1"),
        "(parse-failed)");
    leptris_document_free(doc);
}

TEST(XQueryCore, NullArgumentsRejected) {
    EXPECT_EQ(leptris_xquery_parse(NULL, 0), nullptr);
    LeptrisDocument doc = leptris_parse_string(kBooks, strlen(kBooks),
                                               nullptr);
    ASSERT_NE(doc, nullptr);
    LeptrisXQuery xq = leptris_xquery_parse("1", 1);
    ASSERT_NE(xq, nullptr);
    EXPECT_EQ(leptris_xquery_eval(NULL, doc, NULL), nullptr);
    EXPECT_EQ(leptris_xquery_eval(xq, NULL, NULL), nullptr);
    leptris_xquery_free(xq);
    leptris_document_free(doc);
}

TEST(XQueryCore, DocAndComputedConstructors) {
    /* Saxon t5: doc() + where + order by descending + computed
     * element/attribute/text constructors. */
    LeptrisDocument doc = leptris_parse_string(kBooks, strlen(kBooks),
                                               nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(seq_string(doc,
        "for $b in doc(\"" LEPTRIS_XQUERY_FIXTURE_DIR
        "/books.xml\")//book "
        "where $b/@price > 10 "
        "order by $b/@price descending "
        "return element r { attribute price { $b/@price },"
        " text { $b/title } }"),
        "<r price=\"20\">CC</r> <r price=\"12\">AA</r>");
    leptris_document_free(doc);
}

TEST(XQueryCore, NestedComputedConstructors) {
    /* Saxon t6: <items><n>1</n><n>2</n><n>3</n></items> */
    LeptrisDocument doc = leptris_parse_string(kBooks, strlen(kBooks),
                                               nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(seq_string(doc,
        "element items { for $n in 1 to 3"
        " return element n { $n } }"),
        "<items><n>1</n><n>2</n><n>3</n></items>");
    leptris_document_free(doc);
}

TEST(XQueryCore, DirectConstructorWithTemplates) {
    /* Saxon t7: <out total="3"><x>AA</x></out> — attribute value
     * template + enclosed content expression. */
    LeptrisDocument doc = leptris_parse_string(kBooks, strlen(kBooks),
                                               nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(seq_string(doc, "<a p=\"{1 + 1}\"/>"), "<a p=\"2\"/>");
    EXPECT_EQ(seq_string(doc,
        "<out total=\"{count(//book)}\">"
        "<x>{string(//book[1]/title)}</x></out>"),
        "<out total=\"3\"><x>AA</x></out>");
    leptris_document_free(doc);
}

TEST(XQueryCore, PositionalFor) {
    /* Saxon t8: "1:a 2:b 3:c" */
    LeptrisDocument doc = leptris_parse_string(kBooks, strlen(kBooks),
                                               nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(seq_string(doc,
        "for $x at $i in ('a','b','c')"
        " return concat($i, ':', $x)"),
        "1:a 2:b 3:c");
    leptris_document_free(doc);
}

TEST(XQueryCore, DocumentConstructor) {
    /* Saxon t9: document{} materializes a NODE per iteration —
     * navigation steps into it (string-value of each <n> is the
     * loop variable; value-of joins the text values). */
    LeptrisDocument doc = leptris_parse_string(kBooks, strlen(kBooks),
                                               nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(seq_string(doc,
        "for $v in (1,2) return string(document { element n { $v } }/n)"),
        "1 2");
    EXPECT_EQ(seq_string(doc,
        "count(for $v in (1,2) return document { element n { $v } })"),
        "2");
    leptris_document_free(doc);
}

TEST(XQueryCore, TryCatch) {
    /* #692's silent-wrong case: try/catch must catch dynamic errors
     * and run the matching handler (Saxon t11/t15/t16). */
    LeptrisDocument doc = leptris_parse_string(kBooks, strlen(kBooks),
                                               nullptr);
    ASSERT_NE(doc, nullptr);
    /* No error: the try body's value passes through. */
    EXPECT_EQ(seq_string(doc,
        "try { 1 + count((1,2)) } catch * { -1 }"),
        "3");
    /* Dynamic error: catch * runs; $err:description carries the
     * diagnostic. */
    EXPECT_EQ(seq_string(doc,
        "try { doc('no-such-file-xyz.xml') } catch * {"
        " 'caught:' || contains($err:description, 'doc') }"),
        "caught:true");
    /* Named tests do not match (no code model yet): the error
     * propagates as an evaluation failure. */
    EXPECT_EQ(seq_string(doc,
        "try { doc('no-such-file-xyz.xml') }"
        " catch err:XPST0008 { 'undef' }"),
        "(eval-failed)");
    leptris_document_free(doc);
}

TEST(XQueryCore, GroupBy) {
    /* Saxon g1-g3: groups in first-appearance order; the for var
     * is rebound to the group's items as a sequence. */
    LeptrisDocument doc = leptris_parse_string(
        "<r><book cat='a'/><book cat='b'/><book cat='a'/>"
        "<book cat='c'/><book cat='b'/></r>", 82, nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(seq_string(doc,
        "for $b in //book group by $cat := $b/@cat"
        " return element g { attribute c { $cat },"
        " attribute n { count($b) } }"),
        "<g c=\"a\" n=\"2\"/> <g c=\"b\" n=\"2\"/> <g c=\"c\" n=\"1\"/>");
    /* group by + order by: the sort sees the grouped state. */
    EXPECT_EQ(seq_string(doc,
        "for $b in //book group by $cat := $b/@cat"
        " order by count($b) descending"
        " return $cat || ':' || count($b)"),
        "a:2 b:2 c:1");
    EXPECT_EQ(seq_string(doc,
        "for $x in ('a','b','a') group by $k := $x"
        " return concat($k, ':', count($x))"),
        "a:2 b:1");
    leptris_document_free(doc);
}

TEST(XQueryCore, Issue790GrammarGaps) {
    /* #790: constructor-as-return, FLWOR-with-where/at inside a
     * function argument, cast lexical errors reachable by catch. */
    LeptrisDocument doc = leptris_parse_string(
        "<r><item><name>a</name></item><item><name>b</name></item>"
        "<item><name>c</name></item></r>", 88, nullptr);
    ASSERT_NE(doc, nullptr);
    /* 1. Constructor as the return clause (Saxon t20). */
    EXPECT_EQ(seq_string(doc,
        "for $i in //item return <v>{$i/name/text()}</v>"),
        "<v>a</v> <v>b</v> <v>c</v>");
    /* 2. where / at inside a function-argument FLWOR (Saxon t21). */
    EXPECT_EQ(seq_string(doc,
        "count(for $i in //item where number(1) > 0 return $i)"),
        "3");
    EXPECT_EQ(seq_string(doc,
        "count(for $i at $p in //item return $p)"),
        "3");
    /* 3. cast lexical error is catchable (Saxon t22). */
    EXPECT_EQ(seq_string(doc,
        "try { 'nope' cast as xs:integer } catch * { 'caught' }"),
        "caught");
    leptris_document_free(doc);
}

TEST(XQueryCore, MultiBindingClauses) {
    /* A clause binds several variables: `let $a := 1, $b := 2` /
     * `for $x in ..., $y in ...`. The binding value is an
     * ExprSingle, so the clause-level comma ends it — parenthesized
     * sequences keep their own commas (QT3 K2-ContainsFunc-1). */
    LeptrisDocument doc = leptris_parse_string("<r/>", 4, nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(seq_string(doc,
        "let $a := 1, $b := 2 return $a + $b"),
        "3");
    EXPECT_EQ(seq_string(doc,
        "let $a := (1, 2), $b := 3 return count($a) + $b"),
        "5");
    EXPECT_EQ(seq_string(doc,
        "for $x in (1,2), $y in ('a') return $x * 2"),
        "2 4");
    EXPECT_EQ(seq_string(doc,
        "let $vA := ('B STRING', string('content'))[1] treat as xs:string,"
        " $vB := ('other', string('content'))[1] treat as xs:string"
        " return contains($vA, $vB)"),
        "false");
    leptris_document_free(doc);
}

TEST(XQueryCore, LetReturnKeepsAtomicType) {
    /* A single-tuple FLWOR whose return is an atomic surfaces as
     * the atomic itself: false must stay falsy (QT3
     * K2-ContainsFunc-3 assert-false), numbers keep their type at
     * the boundary. */
    LeptrisDocument doc = leptris_parse_string("<r/>", 4, nullptr);
    ASSERT_NE(doc, nullptr);
    const char* q =
        "let $vA := ('B STRING', string('content'))[1] treat as xs:string,"
        " $vB := ('no match', string('content'))[1] treat as xs:string"
        " return contains(lower-case($vA), lower-case($vB))";
    LeptrisXQuery xq = leptris_xquery_parse(q, strlen(q));
    ASSERT_NE(xq, nullptr);
    LeptrisXPathResult r = leptris_xquery_eval(xq, doc, nullptr);
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(leptris_xpath_result_type(r), LEPTRIS_XPATH_BOOLEAN);
    EXPECT_FALSE(leptris_xpath_result_boolean(r));
    leptris_xpath_result_free(r);
    leptris_xquery_free(xq);

    const char* qn = "let $a := 2, $b := 3 return $a + $b";
    LeptrisXQuery xn = leptris_xquery_parse(qn, strlen(qn));
    ASSERT_NE(xn, nullptr);
    LeptrisXPathResult rn = leptris_xquery_eval(xn, doc, nullptr);
    ASSERT_NE(rn, nullptr);
    EXPECT_EQ(leptris_xpath_result_type(rn), LEPTRIS_XPATH_NUMBER);
    char* s = leptris_xpath_result_string(rn);
    EXPECT_STREQ(s ? s : "", "5");
    leptris_free_string(s);
    leptris_xpath_result_free(rn);
    leptris_xquery_free(xn);

    /* Multi-tuple returns stay the member list. */
    const char* qf = "for $x in (1,2) return $x * 2";
    LeptrisXQuery xf = leptris_xquery_parse(qf, strlen(qf));
    ASSERT_NE(xf, nullptr);
    LeptrisXPathResult rf = leptris_xquery_eval(xf, doc, nullptr);
    ASSERT_NE(rf, nullptr);
    EXPECT_EQ(leptris_xpath_result_type(rf), LEPTRIS_XPATH_NODESET);
    EXPECT_EQ(leptris_xpath_result_count(rf), 2u);
    leptris_xpath_result_free(rf);
    leptris_xquery_free(xf);
    leptris_document_free(doc);
}

TEST(XQueryCore, CollationArgContains) {
    /* fn:contains 3-arg form: the codepoint collation is the
     * default semantics; html-ascii-case-insensitive folds ASCII
     * only (QT3 liam-contains-004: the accented O does not fold). */
    LeptrisDocument doc = leptris_parse_string("<r/>", 4, nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(seq_string(doc,
        "contains('input', '', "
        "'http://www.w3.org/2005/xpath-functions/collation/codepoint')"),
        "true");
    EXPECT_EQ(seq_string(doc,
        "contains('iNPut', 'PU', "
        "'http://www.w3.org/2005/xpath-functions/collation/"
        "html-ascii-case-insensitive')"),
        "true");
    EXPECT_EQ(seq_string(doc,
        "contains('hôtel', 'hôt', "
        "'http://www.w3.org/2005/xpath-functions/collation/"
        "html-ascii-case-insensitive')"),
        "true");
    EXPECT_EQ(seq_string(doc,
        "contains('hôtel', 'HÔT', "
        "'http://www.w3.org/2005/xpath-functions/collation/"
        "html-ascii-case-insensitive')"),
        "false");
    EXPECT_EQ(seq_string(doc,
        "index-of((true(), false()), "
        "contains('input', 'in', "
        "'http://www.w3.org/2005/xpath-functions/collation/codepoint'))"),
        "1");
    leptris_document_free(doc);
}

TEST(XQueryCore, CollationArgStartsEndsWith) {
    /* starts-with/ends-with carry the same 3-arg collation form:
     * codepoint = default, html-ascii-case-insensitive folds ASCII
     * only, any other URI is an unknown-collation error. */
    LeptrisDocument doc = leptris_parse_string("<r/>", 4, nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(seq_string(doc,
        "starts-with('input', 'in', "
        "'http://www.w3.org/2005/xpath-functions/collation/codepoint')"),
        "true");
    EXPECT_EQ(seq_string(doc,
        "starts-with('iNPut', 'IN', "
        "'http://www.w3.org/2005/xpath-functions/collation/"
        "html-ascii-case-insensitive')"),
        "true");
    EXPECT_EQ(seq_string(doc,
        "starts-with('hôtel', 'HÔ', "
        "'http://www.w3.org/2005/xpath-functions/collation/"
        "html-ascii-case-insensitive')"),
        "false");
    EXPECT_EQ(seq_string(doc,
        "ends-with('input', 'put', "
        "'http://www.w3.org/2005/xpath-functions/collation/codepoint')"),
        "true");
    EXPECT_EQ(seq_string(doc,
        "ends-with('inPut', 'PUT', "
        "'http://www.w3.org/2005/xpath-functions/collation/"
        "html-ascii-case-insensitive')"),
        "true");
    EXPECT_EQ(seq_string(doc,
        "ends-with('hôtel', 'TEL', "
        "'http://www.w3.org/2005/xpath-functions/collation/"
        "html-ascii-case-insensitive')"),
        "true");
    EXPECT_EQ(seq_string(doc,
        "ends-with('HÔTEL', 'ôtEL', "
        "'http://www.w3.org/2005/xpath-functions/collation/"
        "html-ascii-case-insensitive')"),
        "false");
    EXPECT_EQ(seq_string(doc,
        "starts-with('a', 'a', "
        "'http://example.org/collation/unknown')"),
        "(eval-failed)");
    EXPECT_EQ(seq_string(doc,
        "ends-with('a', 'a', "
        "'http://example.org/collation/unknown')"),
        "(eval-failed)");
    leptris_document_free(doc);
}

TEST(XQueryCore, TumblingWindow) {
    /* Saxon w1: <w s="1" n="3"/><w s="4" n="3"/> */
    LeptrisDocument doc = leptris_parse_string(kBooks, strlen(kBooks),
                                               nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(seq_string(doc,
        "for tumbling window $w in (1,2,3,4,5,6)"
        " start $s at $sp when true()"
        " end $e at $ep when $ep - $sp ge 2"
        " return <w s='{$s}' n='{count($w)}'/>"),
        "<w s=\"1\" n=\"3\"/> <w s=\"4\" n=\"3\"/>");
    leptris_document_free(doc);
}

TEST(XQueryCore, SlidingWindow) {
    /* Saxon: overlapping windows over (1,2,3,4) */
    LeptrisDocument doc = leptris_parse_string(kBooks, strlen(kBooks),
                                               nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(seq_string(doc,
        "for sliding window $w in (1,2,3,4)"
        " start $s at $sp when true()"
        " end $e at $ep when $ep - $sp ge 1"
        " return string-join(for $x in $w return string($x), ',')"),
        "1,2 2,3 3,4 4");
    leptris_document_free(doc);
}

TEST(XQueryCore, Typeswitch) {
    /* Saxon ts1/ts2: per-case type dispatch with default. */
    LeptrisDocument doc = leptris_parse_string(
        "<r><item>a</item><item>b</item></r>", 35, nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(seq_string(doc,
        "for $v in (42, 'str', //item)"
        " return typeswitch ($v)"
        " case xs:integer return 'int'"
        " case xs:string return 'string'"
        " case element() return 'element'"
        " default return 'other'"),
        "int string element element");
    EXPECT_EQ(seq_string(doc,
        "typeswitch (//item[1]) case node() return 'node'"
        " default return 'no'"),
        "node");
    leptris_document_free(doc);
}

TEST(XQueryCore, NamedCatchWithErrorCode) {
    /* Saxon c1: err:FODC0002 matches a doc() failure. */
    LeptrisDocument doc = leptris_parse_string(kBooks, strlen(kBooks),
                                               nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(seq_string(doc,
        "try { doc('no-file.xml') } catch err:FODC0002 { 'FODC' }"
        " catch * { 'ANY' }"),
        "FODC");
    /* Wrong code: falls to catch *. */
    EXPECT_EQ(seq_string(doc,
        "try { doc('no-file.xml') } catch err:XPST0008 { 'WRONG' }"
        " catch * { 'ANY' }"),
        "ANY");
    leptris_document_free(doc);
}

TEST(XQueryCore, CollectionRequiresCatalog) {
    /* Saxon: no default collection defined — a dynamic error. */
    LeptrisDocument doc = leptris_parse_string(kBooks, strlen(kBooks),
                                               nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(seq_string(doc, "try { count(collection()) }"
                              " catch err:FODC0002 { 'nocoll' }"),
        "nocoll");
    leptris_document_free(doc);
}

/* ---- #684 audit slices: XQuery 1.0 conformance gaps found by the
 * issue-checklist probe battery (all watched RED first). ---- */

TEST(XQueryCore, EmptyComputedConstructors) {
    LeptrisDocument doc = leptris_parse_string(kBooks, strlen(kBooks),
                                               nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(seq_string(doc, "element b { }"), "<b/>");
    EXPECT_EQ(seq_string(doc, "element a { element b { } }"),
              "<a><b/></a>");
    EXPECT_EQ(seq_string(doc, "attribute n { }"), "");
    EXPECT_EQ(seq_string(doc, "text { }"), "");
    EXPECT_EQ(seq_string(doc, "element b { attribute n { }, 'v' }"),
              "<b n=\"\">v</b>");
    leptris_document_free(doc);
}

TEST(XQueryCore, DocumentConstructorWithDirectContent) {
    LeptrisDocument doc = leptris_parse_string(kBooks, strlen(kBooks),
                                               nullptr);
    ASSERT_NE(doc, nullptr);
    /* Direct constructors inside computed-content braces — the
     * textual translation must recurse into ctor keyword braces,
     * not treat them as literal text. */
    /* The document ctor materializes a node: navigate into it. */
    EXPECT_EQ(seq_string(doc, "string(document { <a><b>1</b></a> }/a/b)"),
              "1");
    EXPECT_EQ(seq_string(doc, "name(document { <a><b>1</b></a> }/a)"),
              "a");
    /* Constructors in nested expression positions (function args,
     * FLWOR bodies) keep their value form. */
    EXPECT_EQ(seq_string(doc,
        "string-join((string(document { <a/> }), <b>2</b>), '|')"),
              "|2");
    leptris_document_free(doc);
}

TEST(XQueryCore, VersionDeclaration) {
    LeptrisDocument doc = leptris_parse_string(kBooks, strlen(kBooks),
                                               nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(seq_string(doc, "xquery version '1.0'; 1 + 1"), "2");
    EXPECT_EQ(seq_string(doc,
        "xquery version \"3.1\" encoding \"utf-8\"; count((1,2))"), "2");
    leptris_document_free(doc);
}

TEST(XQueryCore, PrologNamespaceBindsDirectConstructor) {
    LeptrisDocument doc = leptris_parse_string(kBooks, strlen(kBooks),
                                               nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(seq_string(doc,
        "declare namespace p='urn:p'; <p:e>v</p:e>"),
              "<p:e>v</p:e>");
    leptris_document_free(doc);
}

TEST(XQueryCore, WhereDropsFilteredItemsInArgumentPosition) {
    /* #814: the where-desugar's else-arm is `()` — an empty
     * SEQUENCE must contribute NOTHING to the FLWOR result, not an
     * empty-string member (Saxon: "2,3" / "2!"). */
    const char xml[] =
        "<r><item cat='a' v='1'>x</item>"
        "<item cat='b' v='2'>y</item><item cat='a' v='3'>z</item></r>";
    LeptrisDocument doc = leptris_parse_string(xml, strlen(xml), nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(seq_string(doc,
        "string-join(for $i in //item where $i/@v > 1"
        " return string($i/@v), ',')"),
        "2,3");
    EXPECT_EQ(seq_string(doc,
        "concat(for $i in //item where $i/@v = 2"
        " return string($i/@v), '!')"),
        "2!");
    /* Empty-string MEMBERS still count (only empty sequences drop). */
    EXPECT_EQ(seq_string(doc,
        "string-join(for $i in //item return '', ',')"),
        ",,");
    leptris_document_free(doc);
}

TEST(XQueryCore, ArrayConstructorAndChainedLookup) {
    /* #692: computed array constructor `array { ... }` (the [..]
     * form already worked) + chained map/array lookups. */
    LeptrisDocument doc = leptris_parse_string(kBooks, strlen(kBooks),
                                               nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(seq_string(doc, "array { 1, 2 }?2"), "2");
    EXPECT_EQ(seq_string(doc, "array { //book/title }?1"),
              "<title>AA</title>");
    EXPECT_EQ(seq_string(doc, "map { 'k': array { 1, 2 } }?k?2"), "2");
    EXPECT_EQ(seq_string(doc, "array:size(array { 1 to 5 })"), "5");
    leptris_document_free(doc);
}

TEST(XQueryCore, SwitchExpression) {
    /* #692: XQuery 3.0 switch — first matching case operand
     * (value equality) wins; default otherwise. */
    LeptrisDocument doc = leptris_parse_string(kBooks, strlen(kBooks),
                                               nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(seq_string(doc,
        "switch (2) case 1 return 'a' case 2 return 'b'"
        " default return 'c'"), "b");
    EXPECT_EQ(seq_string(doc,
        "switch (9) case 1 return 'a' case 2 return 'b'"
        " default return 'c'"), "c");
    EXPECT_EQ(seq_string(doc,
        "for $b in //book[1]/* "
        "return switch (name($b)) "
        "case 'title' return 'T' case 'author' return 'A' "
        "default return '?'"), "T");
    /* default arm: no case matches. */
    EXPECT_EQ(seq_string(doc,
        "switch (//book[1]/@price) case 1 return 'one'"
        " case 99 return 'ninenine' default return 'other'"), "other");
    leptris_document_free(doc);
}

TEST(XQueryCore, ParseXmlAndFragment) {
    /* #692: fn:parse-xml / parse-xml-fragment. */
    LeptrisDocument doc = leptris_parse_string(kBooks, strlen(kBooks),
                                               nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(seq_string(doc,
        "count(parse-xml('<a><b/><b/></a>')//b)"), "2");
    EXPECT_EQ(seq_string(doc,
        "string(parse-xml('<a>x</a>')/a)"), "x");
    EXPECT_EQ(seq_string(doc,
        "name(parse-xml-fragment('<p/>q')/*[1])"), "p");
    leptris_document_free(doc);
}

TEST(XQueryCore, StringConstructors) {
    /* #692 tail: XQuery 3.1 string constructors. */
    LeptrisDocument doc = leptris_parse_string(kBooks, strlen(kBooks),
                                               nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(seq_string(doc, "`price is {//book[1]/@price}!`"),
              "price is 12!");
    EXPECT_EQ(seq_string(doc, "`{{x}}`"), "{x}");
    EXPECT_EQ(seq_string(doc, "``"), "");
    EXPECT_EQ(seq_string(doc, "`plain`"), "plain");
    EXPECT_EQ(seq_string(doc, "`{1 + 1}`"), "2");
    /* literal that looks like a direct constructor stays text. */
    EXPECT_EQ(seq_string(doc, "`<a/>`"), "<a/>");
    /* embedded double quotes; a brace inside an expr string literal. */
    EXPECT_EQ(seq_string(doc, "`say \"hi\" {1}`"), "say \"hi\" 1");
    EXPECT_EQ(seq_string(doc, "`x{'a}b'}`"), "xa}b");
    /* string ctor in function-argument position. */
    EXPECT_EQ(seq_string(doc, "concat(`A`, `-`, `B`)"), "A-B");
    /* clause keyword inside literal text must not split the FLWOR scan. */
    EXPECT_EQ(seq_string(doc, "`a where b`"), "a where b");
    leptris_document_free(doc);
}

TEST(XQueryCore, ExternalVariableParams) {
    /* `declare variable $x external` + params-by-expression —
     * QT3 <param select> semantics: each value is an XPath
     * expression evaluated in an empty context; a default
     * initializer applies when no binding arrives. */
    LeptrisDocument doc = leptris_parse_string("<r/>", 4, nullptr);
    ASSERT_NE(doc, nullptr);

    const char* q =
        "declare variable $input external; contains($input, 'str')";
    LeptrisXQuery xq = leptris_xquery_parse(q, strlen(q));
    ASSERT_NE(xq, nullptr);
    const char* names[] = {"input"};
    const char* selects[] = {"'a string'"};
    LeptrisXPathResult r = leptris_xquery_eval_params(
        xq, doc, nullptr, names, selects, 1);
    ASSERT_NE(r, nullptr);
    EXPECT_TRUE(leptris_xpath_result_boolean(r));
    leptris_xpath_result_free(r);
    /* Unbound external without default: evaluation error. */
    EXPECT_EQ(leptris_xquery_eval(xq, doc, nullptr), nullptr);
    leptris_xquery_free(xq);

    const char* qd =
        "declare variable $x external := 7; $x + 1";
    LeptrisXQuery xd = leptris_xquery_parse(qd, strlen(qd));
    ASSERT_NE(xd, nullptr);
    /* Default applies when unbound. */
    LeptrisXPathResult rd = leptris_xquery_eval(xd, doc, nullptr);
    ASSERT_NE(rd, nullptr);
    char* s = leptris_xpath_result_string(rd);
    EXPECT_STREQ(s ? s : "", "8");
    leptris_free_string(s);
    leptris_xpath_result_free(rd);
    /* A binding overrides the default. */
    const char* dn[] = {"x"};
    const char* dv[] = {"41"};
    LeptrisXPathResult ro = leptris_xquery_eval_params(
        xd, doc, nullptr, dn, dv, 1);
    ASSERT_NE(ro, nullptr);
    char* so = leptris_xpath_result_string(ro);
    EXPECT_STREQ(so ? so : "", "42");
    leptris_free_string(so);
    leptris_xpath_result_free(ro);
    leptris_xquery_free(xd);

    /* The empty-sequence param binds as the empty sequence. */
    const char* qe =
        "declare variable $empty external; contains($empty, '')";
    LeptrisXQuery xe = leptris_xquery_parse(qe, strlen(qe));
    ASSERT_NE(xe, nullptr);
    const char* en[] = {"empty"};
    const char* ev[] = {"()"};
    LeptrisXPathResult re = leptris_xquery_eval_params(
        xe, doc, nullptr, en, ev, 1);
    ASSERT_NE(re, nullptr);
    EXPECT_TRUE(leptris_xpath_result_boolean(re));
    leptris_xpath_result_free(re);
    leptris_xquery_free(xe);
    leptris_document_free(doc);
}

TEST(XQueryCore, XsIntegerLexicalFidelity) {
    /* xs:integer keeps the int64 value: the decimal string form
     * survives at every boundary (constructor result, string(),
     * let-binding) instead of collapsing through double into
     * scientific notation. Arithmetic demotes to double — that
     * is the documented boundary of this slice. */
    LeptrisDocument doc = leptris_parse_string("<r/>", 4, nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(seq_string(doc,
        "xs:integer('999999999999999999')"),
        "999999999999999999");
    EXPECT_EQ(seq_string(doc,
        "string(xs:integer('999999999999999999'))"),
        "999999999999999999");
    EXPECT_EQ(seq_string(doc,
        "let $x := xs:integer('999999999999999999') return string($x)"),
        "999999999999999999");
    EXPECT_EQ(seq_string(doc,
        "xs:integer('9223372036854775807')"),
        "9223372036854775807");
    EXPECT_EQ(seq_string(doc, "xs:integer(2.0e9)"), "2000000000");
    EXPECT_EQ(seq_string(doc, "xs:integer('-7')"), "-7");
    EXPECT_EQ(seq_string(doc, "xs:integer('5') + 1"), "6");
    EXPECT_EQ(seq_string(doc,
        "xs:decimal('999999999999999999')"),
        "999999999999999999");
    EXPECT_EQ(seq_string(doc, "xs:long('-92233720368547758')"),
              "-92233720368547758");
    EXPECT_EQ(seq_string(doc, "xs:positiveInteger('1')"), "1");
    /* Type bounds reject out-of-range lexicals. */
    EXPECT_EQ(seq_string(doc, "xs:int('2147483648')"), "(eval-failed)");
    EXPECT_EQ(seq_string(doc, "xs:positiveInteger('-1')"),
              "(eval-failed)");
    EXPECT_EQ(seq_string(doc, "xs:unsignedShort('-1')"), "(eval-failed)");
    leptris_document_free(doc);
}


TEST(XQueryCore, StringLiteralCharacterReferences) {
    /* XQuery 3.1 §3.1.1: character references inside a string
     * literal expand to the referenced codepoint — they are
     * EXEMPT from line-end normalization (QT3
     * K-CodepointToStringFunc-13). Raw CR in a literal stays
     * verbatim (this slice expands refs only). */
    LeptrisDocument doc = leptris_parse_string("<r/>", 4, nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(seq_string(doc, "codepoints-to-string(13) eq \"&#xD;\""),
              "true");
    EXPECT_EQ(seq_string(doc, "string-length(\"&#xD;\")"), "1");
    EXPECT_EQ(seq_string(doc,
              "codepoints-to-string(65) eq \"&#x41;\""), "true");
    EXPECT_EQ(seq_string(doc, "string-length(\"&#x1F600;\")"), "1");
    EXPECT_EQ(seq_string(doc,
              "string-to-codepoints(\"&#x1F600;\")"), "128512");
    /* &quot;/&apos;/&amp; predefined entity refs in literals. */
    EXPECT_EQ(seq_string(doc, "string-length(\"&quot;\")"), "1");
    EXPECT_EQ(seq_string(doc, "codepoints-to-string(34) eq \"&quot;\""),
              "true");
    EXPECT_EQ(seq_string(doc, "codepoints-to-string(38) eq \"&amp;\""),
              "true");
    /* A lone '&' that is not a reference stays literal. */
    EXPECT_EQ(seq_string(doc, "string(\"a&b\")"), "a&b");
    leptris_document_free(doc);
}

TEST(XQueryLeaks, RepeatedFunctionDeclarationEvalsDoNotLeak) {
    /* The per-eval registry path: every eval with a `declare
     * function` prolog built a fresh fn registry whose cleanup was
     * gated on context.registry_borrowed — a flag xpath_context_init
     * left as stack garbage on the common no-custom-fns path, so
     * the registry (and its table) leaked whenever the bytes read
     * nonzero. Surfaced as the CI-ASAN abort on Qt3Subset.FnCount
     * (fn-count corpus, 200+ declare-function evals). */
    LeptrisDocument doc = leptris_parse_string("<r/>", 4, nullptr);
    ASSERT_NE(doc, nullptr);
    const char* q =
        "declare function local:f($n as xs:integer) as xs:integer "
        "{ $n + 1 }; local:f(41)";
    for (int i = 0; i < 64; i++) {
        LeptrisXQuery xq = leptris_xquery_parse(q, strlen(q));
        ASSERT_NE(xq, nullptr);
        LeptrisXPathResult r = leptris_xquery_eval(xq, doc, nullptr);
        ASSERT_NE(r, nullptr);
        char* s = leptris_xpath_result_string(r);
        ASSERT_NE(s, nullptr);
        EXPECT_STREQ(s, "42");
        leptris_free_string(s);
        leptris_xpath_result_free(r);
        leptris_xquery_free(xq);
    }
    leptris_document_free(doc);
}

/* Empty aggregates (#1345 follow-up): evaluate_operator's arity
 * guard rejected zero-child ARRAY/MAP ctors, and map entry order
 * was insertion order — deep-equal must be key-order-insensitive. */
TEST(XQueryCtors, EmptyAggregates) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string("<e/>", 4, &st);
    ASSERT_NE(doc, nullptr);
    struct {
        const char* q;
        bool want;
    } cases[] = {
        {"deep-equal([], [])", true},
        {"deep-equal(map {}, map {})", true},
        {"deep-equal([], [1])", false},
        {"deep-equal(map {1:2}, map {})", false},
        {"deep-equal(map {1:true(), 2:false()}, "
         "map {2:false(), 1:true()})", true},
    };
    for (auto& c : cases) {
        LeptrisXQuery xq = leptris_xquery_parse(c.q, strlen(c.q));
        ASSERT_NE(xq, nullptr) << c.q;
        LeptrisXPathResult r = leptris_xquery_eval(xq, doc, NULL);
        ASSERT_NE(r, nullptr) << c.q;
        char* s = leptris_xpath_result_string(r);
        ASSERT_NE(s, nullptr) << c.q;
        EXPECT_STREQ(s, c.want ? "true" : "false") << c.q;
        leptris_free_string(s);
        leptris_xpath_result_free(r);
        leptris_xquery_free(xq);
    }
    leptris_document_free(doc);
}

/* XQuery sequence EBV: a singleton synthetic member takes the
 * ITEM's EBV, not node-existence (QT3 fn-remove-mix-args-017:
 * fn:remove round-trips a false boolean as falsy under
 * assert-false; XPath 1.0 nodeset EBV is untouched — no
 * is_sequence flag on path results). */
TEST(XQueryCtors, SequenceItemEbv) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string("<e/>", 4, &st);
    ASSERT_NE(doc, nullptr);
    struct {
        const char* q;
        bool want;
    } cases[] = {
        {"fn:remove((xs:boolean(\"0\")), 2)", false},
        {"fn:remove((xs:boolean(\"1\")), 2)", true},
        {"fn:remove((0), 2)", false},
        {"fn:remove((1), 2)", true},
        {"fn:remove((\"\"), 2)", false},
        {"fn:remove((\"x\"), 2)", true},
        {"fn:remove((), 2)", false},
        {"fn:remove((false(), true()), 2)", false},
    };
    for (auto& c : cases) {
        LeptrisXQuery xq = leptris_xquery_parse(c.q, strlen(c.q));
        ASSERT_NE(xq, nullptr) << c.q;
        LeptrisXPathResult r = leptris_xquery_eval(xq, doc, NULL);
        ASSERT_NE(r, nullptr) << c.q;
        EXPECT_EQ(leptris_xpath_result_boolean(r), c.want ? 1 : 0)
            << c.q;
        leptris_xpath_result_free(r);
        leptris_xquery_free(xq);
    }
    leptris_document_free(doc);
}

/* unordered{E} / ordered{E} order-mode constructors: order is
 * irrelevant to this engine's sequence model, so the splice strips
 * them to (E) (QT3 K2-SeqReverseFunc-2 nests three deep). */
/* Filter on a non-nodeset base: the atom is a one-item sequence —
 * (1)[1] keeps it, (1)[2] empties, boolean predicates see position
 * 1 of 1 (QT3 K-SeqSubsequenceFunc-34 chains (1)[deep-equal(...)]).
 * The old code returned an empty nodeset unconditionally. */
TEST(XPathFilter, ScalarBase) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string("<e/>", 4, &st);
    ASSERT_NE(doc, nullptr);
    struct {
        const char* q;
        const char* want;
    } cases[] = {
        {"(1)[1]", "1"},
        {"(1)[true()]", "1"},
        {"(2)[1]", "2"},
        {"(1)[2]", ""},
        {"(1)[false()]", ""},
        {"(1)[deep-equal(1, 1)] eq 1", "true"},
        {"(1)[1] + 1", "2"},
    };
    for (auto& c : cases) {
        LeptrisXQuery xq = leptris_xquery_parse(c.q, strlen(c.q));
        ASSERT_NE(xq, nullptr) << c.q;
        LeptrisXPathResult r = leptris_xquery_eval(xq, doc, NULL);
        ASSERT_NE(r, nullptr) << c.q;
        std::string got;
        if (leptris_xpath_result_type(r) == LEPTRIS_XPATH_NODESET) {
            size_t n = leptris_xpath_result_count(r);
            for (size_t i = 0; i < n; i++) {
                const char* v = leptris_xpath_result_node_value(r, i);
                if (i) got += ' ';
                got += v ? v : "";
            }
        } else {
            char* s2 = leptris_xpath_result_string(r);
            got = s2 ? s2 : "";
            leptris_free_string(s2);
        }
        EXPECT_EQ(got, c.want) << c.q;
        leptris_xpath_result_free(r);
        leptris_xquery_free(xq);
    }
    leptris_document_free(doc);
}

TEST(XQueryCtors, OrderModeStrip) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string("<e/>", 4, &st);
    ASSERT_NE(doc, nullptr);
    struct {
        const char* q;
        const char* want;
    } cases[] = {
        {"unordered{\"x\", \"y\"}", "x y"},
        {"ordered { \"x\", \"y\" }", "x y"},
        {"unordered{ordered{unordered{\"x\"}}}", "x"},
        {"declare variable $m := "
         "unordered{ordered{fn:reverse((\"x\",\"y\"))}}; $m",
         "y x"},
    };
    for (auto& c : cases) {
        LeptrisXQuery xq = leptris_xquery_parse(c.q, strlen(c.q));
        ASSERT_NE(xq, nullptr) << c.q;
        LeptrisXPathResult r = leptris_xquery_eval(xq, doc, NULL);
        ASSERT_NE(r, nullptr) << c.q;
        std::string got;
        if (leptris_xpath_result_type(r) == LEPTRIS_XPATH_NODESET) {
            size_t n = leptris_xpath_result_count(r);
            for (size_t i = 0; i < n; i++) {
                const char* v = leptris_xpath_result_node_value(r, i);
                if (i) got += ' ';
                got += v ? v : "";
            }
        } else {
            char* s = leptris_xpath_result_string(r);
            got = s ? s : "";
            leptris_free_string(s);
        }
        EXPECT_EQ(got, c.want) << c.q;
        leptris_xpath_result_free(r);
        leptris_xquery_free(xq);
    }
    leptris_document_free(doc);
}

/* Computed PI and comment constructors (QT3 cbcl-deep-equal-002..004
 * class): the string-level ctor model serializes them to their XML
 * markup, so deep-equal compares target+data / comment text. */
TEST(XQueryCtors, PIConstructor) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string("<e/>", 4, &st);
    ASSERT_NE(doc, nullptr);
    struct {
        const char* q;
        const char* want;
    } cases[] = {
        /* The computed PI constructor yields a real processing-
         * instruction NODE; its string value is the PI data (empty
         * for empty / () content). */
        {"processing-instruction target { \"data\" }", "data"},
        {"processing-instruction target { \"\" }", ""},
        {"processing-instruction target { () }", ""},
    };
    for (auto& c : cases) {
        LeptrisXQuery xq = leptris_xquery_parse(c.q, strlen(c.q));
        ASSERT_NE(xq, nullptr) << c.q;
        LeptrisXPathResult r = leptris_xquery_eval(xq, doc, NULL);
        ASSERT_NE(r, nullptr) << c.q;
        char* s = leptris_xpath_result_string(r);
        ASSERT_NE(s, nullptr) << c.q;
        EXPECT_STREQ(s, c.want) << c.q;
        leptris_free_string(s);
        leptris_xpath_result_free(r);
        leptris_xquery_free(xq);
    }
    /* Node identity/kind: the ctor result is a PI node, so an axis
     * step over it matches processing-instruction(). */
    {
        const char* q =
            "let $p := processing-instruction target { \"data\" } "
            "return count($p/self::processing-instruction())";
        LeptrisXQuery xq = leptris_xquery_parse(q, strlen(q));
        ASSERT_NE(xq, nullptr) << q;
        LeptrisXPathResult r = leptris_xquery_eval(xq, doc, NULL);
        ASSERT_NE(r, nullptr) << q;
        char* s = leptris_xpath_result_string(r);
        ASSERT_NE(s, nullptr);
        EXPECT_STREQ(s, "1");
        leptris_free_string(s);
        leptris_xpath_result_free(r);
        leptris_xquery_free(xq);
    }
    leptris_document_free(doc);
}

TEST(XQueryCtors, CommentConstructor) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string("<e/>", 4, &st);
    ASSERT_NE(doc, nullptr);
    /* A real comment NODE: the result string is the comment content. */
    const char* cq = "comment { \"hello\" }";
    LeptrisXQuery xq = leptris_xquery_parse(cq, strlen(cq));
    ASSERT_NE(xq, nullptr);
    LeptrisXPathResult r = leptris_xquery_eval(xq, doc, NULL);
    ASSERT_NE(r, nullptr);
    char* s = leptris_xpath_result_string(r);
    ASSERT_NE(s, nullptr);
    EXPECT_STREQ(s, "hello");
    leptris_free_string(s);
    leptris_xpath_result_free(r);
    leptris_xquery_free(xq);
    leptris_document_free(doc);
}

TEST(XQueryCtors, PICtorDeepEqualByTargetAndData) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string("<e/>", 4, &st);
    ASSERT_NE(doc, nullptr);
    struct {
        const char* q;
        bool want;
    } cases[] = {
        {"deep-equal(processing-instruction cheese { \"brie\" }, "
         "processing-instruction cheese { \"brie\" })",
         true},
        {"deep-equal(processing-instruction cheese { \"brie\" }, "
         "processing-instruction cheese { \"stilton\" })",
         false},
        {"deep-equal(processing-instruction foo { \"bar\" }, "
         "processing-instruction bar { \"foo\" })",
         false},
    };
    for (auto& c : cases) {
        LeptrisXQuery xq = leptris_xquery_parse(c.q, strlen(c.q));
        ASSERT_NE(xq, nullptr) << c.q;
        LeptrisXPathResult r = leptris_xquery_eval(xq, doc, NULL);
        ASSERT_NE(r, nullptr) << c.q;
        char* s = leptris_xpath_result_string(r);
        ASSERT_NE(s, nullptr) << c.q;
        EXPECT_STREQ(s, c.want ? "true" : "false") << c.q;
        leptris_free_string(s);
        leptris_xpath_result_free(r);
        leptris_xquery_free(xq);
    }
    leptris_document_free(doc);
}

/* Direct PI/comment constructors (QT3 cbcl-deep-equal-002..004):
 * `<?t c?>` and `<!--c-->` translate to the computed forms at the
 * splice, so top-level and element-content occurrences ride the
 * same carrier + target/data deep-equal path. */
TEST(XQueryCtors, DirectPICommentCtors) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string("<e/>", 4, &st);
    ASSERT_NE(doc, nullptr);
    struct {
        const char* q;
        const char* want;
    } cases[] = {
        {"deep-equal(<?cheese brie?>, <?cheese stilton?>)", "false"},
        {"deep-equal(<?foo test?>, <?bar test?>)", "false"},
        {"deep-equal(<?foo bar?>, <?foo bar?>)", "true"},
        {"deep-equal(<?foo?>, <?foo ?>)", "true"},
        {"deep-equal(<!--x-->, <!--x-->)", "true"},
        {"deep-equal(<!--x-->, <!--y-->)", "false"},
        /* result_string is the string-value contract (#514): no
         * text under <doc> renders "". The PI child surviving the
         * <doc> materialization is probed by the axis count. */
        {"<doc><?pi content?></doc>", ""},
        {"count(<doc><?pi content?></doc>/processing-instruction())",
         "1"},
    };
    for (auto& c : cases) {
        LeptrisXQuery xq = leptris_xquery_parse(c.q, strlen(c.q));
        ASSERT_NE(xq, nullptr) << c.q;
        LeptrisXPathResult r = leptris_xquery_eval(xq, doc, NULL);
        ASSERT_NE(r, nullptr) << c.q;
        char* s = leptris_xpath_result_string(r);
        ASSERT_NE(s, nullptr) << c.q;
        EXPECT_STREQ(s, c.want) << c.q;
        leptris_free_string(s);
        leptris_xpath_result_free(r);
        leptris_xquery_free(xq);
    }
    leptris_document_free(doc);
}

/* A keyword computed constructor followed by a PATH STEP PARSES as
 * a path over the ctor result (`document{...}/M`) — the ctor legs
 * in parse_path_expr returned early and never ran the SLASH
 * continuation (fn-subsequence-mix-args-025's parse half). Value
 * pins land with the node-materializing ctor slice: the ctor
 * itself still evaluates to serialized markup text. */
TEST(XQueryCtors, CtorFollowedByPathStep) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string("<e/>", 4, &st);
    ASSERT_NE(doc, nullptr);
    const char* cases[] = {
        "document{<M id=\"1\"/>}/M",
        "document{<M id=\"1\"/>}/M/@id",
        "document{<M id=\"1\"/>}/M/count(subsequence(. ! (., @id), 1, 2))",
        "document{<a/><b/>}/*[2]",
        "map{ 'a': 1 }?a",
    };
    for (const char* q : cases) {
        LeptrisXQuery xq = leptris_xquery_parse(q, strlen(q));
        ASSERT_NE(xq, nullptr) << q;
        LeptrisXPathResult r = leptris_xquery_eval(xq, doc, NULL);
        ASSERT_NE(r, nullptr) << q;
        leptris_xpath_result_free(r);
        leptris_xquery_free(xq);
    }
    leptris_document_free(doc);
}

/* Multi-binding FLWOR: the binding comma (`for $a in X, $b in Y`)
 * belongs to the CLAUSE, not the enclosing sequence — inside parens
 * and in bare let-initializers the tuple domain must survive
 * (QT3 fn-distinct-values-1, cbcl-019 class). */
TEST(XQueryCore, MultiBindingFlwor) {
    LeptrisDocument doc = leptris_parse_string("<e/>", 4, nullptr);
    ASSERT_NE(doc, nullptr);
    struct {
        const char* q;
        const char* want;
    } cases[] = {
        {"count(for $a in (1,2), $b in (10,20) return $a + $b)", "4"},
        {"count(for $a in 1, $b in 2, $c in 3 return $a + $b + $c)",
         "1"},
        {"string-join(for $a in (1,2), $b in (10,20) return $a * $b,"
         " ' ')", "10 20 20 40"},
        {"let $y := (for $a in (1,2), $b in (10,20)"
         " return $a * $b) return count($y)", "4"},
        /* BARE let-initializer (no parens) with a nested FLWOR is
         * an XQ-driver flwor-scanner boundary (separate slice). */
        {"some $x in (1,2), $y in (10,20) satisfies $y gt $x", "true"},
        {"every $x in (1,2), $y in (10,20) satisfies $y gt $x", "true"},
        {"for $a in 1, $b in 2, $c in 3 return $a + $b + $c", "6"},
    };
    for (auto& c : cases) {
        LeptrisXQuery xq = leptris_xquery_parse(c.q, strlen(c.q));
        ASSERT_NE(xq, nullptr) << c.q;
        LeptrisXPathResult r = leptris_xquery_eval(xq, doc, NULL);
        ASSERT_NE(r, nullptr) << c.q;
        char* s = leptris_xpath_result_string(r);
        ASSERT_NE(s, nullptr) << c.q;
        EXPECT_STREQ(s, c.want) << c.q;
        leptris_free_string(s);
        leptris_xpath_result_free(r);
        leptris_xquery_free(xq);
    }
    leptris_document_free(doc);
}

/* XQuery 3.0 string lt/gt: two xs:string operands compare under
 * the codepoint collation ('25ef...' lt '25f0...' is TRUE); the
 * shared XPath-1.0 comparison numeric-coerces numeric-looking
 * strings, which made key ordering compare as number equality. */
TEST(XQueryCore, StringLtGtCodepointOrder) {
    LeptrisDocument doc = leptris_parse_string("<e/>", 4, nullptr);
    ASSERT_NE(doc, nullptr);
    struct {
        const char* q;
        const char* want;
    } cases[] = {
        {"'25efbfb425' lt '25f0989aa025'", "true"},
        {"'25f0989aa025' gt '25efbfb425'", "true"},
        {"'abc' lt 'abd'", "true"},
        {"'abc' lt 'abc'", "false"},
        {"'10' lt '9'", "true"},  /* codepoint, not numeric */
        {"1 lt 2", "true"},       /* numbers still numeric */
    };
#if defined(LEPTRIS_HAS_UTF8PROC) && defined(LEPTRIS_HAS_DUCET)
    /* collation-key is DUCET-gated: absent on utf8proc-less legs
     * (windows core tests build without utf8proc). */
    struct {
        const char* q;
        const char* want;
    } ducet_cases[] = {
        {"collation-key(codepoints-to-string((37, 65500, 37))) lt "
         "collation-key(codepoints-to-string((37, 100000, 37)))",
         "true"},
    };
#endif
    for (auto& c : cases) {
        LeptrisXQuery xq = leptris_xquery_parse(c.q, strlen(c.q));
        ASSERT_NE(xq, nullptr) << c.q;
        LeptrisXPathResult r = leptris_xquery_eval(xq, doc, NULL);
        ASSERT_NE(r, nullptr) << c.q;
        char* s = leptris_xpath_result_string(r);
        ASSERT_NE(s, nullptr) << c.q;
        EXPECT_STREQ(s, c.want) << c.q;
        leptris_free_string(s);
        leptris_xpath_result_free(r);
        leptris_xquery_free(xq);
    }
#if defined(LEPTRIS_HAS_UTF8PROC) && defined(LEPTRIS_HAS_DUCET)
    for (auto& c : ducet_cases) {
        LeptrisXQuery xq = leptris_xquery_parse(c.q, strlen(c.q));
        ASSERT_NE(xq, nullptr) << c.q;
        LeptrisXPathResult r = leptris_xquery_eval(xq, doc, NULL);
        ASSERT_NE(r, nullptr) << c.q;
        char* s = leptris_xpath_result_string(r);
        ASSERT_NE(s, nullptr) << c.q;
        EXPECT_STREQ(s, c.want) << c.q;
        leptris_free_string(s);
        leptris_xpath_result_free(r);
        leptris_xquery_free(xq);
    }
#endif
    leptris_document_free(doc);
}

/* codepoints-to-string round-trips high codepoints: the numeric
 * item spelling of 65500 must reach strtoul intact (a scientific
 * spelling broke the 3-byte encoding path). */
TEST(XQueryCore, CodepointsToStringHighCp) {
    LeptrisDocument doc = leptris_parse_string("<e/>", 4, nullptr);
    ASSERT_NE(doc, nullptr);
    struct {
        const char* q;
        const char* want;
    } cases[] = {
        /* result_string spells only the first item of a sequence;
         * join to observe every codepoint. */
        {"string-join(string-to-codepoints(codepoints-to-string("
         "(37, 65500, 37))), ' ')", "37 65500 37"},
        {"string-join(string-to-codepoints(codepoints-to-string("
         "(37, 100000, 37))), ' ')", "37 100000 37"},
    };
    for (auto& c : cases) {
        LeptrisXQuery xq = leptris_xquery_parse(c.q, strlen(c.q));
        ASSERT_NE(xq, nullptr) << c.q;
        LeptrisXPathResult r = leptris_xquery_eval(xq, doc, NULL);
        ASSERT_NE(r, nullptr) << c.q;
        char* s = leptris_xpath_result_string(r);
        ASSERT_NE(s, nullptr) << c.q;
        EXPECT_STREQ(s, c.want) << c.q;
        leptris_free_string(s);
        leptris_xpath_result_free(r);
        leptris_xquery_free(xq);
    }
    leptris_document_free(doc);
}

/* Cross-type numeric eq is EXACT when either operand carries the
 * decimal lexical (XQuery 3.0: no double rounding of the decimal
 * operand) — the double widening used to make decimal(
 * 2.0000000000100000000001) eq double(2.00000000001) true.
 * fn-distinct-values-1's pair assertion hangs on this. */
TEST(XQueryCore, MixedNumericCompare) {
    LeptrisDocument doc = leptris_parse_string("<e/>", 4, nullptr);
    ASSERT_NE(doc, nullptr);
    struct {
        const char* q;
        const char* want;
    } cases[] = {
        /* both operands decimal: exact value comparison */
        {"xs:decimal('2.0000000000100000000001') = "
         "xs:decimal('2.00000000001')", "false"},
        /* decimal vs double: F&O promotion converts both to double
         * (the decimal rounds onto the same double) */
        {"xs:decimal('2.0000000000100000000001') = "
         "xs:double('2.00000000001')", "true"},
        {"xs:decimal('0.5') = xs:double('0.5')", "true"},
        {"xs:decimal('2.0000000000100000000001') = "
         "xs:double('2.00000000002')", "false"},
        /* decimal vs float: promotion converts the decimal to float
         * (1.00000000001f rounds to 1.0f) */
        {"xs:decimal('1.0000000000100000000001') = "
         "xs:float('1.0')", "true"},
        /* float vs double: BOTH promote up to double — the float is
         * never demoted (Bugzilla 5183 / fn-distinct-values-1) */
        {"xs:float('1.0') = xs:double('1.00000000001')", "false"},
        {"xs:float('1.0') = xs:double('1.0')", "true"},
    };
    for (auto& c : cases) {
        LeptrisXQuery xq = leptris_xquery_parse(c.q, strlen(c.q));
        ASSERT_NE(xq, nullptr) << c.q;
        LeptrisXPathResult r = leptris_xquery_eval(xq, doc, NULL);
        ASSERT_NE(r, nullptr) << c.q;
        char* s = leptris_xpath_result_string(r);
        ASSERT_NE(s, nullptr) << c.q;
        EXPECT_STREQ(s, c.want) << c.q;
        leptris_free_string(s);
        leptris_xpath_result_free(r);
        leptris_xquery_free(xq);
    }
    leptris_document_free(doc);
}


TEST(XQueryCore, VarPredicatePositional) {
    LeptrisDocument doc = leptris_parse_string("<e/>", 4, nullptr);
    ASSERT_NE(doc, nullptr);
    struct {
        const char* q;
        const char* want;
    } cases[] = {
        /* a numeric variable is a POSITIONAL predicate: position()
         * = $p — not EBV. The xq driver binds vars as sequence
         * carriers, so the bare-var predicate took the EBV-true
         * path and kept the whole sequence. */
        {"let $p := 2 return count((10,20,30)[$p])", "1"},
        {"let $p := 2 return (10,20,30)[$p]", "20"},
        {"string-join(for $p in (2,3) return"
         " string((10,20,30)[$p]), '|')", "20|30"},
        {"let $p := 2.0 return count((10,20,30)[$p])", "1"},
        {/* cbcl-distinct-values-007's shape: positional predicate
         * on a singleton sequence (function-call base) */
         "let $p := 1 return"
         " count(xs:dayTimeDuration('PT0S')[$p])", "1"},
        {/* single-item base path: the XQUERY entry must convert the
         * carrier in the AST_PREDICATE handler too */
         "let $p := 2 return"
         " string(adjust-time-to-timezone(xs:time('12:00:00'),"
         " (xs:dayTimeDuration('PT0S')[$p])))", "12:00:00"},
        {"count(distinct-values((xs:time('12:00:00'),"
         " xs:time('12:00:00'), xs:time('20:00:00'),"
         " xs:time('01:00:00+12:00'), xs:time('02:00:00+13:00'))))",
         "3"},
    };
    for (auto& c : cases) {
        LeptrisXQuery xq = leptris_xquery_parse(c.q, strlen(c.q));
        ASSERT_NE(xq, nullptr) << c.q;
        LeptrisXPathResult r = leptris_xquery_eval(xq, doc, NULL);
        ASSERT_NE(r, nullptr) << c.q;
        char* s = leptris_xpath_result_string(r);
        ASSERT_NE(s, nullptr) << c.q;
        EXPECT_STREQ(s, c.want) << c.q;
        leptris_free_string(s);
        leptris_xpath_result_free(r);
        leptris_xquery_free(xq);
    }
    leptris_document_free(doc);
}


TEST(XQueryCore, TimeTzEq) {
    LeptrisDocument doc = leptris_parse_string("<e/>", 4, nullptr);
    ASSERT_NE(doc, nullptr);
    struct {
        const char* q;
        const char* want;
    } cases[] = {
        /* F&O: xs:time equality compares timezone-normalized
         * instants (mod 24h), not lexicals */
        {"xs:time('01:00:00+12:00') = xs:time('13:00:00Z')", "true"},
        {"xs:time('02:00:00+13:00') = xs:time('13:00:00Z')", "true"},
        {"xs:time('01:00:00+12:00') = xs:time('13:30:00Z')", "false"},
        {/* day wrap: 00:00+14:00 is 10:00Z the previous day */
         "xs:time('00:00:00+14:00') = xs:time('10:00:00Z')", "true"},
        {"xs:time('24:00:00') = xs:time('00:00:00')", "true"},
        {"count(distinct-values((xs:time('12:00:00'),"
         " xs:time('12:00:00'), xs:time('20:00:00'),"
         " xs:time('01:00:00+12:00'), xs:time('02:00:00+13:00'))))", "3"},
        {/* order by uses the LINEAR normalized instant: a tz-bearing
         * time can land on the previous UTC day (F&O
         * op:time-less-than; cbcl-distinct-values-007 expectation) */
         "string-join(for $t in (xs:time('12:00:00'),"
         " xs:time('01:00:00+12:00'), xs:time('20:00:00'))"
         " order by $t return string($t), '|')",
         "01:00:00+12:00|12:00:00|20:00:00"},
    };
    for (auto& c : cases) {
        LeptrisXQuery xq = leptris_xquery_parse(c.q, strlen(c.q));
        ASSERT_NE(xq, nullptr) << c.q;
        LeptrisXPathResult r = leptris_xquery_eval(xq, doc, NULL);
        ASSERT_NE(r, nullptr) << c.q;
        char* s = leptris_xpath_result_string(r);
        ASSERT_NE(s, nullptr) << c.q;
        EXPECT_STREQ(s, c.want) << c.q;
        leptris_free_string(s);
        leptris_xpath_result_free(r);
        leptris_xquery_free(xq);
    }
    leptris_document_free(doc);
}

/* ---- F&O §15.3.2 fn:in-scope-prefixes (#2184) -----------------------
 * The prefixes of an element's in-scope namespaces: own declarations
 * plus every ancestor's, the NEAREST binding deciding (a shadowed
 * ancestor prefix never resurfaces; xmlns="" un-declares), the
 * prebound xml prefix, and a zero-length string when a default
 * namespace is in scope. Ground truth: the F&O rules + the XSD 1.1
 * IBM corpus row ns4 (assert test in-scope-prefixes(.) = 'a'). */
TEST(XQueryFn, InScopePrefixes) {
    const char* xml =
        "<x xmlns='http://example/' xmlns:a='http://test'"
        " xmlns:b='http://b'>"
        " <y xmlns:c='http://c' xmlns:a=''/>"
        "</x>";
    LeptrisDocument doc =
        leptris_parse_string(xml, strlen(xml), nullptr);
    ASSERT_NE(doc, nullptr);
    /* the root: a, b declared, the default ns in scope, xml prebound
     * — four prefixes, each existential probe true (the elements are
     * namespace-qualified by the default ns, so the probes walk
     * local-name steps) */
    EXPECT_EQ(seq_string(doc, "count(in-scope-prefixes(/*))"), "4");
    EXPECT_EQ(seq_string(doc, "in-scope-prefixes(/*) = 'a'"), "true");
    EXPECT_EQ(seq_string(doc, "in-scope-prefixes(/*) = 'b'"), "true");
    EXPECT_EQ(seq_string(doc, "in-scope-prefixes(/*) = 'xml'"), "true");
    EXPECT_EQ(seq_string(doc, "in-scope-prefixes(/*) = ''"), "true");
    EXPECT_EQ(seq_string(doc, "in-scope-prefixes(/*) = 'zz'"), "false");
    /* the child: c is its own, b inherits, a was UN-declared by the
     * nearest xmlns:a='', the default ns still in scope, xml prebound
     * — four prefixes, a's probe false */
    EXPECT_EQ(seq_string(doc, "count(in-scope-prefixes(//*[local-name()='y']))"), "4");
    EXPECT_EQ(seq_string(doc,
        "in-scope-prefixes(//*[local-name()='y']) = 'c'"), "true");
    EXPECT_EQ(seq_string(doc,
        "in-scope-prefixes(//*[local-name()='y']) = 'b'"), "true");
    EXPECT_EQ(seq_string(doc,
        "in-scope-prefixes(//*[local-name()='y']) = ''"), "true");
    EXPECT_EQ(seq_string(doc,
        "in-scope-prefixes(//*[local-name()='y']) = 'xml'"), "true");
    EXPECT_EQ(seq_string(doc,
        "in-scope-prefixes(//*[local-name()='y']) = 'a'"), "false");
    leptris_document_free(doc);
}

/* A shadowed prefix reports ONCE (nearest binding decides), and a
 * document with no default namespace yields no zero-length string. */
TEST(XQueryFn, InScopePrefixesShadowAndNoDefault) {
    const char* xml =
        "<r xmlns:p='http://one' xmlns:a='http://test'>"
        " <y xmlns:p='http://two'/>"
        "</r>";
    LeptrisDocument doc =
        leptris_parse_string(xml, strlen(xml), nullptr);
    ASSERT_NE(doc, nullptr);
    /* y reports xml, p (its nearest http://two binding), and the
     * inherited a — the shadowed ancestor p binding never
     * resurfaces — and no zero-length string (no default ns) */
    EXPECT_EQ(seq_string(doc, "count(in-scope-prefixes(//*[local-name()='y']))"), "3");
    EXPECT_EQ(seq_string(doc,
        "in-scope-prefixes(//*[local-name()='y']) = 'p'"), "true");
    EXPECT_EQ(seq_string(doc,
        "in-scope-prefixes(//*[local-name()='y']) = 'a'"), "true");
    EXPECT_EQ(seq_string(doc,
        "in-scope-prefixes(//*[local-name()='y']) = 'xml'"), "true");
    EXPECT_EQ(seq_string(doc,
        "in-scope-prefixes(//*[local-name()='y']) = ''"), "false");
    leptris_document_free(doc);
}

/* A non-element argument is the type error XPTY0004. */
TEST(XQueryFn, InScopePrefixesNonElementArg) {
    LeptrisDocument doc = leptris_parse_string("<r/>", 4, nullptr);
    ASSERT_NE(doc, nullptr);
    LeptrisXQuery xq =
        leptris_xquery_parse("in-scope-prefixes(1)", strlen("in-scope-prefixes(1)"));
    ASSERT_NE(xq, nullptr);
    LeptrisXPathResult r = leptris_xquery_eval(xq, doc, NULL);
    EXPECT_EQ(r, nullptr);
    leptris_xpath_result_free(r);
    leptris_xquery_free(xq);
    leptris_document_free(doc);
}

/* Declared-function bodies that are an XQuery FLWOR clause chain
 * (`let … let … return`, or same-clause comma bindings / `for`
 * clauses) are rewritten into nested single-clause expressions the
 * XPath body parser accepts (the rewrite is semantically identical:
 * each later binding still sees the earlier ones). Unblocks the QT4
 * trans-closure-003a / 004a declared functions. */
TEST(XQueryCore, DeclaredFunctionClauseChainBody) {
    LeptrisDocument doc = leptris_parse_string("<r/>", 4, nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(seq_string(doc,
        "declare function local:f($a as xs:integer) as xs:integer { "
        "let $b := $a + 1 "
        "let $c := $b * 2 "
        "return $c }; local:f(3)"), "8");
    /* same-clause comma bindings */
    EXPECT_EQ(seq_string(doc,
        "declare function local:h($a as xs:integer) as xs:integer { "
        "let $b := $a + 1, $c := $b * 3 return $c }; local:h(2)"), "9");
    /* a `for` clause following a `let` clause */
    EXPECT_EQ(seq_string(doc,
        "declare function local:g($xs as xs:integer*) as xs:integer* { "
        "let $ys := $xs "
        "for $y in $ys return $y * 10 }; local:g((1, 2))"), "10 20");
    /* positional variable `at` and a second `for` clause */
    EXPECT_EQ(seq_string(doc,
        "declare function local:p($xs as xs:integer*) as xs:integer* { "
        "for $x at $i in $xs "
        "for $j in (1, 2) return $x * $i + $j }"
        "; local:p((3, 4))"), "4 5 9 10");
    leptris_document_free(doc);
}

/* Runaway declared-function recursion must raise err:XPDY0130 at the
 * implementation limit instead of overflowing the C stack (each nested
 * declared call adds ~6 KiB of evaluate_expr / evaluate_operator /
 * xpath_call_function_item frames; 8 MiB main stack overflows around
 * 1200-1400 frames). */
TEST(XQueryCore, DeclaredFunctionRecursionDepthLimit) {
    LeptrisDocument doc = leptris_parse_string("<r/>", 4, nullptr);
    ASSERT_NE(doc, nullptr);
    const char* deep =
        "declare function local:f($n as xs:integer) as xs:integer* { "
        "if ($n eq 0) then $n else $n | local:f($n - 1) }; "
        "count(local:f(2000))";
    LeptrisXQuery xq = leptris_xquery_parse(deep, strlen(deep));
    ASSERT_NE(xq, nullptr);
    char ec[64] = "";
    LeptrisXPathResult r = leptris_xquery_eval_params_ec(
        xq, doc, (LeptrisElement)leptris_document_node(doc),
        nullptr, nullptr, 0, 0, ec, sizeof(ec));
    EXPECT_EQ(r, nullptr);
    EXPECT_STREQ(ec, "XPDY0130");
    leptris_xpath_result_free(r);
    leptris_xquery_free(xq);
    /* recursion below the limit still evaluates normally */
    EXPECT_EQ(seq_string(doc,
        "declare function local:g($n as xs:integer) as xs:integer { "
        "if ($n eq 0) then 0 else 1 + local:g($n - 1) }; local:g(50)"),
        "50");
    leptris_document_free(doc);
}
