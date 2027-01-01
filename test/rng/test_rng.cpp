// test/rng/test_rng.cpp — RELAX NG phase-1 specs (#878): the
// XML-syntax schema lowers into the pattern IR with the right
// shapes; errors reject bad schemas.

#include <gtest/gtest.h>

#include "leptris.h"
#include "leptris/error.h"
#include "rng_internal.h"

#include <cstring>
#include <string>

namespace {

#define RNGNS "http://relaxng.org/ns/structure/1.0"

#define SCHEMA(body) \
    ("<grammar xmlns='" RNGNS "'>" body "</grammar>")

size_t count_kind(const RngPattern* p, RngPatternKind k) {
    if (!p) return 0;
    return (p->kind == k ? 1u : 0u) + count_kind(p->first_child, k) +
           count_kind(p->next, k);
}

size_t total_patterns(const RngPattern* p) {
    if (!p) return 0;
    return 1 + total_patterns(p->first_child) + total_patterns(p->next);
}

TEST(RngParse, LowersASimpleSchema) {
    LeptrisStatus st = LEPTRIS_OK;
    const char schema[] = SCHEMA(
        "<start><element name='book'>"
        "<attribute name='id'/>"
        "<oneOrMore><element name='author'><text/></element></oneOrMore>"
        "</element></start>");
    LeptrisRelaxNG rng = leptris_rng_parse(schema, sizeof(schema) - 1, &st);
    ASSERT_EQ(st, LEPTRIS_OK);
    ASSERT_NE(rng, nullptr);

    const RngGrammar* g = ((struct leptris_relaxng*)rng)->grammar;
    ASSERT_NE(g->start, nullptr);
    EXPECT_EQ(count_kind(g->start, RNG_ELEMENT), 2u);
    EXPECT_EQ(count_kind(g->start, RNG_ATTRIBUTE), 1u);
    EXPECT_EQ(count_kind(g->start, RNG_ONE_OR_MORE), 1u);
    EXPECT_EQ(count_kind(g->start, RNG_TEXT), 1u);
    /* start wrapper (GROUP) + 2 element + attr + repeat + text */
    EXPECT_EQ(total_patterns(g->start), 6u);

    /* The root element pattern carries its name. */
    const RngPattern* book = g->start->first_child;
    ASSERT_NE(book, nullptr);
    EXPECT_EQ(book->kind, RNG_ELEMENT);
    EXPECT_STREQ(book->name, "book");

    leptris_rng_free(rng);
}

TEST(RngParse, RefsAndDefines) {
    LeptrisStatus st = LEPTRIS_OK;
    const char schema[] = SCHEMA(
        "<start><ref name='content'/></start>"
        "<define name='content'>"
        "<element name='e'><text/></element>"
        "</define>");
    LeptrisRelaxNG rng = leptris_rng_parse(schema, sizeof(schema) - 1, &st);
    ASSERT_EQ(st, LEPTRIS_OK);
    ASSERT_NE(rng, nullptr);

    const RngGrammar* g = ((struct leptris_relaxng*)rng)->grammar;
    EXPECT_EQ(count_kind(g->start, RNG_REF), 1u);
    const RngPattern* ref = g->start->first_child;
    ASSERT_NE(ref, nullptr);
    EXPECT_EQ(ref->kind, RNG_REF);
    EXPECT_STREQ(ref->name, "content");

    const RngDefine* d = g->defines;
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(ref->define, d);
    EXPECT_STREQ(d->name, "content");
    ASSERT_NE(d->body, nullptr);
    EXPECT_EQ(d->body->kind, RNG_ELEMENT);

    leptris_rng_free(rng);
}

TEST(RngParse, CombineMergesDefines) {
    LeptrisStatus st = LEPTRIS_OK;
    const char schema[] = SCHEMA(
        "<start><ref name='c'/></start>"
        "<define name='c'><element name='x'><empty/></element></define>"
        "<define name='c' combine='choice'>"
        "<element name='y'><empty/></element></define>");
    LeptrisRelaxNG rng = leptris_rng_parse(schema, sizeof(schema) - 1, &st);
    ASSERT_EQ(st, LEPTRIS_OK);
    ASSERT_NE(rng, nullptr);

    const RngDefine* d = ((struct leptris_relaxng*)rng)->grammar->defines;
    ASSERT_NE(d, nullptr);
    ASSERT_NE(d->body, nullptr);
    EXPECT_EQ(d->body->kind, RNG_CHOICE);
    EXPECT_EQ(count_kind(d->body, RNG_ELEMENT), 2u);

    leptris_rng_free(rng);
}

TEST(RngParse, DataValueParamExceptListMixed) {
    LeptrisStatus st = LEPTRIS_OK;
    const char schema[] = SCHEMA(
        "<start><element name='r'>"
        "<data type='integer'><param name='minInclusive'>0</param>"
        "<except><value>5</value></except></data>"
        "<list><data type='token'/></list>"
        "<mixed><element name='m'><empty/></element></mixed>"
        "<value ns='urn:x'>vx</value>"
        "</element></start>");
    LeptrisRelaxNG rng = leptris_rng_parse(schema, sizeof(schema) - 1, &st);
    ASSERT_EQ(st, LEPTRIS_OK);
    ASSERT_NE(rng, nullptr);

    const RngPattern* root =
        ((struct leptris_relaxng*)rng)->grammar->start->first_child;
    ASSERT_NE(root, nullptr);
    EXPECT_EQ(count_kind(root, RNG_DATA), 2u);
    EXPECT_EQ(count_kind(root, RNG_PARAM), 1u);
    EXPECT_EQ(count_kind(root, RNG_EXCEPT), 1u);
    EXPECT_EQ(count_kind(root, RNG_LIST), 1u);
    EXPECT_EQ(count_kind(root, RNG_MIXED), 1u);
    /* Two VALUE nodes: <except><value>5</value></except> and the
     * direct <value ns='urn:x'>vx</value>. */
    EXPECT_EQ(count_kind(root, RNG_VALUE), 2u);

    /* Find the direct value node and check its content + ns. */
    const RngPattern* v = root->first_child;
    while (v && v->kind != RNG_VALUE) {
        v = v->next;
    }
    ASSERT_NE(v, nullptr);
    EXPECT_STREQ(v->value, "vx");
    EXPECT_STREQ(v->ns, "urn:x");

    leptris_rng_free(rng);
}

TEST(RngParse, RejectsWrongRootNamespace) {
    LeptrisStatus st = LEPTRIS_OK;
    const char schema[] =
        "<grammar xmlns='http://example.com/wrong'><start/></grammar>";
    LeptrisRelaxNG rng = leptris_rng_parse(schema, sizeof(schema) - 1, &st);
    EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);
    EXPECT_EQ(rng, nullptr);
}

TEST(RngParse, RejectsUnknownPatternElement) {
    LeptrisStatus st = LEPTRIS_OK;
    const char schema[] = SCHEMA(
        "<start><element name='e'><bogus/></element></start>");
    LeptrisRelaxNG rng = leptris_rng_parse(schema, sizeof(schema) - 1, &st);
    EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);
    EXPECT_EQ(rng, nullptr);
}

TEST(RngParse, SkipsForeignNamespaceAnnotations) {
    /* RELAX NG §"grammar": elements in a foreign namespace — the
     * DTD-compatibility annotations (a:documentation et al.), or any
     * other foreign element — are ignored. Production schemas
     * (metanorma's isodoc-compile.rng) are saturated with them. */
    LeptrisStatus st = LEPTRIS_OK;
    const char schema[] =
        "<grammar xmlns='" RNGNS "'"
        " xmlns:a='http://relaxng.org/ns/compatibility/annotations/1.0'"
        " datatypeLibrary='http://www.w3.org/2001/XMLSchema-datatypes'>"
        "<start><element name='e'>"
        "<a:documentation>docs</a:documentation>"
        "<attribute name='id'>"
        "<a:documentation>the id</a:documentation>"
        "<data type='token'/>"
        "</attribute>"
        "</element></start></grammar>";
    LeptrisRelaxNG rng = leptris_rng_parse(schema, sizeof(schema) - 1, &st);
    ASSERT_EQ(st, LEPTRIS_OK) << "annotations must be skipped, not rejected";
    ASSERT_NE(rng, nullptr);
    const RngGrammar* g = ((struct leptris_relaxng*)rng)->grammar;
    EXPECT_EQ(count_kind(g->start, RNG_ATTRIBUTE), 1u);
    EXPECT_EQ(count_kind(g->start, RNG_DATA), 1u);
    leptris_rng_free(rng);
}

TEST(RngParse, AnyNameNameClassMatchesAnyElement) {
    /* <element><anyName/> is the wildcard name class (RELAX NG
     * 4.14): biblio.rng's recursive AnyElement define. The grammar
     * carries ns — the root's name class inherits it (#2117) while
     * anyName stays unconstrained, matching the ns'd children. */
    LeptrisStatus st = LEPTRIS_OK;
    const char schema[] =
        "<grammar xmlns='" RNGNS "' ns='urn:t'>"
        "<start><element name='r'>"
        "<oneOrMore><element><anyName/>"
        "<attribute><anyName/></attribute><text/>"
        "</element></oneOrMore>"
        "</element></start></grammar>";
    LeptrisRelaxNG rng = leptris_rng_parse(schema, sizeof(schema) - 1, &st);
    ASSERT_EQ(st, LEPTRIS_OK) << "anyName must parse";
    ASSERT_NE(rng, nullptr);
    const char doc[] = "<r xmlns='urn:t'><x a='1'>t</x><y>b='2'>u</y></r>";
    LeptrisDocument d = leptris_parse_string(doc, sizeof(doc) - 1, NULL);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_rng_validate(rng, d), 1);
    leptris_document_free(d);
    leptris_rng_free(rng);
}

TEST(RngParse, CombineSurvivesAcrossMerges) {
    /* @combine may sit on the FIRST declaration: later same-name
     * defines merge without repeating it. The merge path used to
     * free d->combine and re-store the dangling pointer (ASAN:
     * use-after-free on the metanorma include chain). */
    LeptrisStatus st = LEPTRIS_OK;
    const char schema[] = SCHEMA(
        "<start><ref name='c'/></start>"
        "<define name='c' combine='choice'>"
        "<element name='a'><empty/></element></define>"
        "<define name='c'><element name='b'><empty/></element></define>"
        "<define name='c'><element name='d'><empty/></element></define>");
    LeptrisRelaxNG rng = leptris_rng_parse(schema, sizeof(schema) - 1, &st);
    ASSERT_EQ(st, LEPTRIS_OK);
    ASSERT_NE(rng, nullptr);
    const char doc[] = "<d/>";
    LeptrisDocument d2 = leptris_parse_string(doc, sizeof(doc) - 1, NULL);
    ASSERT_NE(d2, nullptr);
    EXPECT_EQ(leptris_rng_validate(rng, d2), 1);
    leptris_document_free(d2);
    leptris_rng_free(rng);
}

TEST(RngParse, RejectsUncombinedRedefinition) {
    LeptrisStatus st = LEPTRIS_OK;
    const char schema[] = SCHEMA(
        "<start><ref name='c'/></start>"
        "<define name='c'><empty/></define>"
        "<define name='c'><empty/></define>");
    LeptrisRelaxNG rng = leptris_rng_parse(schema, sizeof(schema) - 1, &st);
    EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);
    EXPECT_EQ(rng, nullptr);
}

TEST(RngParse, BareElementRoot) {
    LeptrisStatus st = LEPTRIS_OK;
    const char schema[] =
        "<element name='r' xmlns='" RNGNS "'><text/></element>";
    LeptrisRelaxNG rng = leptris_rng_parse(schema, sizeof(schema) - 1, &st);
    ASSERT_EQ(st, LEPTRIS_OK);
    ASSERT_NE(rng, nullptr);
    const RngPattern* start =
        ((struct leptris_relaxng*)rng)->grammar->start;
    ASSERT_NE(start, nullptr);
    EXPECT_EQ(start->kind, RNG_ELEMENT);
    EXPECT_STREQ(start->name, "r");
    leptris_rng_free(rng);
}


// ---- #878: accumulate multiple errors + expose per-error fields ----

TEST(RngErrors, AccumulatesAndExposesPerError) {
    /* schema declares RELAX NG namespace via xmlns. */
    const char* sch =
        "<element xmlns='http://relaxng.org/ns/structure/1.0' name='r'>"
        "<choice><element name='a'><empty/></element>"
        "<element name='b'><empty/></element></choice></element>";
    LeptrisStatus st = LEPTRIS_OK; LeptrisRelaxNG schema = leptris_rng_parse(
        sch, std::strlen(sch), &st);
    ASSERT_NE(schema, nullptr);
    /* Namespace-less instance: with no grammar ns anywhere, the root's
     * name class is the no-namespace, so an xmlns'd root would
     * short-circuit at one root error (Jing-verified). The ns-less
     * instance reaches the content walk — the multi-error subject. */
    const char* ins = "<r><x/><y/></r>";
    LeptrisDocument doc = leptris_parse_string(
        ins, std::strlen(ins), NULL);
    int valid = leptris_rng_validate(schema, doc);
    EXPECT_EQ(valid, 0);
    /* Two wrong children + the parent-incomplete followup — Jing
     * reports all three; the engine used to stop at the first. */
    EXPECT_EQ(leptris_rng_error_count(schema), 3u);
    /* Each error carries a non-zero line (the offending element's
     * source line) and a Jing-vocabulary message. */
    for (unsigned i = 0; i < 3; i++) {
        EXPECT_GT(leptris_rng_error_line(schema, i), 0u) << i;
        EXPECT_NE(leptris_rng_error_message(schema, i), nullptr) << i;
    }
    EXPECT_NE(strstr(leptris_rng_error_message(schema, 0),
                     "not allowed anywhere"), nullptr);
    EXPECT_NE(strstr(leptris_rng_error_message(schema, 2),
                     "incomplete"), nullptr);
    /* First-error accessor remains backward-compatible. */
    EXPECT_NE(leptris_rng_error(schema), nullptr);
    /* Out-of-range index returns NULL and the count is stable. */
    EXPECT_EQ(leptris_rng_error_message(schema, 99), nullptr);
    leptris_document_free(doc);
    leptris_rng_free(schema);
}

// ---- #1137: optional omitted must stay valid ----------------------

TEST(RngErrors, ErrorReportReturnsTheWholeStructuredList) {
    /* The report shape: ONE call returns the full validation
     * report - every record carrying kind, message, offender,
     * line, and column. No per-index accessor stitching. */
    const char* sch =
        "<element xmlns='http://relaxng.org/ns/structure/1.0' name='r'>"
        "<choice><element name='a'><empty/></element>"
        "<element name='b'><empty/></element></choice></element>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisRelaxNG schema = leptris_rng_parse(sch, std::strlen(sch), &st);
    ASSERT_NE(schema, nullptr);
    /* Namespace-less instance (see AccumulatesAndExposesPerError). */
    const char* ins = "<r><x/><y/></r>";
    LeptrisDocument doc = leptris_parse_string(ins, std::strlen(ins), NULL);
    ASSERT_EQ(leptris_rng_validate(schema, doc), 0);

    const LeptrisRngErrorRecord* report = nullptr;
    size_t n = leptris_rng_error_report(schema, &report);
    ASSERT_EQ(n, 3u);
    ASSERT_NE(report, nullptr);
    EXPECT_STREQ(report[0].kind, "not-allowed-anywhere");
    EXPECT_NE(strstr(report[0].message, "not allowed anywhere"), nullptr);
    EXPECT_STREQ(report[0].offender, "x");
    EXPECT_GT(report[0].line, 0u);
    EXPECT_GE(report[0].column, 0u);
    EXPECT_STREQ(report[2].kind, "incomplete");
    EXPECT_NE(strstr(report[2].message, "incomplete"), nullptr);

    /* A valid document reports an empty report (count 0). */
    const char* ok_ins = "<r><a/></r>";
    LeptrisDocument ok = leptris_parse_string(ok_ins, strlen(ok_ins), NULL);
    ASSERT_EQ(leptris_rng_validate(schema, ok), 1);
    const LeptrisRngErrorRecord* empty = (const LeptrisRngErrorRecord*)1;
    EXPECT_EQ(leptris_rng_error_report(schema, &empty), 0u);

    leptris_document_free(ok);
    leptris_document_free(doc);
    leptris_rng_free(schema);
}

TEST(RngRegression, AttributeListBehindRefIsConsumed) {
    /* basicdoc's Root-Attributes shape: the element's content starts
     * with <ref name="Root-Attributes"/> whose define body is a LIST
     * of attribute patterns. pattern_consumes_attr only scanned a
     * pattern's CHILDREN, so attributes behind a ref were never
     * consumed - every metanorma root attribute was a false
     * "not allowed here". */
    LeptrisStatus st = LEPTRIS_OK;
    const char schema[] = SCHEMA(
        "<start><element name='r'>"
        "<ref name='root-attrs'/>"
        "<text/>"
        "</element></start>"
        "<define name='root-attrs'>"
        "<attribute name='type'><value>semantic</value></attribute>"
        "<attribute name='version'/>"
        "</define>");
    LeptrisRelaxNG rng = leptris_rng_parse(schema, sizeof(schema) - 1, &st);
    ASSERT_EQ(st, LEPTRIS_OK);
    ASSERT_NE(rng, nullptr);
    const char doc[] = "<r version='1' type='semantic'>t</r>";
    LeptrisDocument d = leptris_parse_string(doc, sizeof(doc) - 1, NULL);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_rng_validate(rng, d), 1);
    if (leptris_rng_validate(rng, d) != 1) {
        const LeptrisRngErrorRecord* rep = NULL;
        size_t n = leptris_rng_error_report(rng, &rep);
        for (size_t i = 0; i < n; i++)
            fprintf(stderr, "[dbg] %s %s\n", rep[i].kind, rep[i].message);
    }
    leptris_document_free(d);
    leptris_rng_free(rng);
}

static void check_bookmarks(const char* schema, const char* prefix,
                            const char* suffix, bool id_required = true) {
    LeptrisRelaxNG rng = leptris_rng_parse(schema, strlen(schema), nullptr);
    ASSERT_NE(rng, nullptr);
    struct {
        const char* bookmark;
        const char* kind;
        const char* offender;
    } cases[] = {
        {"<bookmark id='i'/>", nullptr, nullptr},
        {"<bookmark/>", id_required ? "missing-required-attr" : nullptr, "bookmark"},
        {"<bookmark id='i' extra='x'/>", "attr-not-allowed", "bookmark"},
        {"<bookmark id='i'>text</bookmark>", "char-content-invalid", "bookmark"},
        {"<bookmark id='i'><![CDATA[text]]></bookmark>",
         "char-content-invalid", "bookmark"},
        {"<bookmark id='i'><![CDATA[ \t\n]]></bookmark>", nullptr, nullptr},
        {"<bookmark id='i'><bad/></bookmark>", "not-allowed-anywhere", "bad"},
    };
    for (const auto& c : cases) {
        std::string xml = std::string(prefix) + c.bookmark + suffix;
        SCOPED_TRACE(xml);
        for (auto flags : {LEPTRIS_PARSE_DEFAULT, LEPTRIS_PARSE_RECOVER}) {
            LeptrisDocument doc = leptris_parse_string_flags(
                xml.c_str(), xml.size(), flags, nullptr);
            ASSERT_NE(doc, nullptr);
            EXPECT_EQ(leptris_rng_validate(rng, doc), c.kind ? 0 : 1);
            const LeptrisRngErrorRecord* report = nullptr;
            size_t n = leptris_rng_error_report(rng, &report);
            EXPECT_EQ(n, c.kind ? 1u : 0u) << (n ? report[0].message : "");
            if (c.kind && n) {
                EXPECT_STREQ(report[0].kind, c.kind);
                EXPECT_STREQ(report[0].offender, c.offender);
            }
            leptris_document_free(doc);
        }
    }
    leptris_rng_free(rng);
}

TEST(Rng2345, RequiredIdBeforeEmpty) {
    check_bookmarks(SCHEMA(
        "<start><element name='bookmark'><ref name='RequiredId'/>"
        "<empty/></element></start>"
        "<define name='RequiredId'><attribute name='id'/></define>"),
        "", "");
}

TEST(Rng2345, ExplicitGroupAroundRequiredIdAndEmpty) {
    check_bookmarks(SCHEMA(
        "<start><element name='bookmark'><group><ref name='RequiredId'/>"
        "<empty/></group></element></start>"
        "<define name='RequiredId'><attribute name='id'/></define>"),
        "", "");
}

TEST(Rng2345, ReferencedGroupAroundRequiredIdAndEmpty) {
    check_bookmarks(SCHEMA(
        "<start><element name='bookmark'><ref name='Body'/></element></start>"
        "<define name='Body'><group><ref name='RequiredId'/><empty/></group></define>"
        "<define name='RequiredId'><attribute name='id'/></define>"),
        "", "");
}

TEST(Rng2345, OneOrMoreWildcardAttributesBeforeEmpty) {
    const char schema[] = SCHEMA(
        "<start><element name='bookmark'><ref name='Attrs'/><empty/></element></start>"
        "<define name='Attrs'><oneOrMore><attribute><anyName/></attribute>"
        "</oneOrMore></define>");
    LeptrisRelaxNG rng = leptris_rng_parse(schema, sizeof(schema) - 1, nullptr);
    ASSERT_NE(rng, nullptr);
    struct { const char* xml; bool valid; } cases[] = {
        {"<bookmark/>", false},
        {"<bookmark id='i'/>", true},
        {"<bookmark title='t' href='h'/>", true},
    };
    for (const auto& c : cases) {
        SCOPED_TRACE(c.xml);
        LeptrisDocument doc = leptris_parse_string(c.xml, strlen(c.xml), nullptr);
        ASSERT_NE(doc, nullptr);
        EXPECT_EQ(leptris_rng_validate(rng, doc), c.valid ? 1 : 0);
        const LeptrisRngErrorRecord* report = nullptr;
        size_t n = leptris_rng_error_report(rng, &report);
        EXPECT_EQ(n, c.valid ? 0u : 1u);
        if (!c.valid && n) {
            EXPECT_STREQ(report[0].kind, "missing-required-attr");
            EXPECT_STREQ(report[0].offender, "bookmark");
        }
        leptris_document_free(doc);
    }
    leptris_rng_free(rng);
}

TEST(Rng2345, ReferencedIdOrEmptyBeforeEmpty) {
    check_bookmarks(SCHEMA(
        "<start><element name='bookmark'><ref name='BookmarkAttrs'/>"
        "<empty/></element></start>"
        "<define name='BookmarkAttrs'><choice><ref name='RequiredId'/>"
        "<empty/></choice></define>"
        "<define name='RequiredId'><attribute name='id'/></define>"),
        "", "", false);
}

TEST(Rng2345, DirectIdOrEmptyInsideReference) {
    check_bookmarks(SCHEMA(
        "<start><element name='bookmark'><ref name='BookmarkAttrs'/>"
        "<empty/></element></start>"
        "<define name='BookmarkAttrs'><choice><empty/>"
        "<attribute name='id'/></choice></define>"),
        "", "", false);
}

TEST(Rng2345, IndependentGroupedAttributeChoices) {
    // Exercise both the former search depth (12) and selection map size (16).
    for (int count : {13, 20}) {
        std::string schema = "<grammar xmlns='" RNGNS "'>"
            "<start><element name='bookmark'><ref name='BookmarkAttrs'/>"
            "<empty/></element></start><define name='BookmarkAttrs'>";
        std::string xml = "<bookmark";
        for (int i = 0; i < count; ++i) {
            std::string n = std::to_string(i);
            schema += "<choice><group><attribute name='a" + n + "'/>"
                "<attribute name='b" + n + "'/></group>"
                "<group><attribute name='c" + n + "'/>"
                "<attribute name='d" + n + "'/></group></choice>";
            if (i + 1 < count) xml += " c" + n + "='1' d" + n + "='2'";
        }
        schema += "</define></grammar>";
        LeptrisRelaxNG rng = leptris_rng_parse(schema.c_str(), schema.size(), nullptr);
        ASSERT_NE(rng, nullptr);
        std::string last = std::to_string(count - 1);
        std::string left = " a" + last + "='1' b" + last + "='2'";
        std::string right = " c" + last + "='1' d" + last + "='2'";
        struct { std::string attrs; bool valid; } cases[] = {
            {left, true}, {right, true}, {"", false}, {left + right, false},
        };
        for (const auto& c : cases) {
            std::string input = xml + c.attrs + "/>";
            SCOPED_TRACE(input);
            LeptrisDocument doc = leptris_parse_string(input.c_str(), input.size(), nullptr);
            ASSERT_NE(doc, nullptr);
            EXPECT_EQ(leptris_rng_validate(rng, doc), c.valid ? 1 : 0);
            const LeptrisRngErrorRecord* report = nullptr;
            size_t n = leptris_rng_error_report(rng, &report);
            EXPECT_EQ(n, c.valid ? 0u : 1u);
            if (!c.valid && n) EXPECT_STREQ(report[0].offender, "bookmark");
            leptris_document_free(doc);
        }
        leptris_rng_free(rng);
    }
}

TEST(Rng2345, OptionalAttributeGroupRequiresBothMembersWhenPresent) {
    const char schema[] = SCHEMA(
        "<start><element name='bookmark'><ref name='BookmarkAttrs'/>"
        "<empty/></element></start>"
        "<define name='BookmarkAttrs'><optional><group>"
        "<attribute name='id'/><attribute name='type'/>"
        "</group></optional></define>");
    LeptrisRelaxNG rng = leptris_rng_parse(schema, sizeof(schema) - 1, nullptr);
    ASSERT_NE(rng, nullptr);
    struct {
        const char* xml;
        const char* missing;
    } cases[] = {
        {"<bookmark/>", nullptr},
        {"<bookmark id='i'/>", "type"},
        {"<bookmark type='x'/>", "id"},
        {"<bookmark type='x' id='i'/>", nullptr},
    };
    for (const auto& c : cases) {
        SCOPED_TRACE(c.xml);
        LeptrisDocument doc = leptris_parse_string(c.xml, strlen(c.xml), nullptr);
        ASSERT_NE(doc, nullptr);
        EXPECT_EQ(leptris_rng_validate(rng, doc), c.missing ? 0 : 1);
        const LeptrisRngErrorRecord* report = nullptr;
        size_t n = leptris_rng_error_report(rng, &report);
        EXPECT_EQ(n, c.missing ? 1u : 0u);
        if (c.missing && n) {
            EXPECT_STREQ(report[0].kind, "missing-required-attr");
            EXPECT_STREQ(report[0].offender, "bookmark");
            EXPECT_NE(strstr(report[0].message, c.missing), nullptr);
        }
        leptris_document_free(doc);
    }
    leptris_rng_free(rng);
}

static void check_bookmark_choice(const char* schema) {
    LeptrisRelaxNG rng = leptris_rng_parse(schema, strlen(schema), nullptr);
    ASSERT_NE(rng, nullptr);
    struct { const char* xml; int valid; } cases[] = {
        {"<bookmark/>", 1},
        {"<bookmark id='i' type='x'/>", 1},
        {"<bookmark href='link' title='t'/>", 1},
        {"<bookmark id='i'/>", 0},
        {"<bookmark href='link'/>", 0},
        {"<bookmark id='i' title='t'/>", 0},
        {"<bookmark id='i' type='x' href='link' title='t'/>", 0},
    };
    for (const auto& c : cases) {
        SCOPED_TRACE(c.xml);
        LeptrisDocument doc = leptris_parse_string(c.xml, strlen(c.xml), nullptr);
        ASSERT_NE(doc, nullptr);
        EXPECT_EQ(leptris_rng_validate(rng, doc), c.valid);
        const LeptrisRngErrorRecord* report = nullptr;
        size_t n = leptris_rng_error_report(rng, &report);
        EXPECT_EQ(n, c.valid ? 0u : 1u);
        if (!c.valid && n) {
            EXPECT_STREQ(report[0].offender, "bookmark");
            EXPECT_STREQ(report[0].kind, "attr-not-allowed");
        }
        leptris_document_free(doc);
    }
    leptris_rng_free(rng);
}

TEST(Rng2345, OptionalAttributeChoiceSelectsOneWholeGroup) {
    check_bookmark_choice(SCHEMA(
        "<start><element name='bookmark'><ref name='BookmarkAttrs'/>"
        "<empty/></element></start>"
        "<define name='BookmarkAttrs'><optional><choice>"
        "<group><attribute name='id'/><attribute name='type'/></group>"
        "<group><attribute name='href'/><attribute name='title'/></group>"
        "</choice></optional></define>"));
}

TEST(Rng2345, OptionalReferenceSelectsOneWholeAttributeBranch) {
    check_bookmark_choice(SCHEMA(
        "<start><element name='bookmark'><ref name='BookmarkAttrs'/>"
        "<empty/></element></start>"
        "<define name='BookmarkAttrs'><optional><ref name='Target'/></optional></define>"
        "<define name='Target'><choice><ref name='Local'/><ref name='Link'/></choice></define>"
        "<define name='Local'><attribute name='id'/><attribute name='type'/></define>"
        "<define name='Link'><attribute name='href'/><attribute name='title'/></define>"));
}

TEST(Rng2345, InterleavedRequiredIdBeforeEmpty) {
    check_bookmarks(SCHEMA(
        "<start><element name='bookmark'><ref name='BookmarkAttrs'/>"
        "<empty/></element></start>"
        "<define name='BookmarkAttrs'><interleave><attribute name='id'/>"
        "<optional><attribute name='type'/></optional></interleave></define>"),
        "", "");
}

TEST(Rng2345, NestedMBxIFBookmarkKeepsListAndClauseInPlace) {
    // A failed bookmark must not cause recovery to skip the enclosing ul
    // or the following recursive clause.
    check_bookmarks(SCHEMA(
        "<start><element name='sections'><ref name='Clause'/></element></start>"
        "<define name='Clause'><element name='clause'>"
        "<optional><group><element name='title'><text/></element>"
        "<element name='ul'><oneOrMore><element name='li'>"
        "<element name='p'><mixed><zeroOrMore><ref name='Bookmark'/>"
        "</zeroOrMore></mixed></element></element></oneOrMore></element>"
        "<ref name='Clause'/></group></optional></element></define>"
        "<define name='Bookmark'><element name='bookmark'>"
        "<ref name='BookmarkAttrs'/><empty/></element></define>"
        "<define name='BookmarkAttrs'><ref name='RequiredId'/>"
        "<optional><attribute name='type'/></optional></define>"
        "<define name='RequiredId'><attribute name='id'/></define>"),
        "<sections><clause><title>MBx-IF</title><ul><li><p>See ",
        "</p></li></ul><clause/></clause></sections>");
}

TEST(RngRegression, RootAttrsBehindDefineElement) {
    /* The metanorma shape: start -> ref -> define -> element, with
     * the element's FIRST content child a ref to an attribute-list
     * define. Gate 1159's fix covered the direct case; this one
     * reproduces the isodoc-compile divergence (false "found
     * attribute flavor ..." on the real chain). */
    LeptrisStatus st = LEPTRIS_OK;
    const char schema[] = SCHEMA(
        "<start><ref name='standard-document'/></start>"
        "<define name='standard-document'>"
        "<element name='metanorma'>"
        "<ref name='root-attrs'/>"
        "<ref name='bibdata'/>"
        "</element></define>"
        "<define name='root-attrs'>"
        "<attribute name='type'><value>semantic</value></attribute>"
        "<attribute name='version'/>"
        "</define>"
        "<define name='bibdata'>"
        "<element name='bibdata'><text/></element>"
        "</define>");
    LeptrisRelaxNG rng = leptris_rng_parse(schema, sizeof(schema) - 1, &st);
    ASSERT_EQ(st, LEPTRIS_OK) << leptris_last_error();
    ASSERT_NE(rng, nullptr);
    const char doc[] =
        "<metanorma version='1' type='semantic'><bibdata>b</bibdata>"
        "</metanorma>";
    LeptrisDocument d = leptris_parse_string(doc, sizeof(doc) - 1, NULL);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_rng_validate(rng, d), 1);
    if (leptris_rng_validate(rng, d) != 1) {
        const LeptrisRngErrorRecord* rep = NULL;
        size_t n = leptris_rng_error_report(rng, &rep);
        for (size_t i = 0; i < n; i++)
            fprintf(stderr, "[dbg] %s:%ld:%ld %s\n", rep[i].kind,
                    (long)rep[i].line, (long)rep[i].column,
                    rep[i].message);
    }
    leptris_document_free(d);
    leptris_rng_free(rng);
}

TEST(RngRegression, RootAttrsNamespacedForm) {
    /* The real chain's namespace form: grammar default ns=... and
     * the instance root carrying xmlns=... - does the element/attr
     * matching still see Root-Attributes? */
    LeptrisStatus st = LEPTRIS_OK;
    const char schema[] =
        "<grammar xmlns='http://relaxng.org/ns/structure/1.0'"
        " ns='https://www.metanorma.org/ns/standoc'>"
        "<start><ref name='standard-document'/></start>"
        "<define name='standard-document'>"
        "<element name='metanorma'>"
        "<ref name='root-attrs'/>"
        "<ref name='bibdata'/>"
        "</element></define>"
        "<define name='root-attrs'>"
        "<attribute name='type'><choice>"
        "<value>semantic</value><value>presentation</value>"
        "</choice></attribute>"
        "<attribute name='version'/>"
        "<attribute name='schema-version'/>"
        "<attribute name='flavor'/>"
        "</define>"
        "<define name='bibdata'>"
        "<element name='bibdata'><text/></element>"
        "</define></grammar>";
    LeptrisRelaxNG rng = leptris_rng_parse(schema, sizeof(schema) - 1, &st);
    ASSERT_EQ(st, LEPTRIS_OK) << leptris_last_error();
    ASSERT_NE(rng, nullptr);
    const char doc[] =
        "<metanorma xmlns='https://www.metanorma.org/ns/standoc'"
        " version='1' type='semantic' schema-version='v2' flavor='standoc'>"
        "<bibdata>b</bibdata></metanorma>";
    LeptrisDocument d = leptris_parse_string(doc, sizeof(doc) - 1, NULL);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_rng_validate(rng, d), 1);
    if (leptris_rng_validate(rng, d) != 1) {
        const LeptrisRngErrorRecord* rep = NULL;
        size_t n = leptris_rng_error_report(rng, &rep);
        for (size_t i = 0; i < n; i++)
            fprintf(stderr, "[dbg] %s:%ld:%ld %s\n", rep[i].kind,
                    (long)rep[i].line, (long)rep[i].column,
                    rep[i].message);
    }
    leptris_document_free(d);
    leptris_rng_free(rng);
}

TEST(RngRegression, AttributeCellDoesNotBlockChildWalk) {
    /* The bibdata divergence shape: element content = [ref to an
     * attribute-list define, element child]. The diagnostic walk
     * treated the attribute cell as non-nullable and BLOCKED there,
     * so the valid child rendered "not allowed here; expected ...
     * bibdata ..." - contradictory. Attributes never gate element
     * order. */
    LeptrisStatus st = LEPTRIS_OK;
    const char schema[] = SCHEMA(
        "<start><element name='r'>"
        "<ref name='attrs'/>"
        "<ref name='bib'/>"
        "</element></start>"
        "<define name='attrs'>"
        "<attribute name='type'/>"
        "</define>"
        "<define name='bib'>"
        "<element name='bibdata'><text/></element>"
        "</define>");
    LeptrisRelaxNG rng = leptris_rng_parse(schema, sizeof(schema) - 1, &st);
    ASSERT_EQ(st, LEPTRIS_OK) << leptris_last_error();
    ASSERT_NE(rng, nullptr);
    const char doc[] = "<r type='t'><bibdata>b</bibdata></r>";
    LeptrisDocument d = leptris_parse_string(doc, sizeof(doc) - 1, NULL);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_rng_validate(rng, d), 1);
    if (leptris_rng_validate(rng, d) != 1) {
        const LeptrisRngErrorRecord* rep = NULL;
        size_t n = leptris_rng_error_report(rng, &rep);
        for (size_t i = 0; i < n; i++)
            fprintf(stderr, "[dbg] %s:%ld %s\n", rep[i].kind,
                    (long)rep[i].line, rep[i].message);
    }
    /* The incomplete form reports the missing child, not a bogus
     * not-allowed-here for the present one. */
    const char doc2[] = "<r type='t'/>";
    LeptrisDocument d2 = leptris_parse_string(doc2, sizeof(doc2) - 1, NULL);
    ASSERT_NE(d2, nullptr);
    EXPECT_EQ(leptris_rng_validate(rng, d2), 0);
    const LeptrisRngErrorRecord* rep2 = NULL;
    size_t n2 = leptris_rng_error_report(rng, &rep2);
    ASSERT_GT(n2, 0u);
    EXPECT_NE(strstr(rep2[0].message, "incomplete"), nullptr)
        << rep2[0].message;
    leptris_document_free(d2);
    leptris_document_free(d);
    leptris_rng_free(rng);
}

TEST(RngRegression, DefineBodyListDrivesTheDiagnosticWalk) {
    /* metanorma's isodoc.rng shape: the metanorma element's content
     * refs Root-Attributes (a define whose body is a LIST of
     * attribute patterns), bibdata, optional metanorma-extension,
     * then DocumentBody (a define body LIST: optional preface +
     * sections). A failure INSIDE bibdata must diagnose there -
     * never as a top-level "bibdata not allowed here" whose own
     * expected list names bibdata. */
    const char* sch = SCHEMA(
        "<start><element name='r'>"
        "<ref name='attrs'/>"
        "<ref name='bib'/>"
        "<optional><ref name='misc'/></optional>"
        "<ref name='body'/>"
        "</element></start>"
        "<define name='attrs'>"
        "<attribute name='version'/>"
        "<attribute name='type'><choice>"
        "<value>semantic</value><value>presentation</value>"
        "</choice></attribute>"
        "</define>"
        "<define name='bib'>"
        "<element name='bibdata'><ref name='bibkids'/></element>"
        "</define>"
        "<define name='bibkids'>"
        "<optional><element name='title'><text/></element></optional>"
        "<element name='language'><text/></element>"
        "</define>"
        "<define name='misc'>"
        "<element name='metanorma-extension'>"
        "<oneOrMore><ref name='any'/></oneOrMore>"
        "</element>"
        "</define>"
        "<define name='any'>"
        "<element><anyName/><zeroOrMore><choice>"
        "<attribute><anyName/></attribute><text/>"
        "</choice></zeroOrMore></element>"
        "</define>"
        "<define name='body'>"
        "<optional><element name='preface'><text/></element></optional>"
        "<element name='sections'><text/></element>"
        "</define>");
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisRelaxNG rng = leptris_rng_parse(sch, strlen(sch), &st);
    ASSERT_EQ(st, LEPTRIS_OK) << leptris_last_error();
    ASSERT_NE(rng, nullptr);

    /* Invalid only inside bibdata: the sole reported error is the
     * stray child there; every well-placed sibling stays silent. */
    const char doc[] =
        "<r version='1' type='semantic'>"
        "<bibdata><title>T</title><language>en</language><bad/></bibdata>"
        "<metanorma-extension><semantic-metadata>x</semantic-metadata>"
        "</metanorma-extension>"
        "<sections>S</sections>"
        "</r>";
    LeptrisDocument d = leptris_parse_string(doc, strlen(doc), NULL);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_rng_validate(rng, d), 0);
    const LeptrisRngErrorRecord* rep = NULL;
    size_t n = leptris_rng_error_report(rng, &rep);
    ASSERT_GT(n, 0u);
    int saw_bad = 0;
    for (size_t i = 0; i < n; i++) {
        if (strstr(rep[i].message, "bad")) saw_bad = 1;
        EXPECT_EQ(strstr(rep[i].message, "bibdata\" not allowed"), nullptr)
            << rep[i].message;
        EXPECT_EQ(strstr(rep[i].message, "metanorma-extension"), nullptr)
            << rep[i].message;
        EXPECT_EQ(strstr(rep[i].message, "sections\" not allowed"), nullptr)
            << rep[i].message;
        EXPECT_EQ(strstr(rep[i].message, "semantic-metadata"), nullptr)
            << rep[i].message;
    }
    EXPECT_EQ(saw_bad, 1);

    /* The same document without the stray child validates (verdict
     * path over the same ref/list/anyName shapes). */
    const char doc2[] =
        "<r version='1' type='semantic'>"
        "<bibdata><title>T</title><language>en</language></bibdata>"
        "<metanorma-extension><semantic-metadata>x</semantic-metadata>"
        "</metanorma-extension>"
        "<sections>S</sections>"
        "</r>";
    LeptrisDocument d2 = leptris_parse_string(doc2, strlen(doc2), NULL);
    ASSERT_NE(d2, nullptr);
    EXPECT_EQ(leptris_rng_validate(rng, d2), 1);
    leptris_document_free(d2);
    leptris_document_free(d);
    leptris_rng_free(rng);
}

TEST(RngRegression, AnyNameElementConsumedByDiagWalk) {
    /* An <element><anyName/> wildcard reached through a ref inside
     * a repeat wrapper: the diagnostic walk must consume any child
     * name and report the real failure (the missing required
     * sibling), not "not allowed anywhere". */
    const char* sch = SCHEMA(
        "<start><element name='r'>"
        "<oneOrMore><ref name='any'/></oneOrMore>"
        "<element name='tail'><text/></element>"
        "</element></start>"
        "<define name='any'>"
        "<element><anyName/><zeroOrMore><choice>"
        "<attribute><anyName/></attribute><text/>"
        "</choice></zeroOrMore></element>"
        "</define>");
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisRelaxNG rng = leptris_rng_parse(sch, strlen(sch), &st);
    ASSERT_EQ(st, LEPTRIS_OK) << leptris_last_error();
    ASSERT_NE(rng, nullptr);
    const char doc[] = "<r><foo whatever='1'>a</foo></r>";
    LeptrisDocument d = leptris_parse_string(doc, strlen(doc), NULL);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_rng_validate(rng, d), 0);
    const LeptrisRngErrorRecord* rep = NULL;
    size_t n = leptris_rng_error_report(rng, &rep);
    ASSERT_GT(n, 0u);
    EXPECT_EQ(n, 1u);
    EXPECT_NE(strstr(rep[0].message, "incomplete"), nullptr)
        << rep[0].message;
    EXPECT_NE(strstr(rep[0].message, "tail"), nullptr) << rep[0].message;
    EXPECT_EQ(strstr(rep[0].message, "foo"), nullptr) << rep[0].message;
    leptris_document_free(d);
    leptris_rng_free(rng);
}

TEST(RngRegression, AttrValueConstraintBehindRefIsEnforcedAndEnumerated) {
    /* metanorma's ParagraphAttributes shape: the attribute's value
     * leaves live behind a ref (Alignments). The verdict must
     * enforce them, and the diagnostic must enumerate the allowed
     * values sorted, or-joined - Jing's formatDataDerivFailures. */
    const char* sch = SCHEMA(
        "<start><element name='r'>"
        "<optional><attribute name='align'><ref name='vals'/></attribute>"
        "</optional><text/></element></start>"
        "<define name='vals'><choice>"
        "<value>right</value><value>left</value>"
        "<value>center</value><value>justified</value>"
        "</choice></define>");
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisRelaxNG rng = leptris_rng_parse(sch, strlen(sch), &st);
    ASSERT_EQ(st, LEPTRIS_OK) << leptris_last_error();
    ASSERT_NE(rng, nullptr);
    const char doc[] = "<r align='mid-air'>t</r>";
    LeptrisDocument d = leptris_parse_string(doc, strlen(doc), NULL);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_rng_validate(rng, d), 0);
    const LeptrisRngErrorRecord* rep = NULL;
    size_t n = leptris_rng_error_report(rng, &rep);
    ASSERT_GT(n, 0u);
    EXPECT_NE(strstr(rep[0].message,
        "value of attribute \"align\" is invalid; must be equal "
        "to \"center\", \"justified\", \"left\" or \"right\""),
        nullptr) << rep[0].message;
    const char ok[] = "<r align='center'>t</r>";
    LeptrisDocument d2 = leptris_parse_string(ok, strlen(ok), NULL);
    ASSERT_NE(d2, nullptr);
    EXPECT_EQ(leptris_rng_validate(rng, d2), 1);
    leptris_document_free(d2);
    leptris_document_free(d);
    leptris_rng_free(rng);
}

TEST(RngRegression, PositionErrorStillReportsAttributeErrors) {
    /* leptris#1704 (Jing parity): an element that fails its
     * position (p under sections) must STILL get its attributes
     * validated — against its own definition — or schema-attribute
     * constraints (align enums) go invisible exactly where
     * documents are most broken. Jing reports both, position
     * first. */
    const char* sch = SCHEMA(
        "<start><element name='r'>"
        "<element name='clause'><text/></element>"
        "</element></start>"
        "<define name='p'>"
        "<optional><attribute name='align'><ref name='vals'/></attribute>"
        "</optional><text/></define>"
        "<define name='vals'><choice>"
        "<value>right</value><value>left</value>"
        "<value>center</value><value>justified</value>"
        "</choice></define>");
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisRelaxNG rng = leptris_rng_parse(sch, strlen(sch), &st);
    ASSERT_EQ(st, LEPTRIS_OK) << leptris_last_error();
    ASSERT_NE(rng, nullptr);
    const char doc[] = "<r><p align='mid-air'>t</p></r>";
    LeptrisDocument d = leptris_parse_string(doc, strlen(doc), NULL);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_rng_validate(rng, d), 0);
    const LeptrisRngErrorRecord* rep = NULL;
    size_t n = leptris_rng_error_report(rng, &rep);
    ASSERT_GE(n, 2u) << "expected position AND attribute errors";
    EXPECT_NE(strstr(rep[0].message, "element \"p\" not allowed"),
              nullptr) << rep[0].message;
    EXPECT_NE(strstr(rep[1].message,
        "value of attribute \"align\" is invalid"),
        nullptr) << rep[1].message;
    leptris_document_free(d);
    leptris_rng_free(rng);
}

TEST(RngRegression, IncompleteNamesTheFirstRequiredElement) {
    /* Jing matchEndTag: requiredElementNames() - the first
     * non-nullable position's names (choice intersects, group
     * takes the leftmost non-nullable member); optional siblings
     * never appear in the message. */
    const char* sch = SCHEMA(
        "<start><element name='r'>"
        "<optional><element name='title'><text/></element></optional>"
        "<element name='owner'><text/></element>"
        "<optional><element name='scope'><text/></element></optional>"
        "</element></start>");
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisRelaxNG rng = leptris_rng_parse(sch, strlen(sch), &st);
    ASSERT_EQ(st, LEPTRIS_OK) << leptris_last_error();
    ASSERT_NE(rng, nullptr);
    const char doc[] = "<r><title>t</title></r>";
    LeptrisDocument d = leptris_parse_string(doc, strlen(doc), NULL);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_rng_validate(rng, d), 0);
    const LeptrisRngErrorRecord* rep = NULL;
    size_t n = leptris_rng_error_report(rng, &rep);
    ASSERT_GT(n, 0u);
    EXPECT_NE(strstr(rep[0].message,
        "element \"r\" incomplete; missing required element "
        "\"owner\""), nullptr) << rep[0].message;
    leptris_document_free(d);
    leptris_rng_free(rng);
}

TEST(RngRegression, DeepAttrErrorThroughNestedRefsIsReported) {
    /* A value-constrained attribute on an element reached through
     * nested refs (sections -> clause -> p): the diagnostic walk
     * must descend and report it, not fail silently. */
    const char* sch = SCHEMA(
        "<start><element name='r'>"
        "<ref name='body'/>"
        "</element></start>"
        "<define name='body'><ref name='sect'/></define>"
        "<define name='sect'><element name='clause'>"
        "<element name='p'>"
        "<optional><attribute name='align'><ref name='vals'/>"
        "</attribute></optional>"
        "<text/></element>"
        "</element></define>"
        "<define name='vals'><choice>"
        "<value>left</value><value>right</value>"
        "</choice></define>");
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisRelaxNG rng = leptris_rng_parse(sch, strlen(sch), &st);
    ASSERT_EQ(st, LEPTRIS_OK) << leptris_last_error();
    ASSERT_NE(rng, nullptr);
    const char doc[] = "<r><clause><p align='mid-air'>t</p></clause></r>";
    LeptrisDocument d = leptris_parse_string(doc, strlen(doc), NULL);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_rng_validate(rng, d), 0);
    const LeptrisRngErrorRecord* rep = NULL;
    size_t n = leptris_rng_error_report(rng, &rep);
    ASSERT_GT(n, 0u);
    EXPECT_NE(strstr(rep[0].message, "attribute \"align\""), nullptr)
        << rep[0].message;
    leptris_document_free(d);
    leptris_rng_free(rng);
}

TEST(RngRegression, OmittedOptionalElementStaysValid) {
    /* v1.9.179 regression: the speculative probe of an omitted
     * <optional> child poisoned the matcher's failed short-circuit,
     * turning valid documents invalid. */
    const char* sch =
        "<element name='library' xmlns='" RNGNS "'>"
        "<oneOrMore><element name='book'>"
        "<attribute name='id'><text/></attribute>"
        "<optional><element name='title'><text/></element></optional>"
        "<element name='author'><text/></element>"
        "</element></oneOrMore></element>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisRelaxNG rng = leptris_rng_parse(sch, strlen(sch), &st);
    ASSERT_NE(rng, nullptr);
    const char* ins =
        "<library><book id='1'><author>A</author></book></library>";
    LeptrisDocument d = leptris_parse_string(ins, strlen(ins), NULL);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_rng_validate(rng, d), 1)
        << "omitted optional must validate (Jing: valid)";
    /* The title PRESENT form stays valid too. */
    const char* ins2 =
        "<library><book id='1'><title>T</title><author>A</author>"
        "</book></library>";
    LeptrisDocument d2 = leptris_parse_string(ins2, strlen(ins2), NULL);
    ASSERT_NE(d2, nullptr);
    EXPECT_EQ(leptris_rng_validate(rng, d2), 1);
    leptris_document_free(d);
    leptris_document_free(d2);
    leptris_rng_free(rng);
}

// ---- #1126: structured kinds on the diag records ------------------

TEST(RngDiagKinds, CorpusCasesCarryTheirKinds) {
    /* 003: <r><c/></r> vs choice(a|b) — child error then parent
     * incomplete. */
    {
        const char* sch =
            "<element xmlns='" RNGNS "' name='r'>"
            "<choice><element name='a'><empty/></element>"
            "<element name='b'><empty/></element></choice>"
            "</element>";
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisRelaxNG rng = leptris_rng_parse(sch, strlen(sch), &st);
        ASSERT_NE(rng, nullptr);
        const char* ins = "<r><c/></r>";
        LeptrisDocument d = leptris_parse_string(ins, strlen(ins), NULL);
        ASSERT_NE(d, nullptr);
        EXPECT_EQ(leptris_rng_validate(rng, d), 0);
        struct leptris_relaxng* r = (struct leptris_relaxng*)rng;
        ASSERT_EQ(r->diag_count, 2);
        EXPECT_EQ(r->diags[0].kind, LEPTRIS_DIAG_NOT_ALLOWED_ANYWHERE);
        EXPECT_EQ(r->diags[1].kind, LEPTRIS_DIAG_INCOMPLETE);
        leptris_document_free(d);
        leptris_rng_free(rng);
    }
    /* 006: group(a,b) vs <b/><a/> — not-allowed-yet + overflow. */
    {
        const char* sch =
            "<element xmlns='" RNGNS "' name='r'>"
            "<group><element name='a'><empty/></element>"
            "<element name='b'><empty/></element></group>"
            "</element>";
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisRelaxNG rng = leptris_rng_parse(sch, strlen(sch), &st);
        ASSERT_NE(rng, nullptr);
        const char* ins = "<r><b/><a/></r>";
        LeptrisDocument d = leptris_parse_string(ins, strlen(ins), NULL);
        ASSERT_NE(d, nullptr);
        EXPECT_EQ(leptris_rng_validate(rng, d), 0);
        struct leptris_relaxng* r = (struct leptris_relaxng*)rng;
        ASSERT_EQ(r->diag_count, 2);
        EXPECT_EQ(r->diags[0].kind, LEPTRIS_DIAG_NOT_ALLOWED_YET);
        EXPECT_EQ(r->diags[1].kind, LEPTRIS_DIAG_NOT_ALLOWED_HERE);
        leptris_document_free(d);
        leptris_rng_free(rng);
    }
    /* 009 / 017 / 000 / 001: character content, attr value, missing
     * attr, extra attr. */
    {
        const char* sch =
            "<element xmlns='" RNGNS "' name='n'>"
            "<data type='integer'/></element>";
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisRelaxNG rng = leptris_rng_parse(sch, strlen(sch), &st);
        ASSERT_NE(rng, nullptr);
        const char* ins = "<n>x</n>";
        LeptrisDocument d = leptris_parse_string(ins, strlen(ins), NULL);
        ASSERT_NE(d, nullptr);
        EXPECT_EQ(leptris_rng_validate(rng, d), 0);
        struct leptris_relaxng* r = (struct leptris_relaxng*)rng;
        ASSERT_EQ(r->diag_count, 1);
        EXPECT_EQ(r->diags[0].kind, LEPTRIS_DIAG_CHAR_CONTENT_INVALID);
        leptris_document_free(d);
        leptris_rng_free(rng);
    }
    {
        const char* sch =
            "<element xmlns='" RNGNS "' name='v'><value>yes</value></element>";
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisRelaxNG rng = leptris_rng_parse(sch, strlen(sch), &st);
        ASSERT_NE(rng, nullptr);
        const char* ins = "<v>no</v>";
        LeptrisDocument d = leptris_parse_string(ins, strlen(ins), NULL);
        ASSERT_NE(d, nullptr);
        EXPECT_EQ(leptris_rng_validate(rng, d), 0);
        struct leptris_relaxng* r = (struct leptris_relaxng*)rng;
        ASSERT_EQ(r->diag_count, 1);
        EXPECT_EQ(r->diags[0].kind, LEPTRIS_DIAG_CHAR_CONTENT_INVALID);
        leptris_document_free(d);
        leptris_rng_free(rng);
    }
    {
        const char* sch =
            "<element xmlns='" RNGNS "' name='a'><attribute name='x'/></element>";
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisRelaxNG rng = leptris_rng_parse(sch, strlen(sch), &st);
        ASSERT_NE(rng, nullptr);
        const char* ins = "<a/>";
        LeptrisDocument d = leptris_parse_string(ins, strlen(ins), NULL);
        ASSERT_NE(d, nullptr);
        EXPECT_EQ(leptris_rng_validate(rng, d), 0);
        struct leptris_relaxng* r = (struct leptris_relaxng*)rng;
        ASSERT_EQ(r->diag_count, 1);
        EXPECT_EQ(r->diags[0].kind, LEPTRIS_DIAG_MISSING_REQUIRED_ATTR);
        leptris_document_free(d);
        leptris_rng_free(rng);
    }
    {
        const char* sch =
            "<element xmlns='" RNGNS "' name='a'><empty/></element>";
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisRelaxNG rng = leptris_rng_parse(sch, strlen(sch), &st);
        ASSERT_NE(rng, nullptr);
        const char* ins = "<a x='1'/>";
        LeptrisDocument d = leptris_parse_string(ins, strlen(ins), NULL);
        ASSERT_NE(d, nullptr);
        EXPECT_EQ(leptris_rng_validate(rng, d), 0);
        struct leptris_relaxng* r = (struct leptris_relaxng*)rng;
        ASSERT_EQ(r->diag_count, 1);
        EXPECT_EQ(r->diags[0].kind, LEPTRIS_DIAG_ATTR_NOT_ALLOWED);
        leptris_document_free(d);
        leptris_rng_free(rng);
    }
}
}  // namespace

/* ---- phase 2: the core validator ------------------------------ */

static int validates(const char* schema_body, const char* doc) {
    LeptrisStatus st = LEPTRIS_OK;
    char sch[2048];
    snprintf(sch, sizeof(sch), "<grammar xmlns='%s'>%s</grammar>",
             RNGNS, schema_body);
    LeptrisRelaxNG rng = leptris_rng_parse(sch, strlen(sch), &st);
    if (!rng) return -1;
    LeptrisDocument d = leptris_parse_string(doc, strlen(doc), &st);
    if (!d) { leptris_rng_free(rng); return -2; }
    int ok = leptris_rng_validate(rng, d);
    leptris_document_free(d);
    leptris_rng_free(rng);
    return ok;
}

TEST(RngNameClass, ChoiceOfNamesIsSeparateFromContentChoice) {
    const char* schema =
        "<start ns='urn:a'><element xmlns:b='urn:b'>"
        "<note xmlns='urn:annotation'/>"
        "<choice><name> one </name><choice><name>b:two</name>"
        "<name ns=''>three</name></choice></choice>"
        "<choice><empty/><element name='child'><empty/></element></choice>"
        "</element></start>";
    EXPECT_EQ(validates(schema, "<one xmlns='urn:a'><child/></one>"), 1);
    EXPECT_EQ(validates(schema, "<q:two xmlns:q='urn:b'/>"), 1);
    EXPECT_EQ(validates(schema, "<three/>"), 1);
    EXPECT_EQ(validates(schema, "<one/>"), 0);
    EXPECT_EQ(validates(schema, "<two xmlns='urn:a'/>"), 0);
    EXPECT_EQ(validates(schema, "<three><bad/></three>"), 0);
}

TEST(RngNameClass, AnyNameSubtractsNamesAndNamespaces) {
    const char* schema =
        "<start><element><anyName><except><name>blocked</name>"
        "<nsName ns='urn:x'><except><name>allowed</name></except></nsName>"
        "</except></anyName><empty/></element></start>";
    EXPECT_EQ(validates(schema, "<blocked/>"), 0);
    EXPECT_EQ(validates(schema, "<blocked xmlns='urn:y'/>"), 1);
    EXPECT_EQ(validates(schema, "<other xmlns='urn:x'/>"), 0);
    EXPECT_EQ(validates(schema, "<allowed xmlns='urn:x'/>"), 1);
}

TEST(RngNameClass, EmptyNamespaceWildcardAndExactNameInOneChoice) {
    const char* schema =
        "<start ns='urn:x'><element><choice><nsName ns=''/>"
        "<name>item</name></choice><empty/></element></start>";
    EXPECT_EQ(validates(schema, "<other/>"), 1);
    EXPECT_EQ(validates(schema, "<item xmlns='urn:x'/>"), 1);
    EXPECT_EQ(validates(schema, "<other xmlns='urn:x'/>"), 0);
}

TEST(RngNameClass, AttributeNamesUseExpandedNamesAndCheckValues) {
    const char* schema =
        "<start><element ns='urn:a' xmlns:s='urn:a'><name>r</name>"
        "<attribute name='plain'/><attribute><choice><name>id</name>"
        "<name ns=''>code</name></choice>"
        "<choice><value>yes</value><value>no</value></choice></attribute>"
        "<attribute name='s:flag'/></element></start>";
    const std::string prefix =
        "<r xmlns='urn:a' xmlns:p='urn:a' xmlns:q='urn:b' plain='x' p:flag='1' ";
    EXPECT_EQ(validates(schema, (prefix + "p:id='yes'/>").c_str()), 1);
    EXPECT_EQ(validates(schema, (prefix + "code='no'/>").c_str()), 1);
    EXPECT_EQ(validates(schema, (prefix + "/>").c_str()), 0);
    EXPECT_EQ(validates(schema, (prefix + "id='yes'/>").c_str()), 0);
    EXPECT_EQ(validates(schema, (prefix + "q:id='yes'/>").c_str()), 0);
    EXPECT_EQ(validates(schema, (prefix + "p:id='bad'/>").c_str()), 0);
    EXPECT_EQ(validates(schema, (prefix + "p:id='yes' code='no'/>").c_str()), 0);
}

TEST(RngNameClass, RepeatedAttributeWildcardsRequireAnAllowedName) {
    const char* schema =
        "<start><element name='r'><oneOrMore><attribute>"
        "<nsName ns='urn:x'><except><choice><name>id</name><name>flag</name>"
        "</choice></except></nsName></attribute></oneOrMore>"
        "<zeroOrMore><attribute><anyName><except><nsName ns='urn:x'/>"
        "</except></anyName></attribute></zeroOrMore></element></start>";
    EXPECT_EQ(validates(schema, "<r xmlns:p='urn:x' p:a='1' p:b='2' id='i'/>"), 1);
    EXPECT_EQ(validates(schema, "<r xmlns:p='urn:x' p:a='1' p:id='i'/>"), 0);
    EXPECT_EQ(validates(schema, "<r xmlns:p='urn:x' p:flag='1'/>"), 0);
    EXPECT_EQ(validates(schema, "<r xmlns:p='urn:y' p:a='1'/>"), 0);
    EXPECT_EQ(validates(schema, "<r/>"), 0);
}

TEST(RngNameClass, EachAttributeRepetitionCanSelectItsOwnNamespace) {
    const char* schema =
        "<start><element name='r'><oneOrMore><ref name='attr'/>"
        "</oneOrMore><empty/></element></start>"
        "<define name='attr'><choice>"
        "<attribute><nsName ns='urn:x'/><value>x</value></attribute>"
        "<attribute><nsName ns='urn:y'><except><name>skip</name></except>"
        "</nsName><value>y</value></attribute>"
        "</choice></define>";
    const std::string root = "<r xmlns:a='urn:x' xmlns:b='urn:y' ";
    struct { const char* attrs; int valid; } cases[] = {
        {"a:id='x' b:id='y'", 1},
        {"b:id='y' a:id='x' b:other='y'", 1},
        {"b:id='y'", 1},
        {"", 0},
        {"a:id='x' b:id='x'", 0},
        {"a:id='x' b:skip='y'", 0},
        {"a:id='x' id='y'", 0},
    };
    for (const auto& c : cases) {
        const std::string xml = root + c.attrs + "/>";
        EXPECT_EQ(validates(schema, xml.c_str()), c.valid) << xml;
    }
}

TEST(RngNameClass, RepetitionAppliesOnlyToChoicesInsideIt) {
    const char* schema =
        "<start><element name='r'><choice>"
        "<oneOrMore><attribute><nsName ns='urn:x'/></attribute></oneOrMore>"
        "<oneOrMore><attribute><nsName ns='urn:y'/></attribute></oneOrMore>"
        "</choice></element></start>";
    EXPECT_EQ(validates(schema, "<r xmlns:a='urn:x' a:id='1' a:k='2'/>"), 1);
    EXPECT_EQ(validates(schema,
        "<r xmlns:a='urn:x' xmlns:b='urn:y' a:id='1' b:id='2'/>"), 0);
}

TEST(RngNameClass, ExplicitAttributeNamesDistinguishIdenticalLocalNames) {
    const char* schema =
        "<start><element name='r'><attribute><name>id</name>"
        "<value>plain</value></attribute><attribute><name ns='urn:x'>id</name>"
        "<value>qualified</value></attribute></element></start>";
    EXPECT_EQ(validates(schema,
        "<r xmlns:p='urn:x' id='plain' p:id='qualified'/>"), 1);
    EXPECT_EQ(validates(schema,
        "<r xmlns:p='urn:x' id='qualified' p:id='plain'/>"), 0);
    EXPECT_EQ(validates(schema, "<r id='plain'/>"), 0);
}

TEST(RngNameClass, ReportsTheMatchingRootBranchAndMissingAttribute) {
    const char* schema = SCHEMA(
        "<start><choice><element name='item'><empty/></element>"
        "<element><nsName ns='urn:x'/><attribute><choice><name>id</name>"
        "<name>code</name></choice></attribute></element></choice></start>");
    LeptrisRelaxNG rng = leptris_rng_parse(schema, strlen(schema), nullptr);
    ASSERT_NE(rng, nullptr);
    const char* xml = "<item xmlns='urn:x'/>";
    LeptrisDocument doc = leptris_parse_string(xml, strlen(xml), nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(leptris_rng_validate(rng, doc), 0);
    const LeptrisRngErrorRecord* report = nullptr;
    ASSERT_EQ(leptris_rng_error_report(rng, &report), 1u);
    EXPECT_STREQ(report[0].kind, "missing-required-attr");
    EXPECT_STREQ(report[0].offender, "item");
    EXPECT_STREQ(report[0].message,
                 "element \"item\" missing required attribute \"code\" or \"id\"");
    leptris_document_free(doc);
    leptris_rng_free(rng);
}

TEST(RngNameClass, RejectsMalformedClassesEvenInBareElementSchemas) {
    for (const char* body : {"<choice/>", "<choice><empty/></choice>",
                             "<name/>", "<name>unknown:r</name>",
                             "<nsName><except/></nsName>",
                             "<nsName><except><nsName/></except></nsName>",
                             "<name>r</name><except/>",
                             "<anyName><except><anyName/></except></anyName>",
                             "<name>r</name><attribute><choice/></attribute>"}) {
        const std::string schema = std::string("<element xmlns='" RNGNS "'>") +
                                   body + "<empty/></element>";
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisRelaxNG rng = leptris_rng_parse(schema.c_str(), schema.size(), &st);
        EXPECT_EQ(rng, nullptr) << schema;
        EXPECT_EQ(st, LEPTRIS_ERROR_PARSE) << schema;
        leptris_rng_free(rng);
    }
}

TEST(Rng2345, OptionalSequenceKeepsAttributeChoiceExclusive) {
    const char* schema =
        "<start><element name='bookmark'><optional>"
        "<choice><attribute name='id'/><attribute name='href'/></choice>"
        "<element name='title'><text/></element>"
        "</optional></element></start>";
    EXPECT_EQ(validates(schema, "<bookmark/>"), 1);
    EXPECT_EQ(validates(schema, "<bookmark id='i'><title/></bookmark>"), 1);
    EXPECT_EQ(validates(schema, "<bookmark id='i' href='h'><title/></bookmark>"), 0);
}

TEST(Rng2345, WildcardMinimumFollowsReferencesAndOptionality) {
    const char* required =
        "<start><element name='bookmark'><oneOrMore><ref name='Attr'/>"
        "</oneOrMore><empty/></element></start>"
        "<define name='Attr'><attribute><anyName/></attribute></define>";
    EXPECT_EQ(validates(required, "<bookmark/>"), 0);
    EXPECT_EQ(validates(required, "<bookmark id='i'/>"), 1);

    const char* optional =
        "<start><element name='bookmark'><optional><ref name='Attrs'/>"
        "</optional><empty/></element></start>"
        "<define name='Attrs'><oneOrMore><attribute><anyName/></attribute>"
        "</oneOrMore></define>";
    EXPECT_EQ(validates(optional, "<bookmark/>"), 1);
    EXPECT_EQ(validates(optional, "<bookmark id='i'/>"), 1);
}

TEST(RngValidate, AcceptsAMatchingDocument) {
    EXPECT_EQ(validates(
        "<start><element name='book'>"
        "<attribute name='id'/>"
        "<oneOrMore><element name='author'><text/></element></oneOrMore>"
        "</element></start>",
        "<book id='b1'><author>A</author><author>B</author></book>"), 1);
}

TEST(RngValidate, RejectsWrongRootName) {
    EXPECT_EQ(validates(
        "<start><element name='book'><empty/></element></start>",
        "<chapter/>"), 0);
}

TEST(RngValidate, RejectsMissingRequiredAttribute) {
    EXPECT_EQ(validates(
        "<start><element name='e'><attribute name='id'/></element></start>",
        "<e/>"), 0);
}

TEST(RngValidate, RejectsUndeclaredAttribute) {
    EXPECT_EQ(validates(
        "<start><element name='e'><empty/></element></start>",
        "<e id='x'/>"), 0);
}

TEST(RngValidate, ChoiceAcceptsEitherAlternative) {
    const char* sch =
        "<start><element name='r'><choice>"
        "<element name='a'><empty/></element>"
        "<element name='b'><empty/></element>"
        "</choice></element></start>";
    EXPECT_EQ(validates(sch, "<r><a/></r>"), 1);
    EXPECT_EQ(validates(sch, "<r><b/></r>"), 1);
    EXPECT_EQ(validates(sch, "<r><c/></r>"), 0);
}

TEST(RngValidate, RepeatsEnforceCardinality) {
    const char* one =
        "<start><element name='r'><oneOrMore>"
        "<element name='i'><empty/></element>"
        "</oneOrMore></element></start>";
    EXPECT_EQ(validates(one, "<r><i/></r>"), 1);
    EXPECT_EQ(validates(one, "<r/>"), 0);
    const char* zero =
        "<start><element name='r'><zeroOrMore>"
        "<element name='i'><empty/></element>"
        "</zeroOrMore></element></start>";
    EXPECT_EQ(validates(zero, "<r/>"), 1);
}

TEST(RngValidate, DataAndValueLeaves) {
    EXPECT_EQ(validates(
        "<start><element name='n'><data type='integer'/></element></start>",
        "<n>42</n>"), 1);
    EXPECT_EQ(validates(
        "<start><element name='n'><data type='integer'/></element></start>",
        "<n>x</n>"), 0);
    EXPECT_EQ(validates(
        "<start><element name='n'><value>yes</value></element></start>",
        "<n>yes</n>"), 1);
    EXPECT_EQ(validates(
        "<start><element name='n'><value>yes</value></element></start>",
        "<n>no</n>"), 0);
}

TEST(RngValidate, TextAndDataStringAcceptEmptyContent) {
    /* RELAX NG: <text/> and <data type='string'/> match zero-length
     * and whitespace-only content; integer does not (Jing-confirmed). */
    const char* text_sch =
        "<start><element name='t'><text/></element></start>";
    EXPECT_EQ(validates(text_sch, "<t/>"), 1);
    EXPECT_EQ(validates(text_sch, "<t>  </t>"), 1);
    EXPECT_EQ(validates(text_sch, "<t><x/></t>"), 0);
    const char* str_sch =
        "<start><element name='n'><data type='string'/></element></start>";
    EXPECT_EQ(validates(str_sch, "<n/>"), 1);
    EXPECT_EQ(validates(str_sch, "<n>  </n>"), 1);
    const char* int_sch =
        "<start><element name='n'><data type='integer'/></element></start>";
    EXPECT_EQ(validates(int_sch, "<n/>"), 0);
    EXPECT_EQ(validates(int_sch, "<n>  </n>"), 0);
    EXPECT_EQ(validates(int_sch, "<n>5</n>"), 1);
}

TEST(RngValidate, ErrorCarriesJingShape) {
    LeptrisStatus st = LEPTRIS_OK;
    const char sch[] =
        "<grammar xmlns='" RNGNS "'>"
        "<start><element name='e'><attribute name='id'/></element></start>"
        "</grammar>";
    LeptrisRelaxNG rng = leptris_rng_parse(sch, sizeof(sch) - 1, &st);
    ASSERT_EQ(st, LEPTRIS_OK);
    const char doc[] = "<e/>\n";
    LeptrisDocument d = leptris_parse_string(doc, sizeof(doc) - 1, &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_rng_validate(rng, d), 0);
    const char* err = leptris_rng_error(rng);
    ASSERT_NE(err, nullptr);
    /* Jing shape: "line:column: error: message" — the parser-recorded
     * start-tag column for <e/> is 5 (the byte after '>'). */
    EXPECT_NE(strstr(err, "1:5: error:"), nullptr) << err;
    EXPECT_NE(strstr(err, "attribute"), nullptr) << err;
    leptris_document_free(d);
    leptris_rng_free(rng);
}

/* ---- phase 3: list tokens, mixed text, ref-cycle safety ------- */

TEST(RngValidate, ListTokenizesWhitespaceSeparatedTokens) {
    const char* sch =
        "<start><element name='r'><list><oneOrMore>"
        "<data type='integer'/>"
        "</oneOrMore></list></element></start>";
    EXPECT_EQ(validates(sch, "<r>1 2 3</r>"), 1);
    EXPECT_EQ(validates(sch, "<r>1 x 3</r>"), 0);
    EXPECT_EQ(validates(sch, "<r>  </r>"), 0);
}

TEST(RngValidate, ListValueTokens) {
    EXPECT_EQ(validates(
        "<start><element name='r'><list><value>a</value><value>b</value>"
        "</list></element></start>",
        "<r>a b</r>"), 1);
    EXPECT_EQ(validates(
        "<start><element name='r'><list><value>a</value><value>b</value>"
        "</list></element></start>",
        "<r>b a</r>"), 0);
}

TEST(RngValidate, MixedAllowsTextAroundElements) {
    EXPECT_EQ(validates(
        "<start><element name='p'><mixed>"
        "<zeroOrMore><element name='em'><text/></element></zeroOrMore>"
        "</mixed></element></start>",
        "<p>hello <em>x</em> world</p>"), 1);
}

TEST(RngValidate, RefRecursionIsGuarded) {
    /* A cyclic define (item -> item*) over a non-recursive document:
     * must terminate with a verdict, not hang. */
    EXPECT_EQ(validates(
        "<start><ref name='i'/></start>"
        "<define name='i'>"
        "<element name='item'>"
        "<choice><empty/><ref name='i'/></choice>"
        "</element></define>",
        "<item><item><item/></item></item>"), 1);
}

/* ---- phase 4: Jing-corpus conformance fixes --------------------- */

TEST(RngValidate, InterleaveConsumesEachChildOnceAndRequiresAll) {
    const char* sch =
        "<start><element name='r'><interleave>"
        "<element name='a'><empty/></element>"
        "<element name='b'><empty/></element>"
        "</interleave></element></start>";
    EXPECT_EQ(validates(sch, "<r><a/><b/></r>"), 1);
    EXPECT_EQ(validates(sch, "<r><b/><a/></r>"), 1);
    EXPECT_EQ(validates(sch, "<r><a/><a/></r>"), 0);
    EXPECT_EQ(validates(sch, "<r><a/></r>"), 0);
}

TEST(RngValidate, ListRejectsTokensNoLeafAccepts) {
    const char* sch =
        "<start><element name='l'><list><oneOrMore>"
        "<data type='integer'/>"
        "</oneOrMore></list></element></start>";
    EXPECT_EQ(validates(sch, "<l>1 2 3</l>"), 1);
    EXPECT_EQ(validates(sch, "<l>1 x</l>"), 0);
    EXPECT_EQ(validates(sch, "<l>x 1</l>"), 0);
}

TEST(RngValidate, StartChoiceFromCombinedDefine) {
    const char* sch =
        "<start><ref name='c'/></start>"
        "<define name='c'><element name='x'><empty/></element></define>"
        "<define name='c' combine='choice'>"
        "<element name='y'><empty/></element></define>";
    EXPECT_EQ(validates(sch, "<x/>"), 1);
    EXPECT_EQ(validates(sch, "<y/>"), 1);
    EXPECT_EQ(validates(sch, "<z/>"), 0);
}

TEST(RngValidate, InvalidVerdictAlwaysCarriesAnError) {
    LeptrisStatus st = LEPTRIS_OK;
    const char sch[] =
        "<grammar xmlns='" RNGNS "'>"
        "<start><ref name='c'/></start>"
        "<define name='c'><element name='x'><empty/></element></define>"
        "<define name='c' combine='choice'>"
        "<element name='y'><empty/></element></define>"
        "</grammar>";
    LeptrisRelaxNG rng = leptris_rng_parse(sch, sizeof(sch) - 1, &st);
    ASSERT_EQ(st, LEPTRIS_OK);
    const char doc[] = "<z/>";
    LeptrisDocument d = leptris_parse_string(doc, sizeof(doc) - 1, &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_rng_validate(rng, d), 0);
    EXPECT_NE(leptris_rng_error(rng), nullptr);
    leptris_document_free(d);
    leptris_rng_free(rng);
}

TEST(RngValidate, AttributeValueConstraint) {
    const char* sch =
        "<start><element name='a'>"
        "<attribute name='k'><value>v</value></attribute>"
        "</element></start>";
    EXPECT_EQ(validates(sch, "<a k='v'/>"), 1);
    EXPECT_EQ(validates(sch, "<a k='w'/>"), 0);
}

/* ---- phase 5: <include> via leptris_rng_parse_file -------------- */

#ifndef LEPTRIS_RNG_INCLUDE_DIR
#define LEPTRIS_RNG_INCLUDE_DIR "test/rng/include-cases"
#endif

static LeptrisRelaxNG parse_file(const char* name) {
    LeptrisStatus st = LEPTRIS_OK;
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", LEPTRIS_RNG_INCLUDE_DIR, name);
    return leptris_rng_parse_file(path, &st);
}

TEST(RngNameClass, UnitsMLNamespaceInIncludedDefine) {
    LeptrisRelaxNG rng = parse_file("units-main.rng");
    ASSERT_NE(rng, nullptr);
    struct { const char* xml; int valid; } cases[] = {
        {"<r><unit xmlns='https://schema.unitsml.org/unitsml/1.0'/></r>", 1},
        {"<r xmlns:u='https://schema.unitsml.org/unitsml/1.0'><u:other/></r>", 1},
        {"<r><unit/></r>", 0},
        {"<r><unit xmlns='urn:wrong'/></r>", 0},
        {"<r><reserved xmlns='https://schema.unitsml.org/unitsml/1.0'/></r>", 0},
    };
    for (const auto& c : cases) {
        SCOPED_TRACE(c.xml);
        LeptrisDocument doc = leptris_parse_string(c.xml, strlen(c.xml), nullptr);
        ASSERT_NE(doc, nullptr);
        EXPECT_EQ(leptris_rng_validate(rng, doc), c.valid);
        if (!c.valid) EXPECT_NE(leptris_rng_error(rng), nullptr);
        leptris_document_free(doc);
    }
    leptris_rng_free(rng);
}

static int file_validates(const char* schema_name, const char* doc) {
    LeptrisRelaxNG rng = parse_file(schema_name);
    if (!rng) return -1;
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument d = leptris_parse_string(doc, strlen(doc), &st);
    if (!d) {
        leptris_rng_free(rng);
        return -2;
    }
    int ok = leptris_rng_validate(rng, d);
    leptris_document_free(d);
    leptris_rng_free(rng);
    return ok;
}

TEST(RngInclude, BareRelativeSchemaFilenameResolvesSiblingIncludes) {
    /* A schema given as a BARE relative filename (no separator)
     * resolves its <include href="sibling.rng"> against the working
     * directory — not against the filename as a directory (#1709
     * follow-up: rng_dir_of left the filename in place). */
    const char* frag_path = "leptris_rng_bare_frag.rng";
    const char* main_path = "leptris_rng_bare_main.rng";
    const char frag_xml[] =
        "<grammar xmlns='http://relaxng.org/ns/structure/1.0'>"
        "<define name='shared'><element name='e'><empty/></element>"
        "</define></grammar>";
    const char main_xml[] =
        "<grammar xmlns='http://relaxng.org/ns/structure/1.0'>"
        "<include href='leptris_rng_bare_frag.rng'/>"
        "<start><ref name='shared'/></start></grammar>";
    FILE* f = fopen(frag_path, "wb");
    ASSERT_NE(f, nullptr);
    fwrite(frag_xml, 1, sizeof(frag_xml) - 1, f);
    fclose(f);
    f = fopen(main_path, "wb");
    ASSERT_NE(f, nullptr);
    fwrite(main_xml, 1, sizeof(main_xml) - 1, f);
    fclose(f);

    LeptrisStatus st = LEPTRIS_OK;
    LeptrisRelaxNG rng = leptris_rng_parse_file(main_path, &st);
    ASSERT_NE(rng, nullptr) << leptris_status_string(st);
    LeptrisDocument d = leptris_parse_string("<e/>", 4, &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_rng_validate(rng, d), 1);
    leptris_document_free(d);
    leptris_rng_free(rng);
    remove(frag_path);
    remove(main_path);
}

TEST(RngInclude, MergesDefinesFromIncludedGrammar) {
    EXPECT_EQ(file_validates("main.rng", "<e/>"), 1);
    EXPECT_EQ(file_validates("main.rng", "<x/>"), 0);
}

TEST(RngInclude, NestedDefineOverridesIncluded) {
    EXPECT_EQ(file_validates("override.rng", "<f/>"), 1);
    EXPECT_EQ(file_validates("override.rng", "<e/>"), 0);
}

TEST(RngInclude, NestedStartOverridesIncluded) {
    EXPECT_EQ(file_validates("start-override.rng", "<e/>"), 1);
    EXPECT_EQ(file_validates("start-override.rng", "<g/>"), 0);
}

TEST(RngInclude, OverrideMustTargetSomething) {
    EXPECT_EQ(parse_file("bad-override.rng"), nullptr);
    EXPECT_EQ(parse_file("bad-start-override.rng"), nullptr);
}

TEST(RngInclude, CyclicIncludeTerminates) {
    EXPECT_EQ(parse_file("self-include.rng"), nullptr);
}

TEST(RngInclude, MissingHrefIsAnError) {
    EXPECT_EQ(parse_file("no-href.rng"), nullptr);
}

TEST(RngInclude, ExternalRefLoadsForeignGrammar) {
    /* externalRef: the referenced grammar's start becomes the
     * pattern body (basicdoc.rng's MathML reference). */
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisRelaxNG rng = parse_file("ext-main.rng");
    ASSERT_NE(rng, nullptr) << leptris_last_error();
    const char doc[] = "<r><lib>hi</lib></r>";
    LeptrisDocument d = leptris_parse_string(doc, sizeof(doc) - 1, &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_rng_validate(rng, d), 1);
    const char bad_xml[] = "<r><nope/></r>";
    LeptrisDocument bad = leptris_parse_string(
        bad_xml, strlen(bad_xml), &st);
    ASSERT_NE(bad, nullptr);
    EXPECT_EQ(leptris_rng_validate(rng, bad), 0);
    leptris_document_free(d);
    leptris_document_free(bad);
    leptris_rng_free(rng);
}

/* RELAX NG 4.5/4.7: an externalRef href resolves against the base
 * URI of the externalRef element itself — the file it was written
 * in — not the top schema's directory. An externalRef inside an
 * included grammar used to resolve against the top schema's
 * directory ("externalRef b.rng: cannot open"). The xbase/ fixtures
 * keep each referenced file out of the top schema's directory. */
TEST(RngInclude, ExternalRefInIncludedGrammarResolvesAgainstItsFile) {
    /* include href with a subdirectory */
    EXPECT_EQ(file_validates("xbase/top.rng", "<r><b/></r>"), 1)
        << leptris_last_error();
    EXPECT_EQ(file_validates("xbase/top.rng", "<r><c/></r>"), 0);
    /* include href climbing out of the top schema's directory */
    EXPECT_EQ(file_validates("xbase/other/top-up.rng", "<r><b/></r>"), 1)
        << leptris_last_error();
}

TEST(RngInclude, ExternalRefResolvesPerLevelInNestedIncludes) {
    /* top -> mid/m.rng -> ../lib/a.rng: mid's externalRef resolves
     * against mid/, lib's against lib/. */
    EXPECT_EQ(file_validates("xbase/top-nested.rng", "<r><b/></r>"), 1)
        << leptris_last_error();
    EXPECT_EQ(file_validates("xbase/top-nested.rng", "<m><c/></m>"), 1)
        << leptris_last_error();
    EXPECT_EQ(file_validates("xbase/top-nested.rng", "<m><b/></m>"), 0);
}

TEST(RngInclude, ExternalRefInIncludeOverrideResolvesAgainstIncluder) {
    /* A define nested in <include> is written in the INCLUDING file,
     * so its externalRef resolves against that file's directory. */
    EXPECT_EQ(file_validates("xbase/top-override.rng", "<r><b/></r>"), 1)
        << leptris_last_error();
}

TEST(RngInclude, FileSchemaErrorsPublishDetail) {
    /* The FILE entry must publish schema-parse detail to
     * leptris_last_error like the string entry — it used to free
     * the handle and return NULL with an empty channel, masking
     * every real reason (the metanorma isodoc triage died on
     * this). */
    EXPECT_EQ(parse_file("bad-construct.rng"), nullptr);
    const char* err = leptris_last_error();
    ASSERT_NE(err, nullptr);
    EXPECT_NE(strstr(err, "unknown pattern"), nullptr) << err;
}

TEST(RngInclude, MissingFileIsAnError) {
    EXPECT_EQ(parse_file("does-not-exist.rng"), nullptr);
}

/* ---- phase 6: <param> datatype facets ---------------------------- */

TEST(RngValidate, DataFacetNumericBounds) {
    const char* min_sch =
        "<start><element name='n'><data type='integer'>"
        "<param name='minInclusive'>5</param></data>"
        "</element></start>";
    EXPECT_EQ(validates(min_sch, "<n>5</n>"), 1);
    EXPECT_EQ(validates(min_sch, "<n>4</n>"), 0);
    EXPECT_EQ(validates(min_sch, "<n>10</n>"), 1);
    const char* max_sch =
        "<start><element name='n'><data type='integer'>"
        "<param name='maxInclusive'>10</param></data>"
        "</element></start>";
    EXPECT_EQ(validates(max_sch, "<n>10</n>"), 1);
    EXPECT_EQ(validates(max_sch, "<n>11</n>"), 0);
    const char* minx_sch =
        "<start><element name='n'><data type='integer'>"
        "<param name='minExclusive'>5</param></data>"
        "</element></start>";
    EXPECT_EQ(validates(minx_sch, "<n>5</n>"), 0);
    EXPECT_EQ(validates(minx_sch, "<n>6</n>"), 1);
}

TEST(RngValidate, DataFacetLengthBounds) {
    /* XSD string length counts raw characters (whitespace counts). */
    const char* min_sch =
        "<start><element name='n'><data type='string'>"
        "<param name='minLength'>2</param></data>"
        "</element></start>";
    EXPECT_EQ(validates(min_sch, "<n>ab</n>"), 1);
    EXPECT_EQ(validates(min_sch, "<n>a</n>"), 0);
    EXPECT_EQ(validates(min_sch, "<n> a</n>"), 1);
    const char* len_sch =
        "<start><element name='n'><data type='string'>"
        "<param name='length'>3</param></data>"
        "</element></start>";
    EXPECT_EQ(validates(len_sch, "<n>abc</n>"), 1);
    EXPECT_EQ(validates(len_sch, "<n>ab</n>"), 0);
}

TEST(RngValidate, DataFacetPattern) {
    /* XSD patterns match the WHOLE value. */
    const char* plus_sch =
        "<start><element name='n'><data type='string'>"
        "<param name='pattern'>[ab]+</param></data>"
        "</element></start>";
    EXPECT_EQ(validates(plus_sch, "<n>aba</n>"), 1);
    EXPECT_EQ(validates(plus_sch, "<n>abc</n>"), 0);
    const char* quant_sch =
        "<start><element name='n'><data type='string'>"
        "<param name='pattern'>[0-9]{2,4}</param></data>"
        "</element></start>";
    EXPECT_EQ(validates(quant_sch, "<n>12</n>"), 1);
    EXPECT_EQ(validates(quant_sch, "<n>12345</n>"), 0);
    EXPECT_EQ(validates(quant_sch, "<n>1</n>"), 0);
    const char* alt_sch =
        "<start><element name='n'><data type='string'>"
        "<param name='pattern'>cat|dog</param></data>"
        "</element></start>";
    EXPECT_EQ(validates(alt_sch, "<n>cat</n>"), 1);
    EXPECT_EQ(validates(alt_sch, "<n>catdog</n>"), 0);
    const char* dot_sch =
        "<start><element name='n'><data type='string'>"
        "<param name='pattern'>a.c</param></data>"
        "</element></start>";
    EXPECT_EQ(validates(dot_sch, "<n>abc</n>"), 1);
    EXPECT_EQ(validates(dot_sch, "<n>ac</n>"), 0);
}

TEST(RngValidate, DataFacetsApplyInListAndAttributeContexts) {
    const char* list_sch =
        "<start><element name='l'><list><oneOrMore>"
        "<data type='integer'><param name='maxInclusive'>3</param></data>"
        "</oneOrMore></list></element></start>";
    EXPECT_EQ(validates(list_sch, "<l>1 2 3</l>"), 1);
    EXPECT_EQ(validates(list_sch, "<l>1 5</l>"), 0);
    const char* attr_sch =
        "<start><element name='a'>"
        "<attribute name='k'><data type='string'>"
        "<param name='pattern'>[0-9]+</param></data></attribute>"
        "</element></start>";
    EXPECT_EQ(validates(attr_sch, "<a k='123'/>"), 1);
    EXPECT_EQ(validates(attr_sch, "<a k='x9'/>"), 0);
}

TEST(RngParse, RejectsIllegalParamName) {
    LeptrisStatus st = LEPTRIS_OK;
    const char sch[] = SCHEMA(
        "<start><element name='n'><data type='string'>"
        "<param name='enumeration'>a</param></data>"
        "</element></start>");
    LeptrisRelaxNG rng = leptris_rng_parse(sch, sizeof(sch) - 1, &st);
    EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);
    EXPECT_EQ(rng, nullptr);
}

TEST(RngParse, XmlNameClassesInPatterns) {
    /* XSD \i (NameStartChar) and \c (NameChar) escapes - the XML
     * ID pattern "\i\c*|\c+#\c+" appears throughout the
     * metanorma schemas. */
    LeptrisStatus st = LEPTRIS_OK;
    const char schema[] = SCHEMA(
        "<start><element name='r'>"
        "<data type='string'>"
        "<param name='pattern'>\\i\\c*|\\c+#\\c+</param>"
        "</data></element></start>");
    LeptrisRelaxNG rng = leptris_rng_parse(schema, sizeof(schema) - 1, &st);
    ASSERT_EQ(st, LEPTRIS_OK);
    ASSERT_NE(rng, nullptr);
    const char good[] = "<r>abc</r>";
    const char good2[] = "<r>a#b</r>";
    const char bad[] = "<r>1ab</r>";
    LeptrisDocument d1 = leptris_parse_string(good, sizeof(good) - 1, NULL);
    LeptrisDocument d2 = leptris_parse_string(good2, sizeof(good2) - 1, NULL);
    LeptrisDocument d3 = leptris_parse_string(bad, sizeof(bad) - 1, NULL);
    ASSERT_TRUE(d1 && d2 && d3);
    EXPECT_EQ(leptris_rng_validate(rng, d1), 1);
    EXPECT_EQ(leptris_rng_validate(rng, d2), 1);
    EXPECT_EQ(leptris_rng_validate(rng, d3), 0);
    leptris_document_free(d1);
    leptris_document_free(d2);
    leptris_document_free(d3);
    leptris_rng_free(rng);
}

TEST(RngParse, RejectsUnsupportedPatternConstruct) {
    /* moxml#464 superseded the \\p{...} rejection (the block and
     * category escapes are supported now); the loud-fail contract
     * holds for the still-unsupported constructs — backreferences. */
    LeptrisStatus st = LEPTRIS_OK;
    const char sch[] = SCHEMA(
        "<start><element name='n'><data type='string'>"
        "<param name='pattern'>(a)\\1</param></data>"
        "</element></start>");
    LeptrisRelaxNG rng = leptris_rng_parse(sch, sizeof(sch) - 1, &st);
    EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);
    EXPECT_EQ(rng, nullptr);
}

TEST(RngParse, SchemaErrorsPublishToLastError) {
    LeptrisStatus st = LEPTRIS_OK;
    const char sch[] = SCHEMA(
        "<start><element name='e'><bogus/></element></start>");
    LeptrisRelaxNG rng = leptris_rng_parse(sch, sizeof(sch) - 1, &st);
    EXPECT_EQ(rng, nullptr);
    const char* err = leptris_last_error();
    ASSERT_NE(err, nullptr);
    EXPECT_NE(strstr(err, "unknown pattern"), nullptr) << err;
}

TEST(RngParse, FileErrorsPublishToLastError) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisRelaxNG rng =
        leptris_rng_parse_file("/nonexistent/leptris-spec.rng", &st);
    EXPECT_EQ(rng, nullptr);
    const char* err = leptris_last_error();
    ASSERT_NE(err, nullptr);
    EXPECT_NE(strstr(err, "open"), nullptr) << err;
}

// #1075 slice 2 found it: the {n} EXACT quantifier parsed as
// open-ended {n,} (the no-comma branch never set the hi bound), so
// [A-Z]{3} matched ABCD. Any RNG schema with exact bounds silently
// accepted longer runs. Never-again spec on the direct engine call.
/* moxml#464: the XSD pattern dialect requires block escapes
 * \p{IsBLOCK} / \P{IsBLOCK} (Part 2 Appendix F). The engine
 * rejected them at parse (bad = loud fail), false-positiving valid
 * instance documents — 330 xsdtests Regex_w3c failures carried the
 * rejection. Blocks are Unicode ranges; the byte-bitmap engine
 * serves the two blocks that fit below 0x100 exactly. */
TEST(RngRegex, BlockEscapes) {
    /* The byte-class matcher serves the two blocks below 0x100
     * exactly; codepoint-wide classes (UTF-8-aware matching of
     * higher blocks) are the next arc (moxml#464). */
    // IsBasicLatin covers TAB LF CR SPACE DEL (the issue repro)
    EXPECT_EQ(rng_regex_matches("\\p{IsBasicLatin}+",
                               "a b\t\n\r\x7F"), 1);
    EXPECT_EQ(rng_regex_matches("\\p{IsBasicLatin}+", "ab"), 1);
    EXPECT_EQ(rng_regex_matches("\\p{IsBasicLatin}", "\xC3"), 0);
    // \P: the complement of the block in the byte world
    EXPECT_EQ(rng_regex_matches("\\P{IsBasicLatin}", "\xC3"), 1);
    EXPECT_EQ(rng_regex_matches("\\P{IsBasicLatin}", "a"), 0);
    // IsLatin-1Supplement covers 0x80-0xFF (single bytes)
    EXPECT_EQ(rng_regex_matches("\\p{IsLatin-1Supplement}", "\xC3"), 1);
    EXPECT_EQ(rng_regex_matches("\\p{IsLatin-1Supplement}+", "ab"), 0);
    // inside a class
    EXPECT_EQ(rng_regex_matches("[\\p{IsBasicLatin}]{2}", "ab"), 1);
    EXPECT_EQ(rng_regex_matches("[\\p{IsBasicLatin}]{2}",
                               "a\xC3"), 0);
}
/* moxml#464 codepoint-wide: blocks above 0xFF ride the unicode
 * ranges with UTF-8 decoding at match time. */
TEST(RngRegex, BlockEscapesUnicode) {
    // Greek: CE B1 = alpha
    EXPECT_EQ(rng_regex_matches("\\p{IsGreek}", "\xCE\xB1"), 1);
    EXPECT_EQ(rng_regex_matches("\\p{IsGreek}", "a"), 0);
    EXPECT_EQ(rng_regex_matches("\\p{IsGreek}+", "\xCE\xB1\xCE\xB2"), 1);
    // Cyrillic: D0 B4 = de
    EXPECT_EQ(rng_regex_matches("\\p{IsCyrillic}+", "\xD0\xB4\xD0\xB0"), 1);
    // negated atom: a is NOT Greek
    EXPECT_EQ(rng_regex_matches("\\P{IsGreek}", "a"), 1);
    EXPECT_EQ(rng_regex_matches("\\P{IsGreek}", "\xCE\xB1"), 0);
    // mixed class: greek letters and ascii lowercase
    EXPECT_EQ(rng_regex_matches("[\\p{IsGreek}a-z]+",
                               "\xCE\xB1" "b" "\xCE\xB2"), 1);
    // CJK smoke
    EXPECT_EQ(rng_regex_matches("\\p{IsCJKUnifiedIdeographs}",
                               "\xE4\xB8\x80"), 1);
}

/* moxml#464 subtraction edges: the subtrahend carries RANGES and
 * categories, not just byte bits — the byte-bitmap merge ignored
 * them, so subtracting a range subtracted nothing. */
TEST(RngRegex, SubtractionWithRangesAndCats) {
    /* byte-only subtraction still exact */
    EXPECT_EQ(rng_regex_matches("[a-z-[aeiou]]+", "bcd"), 1);
    EXPECT_EQ(rng_regex_matches("[a-z-[aeiou]]+", "axe"), 0);
    /* range in the subtrahend: subtract ALL lowercase from the
     * printable-ASCII range */
    EXPECT_EQ(rng_regex_matches("[!-~-[a-z]]+", "AB1!"), 1);
    EXPECT_EQ(rng_regex_matches("[!-~-[a-z]]+", "ab"), 0);
    EXPECT_EQ(rng_regex_matches("[!-~-[a-z]]+", "\xCE\xB1"), 0);
#if defined(LEPTRIS_HAS_UTF8PROC)
    /* category in the subtrahend: letters minus uppercase */
    EXPECT_EQ(rng_regex_matches("[\\p{L}-[\\p{Lu}]]+", "abc"), 1);
    EXPECT_EQ(rng_regex_matches("[\\p{L}-[\\p{Lu}]]+", "ABC"), 0);
    EXPECT_EQ(rng_regex_matches("[\\p{L}-[\\p{Lu}]]+", "\xCE\xB1"), 1);
    EXPECT_EQ(rng_regex_matches("[\\p{L}-[\\p{Lu}]]+", "\xCE\x91"), 0);
    /* block in the subtrahend */
    EXPECT_EQ(rng_regex_matches("[\\p{L}-[\\p{IsGreek}]]+", "abc"), 1);
    EXPECT_EQ(rng_regex_matches("[\\p{L}-[\\p{IsGreek}]]+",
                               "\xCE\xB1"), 0);
#endif
}

/* moxml#464 \d / \D: XML decimal = Nd category — Arabic-Indic
 * and the other unicode digit families are \\d too. */
#if defined(LEPTRIS_HAS_UTF8PROC)
TEST(RngRegex, DigitEscapesAreUnicode) {
    /* U+0660 Arabic-Indic zero = D9 A0 */
    EXPECT_EQ(rng_regex_matches("\\d", "\xD9\xA0"), 1);
    EXPECT_EQ(rng_regex_matches("\\d+", "\xD9\xA0\xD9\xA1"), 1);
    EXPECT_EQ(rng_regex_matches("\\d", "a"), 0);
    EXPECT_EQ(rng_regex_matches("\\D", "\xD9\xA0"), 0);
    EXPECT_EQ(rng_regex_matches("\\D", "a"), 1);
}

TEST(RngRegex, EmptyPatternMatchesEmptyOnly) {
    EXPECT_EQ(rng_regex_matches("", ""), 1);
    EXPECT_EQ(rng_regex_matches("", "a"), 0);
}

TEST(RngRegex, EscapedBracketInRange) {
    EXPECT_EQ(rng_regex_matches("[a-\\}]+", "abc}"), 1);
    EXPECT_EQ(rng_regex_matches("[a-\\}]+", "!"), 0);
    EXPECT_EQ(rng_regex_matches("[1-\\]]+", "12]"), 1);
}

#if defined(LEPTRIS_HAS_UTF8PROC)
/* moxml#464 in-class \P: complement member (reF43/reK4). Exact as
 * the class's only member; the class negation composes. */
TEST(RngRegex, NegatedPropertyInsideClass) {
    EXPECT_EQ(rng_regex_matches("[^\\P{IsBasicLatin}]", "a"), 1);
    EXPECT_EQ(rng_regex_matches("[^\\P{IsBasicLatin}]", "\xC3"), 0);
    EXPECT_EQ(rng_regex_matches("[\\P{L}*]", "*"), 1);
    EXPECT_EQ(rng_regex_matches("[\\P{L}*]", "a"), 0);
    EXPECT_EQ(rng_regex_matches("[\\P{L}]", "\xCE\xB1"), 0);
    EXPECT_EQ(rng_regex_matches("[\\P{L}]{0,2}", "*!"), 1);
}
#endif

TEST(RngRegex, AstralCharClassMember) {
    /* U+10000 = F0 90 80 80 */
    EXPECT_EQ(rng_regex_matches("[\xF0\x90\x80\x80]",
                               "\xF0\x90\x80\x80"), 1);
    EXPECT_EQ(rng_regex_matches("[\xF0\x90\x80\x80]", "a"), 0);
}
#endif

/* moxml#464 \i / \c: XML NameStartChar / NameChar escapes. */
TEST(RngRegex, NameCharEscapes) {
    EXPECT_EQ(rng_regex_matches("\\i+", "abc_:def"), 1);
    EXPECT_EQ(rng_regex_matches("\\i", "9"), 0);
    EXPECT_EQ(rng_regex_matches("\\c+", "a-b.c9_d:e"), 1);
    EXPECT_EQ(rng_regex_matches("\\c", "*"), 0);
#if defined(LEPTRIS_HAS_UTF8PROC)
    /* non-ASCII letters are NameStartChars */
    EXPECT_EQ(rng_regex_matches("\\i", "\xCE\xB1"), 1);
    EXPECT_EQ(rng_regex_matches("\\c", "\xCE\xB1"), 1);
    /* Latin-1 symbols are NOT NameStartChars (the old 0x80-0xFF
     * blanket accepted them): U+00D7 multiplication sign is Sm */
    EXPECT_EQ(rng_regex_matches("\\i", "\xC3\x97"), 0);
    EXPECT_EQ(rng_regex_matches("\\c", "\xC3\x97"), 0);
    /* combining marks are NameChars but not NameStartChars:
     * U+0300 combining grave is Mn */
    EXPECT_EQ(rng_regex_matches("\\i", "\xCC\x80"), 0);
    EXPECT_EQ(rng_regex_matches("\\c", "\xCC\x80"), 1);
#endif
}

/* moxml#464 category escapes: \p{L} family masks over the
 * utf8proc categories (LEPTRIS_HAS_UTF8PROC builds). */
#if defined(LEPTRIS_HAS_UTF8PROC)
TEST(RngRegex, CategoryEscapes) {
    EXPECT_EQ(rng_regex_matches("\\p{L}+", "abc"), 1);
    EXPECT_EQ(rng_regex_matches("\\p{L}+", "a1"), 0);
    EXPECT_EQ(rng_regex_matches("\\p{L}", "\xC3\xA9"), 1);
    EXPECT_EQ(rng_regex_matches("\\p{Lu}", "A"), 1);
    EXPECT_EQ(rng_regex_matches("\\p{Lu}", "a"), 0);
    EXPECT_EQ(rng_regex_matches("\\p{Nd}+", "123"), 1);
    EXPECT_EQ(rng_regex_matches("\\p{Nd}+", "abc"), 0);
    EXPECT_EQ(rng_regex_matches("\\P{L}", "7"), 1);
    EXPECT_EQ(rng_regex_matches("\\P{L}", "a"), 0);
    EXPECT_EQ(rng_regex_matches("[\\p{L}\\p{Nd}]+", "a7"), 1);
}
#else
TEST(RngRegex, CategoryEscapesRequiresUtf8proc) { GTEST_SKIP(); }
#endif

TEST(RngRegex, ExactQuantifierIsClosed) {
    EXPECT_EQ(rng_regex_matches("[A-Z]{3}", "ABC"), 1);
    EXPECT_EQ(rng_regex_matches("[A-Z]{3}", "ABCD"), 0);
    EXPECT_EQ(rng_regex_matches("[A-Z]{3}", "AB"), 0);
    EXPECT_EQ(rng_regex_matches("a{2,3}", "aa"), 1);
    EXPECT_EQ(rng_regex_matches("a{2,3}", "aaa"), 1);
    EXPECT_EQ(rng_regex_matches("a{2,3}", "aaaa"), 0);
    EXPECT_EQ(rng_regex_matches("a{2}", "aa"), 1);
    EXPECT_EQ(rng_regex_matches("a{2}", "aaa"), 0);
}

/* ---- leptris#1703: combine across multi-hop include chains ------- */

TEST(RngIncludeMultiHop, InterleaveSurvivesThreeHops) {
    /* inner defines a; mid's nested include-define interleave-adds b,
     * mid's own define interleave-adds c; outer's nested include-
     * define interleave-adds d, outer's own define interleave-adds
     * e. The first cut dropped every accumulated body at each
     * include's nested-define REPLACE — permissions vanished. */
    EXPECT_EQ(file_validates("comb3-outer.rng",
                             "<root><a/><b/><c/><d/><e/></root>"),
              1);
    /* Every member must also be accepted alone (cardinality is
     * zeroOrMore per branch, not singleton). */
    EXPECT_EQ(file_validates("comb3-outer.rng", "<root><b/><d/></root>"),
              1);
}

TEST(RngIncludeMultiHop, InterleaveRejectsUnknownElement) {
    EXPECT_EQ(file_validates("comb3-outer.rng", "<root><z/></root>"),
              0);
}

TEST(RngIncludeMultiHop, ChoiceUnionSurvivesIncludeHop) {
    /* inner allows a; the include's nested define choice-adds b —
     * the union must hold both. */
    EXPECT_EQ(file_validates("comb3-choice-outer.rng", "<root><a/></root>"),
              1);
    EXPECT_EQ(file_validates("comb3-choice-outer.rng", "<root><b/></root>"),
              1);
    EXPECT_EQ(file_validates("comb3-choice-outer.rng", "<root><z/></root>"),
              0);
}

/* ---- leptris#1709: multi-depth combines + duplicated includes ----- */

TEST(Rng1709Shapes, DuplicatedIncludeKeepsBothBranches) {
    /* shared included DIRECTLY and via mid: the direct include's
     * merge must not clobber mid's combined branch (the two paths
     * shared one body tree in the first cut). */
    EXPECT_EQ(file_validates("dup-inc-top.rng", "<root><a/><b/></root>"),
              1);
    EXPECT_EQ(file_validates("dup-inc-top.rng", "<root><a/></root>"), 1);
    EXPECT_EQ(file_validates("dup-inc-top.rng", "<root><b/></root>"), 1);
    EXPECT_EQ(file_validates("dup-inc-top.rng", "<root><z/></root>"), 0);
}

TEST(Rng1709Shapes, AttributeChoiceWithTextBranchAcceptsAny) {
    /* bDateAttributes shape: CHOICE[enum-ref, text] — the text
     * branch accepts values outside the enum. */
    EXPECT_EQ(file_validates("attr-text-choice.rng",
                             "<date type='published'/>"),
              1);
    EXPECT_EQ(file_validates("attr-text-choice.rng",
                             "<date type='effective'/>"),
              1);
    /* attribute absent: the attribute is required by its own
     * definition here, but the harness shape keeps it simple — the
     * enum hit and text hit are the contract under test. */
}

/* ---- leptris#2078: wrapper bodies are implicit groups ------------- */

TEST(Rng2078Wrappers, OneOrMoreOverMultiElementBody) {
    /* Jing §4.10: the XML form flattens a multi-child wrapper body as
     * siblings — an implicit group. match_seq handed the wrapper only
     * first_child, so the sibling chain past the first element was
     * never matched (openmath2.rng's OMATP shape). */
    const char* schema =
        "<element name=\"root\" xmlns=\"http://relaxng.org/ns/structure/1.0\">"
        "<oneOrMore>"
        "<element name=\"a\"><empty/></element>"
        "<element name=\"b\"><empty/></element>"
        "</oneOrMore></element>";
    LeptrisRelaxNG rng =
        leptris_rng_parse(schema, strlen(schema), nullptr);
    ASSERT_NE(rng, nullptr);
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument d = leptris_parse_string(
        "<root><a/><b/></root>", strlen("<root><a/><b/></root>"), &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_rng_validate(rng, d), 1)
        << "oneOrMore over an (a,b) body must accept <a/><b/>";
    leptris_document_free(d);
    d = leptris_parse_string(
        "<root><a/><b/><a/><b/></root>", 29, &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_rng_validate(rng, d), 1)
        << "the repetition must cover the WHOLE body per iteration";
    leptris_document_free(d);
    d = leptris_parse_string("<root><a/></root>", 17, &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_rng_validate(rng, d), 0)
        << "a half-iteration (a without b) must still reject";
    leptris_document_free(d);
    leptris_rng_free(rng);
}

TEST(Rng2078Wrappers, OptionalOverMultiElementBody) {
    const char* schema =
        "<element name=\"root\" xmlns=\"http://relaxng.org/ns/structure/1.0\">"
        "<optional>"
        "<element name=\"a\"><empty/></element>"
        "<element name=\"b\"><empty/></element>"
        "</optional></element>";
    LeptrisRelaxNG rng =
        leptris_rng_parse(schema, strlen(schema), nullptr);
    ASSERT_NE(rng, nullptr);
    LeptrisStatus st = LEPTRIS_OK;
    /* present as a unit: accept; absent: accept; half-present: reject */
    const char* ok1 = "<root><a/><b/></root>";
    const char* ok2 = "<root/>";
    const char* bad = "<root><a/></root>";
    LeptrisDocument d = leptris_parse_string(ok1, strlen(ok1), &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_rng_validate(rng, d), 1);
    leptris_document_free(d);
    d = leptris_parse_string(ok2, strlen(ok2), &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_rng_validate(rng, d), 1);
    leptris_document_free(d);
    d = leptris_parse_string(bad, strlen(bad), &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_rng_validate(rng, d), 0);
    leptris_document_free(d);
    leptris_rng_free(rng);
}

TEST(Rng2078Wrappers, ZeroOrMoreOverMultiElementBody) {
    const char* schema =
        "<element name=\"root\" xmlns=\"http://relaxng.org/ns/structure/1.0\">"
        "<zeroOrMore>"
        "<element name=\"a\"><empty/></element>"
        "<element name=\"b\"><empty/></element>"
        "</zeroOrMore></element>";
    LeptrisRelaxNG rng =
        leptris_rng_parse(schema, strlen(schema), nullptr);
    ASSERT_NE(rng, nullptr);
    LeptrisStatus st = LEPTRIS_OK;
    const char* doc1 = "<root><a/><b/><a/></root>";  /* trailing half: reject */
    LeptrisDocument d = leptris_parse_string(
        "<root><a/><b/></root>", strlen("<root><a/><b/></root>"), &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_rng_validate(rng, d), 1);
    leptris_document_free(d);
    d = leptris_parse_string(doc1, strlen(doc1), &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_rng_validate(rng, d), 0)
        << "a whole-body iteration cannot end mid-body";
    leptris_document_free(d);
    leptris_rng_free(rng);
}

/* ---- leptris#2079: a choice of attributes is exclusive ------------ */

TEST(Rng2079AttrChoice, ExactlyOneBranchWins) {
    /* openmath2.rng's OMF: <choice> of dec(hex? no—double) and hex —
     * per-attribute existence over the union of branches admitted
     * BOTH at once; the choice must pick exactly one branch as a
     * set. */
    const char* schema =
        "<element name=\"OMF\" xmlns=\"http://relaxng.org/ns/structure/1.0\">"
        "<optional><attribute name=\"id\"><data type=\"string\"/></attribute></optional>"
        "<choice>"
        "<attribute name=\"dec\"><data type=\"double\"/></attribute>"
        "<attribute name=\"hex\"><data type=\"hexBinary\"/></attribute>"
        "</choice></element>";
    LeptrisRelaxNG rng =
        leptris_rng_parse(schema, strlen(schema), nullptr);
    ASSERT_NE(rng, nullptr);
    LeptrisStatus st = LEPTRIS_OK;
    struct { const char* doc; int want; const char* why; } cases[] = {
        {"<OMF dec=\"0.5\"/>", 1, "dec alone: the dec branch"},
        {"<OMF hex=\"4142\"/>", 1, "hex alone (even-length hex): the hex branch"},
        {"<OMF dec=\"0.5\" hex=\"A\"/>", 0,  /* also: A is invalid hexBinary */
         "both attributes: two branches at once must reject"},
        {"<OMF/>", 0, "neither: the choice is required"},
        {"<OMF id=\"x\" dec=\"0.5\"/>", 1,
         "an optional attr outside the choice rides along"},
    };
    for (auto& c : cases) {
        LeptrisDocument d = leptris_parse_string(c.doc, strlen(c.doc), &st);
        ASSERT_NE(d, nullptr) << c.doc;
        EXPECT_EQ(leptris_rng_validate(rng, d), c.want)
            << c.why << " — doc: " << c.doc;
        leptris_document_free(d);
    }
    leptris_rng_free(rng);
}

/* ---- leptris#2110: a content choice of elements imposes no attr
 * requirement on the parent ------------------------------------------
 * Since #2079's whole-branch selection, the requirement walk's
 * unassigned-choice path descended through the alternatives into the
 * ELEMENT bodies and demanded the child elements' required attributes
 * from the PARENT (openmath2.rng's omel: OMS requires cd+name, checked
 * against OMOBJ) — every OpenMath document rejected in ~seconds.
 * An element alternative's requirements belong to the child element,
 * which is validated on its own visit. */

TEST(Rng2110AttrChoiceElementReq, ContentChoiceSparesParent) {
    const char* schema =
        "<grammar xmlns=\"http://relaxng.org/ns/structure/1.0\">"
        "<start><ref name=\"root\"/></start>"
        "<define name=\"root\">"
        "<element name=\"root\">"
        "<ref name=\"common\"/>"
        "<ref name=\"omel\"/>"
        "</element></define>"
        "<define name=\"common\">"
        "<optional><attribute name=\"id\"><data type=\"string\"/></attribute></optional>"
        "</define>"
        "<define name=\"omel\">"
        "<choice><ref name=\"a\"/><ref name=\"b\"/></choice>"
        "</define>"
        "<define name=\"a\">"
        "<element name=\"a\">"
        "<attribute name=\"req1\"><data type=\"string\"/></attribute>"
        "</element></define>"
        "<define name=\"b\">"
        "<element name=\"b\">"
        "<attribute name=\"req2\"><data type=\"string\"/></attribute>"
        "</element></define>"
        "</grammar>";
    LeptrisRelaxNG rng =
        leptris_rng_parse(schema, strlen(schema), nullptr);
    ASSERT_NE(rng, nullptr);
    LeptrisStatus st = LEPTRIS_OK;
    struct { const char* doc; int want; const char* why; } cases[] = {
        {"<root><a req1=\"x\"/></root>", 1,
         "element branch: the child's required attr is checked at the child"},
        {"<root><b req2=\"y\"/></root>", 1, "the other element branch"},
        {"<root id=\"i\"><a req1=\"x\"/></root>", 1,
         "the optional parent attr rides along"},
        {"<root/>", 0, "the choice itself is required"},
        {"<root><a req1=\"x\" req2=\"y\"/></root>", 0,
         "an attribute the chosen element does not allow still rejects"},
    };
    for (auto& c : cases) {
        LeptrisDocument d = leptris_parse_string(c.doc, strlen(c.doc), &st);
        ASSERT_NE(d, nullptr) << c.doc;
        EXPECT_EQ(leptris_rng_validate(rng, d), c.want)
            << c.why << " — doc: " << c.doc;
        leptris_document_free(d);
    }
    leptris_rng_free(rng);
}

TEST(Rng2110AttrChoiceElementReq, OpenmathObjShape) {
    /* alg1-001 distillation: optional-folded attribute choices beside
     * a content choice of element refs (the openmath2.rng OMOBJ/omel
     * shape). Jing-verified valid; 1.9.427+ rejected it in seconds. */
    const char* schema =
        "<grammar xmlns=\"http://relaxng.org/ns/structure/1.0\">"
        "<start><element name=\"OMOBJ\">"
        "<optional><attribute name=\"version\"><data type=\"string\"/></attribute></optional>"
        "<ref name=\"common\"/>"
        "<ref name=\"omel\"/>"
        "</element></start>"
        "<define name=\"common\">"
        "<optional><attribute name=\"cdbase\"><data type=\"string\"/></attribute></optional>"
        "</define>"
        "<define name=\"omel\">"
        "<choice><ref name=\"OMS\"/><ref name=\"OMV\"/></choice>"
        "</define>"
        "<define name=\"OMS\"><element name=\"OMS\">"
        "<attribute name=\"cd\"><data type=\"string\"/></attribute>"
        "<attribute name=\"name\"><data type=\"string\"/></attribute>"
        "</element></define>"
        "<define name=\"OMV\"><element name=\"OMV\">"
        "<attribute name=\"name\"><data type=\"string\"/></attribute>"
        "</element></define>"
        "</grammar>";
    LeptrisRelaxNG rng =
        leptris_rng_parse(schema, strlen(schema), nullptr);
    ASSERT_NE(rng, nullptr);
    LeptrisStatus st = LEPTRIS_OK;
    struct { const char* doc; int want; const char* why; } cases[] = {
        {"<OMOBJ version=\"2.0\" cdbase=\"x\">"
         "<OMS cd=\"q\" name=\"forall\"/></OMOBJ>", 1,
         "the alg1-001 head shape"},
        {"<OMOBJ><OMS cd=\"q\" name=\"forall\"/></OMOBJ>", 1,
         "all optionals absent"},
        {"<OMOBJ><OMV name=\"a\"/></OMOBJ>", 1, "the other omel branch"},
        {"<OMOBJ><OMS cd=\"q\"/></OMOBJ>", 0,
         "the CHILD's own missing required attr still rejects"},
        {"<OMOBJ><OMX/></OMOBJ>", 0, "unknown child rejects"},
    };
    for (auto& c : cases) {
        LeptrisDocument d = leptris_parse_string(c.doc, strlen(c.doc), &st);
        ASSERT_NE(d, nullptr) << c.doc;
        EXPECT_EQ(leptris_rng_validate(rng, d), c.want)
            << c.why << " — doc: " << c.doc;
        leptris_document_free(d);
    }
    leptris_rng_free(rng);
}

TEST(Rng2110AttrChoiceElementReq, NestedAttrChoiceStaysInTheChild) {
    /* The alg1-001 trigger: collect_attr_choices descended through
     * element boundaries, so the omel -> OMF ref pulled OMF's dec/hex
     * attribute-choice into OMOBJ's selection map — the search then
     * demanded OMF's attributes from OMOBJ and every assignment
     * failed ("attribute combination matches no branch"). An element
     * subtree's attr-choices belong to that element alone. */
    const char* schema =
        "<grammar ns=\"http://www.openmath.org/OpenMath\""
        " xmlns=\"http://relaxng.org/ns/structure/1.0\""
        " datatypeLibrary=\"http://www.w3.org/2001/XMLSchema-datatypes\">"
        "<start><element name=\"OMOBJ\">"
        "<optional><attribute name=\"version\"><data type=\"string\"/></attribute></optional>"
        "<ref name=\"common\"/>"
        "<ref name=\"omel\"/>"
        "</element></start>"
        "<define name=\"common\">"
        "<optional><attribute name=\"cdbase\"><data type=\"string\"/></attribute></optional>"
        "</define>"
        "<define name=\"omel\">"
        "<choice><ref name=\"OMS\"/><ref name=\"OMF\"/></choice>"
        "</define>"
        "<define name=\"OMS\"><element name=\"OMS\">"
        "<attribute name=\"cd\"><data type=\"string\"/></attribute>"
        "<attribute name=\"name\"><data type=\"string\"/></attribute>"
        "</element></define>"
        "<define name=\"OMF\"><element name=\"OMF\">"
        "<choice>"
        "<attribute name=\"dec\"><data type=\"double\"/></attribute>"
        "<attribute name=\"hex\"><data type=\"hexBinary\"/></attribute>"
        "</choice>"
        "</element></define>"
        "</grammar>";
    LeptrisRelaxNG rng =
        leptris_rng_parse(schema, strlen(schema), nullptr);
    ASSERT_NE(rng, nullptr);
    LeptrisStatus st = LEPTRIS_OK;
    struct { const char* doc; int want; const char* why; } cases[] = {
        {"<OMOBJ xmlns=\"http://www.openmath.org/OpenMath\" version=\"2.0\""
         " cdbase=\"x\"><OMS cd=\"q\" name=\"forall\"/></OMOBJ>", 1,
         "OMS branch: OMF's dec/hex choice must not be demanded here"},
        {"<OMOBJ xmlns=\"http://www.openmath.org/OpenMath\">"
         "<OMF dec=\"0.5\"/></OMOBJ>", 1,
         "the OMF branch: its own choice takes dec alone"},
        {"<OMOBJ xmlns=\"http://www.openmath.org/OpenMath\">"
         "<OMF hex=\"4142\"/></OMOBJ>", 1, "or hex alone"},
        {"<OMOBJ xmlns=\"http://www.openmath.org/OpenMath\">"
         "<OMF dec=\"0.5\" hex=\"41\"/></OMOBJ>", 0,
         "both branches at once still rejects"},
    };
    for (auto& c : cases) {
        LeptrisDocument d = leptris_parse_string(c.doc, strlen(c.doc), &st);
        ASSERT_NE(d, nullptr) << c.doc;
        EXPECT_EQ(leptris_rng_validate(rng, d), c.want)
            << c.why << " — doc: " << c.doc;
        leptris_document_free(d);
    }
    leptris_rng_free(rng);
}

TEST(Rng2110AttrChoiceElementReq, CyclicContentDedupesTheAttrChoice) {
    /* openmath2.rng's real shape: omel reaches OME/notom, which reach
     * omel again. The collect walk treated the cyclic graph as a tree
     * (depth cap 24) and collected the same OMF choice once per lap —
     * 16 entries (RNG_ATTR_SEL_MAX) — while the selection search's
     * depth cap is 12, so no element could ever validate, and the
     * re-walk cost seconds per element. Collection must visit each
     * node once and keep one entry per distinct choice. */
    const char* schema =
        "<grammar xmlns=\"http://relaxng.org/ns/structure/1.0\">"
        "<start><element name=\"OMOBJ\">"
        "<optional><attribute name=\"version\"><data type=\"string\"/></attribute></optional>"
        "<ref name=\"omel\"/>"
        "</element></start>"
        "<define name=\"omel\">"
        "<choice><ref name=\"OMS\"/><ref name=\"OMF\"/><ref name=\"loop\"/></choice>"
        "</define>"
        "<define name=\"loop\"><element name=\"L\">"
        "<zeroOrMore><choice><ref name=\"omel\"/><ref name=\"loop\"/></choice></zeroOrMore>"
        "</element></define>"
        "<define name=\"OMS\"><element name=\"OMS\">"
        "<attribute name=\"cd\"><data type=\"string\"/></attribute>"
        "<attribute name=\"name\"><data type=\"string\"/></attribute>"
        "</element></define>"
        "<define name=\"OMF\"><element name=\"OMF\">"
        "<choice>"
        "<attribute name=\"dec\"><data type=\"double\"/></attribute>"
        "<attribute name=\"hex\"><data type=\"hexBinary\"/></attribute>"
        "</choice>"
        "</element></define>"
        "</grammar>";
    LeptrisRelaxNG rng =
        leptris_rng_parse(schema, strlen(schema), nullptr);
    ASSERT_NE(rng, nullptr);
    LeptrisStatus st = LEPTRIS_OK;
    struct { const char* doc; int want; const char* why; } cases[] = {
        {"<OMOBJ version=\"2.0\"><OMS cd=\"q\" name=\"forall\"/></OMOBJ>", 1,
         "the OMF choice must be collected once, not per cycle lap"},
        {"<OMOBJ><OMF dec=\"0.5\"/></OMOBJ>", 1, "dec alone"},
        {"<OMOBJ><L><OMS cd=\"q\" name=\"x\"/></L></OMOBJ>", 1,
         "through the recursive element"},
    };
    for (auto& c : cases) {
        LeptrisDocument d = leptris_parse_string(c.doc, strlen(c.doc), &st);
        ASSERT_NE(d, nullptr) << c.doc;
        EXPECT_EQ(leptris_rng_validate(rng, d), c.want)
            << c.why << " — doc: " << c.doc;
        leptris_document_free(d);
    }
    leptris_rng_free(rng);
}

/* ---- leptris#2080: <data> content lexes through the XSD builtins -- */

TEST(Rng2080Data, Base64BinaryLexes) {
    /* openmath2.rng's OMB: element content typed base64Binary must
     * actually lex — "not-base64!!!" validated before the dispatch
     * reached the engine's builtin lexers. */
    const char* schema =
        "<element name=\"OMB\" xmlns=\"http://relaxng.org/ns/structure/1.0\">"
        "<data type=\"base64Binary\"/></element>";
    LeptrisRelaxNG rng =
        leptris_rng_parse(schema, strlen(schema), nullptr);
    ASSERT_NE(rng, nullptr);
    LeptrisStatus st = LEPTRIS_OK;
    struct { const char* doc; int want; } cases[] = {
        {"<OMB>not-base64!!!</OMB>", 0},
        {"<OMB>aGVsbG8=</OMB>", 1},          /* "hello" */
        {"<OMB>AB==</OMB>", 1},              /* padded */
        {"<OMB>A===</OMB>", 0},              /* over-padded */
        {"<OMB>AB</OMB>", 1},                /* unpadded 2 bytes */
        {"<OMB>ABC</OMB>", 1},   /* unpadded 3 chars: 2 bytes */               /* remainder 1 byte */
    };
    for (auto& c : cases) {
        LeptrisDocument d = leptris_parse_string(c.doc, strlen(c.doc), &st);
        ASSERT_NE(d, nullptr) << c.doc;
        EXPECT_EQ(leptris_rng_validate(rng, d), c.want)
            << "doc: " << c.doc;
        leptris_document_free(d);
    }
    leptris_rng_free(rng);
}

/* The #2080 residual shape: an attribute pattern (optional or
 * required) BESIDE the data leaf. has_element_patterns counted the
 * wrapper kinds as element patterns, so [optional(attr), data]
 * took the element-content branch, the data leaf never saw the
 * text, and every datatype lexed as garbage-in-garbage-valid. The
 * element-pattern question must descend through wrappers and
 * refs. */
/* #1883's openmath CD-loading shape: a RelaxNG <data type="anyURI"/>
 * element whose content is space-padded - XSD Part 2's collapse
 * facet trims before the lexical check (Jing accepts). */
TEST(Rng2080Data, AnyURICollapsesPaddedContent) {
    const char* schema =
        "<element name=\"CDURL\" xmlns=\"http://relaxng.org/ns/structure/1.0\""
        " datatypeLibrary=\"http://www.w3.org/2001/XMLSchema-datatypes\">"
        "<data type=\"anyURI\"/></element>";
    LeptrisRelaxNG rng =
        leptris_rng_parse(schema, strlen(schema), nullptr);
    ASSERT_NE(rng, nullptr);
    LeptrisStatus st = LEPTRIS_OK;
    struct { const char* doc; int want; const char* why; } cases[] = {
        {"<CDURL> http://www.openmath.org/cd/alg1.ocd </CDURL>", 1,
         "the openmath CDURL shape: padded URI collapses"},
        {"<CDURL>   </CDURL>", 1, "whitespace-only collapses to the empty URI"},
        {"<CDURL>http://x</CDURL>", 1, "unpadded stays valid"},
        {"<CDURL>ht\ttp://x</CDURL>", 0, "an interior control character still rejects"},
    };
    for (auto& c : cases) {
        LeptrisDocument d = leptris_parse_string(c.doc, strlen(c.doc), &st);
        ASSERT_NE(d, nullptr) << c.doc;
        EXPECT_EQ(leptris_rng_validate(rng, d), c.want)
            << c.why << " — doc: " << c.doc;
        leptris_document_free(d);
    }
    leptris_rng_free(rng);
}

/* The externalRef splice rides the ELEMENT branch: a ref whose
 * target body is a text leaf (the v188 externalRef-splice shape)
 * is matched by match_seq's ref expansion - routing it to the
 * text branch failed every spliced text element (the ruby v188
 * lockstep caught it on the 1.9.431 ride). */
TEST(Rng2110RefShapes, ExternalRefTextPayloadSplicesAndValidates) {
    const char* child =
        "<grammar xmlns=\"http://relaxng.org/ns/structure/1.0\">"
        "<start><element name=\"e\"><ref name=\"payload\"/></element></start>"
        "<define name=\"payload\"><text/></define></grammar>";
    const char* host =
        "<grammar xmlns=\"http://relaxng.org/ns/structure/1.0\">"
        "<start><element name=\"r\"><externalRef href=\"child.rng\"/></element></start>"
        "</grammar>";
    LeptrisRelaxNG rng = nullptr;
    {
        LeptrisStatus st = LEPTRIS_OK;
        /* both files land in the test's cwd; the href resolves there */
        FILE* f = fopen("child.rng", "wb");
        ASSERT_NE(f, nullptr);
        fwrite(child, 1, strlen(child), f);
        fclose(f);
        f = fopen("host.rng", "wb");
        ASSERT_NE(f, nullptr);
        fwrite(host, 1, strlen(host), f);
        fclose(f);
        rng = leptris_rng_parse_file("host.rng", &st);
        ASSERT_NE(rng, nullptr) << "host parse failed: " << (int)st;
        remove("child.rng");
        remove("host.rng");
    }
    LeptrisStatus st = LEPTRIS_OK;
    struct { const char* doc; int want; const char* why; } cases[] = {
        {"<r><e>t</e></r>", 1, "the spliced text element validates"},
        {"<r><x/></r>", 0, "a wrong child still rejects"},
    };
    for (auto& c : cases) {
        LeptrisDocument d = leptris_parse_string(c.doc, strlen(c.doc), &st);
        ASSERT_NE(d, nullptr) << c.doc;
        EXPECT_EQ(leptris_rng_validate(rng, d), c.want)
            << c.why << " — doc: " << c.doc;
        leptris_document_free(d);
    }
    leptris_rng_free(rng);
}

TEST(Rng2080Data, DataLexesBesideAttributePatterns) {
    const char* opt_schema =
        "<element name=\"OMB\" xmlns=\"http://relaxng.org/ns/structure/1.0\""
        " datatypeLibrary=\"http://www.w3.org/2001/XMLSchema-datatypes\">"
        "<optional><attribute name=\"id\"><data type=\"string\"/></attribute></optional>"
        "<data type=\"base64Binary\"/></element>";
    const char* req_schema =
        "<element name=\"OMB\" xmlns=\"http://relaxng.org/ns/structure/1.0\""
        " datatypeLibrary=\"http://www.w3.org/2001/XMLSchema-datatypes\">"
        "<attribute name=\"id\"><data type=\"string\"/></attribute>"
        "<data type=\"base64Binary\"/></element>";
    const char* dbl_schema =
        "<element name=\"D\" xmlns=\"http://relaxng.org/ns/structure/1.0\""
        " datatypeLibrary=\"http://www.w3.org/2001/XMLSchema-datatypes\">"
        "<optional><attribute name=\"id\"><data type=\"string\"/></attribute></optional>"
        "<data type=\"double\"/></element>";
    struct { const char* schema; const char* doc; int want; const char* why; } cases[] = {
        {opt_schema, "<OMB>not-base64!!!</OMB>", 0, "optional attr beside data: garbage base64 rejects"},
        {opt_schema, "<OMB>aGVsbG8=</OMB>", 1, "optional attr beside data: valid base64 accepts"},
        {opt_schema, "<OMB id=\"x\">not-base64!!!</OMB>", 0, "with the optional present: still lexes"},
        {req_schema, "<OMB id=\"x\">not-base64!!!</OMB>", 0, "required attr beside data: garbage rejects"},
        {req_schema, "<OMB id=\"x\">aGVsbG8=</OMB>", 1, "required attr beside data: valid accepts"},
        {req_schema, "<OMB>not-base64!!!</OMB>", 0, "missing required attr still rejects"},
        {dbl_schema, "<D>not-a-double!!!</D>", 0, "the same shape on double rejects"},
        {dbl_schema, "<D>0.5</D>", 1, "double accepts a real double"},
    };
    for (auto& c : cases) {
        LeptrisRelaxNG rng =
            leptris_rng_parse(c.schema, strlen(c.schema), nullptr);
        ASSERT_NE(rng, nullptr) << c.why;
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument d = leptris_parse_string(c.doc, strlen(c.doc), &st);
        ASSERT_NE(d, nullptr) << c.doc;
        EXPECT_EQ(leptris_rng_validate(rng, d), c.want)
            << c.why << " — doc: " << c.doc;
        leptris_document_free(d);
        leptris_rng_free(rng);
    }
}

TEST(Rng2080Data, HexBinaryLexes) {
    const char* schema =
        "<element name=\"H\" xmlns=\"http://relaxng.org/ns/structure/1.0\">"
        "<data type=\"hexBinary\"/></element>";
    LeptrisRelaxNG rng =
        leptris_rng_parse(schema, strlen(schema), nullptr);
    ASSERT_NE(rng, nullptr);
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument d = leptris_parse_string("<H>zz</H>", strlen("<H>zz</H>"), &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_rng_validate(rng, d), 0);
    leptris_document_free(d);
    d = leptris_parse_string("<H>0A</H>", strlen("<H>0A</H>"), &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_rng_validate(rng, d), 1);
    leptris_document_free(d);
    leptris_rng_free(rng);
}

/* #2088: a combine="choice" merge wraps BOTH bodies in an implicit
 * group (Jing §4.10) — the merged combinator's alternatives are
 * whole bodies, not their first elements. A bare sibling chain as a
 * branch made match_seq treat the pre-existing body's 2nd..nth
 * elements as further ALTERNATIVES: <root><a/><b/></root> consumed
 * a as the whole first alternative and stranded b ("element b not
 * allowed here") — the openmath3 OMBIND shape. Same rule for
 * combine="interleave" and for include overrides. */
TEST(Rng2088CombineMerge, ChoiceBranchesAreWholeBodies) {
    const char* schema =
        "<grammar ns=\"http://ex\" xmlns=\"http://relaxng.org/ns/structure/1.0\">"
        "<define name=\"content\">"
        "<element name=\"a\"><empty/></element>"
        "<element name=\"b\"><empty/></element>"
        "</define>"
        "<define name=\"content\" combine=\"choice\">"
        "<element name=\"c\"><empty/></element>"
        "</define>"
        "<start><element name=\"root\"><ref name=\"content\"/></element></start>"
        "</grammar>";
    LeptrisRelaxNG rng =
        leptris_rng_parse(schema, strlen(schema), nullptr);
    ASSERT_NE(rng, nullptr);
    LeptrisStatus st = LEPTRIS_OK;
    struct { const char* doc; int want; const char* why; } cases[] = {
        {"<root xmlns=\"http://ex\"><a/></root>", 0,
         "a alone: the base group requires b too"},
        {"<root xmlns=\"http://ex\"><a/><b/></root>", 1,
         "first body is a whole group: a AND b pass"},
        {"<root xmlns=\"http://ex\"><c/></root>", 1, "the combined-in branch"},
        {"<root xmlns=\"http://ex\"><a/><c/></root>", 0,
         "mixing bodies: choice picks one branch, not both"},
        {"<root xmlns=\"http://ex\"><b/></root>", 0,
         "b alone: the group needs a first"},
    };
    for (auto& c : cases) {
        LeptrisDocument d = leptris_parse_string(c.doc, strlen(c.doc), &st);
        ASSERT_NE(d, nullptr) << c.doc;
        EXPECT_EQ(leptris_rng_validate(rng, d), c.want)
            << c.why << " — doc: " << c.doc;
        leptris_document_free(d);
    }
    leptris_rng_free(rng);
}

TEST(Rng2088CombineMerge, InterleaveBranchesAreWholeBodies) {
    const char* schema =
        "<grammar ns=\"http://ex\" xmlns=\"http://relaxng.org/ns/structure/1.0\">"
        "<define name=\"content\">"
        "<element name=\"a\"><empty/></element>"
        "<element name=\"b\"><empty/></element>"
        "</define>"
        "<define name=\"content\" combine=\"interleave\">"
        "<element name=\"c\"><empty/></element>"
        "</define>"
        "<start><element name=\"root\"><ref name=\"content\"/></element></start>"
        "</grammar>";
    LeptrisRelaxNG rng =
        leptris_rng_parse(schema, strlen(schema), nullptr);
    ASSERT_NE(rng, nullptr);
    LeptrisStatus st = LEPTRIS_OK;
    struct { const char* doc; int want; const char* why; } cases[] = {
        {"<root xmlns=\"http://ex\"><a/><b/><c/></root>", 1,
         "a,b from the base group; c merged in — any order"},
        {"<root xmlns=\"http://ex\"><c/><b/><a/></root>", 0,
         "interleave frees order BETWEEN branches, not within a "
         "body's group (a precedes b)"},
        {"<root xmlns=\"http://ex\"><a/><c/></root>", 0,
         "b is required by the base group even merged"},
    };
    for (auto& c : cases) {
        LeptrisDocument d = leptris_parse_string(c.doc, strlen(c.doc), &st);
        ASSERT_NE(d, nullptr) << c.doc;
        EXPECT_EQ(leptris_rng_validate(rng, d), c.want)
            << c.why << " — doc: " << c.doc;
        leptris_document_free(d);
    }
    leptris_rng_free(rng);
}

TEST(Rng2088CombineMerge, RepeatedChoiceMergeKeepsEarlierBodiesGrouped) {
    /* Three merge hops: base(a,b) + choice(c) + choice(d) — every
     * earlier body stays a whole group through the chain. */
    const char* schema =
        "<grammar ns=\"http://ex\" xmlns=\"http://relaxng.org/ns/structure/1.0\">"
        "<define name=\"content\">"
        "<element name=\"a\"><empty/></element>"
        "<element name=\"b\"><empty/></element>"
        "</define>"
        "<define name=\"content\" combine=\"choice\">"
        "<element name=\"c\"><empty/></element>"
        "</define>"
        "<define name=\"content\" combine=\"choice\">"
        "<element name=\"d\"><empty/></element>"
        "</define>"
        "<start><element name=\"root\"><ref name=\"content\"/></element></start>"
        "</grammar>";
    LeptrisRelaxNG rng =
        leptris_rng_parse(schema, strlen(schema), nullptr);
    ASSERT_NE(rng, nullptr);
    LeptrisStatus st = LEPTRIS_OK;
    struct { const char* doc; int want; const char* why; } cases[] = {
        {"<root xmlns=\"http://ex\"><a/><b/></root>", 1,
         "the original body through two merge hops"},
        {"<root xmlns=\"http://ex\"><c/></root>", 1, "hop 1's branch"},
        {"<root xmlns=\"http://ex\"><d/></root>", 1, "hop 2's branch"},
        {"<root xmlns=\"http://ex\"><b/></root>", 0, "b alone still rejects"},
    };
    for (auto& c : cases) {
        LeptrisDocument d = leptris_parse_string(c.doc, strlen(c.doc), &st);
        ASSERT_NE(d, nullptr) << c.doc;
        EXPECT_EQ(leptris_rng_validate(rng, d), c.want)
            << c.why << " — doc: " << c.doc;
        leptris_document_free(d);
    }
    leptris_rng_free(rng);
}

/* ruby#650 (regression in 1.9.428.0): combine="interleave" makes the
 * merged pattern interleave(base, added) — RELAX NG §4.17. An element
 * of the ADDED pattern may sit BETWEEN any two elements of the base
 * sequence: the merged document is any interleaving of the two body
 * sequences. The bare-chain pre-428 form accidentally allowed this
 * (every element was its own branch); the grouped form needs the
 * interleave walk to DEFER a branch — a full partition search with
 * backtracking, like Jing. */
TEST(Rng650InterleaveCombine, AddedElementMaySplitTheBaseSequence) {
    const char* schema =
        "<grammar xmlns=\"http://relaxng.org/ns/structure/1.0\">"
        "<start><element name=\"ext\"><ref name=\"Ext\"/></element></start>"
        "<define name=\"Ext\">"
        "<element name=\"doctype\"><text/></element>"
        "<element name=\"flavor\"><text/></element>"
        "<zeroOrMore><element name=\"ics\"><text/></element></zeroOrMore>"
        "</define>"
        "<define name=\"Ext\" combine=\"interleave\">"
        "<optional><element name=\"price-code\"><text/></element></optional>"
        "</define>"
        "</grammar>";
    LeptrisRelaxNG rng =
        leptris_rng_parse(schema, strlen(schema), nullptr);
    ASSERT_NE(rng, nullptr);
    LeptrisStatus st = LEPTRIS_OK;
    struct { const char* doc; int want; const char* why; } cases[] = {
        {"<ext><doctype/><price-code/><flavor/></ext>", 1,
         "the added element BETWEEN two base elements (§4.17)"},
        {"<ext><doctype/><flavor/><price-code/></ext>", 1,
         "the added element after the base"},
        {"<ext><price-code/><doctype/><flavor/></ext>", 1,
         "the added element before the base"},
        {"<ext><doctype/><flavor/><ics/><price-code/><ics/></ext>", 1,
         "ics both sides of the added element (the relaton ics shape)"},
        {"<ext><doctype/></ext>", 0, "flavor is required"},
        {"<ext><price-code/></ext>", 0, "the base is still required"},
    };
    for (auto& c : cases) {
        LeptrisDocument d = leptris_parse_string(c.doc, strlen(c.doc), &st);
        ASSERT_NE(d, nullptr) << c.doc;
        EXPECT_EQ(leptris_rng_validate(rng, d), c.want)
            << c.why << " — doc: " << c.doc;
        leptris_document_free(d);
    }
    leptris_rng_free(rng);
}

/* ruby#650 follow-up: a zero-width member in the MIDDLE of the base
 * group (an optional element, an optional attribute, an empty repeat)
 * must advance the group's cursor, not finish the whole group. The
 * Metanorma shape is BibDataExtensionType: @schema-version?, doctype,
 * subdoctype?, flavor, ics*, ... interleaved with a flavor's ext
 * elements. Jing accepts every valid row below. */
TEST(Rng650InterleaveCombine, ZeroWidthGroupMemberAdvancesTheCursor) {
    const char* schema =
        "<grammar xmlns=\"http://relaxng.org/ns/structure/1.0\">"
        "<start><element name=\"ext\"><ref name=\"Ext\"/></element></start>"
        "<define name=\"Ext\">"
        "<optional><attribute name=\"schema-version\"/></optional>"
        "<element name=\"doctype\"><text/></element>"
        "<optional><element name=\"subdoctype\"><text/></element></optional>"
        "<element name=\"flavor\"><text/></element>"
        "<zeroOrMore><element name=\"ics\"><text/></element></zeroOrMore>"
        "</define>"
        "<define name=\"Ext\" combine=\"interleave\">"
        "<optional><element name=\"ipn\"><text/></element></optional>"
        "<optional><element name=\"studyperiod\"><text/></element></optional>"
        "</define>"
        "</grammar>";
    LeptrisRelaxNG rng =
        leptris_rng_parse(schema, strlen(schema), nullptr);
    ASSERT_NE(rng, nullptr);
    LeptrisStatus st = LEPTRIS_OK;
    struct { const char* doc; int want; const char* why; } cases[] = {
        {"<ext><doctype/><flavor/><ipn/><studyperiod/></ext>", 1,
         "optional subdoctype and attribute skipped (metanorma-itu)"},
        {"<ext><doctype/><flavor/></ext>", 1, "base only, optionals skipped"},
        {"<ext><doctype/><ipn/><flavor/></ext>", 1,
         "added element where the skipped optional would sit"},
        {"<ext schema-version=\"v1\"><doctype/><subdoctype/><flavor/>"
         "<ics/><studyperiod/></ext>", 1, "every optional present"},
        {"<ext><doctype/><ipn/><subdoctype/><flavor/></ext>", 1,
         "added element before the optional member"},
        {"<ext><doctype/><ipn/></ext>", 0,
         "skipping the optional still requires flavor"},
        {"<ext><doctype/><flavor/><subdoctype/></ext>", 0,
         "base order is kept: subdoctype after flavor rejects"},
    };
    for (auto& c : cases) {
        LeptrisDocument d = leptris_parse_string(c.doc, strlen(c.doc), &st);
        ASSERT_NE(d, nullptr) << c.doc;
        EXPECT_EQ(leptris_rng_validate(rng, d), c.want)
            << c.why << " — doc: " << c.doc;
        leptris_document_free(d);
    }
    leptris_rng_free(rng);
}

TEST(RngRegression, PositionErrorFindsTheElementUnderARoleDefine) {
    /* leptris#1704 in the shape real grammars use: the define is
     * named after the role (basicdoc "paragraph"), the element
     * pattern inside it is <p>. The misplaced <p> still gets its
     * attributes checked against that element pattern (Jing). */
    const char* sch = SCHEMA(
        "<start><element name='doc'>"
        "<element name='preface'><zeroOrMore><ref name='paragraph'/>"
        "</zeroOrMore></element>"
        "<element name='sections'><zeroOrMore><element name='clause'>"
        "<zeroOrMore><ref name='paragraph'/></zeroOrMore></element>"
        "</zeroOrMore></element>"
        "</element></start>"
        "<define name='paragraph'><element name='p'>"
        "<optional><attribute name='id'/></optional>"
        "<optional><attribute name='align'><choice>"
        "<value>left</value><value>right</value>"
        "</choice></attribute></optional><text/></element></define>"
        "<define name='paragraph-no-id'><element name='p'>"
        "<text/></element></define>");
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisRelaxNG rng = leptris_rng_parse(sch, strlen(sch), &st);
    ASSERT_EQ(st, LEPTRIS_OK) << leptris_last_error();
    ASSERT_NE(rng, nullptr);
    const char doc[] =
        "<doc><preface/><sections><clause><p>a</p></clause>"
        "<p align='mid-air'>b</p></sections></doc>";
    LeptrisDocument d = leptris_parse_string(doc, strlen(doc), NULL);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_rng_validate(rng, d), 0);
    const LeptrisRngErrorRecord* rep = NULL;
    size_t n = leptris_rng_error_report(rng, &rep);
    ASSERT_GE(n, 2u) << "expected position AND attribute errors";
    EXPECT_NE(strstr(rep[0].message, "element \"p\" not allowed"),
              nullptr) << rep[0].message;
    EXPECT_NE(strstr(rep[1].message,
        "value of attribute \"align\" is invalid; must be equal to "
        "\"left\" or \"right\""), nullptr) << rep[1].message;
    for (size_t i = 0; i < n; i++)
        EXPECT_EQ(strstr(rep[i].message, "no attributes allowed"),
                  nullptr) << rep[i].message;
    leptris_document_free(d);
    leptris_rng_free(rng);
}

/* ---- leptris#2093: combine="interleave" interleaves INTO a group ---
 * The merged define is interleave(group(base...), group(added...))
 * (RELAX NG §4.17). Interleave is a shuffle of the branch sequences:
 * a group branch keeps its own order, but members of the other
 * branch may sit between its members. Regression since 1.9.428. */

/* Validate; collect the joined diagnostic messages into *msgs. */
static int rng2093_check(LeptrisRelaxNG rng, const char* doc,
                         std::string* msgs) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument d = leptris_parse_string(doc, strlen(doc), &st);
    if (!d) return -2;
    int ok = leptris_rng_validate(rng, d);
    msgs->clear();
    const LeptrisRngErrorRecord* rep = NULL;
    size_t n = leptris_rng_error_report(rng, &rep);
    for (size_t i = 0; i < n; i++) {
        if (i) *msgs += " | ";
        *msgs += rep[i].message ? rep[i].message : "";
    }
    leptris_document_free(d);
    return ok;
}

TEST(RngMetanorma, RiceValidatesAgainstUnifiedGrammar) {
    LeptrisRelaxNG rng = parse_file("rice/standoc-compile.rng");
    ASSERT_NE(rng, nullptr) << leptris_last_error();
    LeptrisDocument doc = leptris_parse_file(
        LEPTRIS_RNG_INCLUDE_DIR "/rice/iso-semantic.xml", nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(leptris_rng_validate(rng, doc), 1) << leptris_rng_error(rng);
    EXPECT_EQ(leptris_rng_error_count(rng), 0u);
    leptris_document_free(doc);
    leptris_rng_free(rng);
}

TEST(RngMetanorma, TermExpressionDoesNotRequireBilingualAttributes) {
    // The other branch requires language. Checking the entire sibling
    // list for the first ref used to require it for plain expressions too.
    const char schema[] = SCHEMA(
        "<start><element name='preferred'><choice><ref name='Designation'/>"
        "<ref name='BilingualDesignation'/></choice></element></start>"
        "<define name='Designation'><optional><attribute name='absent'/>"
        "</optional><element name='expression'><oneOrMore>"
        "<element name='name'><text/></element></oneOrMore></element></define>"
        "<define name='BilingualDesignation'><attribute name='language'/>"
        "<text/></define>");
    LeptrisRelaxNG rng = leptris_rng_parse(schema, strlen(schema), nullptr);
    ASSERT_NE(rng, nullptr);
    std::string msgs;
    EXPECT_EQ(rng2093_check(rng, "<preferred><expression><name>paddy</name>"
                            "</expression></preferred>", &msgs), 1) << msgs;
    EXPECT_EQ(rng2093_check(rng, "<preferred language='en'>rice</preferred>",
                            &msgs), 1) << msgs;
    EXPECT_EQ(rng2093_check(rng, "<preferred><expression/></preferred>", &msgs), 0);
    for (const char* doc : {
            "<preferred>rice</preferred>",
            "<preferred language='en'><expression><name>rice</name>"
            "</expression></preferred>",
            "<preferred>stray<expression><name>rice</name></expression></preferred>"}) {
        EXPECT_EQ(rng2093_check(rng, doc, &msgs), 0) << doc;
        EXPECT_FALSE(msgs.empty()) << doc;
    }
    leptris_rng_free(rng);
}

TEST(RngMetanorma, ReferencedDesignationChoiceKeepsAttributesAndContentTogether) {
    const char schema[] = SCHEMA(
        "<start><element name='preferred'><attribute name='id'/>"
        "<ref name='designation'/></element></start>"
        "<define name='designation'><element name='expression'><text/></element>"
        "</define><define name='designation' combine='choice'>"
        "<attribute name='language'/><oneOrMore><choice><text/>"
        "<element name='em'><text/></element></choice></oneOrMore></define>");
    LeptrisRelaxNG rng = leptris_rng_parse(schema, strlen(schema), nullptr);
    ASSERT_NE(rng, nullptr);
    std::string msgs;
    for (const char* doc : {
            "<preferred id='a'><expression>rice</expression></preferred>",
            "<preferred id='b' language='en'>rough <em>rice</em></preferred>"})
        EXPECT_EQ(rng2093_check(rng, doc, &msgs), 1) << doc << msgs;
    for (const char* doc : {
            "<preferred id='a'>rice</preferred>",
            "<preferred id='a'><em>rice</em></preferred>",
            "<preferred id='b' language='en'><expression>rice</expression></preferred>"}) {
        EXPECT_EQ(rng2093_check(rng, doc, &msgs), 0) << doc;
        EXPECT_FALSE(msgs.empty()) << doc;
    }
    leptris_rng_free(rng);
}

TEST(RngInterleave, ReportsAttributeChoiceInsideInterleave) {
    const char* schemas[] = {
        SCHEMA("<start><element name='r'><ref name='x'/></element></start>"
               "<define name='x'><element name='g'><empty/></element></define>"
               "<define name='x' combine='interleave'><choice><attribute name='p'/>"
               "<element name='a'><empty/></element></choice></define>"),
        SCHEMA("<start><element name='r'><interleave><element name='g'><empty/>"
               "</element><choice><attribute name='p'/><element name='a'>"
               "<empty/></element></choice></interleave></element></start>"),
        SCHEMA("<start><element name='r'><interleave><element name='g'><empty/>"
               "</element><choice><attribute name='p'/><mixed><element name='a'>"
               "<empty/></element></mixed></choice></interleave></element></start>"),
        SCHEMA("<start><element name='r'><interleave><element name='g'><empty/>"
               "</element><choice><attribute name='p'/><ref name='y'/></choice>"
               "</interleave></element></start><define name='y'><optional>"
               "<element name='b'><empty/></element></optional>"
               "<element name='a'><empty/></element></define>"),
    };
    for (const char* schema : schemas) {
        SCOPED_TRACE(schema);
        LeptrisRelaxNG rng = leptris_rng_parse(schema, strlen(schema), nullptr);
        ASSERT_NE(rng, nullptr);
        std::string msgs;
        EXPECT_EQ(rng2093_check(rng, "<r><g/></r>", &msgs), 0);
        EXPECT_NE(msgs.find("missing required element \"a\""), std::string::npos) << msgs;
        EXPECT_EQ(rng2093_check(rng, "<r p='1'><g/><a/></r>", &msgs), 0);
        EXPECT_NE(msgs.find("element \"a\" not allowed here"), std::string::npos) << msgs;
        EXPECT_EQ(rng2093_check(rng, "<r p='1'><g/></r>", &msgs), 1) << msgs;
        EXPECT_EQ(rng2093_check(rng, "<r><a/><g/></r>", &msgs), 1) << msgs;
        leptris_rng_free(rng);
    }
}

TEST(RngInterleave, ReportsIncompleteIterationInSelectedChoice) {
    const char schema[] = SCHEMA(
        "<start><element name='r'><choice><zeroOrMore><interleave>"
        "<element name='e'><empty/></element><element name='g'><empty/></element>"
        "</interleave></zeroOrMore><group><attribute name='p'/>"
        "<element name='f'><empty/></element></group></choice></element></start>");
    LeptrisRelaxNG rng = leptris_rng_parse(schema, strlen(schema), nullptr);
    ASSERT_NE(rng, nullptr);
    std::string msgs;
    EXPECT_EQ(rng2093_check(rng, "<r><g/><g/></r>", &msgs), 0);
    EXPECT_NE(msgs.find("element \"g\" not allowed"), std::string::npos) << msgs;
    EXPECT_EQ(rng2093_check(rng, "<r><g/></r>", &msgs), 0);
    EXPECT_NE(msgs.find("missing required element \"e\""), std::string::npos) << msgs;
    EXPECT_EQ(rng2093_check(rng, "<r><g/><e/><e/><g/></r>", &msgs), 1) << msgs;
    leptris_rng_free(rng);
}

TEST(RngInterleave, LongAlternatingRunsDoNotExhaustTheCallStack) {
    const char schema[] = SCHEMA(
        "<start><element name='r'><interleave><zeroOrMore>"
        "<element name='p'><empty/></element></zeroOrMore><zeroOrMore>"
        "<element name='q'><empty/></element></zeroOrMore></interleave>"
        "</element></start>");
    LeptrisRelaxNG rng = leptris_rng_parse(schema, strlen(schema), nullptr);
    ASSERT_NE(rng, nullptr);
    std::string xml = "<r>", msgs;
    for (int i = 0; i < 40000; ++i) xml += "<p/><q/>";
    xml += "</r>";
    EXPECT_EQ(rng2093_check(rng, xml.c_str(), &msgs), 1) << msgs;
    EXPECT_TRUE(msgs.empty());
    leptris_rng_free(rng);
}

TEST(RngMetanorma, AllRequiredInterleaveChildrenReachTheMatcher) {
    std::string schema = "<element xmlns='" RNGNS "' name='ext'><interleave>";
    std::string children;
    for (int i = 0; i < 65; ++i) {
        std::string name = "field" + std::to_string(i);
        schema += "<element name='" + name + "'><empty/></element>";
        children = "<" + name + "/>" + children;
    }
    schema += "</interleave></element>";
    LeptrisRelaxNG rng = leptris_rng_parse(schema.data(), schema.size(), nullptr);
    ASSERT_NE(rng, nullptr);
    std::string msgs;
    std::string doc = "<ext>" + children + "</ext>";
    EXPECT_EQ(rng2093_check(rng, doc.c_str(), &msgs), 1) << msgs;
    EXPECT_TRUE(msgs.empty());
    leptris_rng_free(rng);
}

TEST(RngMetanorma, ReportsUnexpectedChildrenBeyondTheInlineBuffer) {
    const char schema[] = SCHEMA(
        "<start><element name='ext'><zeroOrMore><element name='item'>"
        "<empty/></element></zeroOrMore></element></start>");
    LeptrisRelaxNG rng = leptris_rng_parse(schema, strlen(schema), nullptr);
    ASSERT_NE(rng, nullptr);
    std::string msgs, children;
    for (int i = 1; i <= 130; ++i) {
        children += "<item/>";
        if (i != 64 && i != 130) continue;
        std::string doc = "<ext>" + children + "<unexpected/></ext>";
        EXPECT_EQ(rng2093_check(rng, doc.c_str(), &msgs), 0) << i;
        EXPECT_NE(msgs.find("unexpected"), std::string::npos) << msgs;
        EXPECT_EQ(leptris_rng_error_count(rng), 1u);
    }
    leptris_rng_free(rng);
}

TEST(RngErrors, ReportsIndependentAttributeAndTextErrors) {
    const char schema[] = SCHEMA(
        "<start><element name='amount'><attribute name='unit'/>"
        "<data type='integer'/></element></start>");
    LeptrisRelaxNG rng = leptris_rng_parse(schema, strlen(schema), nullptr);
    ASSERT_NE(rng, nullptr);
    std::string msgs;
    EXPECT_EQ(rng2093_check(rng, "<amount>bad</amount>", &msgs), 0);
    EXPECT_EQ(leptris_rng_error_count(rng), 2u) << msgs;
    EXPECT_NE(msgs.find("missing required attribute"), std::string::npos) << msgs;
    EXPECT_NE(msgs.find("must be an integer"), std::string::npos) << msgs;
    leptris_rng_free(rng);
}

TEST(RngMetanorma, TextPatternsMatchAsWholeChoiceAlternatives) {
    struct Row {
        const char* pattern;
        const char* valid;
        const char* invalid;
    };
    const Row rows[] = {
        {"<value>yes</value>", "<on>yes</on>", "<on>maybe</on>"},
        {"<data type='integer'/>", "<on>42</on>", "<on>bad</on>"},
        {"<list><value>a</value><value>b</value></list>",
         "<on>a b</on>", "<on>a c</on>"},
        {"<list><value>a</value><value>b</value></list>",
         "<on>a b</on>", "<on>a</on>"},
        {"<oneOrMore><attribute name='unit'/><value>kg</value></oneOrMore>",
         "<on unit='1'>kg</on>", "<on unit='1'>lb</on>"},
        {"<oneOrMore><value>yes</value></oneOrMore>", "<on>yes</on>", "<on/>"},
        {"<zeroOrMore><value>yes</value></zeroOrMore>", "<on>yes</on>", "<on>bad</on>"},
        {"<zeroOrMore><attribute name='mark'/><value>yes</value></zeroOrMore>",
         "<on/>", "<on mark='1'/>"},
        {"<optional><value>yes</value></optional>", "<on>yes</on>", "<on>bad</on>"},
        {"<mixed><empty/></mixed>", "<on>free</on>", "<on><stray/></on>"},
        {"<mixed><attribute name='lang'/></mixed>",
         "<on lang='en'>free</on>", "<on>free</on>"},
        {"<text/>", "<on>free</on>", "<on><stray/></on>"},
        {"<notAllowed/>", nullptr, "<on/>"},
    };
    for (const auto& row : rows) {
        const std::string pattern = row.pattern;
        const std::string choice = "<choice>" + pattern +
            "<value>none</value><group><attribute name='unknown'/>"
            "<value>--</value></group></choice>";
        struct Model {
            std::string content, definitions;
            bool choice;
        };
        const Model models[] = {
            {pattern, "", false},
            {"<ref name='body'/>", "<define name='body'>" + pattern + "</define>", false},
            {choice, "", true},
            {"<ref name='body'/>", "<define name='body'>" + choice + "</define>", true},
            {"<ref name='body'/>", "<define name='body'>" + pattern + "</define>"
             "<define name='body' combine='choice'><value>none</value></define>"
             "<define name='body' combine='choice'><attribute name='unknown'/>"
             "<value>--</value></define>", true},
        };
        for (const auto& model : models) {
            std::string schema = "<grammar xmlns='" RNGNS "' "
                "datatypeLibrary='http://www.w3.org/2001/XMLSchema-datatypes'>"
                "<start><element name='on'>" + model.content +
                "</element></start>" + model.definitions + "</grammar>";
            SCOPED_TRACE(schema);
            LeptrisRelaxNG rng = leptris_rng_parse(schema.data(), schema.size(), nullptr);
            ASSERT_NE(rng, nullptr);
            auto check = [&](const char* xml, int expected) {
                SCOPED_TRACE(xml);
                std::string messages;
                EXPECT_EQ(rng2093_check(rng, xml, &messages), expected) << messages;
                EXPECT_EQ(leptris_rng_error_count(rng), expected ? 0u : 1u) << messages;
                EXPECT_EQ(messages.empty(), expected != 0) << messages;
                EXPECT_EQ(leptris_rng_error(rng) == nullptr, expected != 0);
            };
            if (row.valid) check(row.valid, 1);
            check(row.invalid, 0);
            if (model.choice) {
                // A failed list trial must leave the next alternative clean.
                check("<on>none</on>", 1);
                check("<on unknown='yes'>--</on>", 1);
                check("<on unknown='yes'>none</on>", 0);
            }
            leptris_rng_free(rng);
        }
    }
}

TEST(RngMetanorma, DateChoiceChecksReferencedDatatypeAndLiterals) {
    const char schema[] = SCHEMA(
        "<start><element name='on'><choice><ref name='date'/>"
        "<value>--</value></choice></element></start>"
        "<define name='date'><data type='string'>"
        "<param name='pattern'>[0-9]{4}-[0-9]{2}-[0-9]{2}</param>"
        "</data></define>");
    LeptrisRelaxNG rng = leptris_rng_parse(schema, strlen(schema), nullptr);
    ASSERT_NE(rng, nullptr);
    std::string msgs;
    EXPECT_EQ(rng2093_check(rng, "<on>2024-09-17</on>", &msgs), 1) << msgs;
    EXPECT_EQ(rng2093_check(rng, "<on>--</on>", &msgs), 1) << msgs;
    EXPECT_EQ(rng2093_check(rng, "<on>bad</on>", &msgs), 0);
    EXPECT_NE(msgs.find("character content"), std::string::npos) << msgs;
    leptris_rng_free(rng);
}

TEST(RngMetanorma, ReferencedTextChoiceAllowsAnOptionalValue) {
    const char schema[] = SCHEMA(
        "<start><element name='on'><ref name='answer'/></element></start>"
        "<define name='answer'><choice><optional><value>yes</value></optional>"
        "<value>no</value></choice></define>");
    LeptrisRelaxNG rng = leptris_rng_parse(schema, strlen(schema), nullptr);
    ASSERT_NE(rng, nullptr);
    std::string msgs;
    for (const char* doc : {"<on>yes</on>", "<on/>", "<on>no</on>"}) {
        EXPECT_EQ(rng2093_check(rng, doc, &msgs), 1) << doc << msgs;
        EXPECT_TRUE(msgs.empty()) << msgs;
    }
    EXPECT_EQ(rng2093_check(rng, "<on>maybe</on>", &msgs), 0);
    EXPECT_NE(msgs.find("character content"), std::string::npos) << msgs;
    leptris_rng_free(rng);
}

TEST(RngMetanorma, OptionalTextBranchRequiresItsWholeGroupWhenPresent) {
    const char schema[] = SCHEMA(
        "<start><element name='on'><ref name='answer'/></element></start>"
        "<define name='answer'><choice><optional><attribute name='marked'/>"
        "<value>yes</value></optional><value>no</value></choice></define>");
    LeptrisRelaxNG rng = leptris_rng_parse(schema, strlen(schema), nullptr);
    ASSERT_NE(rng, nullptr);
    std::string msgs;
    for (const char* doc : {"<on/>", "<on marked='1'>yes</on>", "<on>no</on>"})
        EXPECT_EQ(rng2093_check(rng, doc, &msgs), 1) << doc << msgs;
    for (const char* doc : {"<on marked='1'/>", "<on>yes</on>",
                            "<on marked='1'>no</on>"})
        EXPECT_EQ(rng2093_check(rng, doc, &msgs), 0) << doc;
    leptris_rng_free(rng);
}

TEST(RngMetanorma, DateAndUnknownMarkerMustMatchTheSameAlternative) {
    const char* models[] = {
        "<choice><ref name='date'/><group><attribute name='unknown'/>"
        "<value>--</value></group></choice>",
        "<ref name='combined'/>",
        "<ref name='alias'/>",
    };
    for (const char* model : models) {
        SCOPED_TRACE(model);
        std::string schema = "<grammar xmlns='" RNGNS "'>"
            "<start><element name='on'><optional><attribute name='source'/>"
            "</optional>";
        schema += model;
        schema += "</element></start>"
            "<define name='date'><data type='string'>"
            "<param name='pattern'>[0-9]{4}-[0-9]{2}-[0-9]{2}</param>"
            "</data></define>"
            "<define name='alias'><ref name='combined'/></define>"
            "<define name='combined'><ref name='date'/></define>"
            "<define name='combined' combine='choice'>"
            "<attribute name='unknown'/><value>--</value></define></grammar>";
        LeptrisRelaxNG rng = leptris_rng_parse(schema.data(), schema.size(), nullptr);
        ASSERT_NE(rng, nullptr);
        std::string msgs;
        for (const char* doc : {"<on>2024-09-17</on>",
                                "<on source='iso'>2024-09-17</on>",
                                "<on unknown='yes'>--</on>"}) {
            EXPECT_EQ(rng2093_check(rng, doc, &msgs), 1) << doc << msgs;
        }
        for (const char* doc : {"<on unknown='yes'>2024-09-17</on>",
                                "<on>--</on>", "<on unknown='yes'>bad</on>"}) {
            EXPECT_EQ(rng2093_check(rng, doc, &msgs), 0) << doc;
            EXPECT_NE(msgs.find("character content"), std::string::npos) << doc;
        }
        leptris_rng_free(rng);
    }
}

TEST(RngMetanorma, InterleavedExtensionsCanInterruptTheBaseSequence) {
    std::string schema = "<grammar xmlns='" RNGNS "'>"
        "<start><element name='ext'><ref name='base'/></element></start>"
        "<define name='base'><oneOrMore><element name='doctype'><empty/>"
        "</element></oneOrMore>"
        "<element name='flavor'><empty/></element></define>";
    // Enough independent optional branches to exceed the old cursor
    // array and exhaust a search that enumerates orders of empty skips.
    for (int i = 0; i < 70; ++i) {
        schema += "<define name='base' combine='interleave'>"
                  "<optional><element name='field" + std::to_string(i) +
                  "'><empty/></element></optional></define>";
    }
    schema += "</grammar>";
    LeptrisRelaxNG rng = leptris_rng_parse(schema.data(), schema.size(), nullptr);
    ASSERT_NE(rng, nullptr);
    std::string msgs;
    EXPECT_EQ(rng2093_check(rng,
        "<ext><doctype/><field69/><field0/><flavor/></ext>", &msgs), 1) << msgs;
    EXPECT_EQ(rng2093_check(rng,
        "<ext><doctype/><field1/><doctype/><flavor/></ext>", &msgs), 1) << msgs;
    EXPECT_EQ(rng2093_check(rng, "<ext><field1/><flavor/></ext>", &msgs), 0);
    EXPECT_EQ(rng2093_check(rng, "<ext><doctype/><field69/></ext>", &msgs), 0);
    EXPECT_EQ(rng2093_check(rng,
        "<ext><doctype/><flavor/><unknown/></ext>", &msgs), 0);
    leptris_rng_free(rng);
}

TEST(Rng2093InterleaveIntoGroup, AddedBodyGoesBetweenBaseMembers) {
    const char* schema =
        "<grammar xmlns=\"http://relaxng.org/ns/structure/1.0\">"
        "<start><element name=\"root\"><ref name=\"content\"/></element></start>"
        "<define name=\"content\">"
        "<element name=\"a\"><empty/></element>"
        "<element name=\"b\"><empty/></element>"
        "</define>"
        "<define name=\"content\" combine=\"interleave\">"
        "<element name=\"c\"><empty/></element>"
        "</define>"
        "</grammar>";
    LeptrisRelaxNG rng = leptris_rng_parse(schema, strlen(schema), nullptr);
    ASSERT_NE(rng, nullptr);
    struct { const char* doc; int want; } cases[] = {
        {"<root><a/><b/><c/></root>", 1},
        {"<root><c/><a/><b/></root>", 1},
        {"<root><a/><c/><b/></root>", 1},   /* the #2093 regression */
        {"<root><c/><b/><a/></root>", 0},   /* a precedes b */
        {"<root><b/><a/><c/></root>", 0},
        {"<root><a/><b/></root>", 0},       /* c is required */
        {"<root><a/><c/><c/><b/></root>", 0},
    };
    std::string msgs;
    for (auto& c : cases) {
        EXPECT_EQ(rng2093_check(rng, c.doc, &msgs), c.want)
            << c.doc << " — " << msgs;
        if (c.want == 1) EXPECT_EQ(msgs, "") << c.doc;
    }
    EXPECT_EQ(rng2093_check(rng, "<root><c/><b/><a/></root>", &msgs), 0);
    EXPECT_NE(msgs.find("element \"b\""), std::string::npos) << msgs;
    leptris_rng_free(rng);
}

/* ruby#650 shape: Ext = doctype, flavor, ics*  |=  interleave price-code? */
static const char* const k2093Valid[] = {
    "<ext><price-code/><doctype/><flavor/><ics/><ics/></ext>",
    "<ext><doctype/><price-code/><flavor/><ics/><ics/></ext>",
    "<ext><doctype/><flavor/><price-code/><ics/><ics/></ext>",
    "<ext><doctype/><flavor/><ics/><price-code/><ics/></ext>",
    "<ext><doctype/><flavor/><ics/><ics/><price-code/></ext>",
    "<ext><doctype/><flavor/></ext>",
};
static const char* const k2093Invalid[] = {
    "<ext><flavor/><doctype/><price-code/></ext>",
    "<ext><doctype/><price-code/><flavor/><price-code/></ext>",
    "<ext><doctype/><ics/><flavor/></ext>",
};

static void rng2093_shape(LeptrisRelaxNG rng) {
    std::string msgs;
    for (const char* doc : k2093Valid) {
        EXPECT_EQ(rng2093_check(rng, doc, &msgs), 1) << doc << " — " << msgs;
        EXPECT_EQ(msgs, "") << doc;
    }
    for (const char* doc : k2093Invalid)
        EXPECT_EQ(rng2093_check(rng, doc, &msgs), 0) << doc;
}

TEST(Rng2093InterleaveIntoGroup, Ruby650InlineShape) {
    const char* schema =
        "<grammar xmlns=\"http://relaxng.org/ns/structure/1.0\">"
        "<start><element name=\"ext\"><ref name=\"Ext\"/></element></start>"
        "<define name=\"Ext\">"
        "<element name=\"doctype\"><empty/></element>"
        "<element name=\"flavor\"><empty/></element>"
        "<zeroOrMore><element name=\"ics\"><empty/></element></zeroOrMore>"
        "</define>"
        "<define name=\"Ext\" combine=\"interleave\">"
        "<optional><element name=\"price-code\"><empty/></element></optional>"
        "</define>"
        "</grammar>";
    LeptrisRelaxNG rng = leptris_rng_parse(schema, strlen(schema), nullptr);
    ASSERT_NE(rng, nullptr);
    rng2093_shape(rng);
    leptris_rng_free(rng);
}

TEST(Rng2093InterleaveIntoGroup, Ruby650IncludeForm) {
    LeptrisRelaxNG rng = parse_file("i2093-ext.rng");
    ASSERT_NE(rng, nullptr);
    rng2093_shape(rng);
    leptris_rng_free(rng);
}

TEST(Rng2093InterleaveIntoGroup, WindowStopsWhereTheInterleaveEnds) {
    /* An interleave followed by a sibling (or the next pass of a
     * repeat) that matches one of its names: the interleave must
     * leave those children alone. */
    struct { const char* content; const char* doc; int want; } cases[] = {
        {"<oneOrMore><interleave><element name='a'><empty/></element>"
         "<element name='b'><empty/></element></interleave></oneOrMore>",
         "<r><a/><b/><b/><a/></r>", 1},
        {"<oneOrMore><interleave><element name='a'><empty/></element>"
         "<element name='b'><empty/></element></interleave></oneOrMore>",
         "<r><b/><a/><a/><b/><a/><b/></r>", 1},
        {"<interleave><element name='a'><empty/></element>"
         "<element name='b'><empty/></element></interleave>"
         "<element name='a'><empty/></element>",
         "<r><a/><b/><a/></r>", 1},
        /* shuffle needed AND a following sibling of the same name */
        {"<interleave><group><element name='a'><empty/></element>"
         "<element name='b'><empty/></element></group>"
         "<element name='c'><empty/></element></interleave>"
         "<element name='a'><empty/></element>",
         "<r><a/><c/><b/><a/></r>", 1},
        {"<oneOrMore><interleave><group><element name='a'><empty/></element>"
         "<element name='b'><empty/></element></group>"
         "<element name='c'><empty/></element></interleave></oneOrMore>",
         "<r><a/><c/><b/><a/><c/><b/></r>", 1},
        {"<oneOrMore><interleave><group><element name='a'><empty/></element>"
         "<element name='b'><empty/></element></group>"
         "<element name='c'><empty/></element></interleave></oneOrMore>",
         "<r><a/><c/><a/><b/><c/><b/></r>", 0},
    };
    for (auto& c : cases) {
        std::string schema =
            std::string("<grammar xmlns='" RNGNS "'><start>"
                        "<element name='r'>") +
            c.content + "</element></start></grammar>";
        LeptrisRelaxNG rng =
            leptris_rng_parse(schema.c_str(), schema.size(), nullptr);
        ASSERT_NE(rng, nullptr) << c.content;
        std::string msgs;
        EXPECT_EQ(rng2093_check(rng, c.doc, &msgs), c.want)
            << c.content << " / " << c.doc << " — " << msgs;
        leptris_rng_free(rng);
    }
}

static std::string rng2093_repeat(const char* unit, int times) {
    std::string s;
    for (int i = 0; i < times; i++) s += unit;
    return s;
}

TEST(Rng2093InterleaveIntoGroup, RepeatBranchesBeforeASiblingStayInBudget) {
    /* interleave(a*, b*) followed by a sibling never reaches the
     * "complete at n" early exit: unmemoized full enumeration spent
     * its whole 200000-step budget already at 10 pairs and answered
     * only because the search order found the furthest end first.
     * Memoized, 31 pairs take ~200 steps. Kept under 64 children:
     * element_ok reads at most 64 element children. */
    const char* sch = SCHEMA(
        "<start><element name='r'><interleave>"
        "<zeroOrMore><element name='a'><empty/></element></zeroOrMore>"
        "<zeroOrMore><element name='b'><empty/></element></zeroOrMore>"
        "</interleave><element name='c'><empty/></element>"
        "</element></start>");
    LeptrisRelaxNG rng = leptris_rng_parse(sch, strlen(sch), nullptr);
    ASSERT_NE(rng, nullptr);
    std::string msgs;
    for (int pairs : {5, 20, 31}) {
        std::string doc = "<r>" + rng2093_repeat("<a/><b/>", pairs) +
                          "<c/></r>";
        EXPECT_EQ(rng2093_check(rng, doc.c_str(), &msgs), 1)
            << pairs << " pairs — " << msgs;
        doc = "<r>" + rng2093_repeat("<a/><b/>", pairs) + "<c/><a/></r>";
        EXPECT_EQ(rng2093_check(rng, doc.c_str(), &msgs), 0)
            << pairs << " pairs + trailing a";
    }
    leptris_rng_free(rng);
}

TEST(Rng2093InterleaveIntoGroup, DiagnosisKeepsTheGroupBranchTail) {
    /* Invalid for an unrelated reason (a stray element at the end).
     * The diagnosis must name only the stray element: after doctype
     * consumes, the base group's tail (flavor, ics*) survives in the
     * interleave state — dropping it reported the correctly placed
     * flavor as "not allowed here". */
    const char* schema =
        "<grammar xmlns=\"http://relaxng.org/ns/structure/1.0\">"
        "<start><element name=\"ext\"><ref name=\"Ext\"/></element></start>"
        "<define name=\"Ext\">"
        "<element name=\"doctype\"><empty/></element>"
        "<element name=\"flavor\"><empty/></element>"
        "<zeroOrMore><element name=\"ics\"><empty/></element></zeroOrMore>"
        "</define>"
        "<define name=\"Ext\" combine=\"interleave\">"
        "<optional><element name=\"price-code\"><empty/></element></optional>"
        "</define>"
        "</grammar>";
    LeptrisRelaxNG rng = leptris_rng_parse(schema, strlen(schema), nullptr);
    ASSERT_NE(rng, nullptr);
    std::string msgs;
    const char* doc =
        "<ext><doctype/><price-code/><flavor/><ics/><bogus/></ext>";
    EXPECT_EQ(rng2093_check(rng, doc, &msgs), 0);
    EXPECT_NE(msgs.find("\"bogus\""), std::string::npos) << msgs;
    EXPECT_EQ(msgs.find("element \"flavor\" not allowed"), std::string::npos)
        << msgs;
    EXPECT_EQ(msgs.find("element \"ics\" not allowed"), std::string::npos)
        << msgs;
    leptris_rng_free(rng);
}

/* ---- #2117: RelaxNG name-class namespaces ----
 *
 * The grammar-level ns attribute must reach ELEMENT name-classes
 * (RNG 4.1: a name class without its own ns inherits the nearest
 * ancestor grammar's ns; ATTRIBUTE name-classes default to NO
 * namespace). The engine skipped the ns comparison entirely, so
 * ns-less instances matched namespaced schemas: the OpenMath 2.0
 * standard's own namespace-less examples validated as conformant
 * that Jing rejects with exactly one root error (plurimath/
 * openmath#25: 4/1843 corpus rows). */

TEST(Rng2117NameClassNsInheritance, GrammarNsReachesElementNameClass) {
    /* openmath2.rng's shape: <grammar ns="http://om"> + <element
     * name="OMOBJ"> with no ns attribute of its own. */
    const char* schema =
        "<grammar xmlns=\"http://relaxng.org/ns/structure/1.0\""
        " ns=\"http://om\">"
        "<start><element name=\"OMOBJ\">"
        "<optional><attribute name=\"version\"><data type=\"string\"/></attribute></optional>"
        "<element name=\"OMS\">"
        "<attribute name=\"cd\"><data type=\"string\"/></attribute>"
        "<attribute name=\"name\"><data type=\"string\"/></attribute>"
        "</element>"
        "</element></start>"
        "</grammar>";
    LeptrisRelaxNG rng = leptris_rng_parse(schema, strlen(schema), nullptr);
    ASSERT_NE(rng, nullptr);
    struct { const char* doc; int want; const char* why; } cases[] = {
        {"<OMOBJ xmlns=\"http://om\" version=\"2.0\">"
         "<OMS cd=\"a\" name=\"b\"/></OMOBJ>", 1,
         "declared in the grammar's namespace: valid"},
        {"<OMOBJ version=\"2.0\"><OMS cd=\"a\" name=\"b\"/></OMOBJ>", 0,
         "namespace-less OMOBJ is NOT the schema's OMOBJ (Jing: 1 error)"},
        {"<OMOBJ xmlns=\"http://other\"><OMS cd=\"a\" name=\"b\"/></OMOBJ>", 0,
         "a foreign namespace is not the schema's either"},
    };
    for (auto& c : cases) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument d = leptris_parse_string(c.doc, strlen(c.doc), &st);
        ASSERT_NE(d, nullptr) << c.doc;
        std::string msgs;
        EXPECT_EQ(rng2093_check(rng, c.doc, &msgs), c.want)
            << c.why << " — " << msgs;
        leptris_document_free(d);
    }
    leptris_rng_free(rng);
}

TEST(Rng2117NameClassNsInheritance, NsLessRootFailsExactlyOnce) {
    /* The #2117 l2430 shape: a namespace-less document whose CONTENT
     * is also invalid (OMR carries xref where href is required). Jing
     * reports ONE error — the root's name-class failure — and does
     * not descend. The engine reported the two content defects. */
    const char* schema =
        "<grammar xmlns=\"http://relaxng.org/ns/structure/1.0\""
        " ns=\"http://om\">"
        "<start><element name=\"OMOBJ\">"
        "<element name=\"OMA\">"
        "<element name=\"OMS\">"
        "<attribute name=\"cd\"><data type=\"string\"/></attribute>"
        "<attribute name=\"name\"><data type=\"string\"/></attribute>"
        "</element>"
        "<element name=\"OMI\"><text/></element>"
        "<element name=\"OMA\">"
        "<element name=\"OMS\">"
        "<attribute name=\"cd\"><data type=\"string\"/></attribute>"
        "<attribute name=\"name\"><data type=\"string\"/></attribute>"
        "</element>"
        "<element name=\"OMI\"><text/></element>"
        "<element name=\"OMR\">"
        "<attribute name=\"href\"><data type=\"string\"/></attribute>"
        "</element>"
        "</element>"
        "</element>"
        "</element></start>"
        "</grammar>";
    LeptrisRelaxNG rng = leptris_rng_parse(schema, strlen(schema), nullptr);
    ASSERT_NE(rng, nullptr);
    LeptrisStatus st = LEPTRIS_OK;
    const char* doc =
        "<OMOBJ version=\"2.0\">"
        "<OMA><OMS cd=\"arith1\" name=\"divide\"/><OMI>1</OMI>"
        "<OMA><OMS cd=\"arith1\" name=\"plus\"/><OMI>1</OMI>"
        "<OMR xref=\"foo\"/></OMA></OMA></OMOBJ>";
    LeptrisDocument d = leptris_parse_string(doc, strlen(doc), &st);
    ASSERT_NE(d, nullptr);
    std::string msgs;
    EXPECT_EQ(rng2093_check(rng, doc, &msgs), 0) << msgs;
    EXPECT_EQ(leptris_rng_error_count(rng), 1u)
        << "the root namespace failure short-circuits — got: " << msgs;
    leptris_document_free(d);
    /* The same document declared in the schema's namespace surfaces
     * the real content defect, once. */
    const char* ns_doc =
        "<OMOBJ xmlns=\"http://om\" version=\"2.0\">"
        "<OMA><OMS cd=\"arith1\" name=\"divide\"/><OMI>1</OMI>"
        "<OMA><OMS cd=\"arith1\" name=\"plus\"/><OMI>1</OMI>"
        "<OMR xref=\"foo\"/></OMA></OMA></OMOBJ>";
    d = leptris_parse_string(ns_doc, strlen(ns_doc), &st);
    ASSERT_NE(d, nullptr);
    msgs.clear();
    EXPECT_EQ(rng2093_check(rng, ns_doc, &msgs), 0) << msgs;
    leptris_document_free(d);
    leptris_rng_free(rng);
}

TEST(Rng2117NameClassNsInheritance, NoGrammarNsMatchesOnlyNsLess) {
    /* Strictness in the other direction: a grammar without any ns
     * (name-class namespace = none) matches only namespace-less
     * elements. The engine used to match ANY namespace. */
    const char* schema =
        "<grammar xmlns=\"http://relaxng.org/ns/structure/1.0\">"
        "<start><element name=\"r\">"
        "<element name=\"s\"><empty/></element>"
        "</element></start>"
        "</grammar>";
    LeptrisRelaxNG rng = leptris_rng_parse(schema, strlen(schema), nullptr);
    ASSERT_NE(rng, nullptr);
    struct { const char* doc; int want; const char* why; } cases[] = {
        {"<r><s/></r>", 1, "both sides namespace-less"},
        {"<r xmlns=\"q\"><s/></r>", 0, "root in a namespace cannot match"},
        {"<r><s xmlns=\"q\"/></r>", 0, "child in a namespace cannot match"},
    };
    for (auto& c : cases) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument d = leptris_parse_string(c.doc, strlen(c.doc), &st);
        ASSERT_NE(d, nullptr) << c.doc;
        std::string msgs;
        EXPECT_EQ(rng2093_check(rng, c.doc, &msgs), c.want)
            << c.why << " — " << msgs;
        leptris_document_free(d);
    }
    leptris_rng_free(rng);
}

TEST(Rng2117NameClassNsInheritance, AttributeNameClassKeepsNoNsDefault) {
    /* Attribute name-classes do NOT inherit the grammar ns (Jing's
     * reading — OpenMath's unprefixed cd/name attributes validate).
     * A PREFIXED attribute in the schema's namespace must NOT match
     * a plain name class. */
    const char* schema =
        "<grammar xmlns=\"http://relaxng.org/ns/structure/1.0\""
        " ns=\"http://om\">"
        "<start><element name=\"OMS\">"
        "<attribute name=\"cd\"><data type=\"string\"/></attribute>"
        "</element></start>"
        "</grammar>";
    LeptrisRelaxNG rng = leptris_rng_parse(schema, strlen(schema), nullptr);
    ASSERT_NE(rng, nullptr);
    struct { const char* doc; int want; const char* why; } cases[] = {
        {"<OMS xmlns=\"http://om\" cd=\"a\"/>", 1,
         "unprefixed attribute (no namespace) matches the plain class"},
        {"<OMS xmlns=\"http://om\" xmlns:cd=\"http://om\" cd:cd=\"a\"/>", 0,
         "a prefixed attribute is in a namespace and cannot match"},
    };
    for (auto& c : cases) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument d = leptris_parse_string(c.doc, strlen(c.doc), &st);
        ASSERT_NE(d, nullptr) << c.doc;
        std::string msgs;
        EXPECT_EQ(rng2093_check(rng, c.doc, &msgs), c.want)
            << c.why << " — " << msgs;
        leptris_document_free(d);
    }
    leptris_rng_free(rng);
}

/* ---- #2133: <include> is a lexical splice - ns inheritance flows ----
 *
 * RNG 6.1 replaces <include> with the referenced grammar's CONTENT,
 * so the included name classes' closest-ancestor grammar is the
 * INCLUDING grammar: a name class without its own ns (and without
 * the included grammar's own ns attribute) inherits the INCLUDING
 * grammar's ns. The engine parsed each included grammar with an
 * independent default_ns, and the #2122 strict no-namespace default
 * made ns-less included fragments unable to match namespaced
 * documents: metanorma's standoc-compile.rng (a top grammar with
 * ns + two ns-less includes, the second combining defines from the
 * first) rejected even the root element with the self-contradictory
 * `element "metanorma" not allowed anywhere; expected element
 * "metanorma"`. */

TEST(RngIncludeNs, IncludedGrammarInheritsIncludingNs) {
    const char* frag_path = "leptris_rng_ns_frag.rng";
    const char* main_path = "leptris_rng_ns_main.rng";
    /* The fragment: ns-less grammar, defines the element. */
    const char frag_xml[] =
        "<grammar xmlns='http://relaxng.org/ns/structure/1.0'>"
        "<define name='entry'><element name='e'><empty/></element>"
        "</define></grammar>";
    /* The top: ns='http://x', includes the fragment, the start
     * references the FRAGMENT's define. */
    const char main_xml[] =
        "<grammar xmlns='http://relaxng.org/ns/structure/1.0'"
        " ns='http://x'>"
        "<include href='leptris_rng_ns_frag.rng'/>"
        "<start><ref name='entry'/></start></grammar>";
    FILE* f = fopen(frag_path, "wb");
    ASSERT_NE(f, nullptr);
    fwrite(frag_xml, 1, sizeof(frag_xml) - 1, f);
    fclose(f);
    f = fopen(main_path, "wb");
    ASSERT_NE(f, nullptr);
    fwrite(main_xml, 1, sizeof(main_xml) - 1, f);
    fclose(f);

    LeptrisStatus st = LEPTRIS_OK;
    LeptrisRelaxNG rng = leptris_rng_parse_file(main_path, &st);
    ASSERT_NE(rng, nullptr) << leptris_status_string(st);
    /* The namespaced document validates: the included define
     * inherited http://x. */
    const char good[] = "<e xmlns='http://x'/>";
    LeptrisDocument d = leptris_parse_string(good, strlen(good), &st);
    ASSERT_NE(d, nullptr);
    std::string msgs;
    EXPECT_EQ(rng2093_check(rng, good, &msgs), 1) << msgs;
    leptris_document_free(d);
    /* The no-namespace document no longer matches (strict). */
    const char bad[] = "<e/>";
    d = leptris_parse_string(bad, strlen(bad), &st);
    ASSERT_NE(d, nullptr);
    msgs.clear();
    EXPECT_EQ(rng2093_check(rng, bad, &msgs), 0) << msgs;
    leptris_document_free(d);
    leptris_rng_free(rng);
    remove(frag_path);
    remove(main_path);
}

TEST(RngIncludeNs, IncludedOwnNsKeepsPrecedence) {
    /* An included grammar that DECLARES its own ns governs its own
     * name classes - the including grammar's ns does not leak in. */
    const char* frag_path = "leptris_rng_ns_own_frag.rng";
    const char* main_path = "leptris_rng_ns_own_main.rng";
    const char frag_xml[] =
        "<grammar xmlns='http://relaxng.org/ns/structure/1.0'"
        " ns='http://y'>"
        "<define name='entry'><element name='e'><empty/></element>"
        "</define></grammar>";
    const char main_xml[] =
        "<grammar xmlns='http://relaxng.org/ns/structure/1.0'"
        " ns='http://x'>"
        "<include href='leptris_rng_ns_own_frag.rng'/>"
        "<start><ref name='entry'/></start></grammar>";
    FILE* f = fopen(frag_path, "wb");
    ASSERT_NE(f, nullptr);
    fwrite(frag_xml, 1, sizeof(frag_xml) - 1, f);
    fclose(f);
    f = fopen(main_path, "wb");
    ASSERT_NE(f, nullptr);
    fwrite(main_xml, 1, sizeof(main_xml) - 1, f);
    fclose(f);

    LeptrisStatus st = LEPTRIS_OK;
    LeptrisRelaxNG rng = leptris_rng_parse_file(main_path, &st);
    ASSERT_NE(rng, nullptr) << leptris_status_string(st);
    const char y_doc[] = "<e xmlns='http://y'/>";
    LeptrisDocument d = leptris_parse_string(y_doc, strlen(y_doc), &st);
    ASSERT_NE(d, nullptr);
    std::string msgs;
    EXPECT_EQ(rng2093_check(rng, y_doc, &msgs), 1) << msgs;
    leptris_document_free(d);
    const char x_doc[] = "<e xmlns='http://x'/>";
    d = leptris_parse_string(x_doc, strlen(x_doc), &st);
    ASSERT_NE(d, nullptr);
    msgs.clear();
    EXPECT_EQ(rng2093_check(rng, x_doc, &msgs), 0) << msgs;
    leptris_document_free(d);
    leptris_rng_free(rng);
    remove(frag_path);
    remove(main_path);
}

TEST(RngIncludeNs, CombineAcrossIncludesInheritsNs) {
    /* The #2133 core shape: the top composes TWO includes; the
     * second's define combines (choice) against the first's define
     * name; the start references that combined name. Both fragments
     * are ns-less; the top carries the ns. */
    const char* a_path = "leptris_rng_ns_comb_a.rng";
    const char* b_path = "leptris_rng_ns_comb_b.rng";
    const char* main_path = "leptris_rng_ns_comb_main.rng";
    const char a_xml[] =
        "<grammar xmlns='http://relaxng.org/ns/structure/1.0'>"
        "<define name='meta'><element name='metanorma'><empty/></element>"
        "</define></grammar>";
    const char b_xml[] =
        "<grammar xmlns='http://relaxng.org/ns/structure/1.0'>"
        "<define name='meta' combine='choice'>"
        "<element name='other'><empty/></element></define></grammar>";
    const char main_xml[] =
        "<grammar xmlns='http://relaxng.org/ns/structure/1.0'"
        " ns='http://x'>"
        "<include href='leptris_rng_ns_comb_a.rng'/>"
        "<include href='leptris_rng_ns_comb_b.rng'/>"
        "<start><ref name='meta'/></start></grammar>";
    FILE* f = fopen(a_path, "wb");
    ASSERT_NE(f, nullptr);
    fwrite(a_xml, 1, sizeof(a_xml) - 1, f);
    fclose(f);
    f = fopen(b_path, "wb");
    ASSERT_NE(f, nullptr);
    fwrite(b_xml, 1, sizeof(b_xml) - 1, f);
    fclose(f);
    f = fopen(main_path, "wb");
    ASSERT_NE(f, nullptr);
    fwrite(main_xml, 1, sizeof(main_xml) - 1, f);
    fclose(f);

    LeptrisStatus st = LEPTRIS_OK;
    LeptrisRelaxNG rng = leptris_rng_parse_file(main_path, &st);
    ASSERT_NE(rng, nullptr) << leptris_status_string(st);
    const char doc1[] = "<metanorma xmlns='http://x'/>";
    LeptrisDocument d = leptris_parse_string(doc1, strlen(doc1), &st);
    ASSERT_NE(d, nullptr);
    std::string msgs;
    EXPECT_EQ(rng2093_check(rng, doc1, &msgs), 1) << msgs;
    leptris_document_free(d);
    const char doc2[] = "<other xmlns='http://x'/>";
    d = leptris_parse_string(doc2, strlen(doc2), &st);
    ASSERT_NE(d, nullptr);
    msgs.clear();
    EXPECT_EQ(rng2093_check(rng, doc2, &msgs), 1) << msgs;
    leptris_document_free(d);
    leptris_rng_free(rng);
    remove(a_path);
    remove(b_path);
    remove(main_path);
}

/* ---- 2027 RELAX NG conformance gaps (leptris#2634) --------- */

TEST(Rng2027Conformance, WhitespaceCollapseForDataTokenAndValue) {
    EXPECT_EQ(validates(
        "<start><element name='test'><data type='token'>"
        "<param name='pattern'>[a-z]+</param></data></element></start>",
        "<test> ooo </test>"), 1);
    EXPECT_EQ(validates(
        "<start><element name='card'><attribute name='preferredFormat'>"
        "<choice><value>html</value><value>text</value></choice>"
        "</attribute><empty/></element></start>",
        "<card preferredFormat='  html  '/>"), 1);
    EXPECT_EQ(validates(
        "<start><element name='card'><element name='preferredFormat'>"
        "<choice><value>html</value><value>text</value></choice>"
        "</element></element></start>",
        "<card><preferredFormat>  html  </preferredFormat></card>"), 1);
}

TEST(Rng2027Conformance, ListAttributeAndRepeatedGroupValidation) {
    const char* attr_list =
        "<start><element name='number'><attribute name='val'><list>"
        "<oneOrMore><choice><value>1</value><value>2</value>"
        "<value>3</value></choice></oneOrMore></list></attribute>"
        "<text/></element></start>";
    EXPECT_EQ(validates(attr_list, "<number val='a 1 b 2 c 3'/>"), 0);
    EXPECT_EQ(validates(attr_list, "<number val='1 a 2 b 3 c'/>"), 0);
    EXPECT_EQ(validates(attr_list, "<number val='1 2 3'/>"), 1);
    const char* pair_list =
        "<start><element name='path'><list><oneOrMore>"
        "<data type='double'/><data type='double'/>"
        "</oneOrMore></list></element></start>";
    EXPECT_EQ(validates(pair_list, "<path>1.2 3.4 5.6</path>"), 0);
    EXPECT_EQ(validates(pair_list, "<path>1.2 3.4 5 6 7 8</path>"), 1);
}

TEST(Rng2027Conformance, ExternalRefBarePatternRoot) {
    const char* pat = "leptris_rng_ext_pattern.rng";
    const char* main = "leptris_rng_ext_main.rng";
    const char pat_xml[] =
        "<group xmlns='http://relaxng.org/ns/structure/1.0'>"
        "<element name='a'><text/></element>"
        "<element name='b'><text/></element></group>";
    const char main_xml[] =
        "<element name='data' xmlns='http://relaxng.org/ns/structure/1.0'>"
        "<choice><externalRef href='leptris_rng_ext_pattern.rng'/>"
        "</choice></element>";
    FILE* f = fopen(pat, "wb"); ASSERT_NE(f, nullptr);
    fwrite(pat_xml, 1, sizeof(pat_xml) - 1, f); fclose(f);
    f = fopen(main, "wb"); ASSERT_NE(f, nullptr);
    fwrite(main_xml, 1, sizeof(main_xml) - 1, f); fclose(f);
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisRelaxNG rng = leptris_rng_parse_file(main, &st);
    ASSERT_NE(rng, nullptr) << leptris_last_error();
    const char good[] = "<data><a>x</a><b>y</b></data>";
    const char bad[] = "<data><a>x</a></data>";
    LeptrisDocument d = leptris_parse_string(good, strlen(good), &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_rng_validate(rng, d), 1);
    leptris_document_free(d);
    d = leptris_parse_string(bad, strlen(bad), &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_rng_validate(rng, d), 0);
    leptris_document_free(d);
    leptris_rng_free(rng);
    remove(pat); remove(main);
}

TEST(Rng2027Conformance, NestedGrammarWithParentRefAndInclude) {
    const char* table = "leptris_rng_nested_table.rng";
    const char* main = "leptris_rng_nested_main.rng";
    const char table_xml[] =
        "<grammar xmlns='http://relaxng.org/ns/structure/1.0'>"
        "<define name='cell.content'><notAllowed/></define>"
        "<start><element name='table'><oneOrMore><element name='tr'>"
        "<oneOrMore><element name='td'><ref name='cell.content'/></element>"
        "</oneOrMore></element></oneOrMore></element></start></grammar>";
    const char main_xml[] =
        "<grammar xmlns='http://relaxng.org/ns/structure/1.0'>"
        "<start><element name='doc'><zeroOrMore><choice>"
        "<element name='p'><ref name='inline'/></element>"
        "<grammar><include href='leptris_rng_nested_table.rng'>"
        "<define name='cell.content'><parentRef name='inline'/></define>"
        "</include></grammar>"
        "</choice></zeroOrMore></element></start>"
        "<define name='inline'><zeroOrMore><choice><text/>"
        "<element name='em'><ref name='inline'/></element></choice>"
        "</zeroOrMore></define></grammar>";
    FILE* f = fopen(table, "wb"); ASSERT_NE(f, nullptr);
    fwrite(table_xml, 1, sizeof(table_xml) - 1, f); fclose(f);
    f = fopen(main, "wb"); ASSERT_NE(f, nullptr);
    fwrite(main_xml, 1, sizeof(main_xml) - 1, f); fclose(f);
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisRelaxNG rng = leptris_rng_parse_file(main, &st);
    ASSERT_NE(rng, nullptr) << leptris_last_error();
    const char good[] =
        "<doc><p>hi</p><table><tr><td><em>x</em></td></tr></table></doc>";
    const char bad[] = "<doc><table><tr/></table></doc>";
    LeptrisDocument d = leptris_parse_string(good, strlen(good), &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_rng_validate(rng, d), 1);
    leptris_document_free(d);
    d = leptris_parse_string(bad, strlen(bad), &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_rng_validate(rng, d), 0);
    leptris_document_free(d);
    leptris_rng_free(rng);
    remove(table); remove(main);
}

TEST(Rng2027Conformance, IncludeOverrideDivAndStartCombine) {
    const char* inc = "leptris_rng_div_inc.rng";
    const char* main = "leptris_rng_div_main.rng";
    const char inc_xml[] =
        "<grammar xmlns='http://relaxng.org/ns/structure/1.0'>"
        "<start><notAllowed/></start></grammar>";
    const char main_xml[] =
        "<grammar xmlns='http://relaxng.org/ns/structure/1.0'>"
        "<include href='leptris_rng_div_inc.rng'><div>"
        "<start><element name='root'><empty/></element></start>"
        "</div></include></grammar>";
    FILE* f = fopen(inc, "wb"); ASSERT_NE(f, nullptr);
    fwrite(inc_xml, 1, sizeof(inc_xml) - 1, f); fclose(f);
    f = fopen(main, "wb"); ASSERT_NE(f, nullptr);
    fwrite(main_xml, 1, sizeof(main_xml) - 1, f); fclose(f);
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisRelaxNG rng = leptris_rng_parse_file(main, &st);
    ASSERT_NE(rng, nullptr) << leptris_last_error();
    const char doc[] = "<root/>";
    LeptrisDocument d = leptris_parse_string(doc, strlen(doc), &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_rng_validate(rng, d), 1);
    leptris_document_free(d);
    leptris_rng_free(rng);
    remove(inc); remove(main);
}

TEST(Rng2027Conformance, SchemaValidityErrorsRejected) {
    EXPECT_EQ(validates(
        "<start><element name='x'/></start>", "<x/>"), -1);
    EXPECT_EQ(validates(
        "<start><element name='bad'><data type='string'/>"
        "<element name='note'><text/></element></element></start>",
        "<bad><note/></bad>"), -1);
    EXPECT_EQ(validates(
        "<start><element name='example'><zeroOrMore><attribute>"
        "<anyName/></attribute></zeroOrMore>"
        "<optional><attribute name='xml:space'><choice>"
        "<value>default</value><value>preserve</value></choice>"
        "</attribute></optional></element></start>",
        "<example/>"), -1);
    EXPECT_EQ(validates(
        "<start><ref name='inline'/></start>"
        "<define name='inline'><choice><text/>"
        "<element name='b'><ref name='inline'/></element></choice>"
        "<optional><ref name='inline'/></optional></define>",
        "<b/>"), -1);
}

TEST(Rng2027Conformance, InterleaveRefSequenceBranchPauses) {
    EXPECT_EQ(validates(
        "<start><element name='disk'>"
        "<attribute name='type'><value>file</value></attribute>"
        "<interleave>"
        "<optional><element name='source'><attribute name='file'/>"
        "<empty/></element></optional>"
        "<ref name='spec'/></interleave></element></start>"
        "<define name='spec'>"
        "<optional><element name='driver'><empty/></element></optional>"
        "<element name='target'><empty/></element></define>",
        "<disk type='file'><driver/><source file='x'/><target/></disk>"), 1);
    EXPECT_EQ(validates(
        "<start><element name='disk'>"
        "<attribute name='type'><value>file</value></attribute>"
        "<interleave>"
        "<optional><element name='source'><attribute name='file'/>"
        "<empty/></element></optional>"
        "<ref name='spec'/></interleave></element></start>"
        "<define name='spec'>"
        "<optional><element name='driver'><empty/></element></optional>"
        "<element name='target'><empty/></element></define>",
        "<disk type='file'><driver/><target/></disk>"), 1);
}
