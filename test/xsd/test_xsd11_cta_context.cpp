// test/xsd/test_xsd11_cta_context.cpp — #2277 (lutaml/moxml#632): the
// XSD 1.1 §3.12.4 {test} DATA MODEL. A conditional type assignment's
// test never sees the instance tree: it evaluates against a model
// built from E alone — E's [attributes] (not its [children]), E's
// [in-scope namespaces], E's [inherited attributes] copied as if they
// were E's own — and clause 1.2 blanks the copy's [parent] and
// [children]. So `empty(..)`, `string() = ''`, `empty(following::*)`,
// `empty(preceding::*)` and `(. is root())` hold BY CONSTRUCTION.
//
// The engine materializes that model as a detached root-only document
// (xsd_cta_context_doc) for EVERY test-carrying chain. The #2149 lane
// built it only when E inherited an attribute, so a test on an element
// without one ran in place and saw the real parent, children and
// siblings — saxon cta0017.v01's false-invalid. fn:root (F&O 14.5) is
// registered for the `. is root()` form and answers the context's
// root: the document element on an attached tree, the node itself on
// the parentless copy.
//
// Corpus rows ride the pinned xsd11-cases snapshot (w3c/xsdtests @
// 7bc3365c, saxonData/CTA — the `full-xpath-in-CTA` testGroups whose
// @version is not "1.1" and therefore sit outside MANIFEST.tsv; see
// xsd/xsd11-dispositions/README.md), oracle = the suite metadata.
#include <gtest/gtest.h>

#include <cstring>
#include <string>

#include "leptris.h"

namespace {

const char* kCases = LEPTRIS_XSD11_CASES_DIR;

std::string path(const char* name) {
    return std::string(kCases) + "/" + name;
}

/* Verdict of an inline instance against an inline schema: 1 valid,
 * 0 invalid, -1 when either side fails to compile/parse. The schema
 * rides the 1.1 processor dial, like the conformance harness. */
int verdict(const char* xsd, const char* xml) {
    LeptrisStatus st = (LeptrisStatus)0;
    LeptrisXsdSchema s = leptris_xsd_compile(xsd, std::strlen(xsd), &st);
    EXPECT_NE(s, (LeptrisXsdSchema)0) << "schema must compile";
    if (!s) return -1;
    EXPECT_EQ(leptris_xsd_error(s), nullptr) << leptris_xsd_error(s);
    leptris_xsd_set_processor_dialect(s, 1);
    LeptrisStatus pst = (LeptrisStatus)0;
    LeptrisDocument d = leptris_parse_string(xml, std::strlen(xml), &pst);
    EXPECT_NE(d, (LeptrisDocument)0) << "instance must parse";
    if (!d) {
        leptris_xsd_free(s);
        return -1;
    }
    int v = leptris_xsd_validate(s, d);
    leptris_document_free(d);
    leptris_xsd_free(s);
    return v;
}

/* Verdict of a corpus instance against a corpus schema. */
int verdict_of(const char* schema, const char* instance) {
    LeptrisStatus st = (LeptrisStatus)0;
    LeptrisXsdSchema s =
        leptris_xsd_compile_file(path(schema).c_str(), &st);
    EXPECT_NE(s, (LeptrisXsdSchema)0) << schema << " must compile";
    EXPECT_EQ(st, LEPTRIS_OK) << schema << " compile status";
    if (!s) return -1;
    leptris_xsd_set_processor_dialect(s, 1);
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

/* Compile result: 1 = clean, 0 = rejected. */
int compile_of(const char* schema) {
    LeptrisStatus st = (LeptrisStatus)0;
    LeptrisXsdSchema s =
        leptris_xsd_compile_file(path(schema).c_str(), &st);
    EXPECT_NE(s, (LeptrisXsdSchema)0) << schema << " must produce a handle";
    if (!s) return 0;
    int ok = (st == LEPTRIS_OK) && leptris_xsd_error(s) == nullptr;
    leptris_xsd_free(s);
    return ok ? 1 : 0;
}

const char* kSchemaHead =
    "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
    "<xs:element name=\"doc\"><xs:complexType><xs:sequence>"
    "<xs:element name=\"before\"/>"
    "<xs:element ref=\"event\"/>"
    "<xs:element name=\"after\"/>"
    "</xs:sequence></xs:complexType></xs:element>"
    "<xs:element name=\"event\"><xs:complexType><xs:sequence>"
    "<xs:element ref=\"when\"/></xs:sequence></xs:complexType></xs:element>";

/* The instance every inline test walks: <when> has a parent, text
 * content, an ancestor, a preceding element and a following one —
 * exactly what the model must NOT show the test. */
const char* kInstance =
    "<doc><before/><event><when>2010-10-16</when></event><after/></doc>";

/* Wrap a {test} in a two-row table: the first alternative's test
 * selects xs:date (2010-10-16 is a valid date), the test-less default
 * is xs:error — so a TRUE test validates and a FALSE one is invalid,
 * whichever row carries the verdict (§2.2.1.1). */
std::string table(const char* test) {
    return std::string(kSchemaHead) +
           "<xs:element name=\"when\" type=\"unionType\">"
           "<xs:alternative test=\"" + test + "\" type=\"xs:date\"/>"
           "<xs:alternative type=\"xs:error\"/>"
           "</xs:element>"
           "<xs:simpleType name=\"unionType\">"
           "<xs:union memberTypes=\"xs:date xs:time xs:gYearMonth\"/>"
           "</xs:simpleType></xs:schema>";
}

}  // namespace

/* ---- the issue's minimal repro (no inheritable attribute, no root())
 * ------------------------------------------------------------------------
 * The #2149 lane evaluated this IN PLACE (E inherits nothing), so
 * `empty(..)` saw <event> and `string()` saw "2010-10-16" — both
 * false — and the test-less xs:error default fired. §3.12.4: both
 * hold on the copy. RED on main. */
TEST(Xsd11CtaContext, IssueReproRunsOnIsolatedCopy) {
    EXPECT_EQ(verdict(table("empty(..) and string() = ''").c_str(),
                      kInstance),
              1);
}

/* ---- the saxon corpus row (saxonMeta/CTA.testSet:782-812,
 * full-xpath-in-CTA cta0017, "XPath expression can only access
 * attributes") ----------------------------------------------------------
 * <event> carries an inheritable @type, so the detached context WAS
 * built before — then `(. is root())` could not compile (fn:root was
 * unregistered), compiled == NULL evaluated false, and the xs:error
 * default fired. RED on main: schema + instance rows. */
TEST(Xsd11CtaContext, SaxonCta0017FullXPathInCTA) {
    EXPECT_EQ(compile_of("saxonData/CTA/cta0017.xsd"), 1);
    EXPECT_EQ(verdict_of("saxonData/CTA/cta0017.xsd",
                         "saxonData/CTA/cta0017.v01.xml"),
              1);
}

/* ---- what the model hides, and what it keeps ------------------------- */

/* Every structural probe the Note names: the copy has no parent, no
 * ancestors, no children, no descendants, no siblings, no text — and
 * is its own root. The sanity block proves the INSTANCE tree carries
 * all of them, so the test passes only because the model hides them. */
TEST(Xsd11CtaContext, ParentChildrenSiblingsAreNotRepresented) {
    {
        LeptrisStatus pst = (LeptrisStatus)0;
        LeptrisDocument d =
            leptris_parse_string(kInstance, std::strlen(kInstance), &pst);
        ASSERT_NE(d, (LeptrisDocument)0);
        LeptrisElement doc = leptris_document_root(d);
        ASSERT_NE(doc, nullptr);
        LeptrisElement when = leptris_element_first_child(
            leptris_element_first_child(doc, "event"), "when");
        ASSERT_NE(when, nullptr);
        EXPECT_NE(leptris_element_parent(when), nullptr);
        EXPECT_STRNE(leptris_element_text(when), "");
        /* the same probes, evaluated on the INSTANCE tree, see them */
        LeptrisXPathResult r = leptris_xpath_eval(d, when,
            "count(..) + count(following::*) + count(preceding::*) + "
            "count(ancestor::*)");
        ASSERT_NE(r, nullptr);
        EXPECT_EQ(leptris_xpath_result_number(r), 5.0);
        leptris_xpath_result_free(r);
        leptris_document_free(d);
    }
    const char* probes =
        "empty(..) and empty(ancestor::*) and empty(*) and "
        "empty(text()) and empty(descendant::*) and string() = '' and "
        "empty(following::*) and empty(following-sibling::*) and "
        "empty(preceding::*) and empty(preceding-sibling::*) and "
        "(. is root()) and count(root()) = 1";
    EXPECT_EQ(verdict(table(probes).c_str(), kInstance), 1);
    /* Each probe on its own — one failing conjunct must be locatable. */
    EXPECT_EQ(verdict(table("empty(..)").c_str(), kInstance), 1);
    EXPECT_EQ(verdict(table("empty(following::*)").c_str(), kInstance), 1);
    EXPECT_EQ(verdict(table("empty(preceding::*)").c_str(), kInstance), 1);
    EXPECT_EQ(verdict(table("string() = ''").c_str(), kInstance), 1);
    EXPECT_EQ(verdict(table("(. is root())").c_str(), kInstance), 1);
    /* Falsifiable direction: a probe the copy CANNOT satisfy selects
     * xs:error — the content is a date, so the invalid verdict comes
     * from the selection, not the content. */
    EXPECT_EQ(verdict(table("exists(..)").c_str(), kInstance), 0);
    EXPECT_EQ(verdict(table("exists(following::*)").c_str(), kInstance), 0);
    EXPECT_EQ(verdict(table("exists(preceding::*)").c_str(), kInstance), 0);
    EXPECT_EQ(verdict(table("string() = '2010-10-16'").c_str(), kInstance),
              0);
    EXPECT_EQ(verdict(table(". is root()").c_str(), kInstance), 1);
    EXPECT_EQ(verdict(table(". is ..").c_str(), kInstance), 0);
}

/* E's own attributes and the inherited set ARE the model. */
TEST(Xsd11CtaContext, OwnAndInheritedAttributesAreRepresented) {
    const char* xsd =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:element name=\"doc\"><xs:complexType><xs:sequence>"
        "<xs:element ref=\"when\"/></xs:sequence>"
        "<xs:attribute name=\"inh\" inheritable=\"true\"/>"
        "</xs:complexType></xs:element>"
        "<xs:element name=\"when\" type=\"unionType\">"
        "<xs:alternative test=\"@own = 'o' and @inh = 'i'\" "
        "type=\"xs:date\"/>"
        "<xs:alternative type=\"xs:error\"/>"
        "</xs:element>"
        "<xs:simpleType name=\"unionType\">"
        "<xs:union memberTypes=\"xs:date xs:time\"/></xs:simpleType>"
        "</xs:schema>";
    EXPECT_EQ(verdict(xsd, "<doc inh=\"i\"><when own=\"o\">2010-10-16</when>"
                           "</doc>"),
              1);
    /* the inherited value is READ: a different ancestor value selects
     * xs:error */
    EXPECT_EQ(verdict(xsd, "<doc inh=\"x\"><when own=\"o\">2010-10-16</when>"
                           "</doc>"),
              0);
}

/* The copy is E as spelled — prefix, local name, namespace — so
 * name-shaped tests read E's identity (a namespace-less stand-in
 * would fail `self::t:when` and `namespace-uri()`). Both instance
 * spellings of the same expanded name are covered: the prefixed one
 * keeps its prefix in name(), the default-namespace one has none. */
TEST(Xsd11CtaContext, ElementNameAndNamespaceAreRepresented) {
    const char* head =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\" "
        "xmlns:t=\"urn:t\" targetNamespace=\"urn:t\" "
        "elementFormDefault=\"qualified\">"
        "<xs:element name=\"doc\"><xs:complexType><xs:sequence>"
        "<xs:element ref=\"t:when\"/></xs:sequence></xs:complexType></xs:element>"
        "<xs:element name=\"when\" type=\"unionType\">";
    const char* tail =
        "</xs:element>"
        "<xs:simpleType name=\"unionType\">"
        "<xs:union memberTypes=\"xs:date xs:time\"/></xs:simpleType>"
        "</xs:schema>";
    const char* prefixed =
        "<t:doc xmlns:t=\"urn:t\"><t:when>2010-10-16</t:when></t:doc>";
    const char* defaultns =
        "<doc xmlns=\"urn:t\"><when>2010-10-16</when></doc>";
    /* the identity probes both spellings share */
    std::string both = std::string(head) +
        "<xs:alternative test=\"self::t:when and local-name() = 'when' "
        "and namespace-uri() = 'urn:t'\" type=\"xs:date\"/>"
        "<xs:alternative type=\"xs:error\"/>" + tail;
    EXPECT_EQ(verdict(both.c_str(), prefixed), 1);
    EXPECT_EQ(verdict(both.c_str(), defaultns), 1);
    /* name() is E's spelled QName: with the prefix, without it — and
     * never the other spelling */
    std::string named_t = std::string(head) +
        "<xs:alternative test=\"name() = 't:when'\" type=\"xs:date\"/>"
        "<xs:alternative type=\"xs:error\"/>" + tail;
    EXPECT_EQ(verdict(named_t.c_str(), prefixed), 1);
    EXPECT_EQ(verdict(named_t.c_str(), defaultns), 0);
    std::string named_bare = std::string(head) +
        "<xs:alternative test=\"name() = 'when'\" type=\"xs:date\"/>"
        "<xs:alternative type=\"xs:error\"/>" + tail;
    EXPECT_EQ(verdict(named_bare.c_str(), defaultns), 1);
    EXPECT_EQ(verdict(named_bare.c_str(), prefixed), 0);
    /* falsifiable: the namespace probe alone must be able to fail */
    std::string wrong_ns = std::string(head) +
        "<xs:alternative test=\"namespace-uri() = 'urn:other'\" "
        "type=\"xs:date\"/>"
        "<xs:alternative type=\"xs:error\"/>" + tail;
    EXPECT_EQ(verdict(wrong_ns.c_str(), defaultns), 0);
}

/* E's [in-scope namespaces] ride the copy: a prefix declared on an
 * ANCESTOR resolves for the test (resolve-QName reads the node's own
 * in-scope bindings). The probe uses a prefix the SCHEMA does not
 * bind — the CTA prolog declares the schema document's prefixes, and
 * resolve-QName falls back to those, so `xs:` would resolve either
 * way. saxon cta0006.v01 is the corpus row that rides this (its
 * `xmlns:xsd` sits on <messages>), and cta0003 rides the default-
 * namespace half (`self::c2:message` under xmlns="http://cta0002/"). */
TEST(Xsd11CtaContext, InScopeNamespacesAreRepresented) {
    const char* xsd =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:element name=\"doc\"><xs:complexType><xs:sequence>"
        "<xs:element ref=\"when\"/></xs:sequence></xs:complexType></xs:element>"
        "<xs:element name=\"when\" type=\"unionType\">"
        "<xs:alternative test=\"namespace-uri-from-QName("
        "resolve-QName(@kind, .)) = 'urn:k'\" type=\"xs:date\"/>"
        "<xs:alternative type=\"xs:error\"/>"
        "</xs:element>"
        "<xs:simpleType name=\"unionType\">"
        "<xs:union memberTypes=\"xs:date xs:time\"/></xs:simpleType>"
        "</xs:schema>";
    /* the prefix is declared on the ANCESTOR only */
    EXPECT_EQ(verdict(xsd,
                      "<doc xmlns:k=\"urn:k\">"
                      "<when kind=\"k:date\">2010-10-16</when></doc>"),
              1);
    /* no binding anywhere: the resolution yields no namespace URI →
     * the probe is false → xs:error */
    EXPECT_EQ(verdict(xsd,
                      "<doc><when kind=\"k:date\">2010-10-16</when></doc>"),
              0);
}

/* An `xmlns=""` on E keeps the copy in no namespace when an ancestor
 * bound a default namespace (the local particle is unqualified, so
 * the instance's undeclaration is exactly what the schema declares). */
TEST(Xsd11CtaContext, DefaultNamespaceUndeclarationIsRepresented) {
    const char* xsd_head =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\" "
        "targetNamespace=\"urn:x\" elementFormDefault=\"unqualified\">"
        "<xs:element name=\"doc\"><xs:complexType><xs:sequence>"
        "<xs:element name=\"when\" type=\"unionType\">";
    const char* xsd_tail =
        "</xs:element></xs:sequence></xs:complexType></xs:element>"
        "<xs:simpleType name=\"unionType\">"
        "<xs:union memberTypes=\"xs:date xs:time\"/></xs:simpleType>"
        "</xs:schema>";
    const char* xml =
        "<doc xmlns=\"urn:x\"><when xmlns=\"\">2010-10-16</when></doc>";
    std::string in_none = std::string(xsd_head) +
        "<xs:alternative test=\"namespace-uri() = ''\" type=\"xs:date\"/>"
        "<xs:alternative type=\"xs:error\"/>" + xsd_tail;
    EXPECT_EQ(verdict(in_none.c_str(), xml), 1);
    /* falsifiable direction: the same instance, the opposite probe */
    std::string in_x = std::string(xsd_head) +
        "<xs:alternative test=\"namespace-uri() = 'urn:x'\" "
        "type=\"xs:date\"/>"
        "<xs:alternative type=\"xs:error\"/>" + xsd_tail;
    EXPECT_EQ(verdict(in_x.c_str(), xml), 0);
}

/* Attribute values reach the copy byte for byte: markup characters,
 * the whitespace normalization would fold, and values past the old
 * 512-byte escape buffer. */
TEST(Xsd11CtaContext, AttributeValuesArePreserved) {
    const char* xsd =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:element name=\"doc\"><xs:complexType><xs:sequence>"
        "<xs:element ref=\"when\"/></xs:sequence></xs:complexType></xs:element>"
        "<xs:element name=\"when\" type=\"unionType\">"
        "<xs:alternative test=\"@v = 'a&amp;b&lt;c&quot;d&#9;e' and "
        "string-length(@long) = 700\" type=\"xs:date\"/>"
        "<xs:alternative type=\"xs:error\"/>"
        "</xs:element>"
        "<xs:simpleType name=\"unionType\">"
        "<xs:union memberTypes=\"xs:date xs:time\"/></xs:simpleType>"
        "</xs:schema>";
    std::string xml =
        "<doc><when v=\"a&amp;b&lt;c&quot;d&#9;e\" long=\"";
    for (int i = 0; i < 700; i++) xml += (char)('a' + (i % 26));
    xml += "\">2010-10-16</when></doc>";
    EXPECT_EQ(verdict(xsd, xml.c_str()), 1);
}

/* ---- corpus regression rows for the copy's fidelity ------------------
 * Both were green on main through IN-PLACE evaluation (E inherits
 * nothing); a namespace-less copy would flip them: cta0003's
 * `self::c2:message` would stop matching (n01 must stay invalid — the
 * selected c2:treq demands an <e>), cta0006's `resolve-QName(@kind,.)`
 * would lose the ancestor's xmlns:xsd. */
TEST(Xsd11CtaContext, CorpusCta0003DefaultNamespaceNameTest) {
    EXPECT_EQ(verdict_of("saxonData/CTA/cta0003.xsd",
                         "saxonData/CTA/cta0003.v01.xml"),
              1);
    EXPECT_EQ(verdict_of("saxonData/CTA/cta0003.xsd",
                         "saxonData/CTA/cta0003.n01.xml"),
              0);
}

TEST(Xsd11CtaContext, CorpusCta0006ResolveQNameInScopeBinding) {
    EXPECT_EQ(verdict_of("saxonData/CTA/cta0006.xsd",
                         "saxonData/CTA/cta0006.v01.xml"),
              1);
}
