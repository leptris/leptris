// test/xsd/test_xsd_compile.cpp — #1075 slice 1: the compilation
// surface. The corpus gate (Libxml2Corpus) walks every vendored
// libxml2 test/schemas fixture through leptris_xsd_compile: no
// crashes, clean statuses, and a compile-success floor pinned from
// the first run — regressions drop the count, later slices raise
// it (the red-list records why each remaining red is red).
#include <gtest/gtest.h>

#include <cstdio>
#include <fstream>
#include <cstring>
#include <string>
#include <algorithm>
#include <vector>

#include "leptris.h"

#ifdef _WIN32
#include <windows.h>
static std::vector<std::string> list_dir(const std::string& path) {
    std::vector<std::string> out;
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((path + "\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return out;
    do {
        out.push_back(fd.cFileName);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    return out;
}
#else
#include <dirent.h>
static std::vector<std::string> list_dir(const std::string& path) {
    std::vector<std::string> out;
    DIR* d = opendir(path.c_str());
    if (!d) return out;
    while (struct dirent* e = readdir(d)) out.push_back(e->d_name);
    closedir(d);
    return out;
}
#endif

namespace {

std::string slurp(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) return {};
    std::string out;
    char buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) out.append(buf, n);
    fclose(f);
    return out;
}

std::vector<std::string> fixture_dir(const char* sub) {
#ifndef LEPTRIS_XSD_CASES_DIR
#define LEPTRIS_XSD_CASES_DIR "libxml2-cases"
#endif
    const char* root = LEPTRIS_XSD_CASES_DIR;
    std::string path = std::string(root) + "/" + sub;
    std::vector<std::string> out;
    for (const std::string& name : list_dir(path))
        if (std::strstr(name.c_str(), ".xsd"))
            out.push_back(path + "/" + name);
    std::sort(out.begin(), out.end());
    return out;
}

TEST(XsdCompile, MinimalSchemaCountsDeclarations) {
    const char* xsd =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:element name=\"a\"/>"
        "<xs:complexType name=\"t\"/>"
        "<xs:simpleType name=\"s\"/>"
        "</xs:schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(xsd, strlen(xsd), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    EXPECT_EQ(st, LEPTRIS_OK);
    EXPECT_EQ(leptris_xsd_declaration_count(s), 3u);
    EXPECT_EQ(leptris_xsd_error(s), nullptr);
    leptris_xsd_free(s);
}

TEST(XsdCompile, DefaultNamespaceSpellingBinds) {
    const char* xsd =
        "<schema xmlns=\"http://www.w3.org/2001/XMLSchema\">"
        "<element name=\"a\"/>"
        "</schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(xsd, strlen(xsd), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    EXPECT_EQ(st, LEPTRIS_OK);
    EXPECT_EQ(leptris_xsd_declaration_count(s), 1u);
    leptris_xsd_free(s);
}

TEST(XsdCompile, NonSchemaRootCarriesTheError) {
    const char* not_schema = "<r><a/></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s =
        leptris_xsd_compile(not_schema, strlen(not_schema), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);
    EXPECT_NE(leptris_xsd_error(s), nullptr);
    leptris_xsd_free(s);
}

TEST(XsdCompile, MalformedTextIsACleanParseError) {
    const char* broken = "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\"";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(broken, strlen(broken), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);
    leptris_xsd_free(s);
}

TEST(XsdCompile, NullTolerant) {
    LeptrisStatus st = LEPTRIS_OK;
    EXPECT_EQ(leptris_xsd_compile(NULL, 0, &st), (LeptrisXsdSchema)0);
    EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);
    EXPECT_EQ(leptris_xsd_declaration_count(NULL), 0u);
    leptris_xsd_free(NULL);
    EXPECT_EQ(leptris_xsd_error(NULL), nullptr);
}

// The differential gate: every vendored fixture compiles or fails
// CLEANLY; the success floor is pinned from the first measured run
// (slice 1). Raising it is progress; lowering it is a regression.
TEST(Libxml2Corpus, EveryFixtureCompilesOrFailsCleanly) {
    size_t ok = 0, failed = 0;
    for (const std::string& path : fixture_dir(".")) {
        LeptrisStatus st = (LeptrisStatus)0;
        /* compile_file: xs:include/xs:import schemaLocations
         * resolve against the fixture's own directory */
        LeptrisXsdSchema s = leptris_xsd_compile_file(path.c_str(), &st);
        ASSERT_NE(s, (LeptrisXsdSchema)0) << path;
        if (st == LEPTRIS_OK)
            ok++;
        else
            failed++;
        leptris_xsd_free(s);
    }
    EXPECT_GE(ok + failed, 160u) << "fixture set shrank";
    // Compile floor: was 163/163 when compile was unconditional —
    // the structure checks (#1691) now legitimately reject the
    // schema-error fixtures (slices 1-3: src-attribute/src-element
    // clauses, occurrence ordering, include-tns, xsi/xmlns
    // reservations). The floor is the CROSS-PLATFORM minimum:
    // Linux (case-sensitive fs) resolves 4 more fixtures'
    // schemaLocations than macOS (delta tracked in #1691). The
    // differential expectations live in XsdConformance
    // (MANIFEST.tsv). Monotonic.
    RecordProperty("ok", std::to_string(ok));
    RecordProperty("failed", std::to_string(failed));
    // 150 -> 147 (slice 4: transitive include-tns, content-type
    // mismatch, attribute-wildcard restriction) -> 142 (slice 5:
    // ref QNames must resolve) -> 139 (slice 6: UPA —
    // non-deterministic content models rejected) -> 136 (the
    // src-attribute declaration clauses: use=required+default,
    // @ref with type/form/inline-child, @type with inline child)
    // -> 135 (an xs:-prefixed type reference must resolve:
    // length3's xs:non-positive-integer is a 1999-draft name)
    // -> 132 (#2185: the three oracle-invalid derivation-ok
    // fixtures — derivation-ok-extension-err_0 (duplicate
    // attribute use), derivation-ok-restriction-2-1-1_0 and
    // restriction-attr1_0 (weakened base uses) — now fail
    // compile).
    // -> 131 (#2184: the substitution-group compile constraints —
    // the oracle-invalid oss-fuzz-51295_0 fixture carries a circular
    // substitution-group graph (structures 3.3.6.1.5) and now fails
    // compile; its manifest rows expect schema-error).
    EXPECT_GE(ok, 131u) << "compile-success floor regressed";
}

}  // namespace

// leptris#1644: a dense include/import DAG must capture each schema
// unit exactly once. Without a visited set, every path through the
// DAG re-parses and re-captures the whole subtree (the dml-main
// blowup: multi-GB / minutes at include_depth 16). Unique captures
// here: 6 element declarations + 8 include markers = 14;
// path-enumerated capture reports 21 (a2/b2 twice, s four times).
TEST(XsdCompile, ImportDagCapturesEachUnitOnce) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile_file(
        LEPTRIS_XSD_CASES_DIR "/import_dag/w.xsd", &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0) << "status " << (int)st;
    EXPECT_EQ(leptris_xsd_declaration_count(s), 14u);
    leptris_xsd_free(s);
}

// leptris-ruby#440/#439: the merged-import schema is FLAT, so
// same-name declarations from different namespaces collide. Every
// lookup must key by (declaring targetNamespace, name) — a
// resolving namespace in hand forbids a foreign-namespace fallback
// (wml's CT_TcPr vs dml's, dml's global tcPr element hijacking
// wml's local particle, r:id resolved through the import).
TEST(XsdCompile, SameNameTypesAcrossImportsResolveByNamespace) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile_file(
        LEPTRIS_XSD_CASES_DIR "/ns_collision/w.xsd", &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0) << "status " << (int)st;
    const char doc[] =
        "<w:r xmlns:w=\"urn:w\"><w:tcPr/></w:r>";
    LeptrisDocument d = leptris_parse_string(doc, strlen(doc), &st);
    ASSERT_NE(d, nullptr);
    // w's CT_T carries tcPr; d's same-name CT_T carries dOnly1/2 —
    // a cross-namespace mis-resolution rejects this document.
    EXPECT_EQ(leptris_xsd_validate(s, d), 1);
    leptris_document_free(d);
    // The d-namespace element resolves against d's model.
    const char ddoc[] = "<d:r xmlns:d=\"urn:d\"><d:dOnly1/></d:r>";
    LeptrisDocument dd = leptris_parse_string(ddoc, strlen(ddoc), &st);
    ASSERT_NE(dd, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, dd), 1);
    leptris_document_free(dd);
    leptris_xsd_free(s);
}

TEST(XsdCompile, QualifiedAttrFromImportedNamespaceValidates) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile_file(
        LEPTRIS_XSD_CASES_DIR "/ns_import_attrs/w.xsd", &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0) << "status " << (int)st;
    // r:id resolved through the import; kind required by w's own
    // attribute row.
    const char doc[] =
        "<w:ref xmlns:w=\"urn:w\" xmlns:r=\"urn:r\""
        " r:id=\"rId6\" kind=\"even\"/>";
    LeptrisDocument d = leptris_parse_string(doc, strlen(doc), &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, d), 1);
    leptris_document_free(d);
    // Negative control: an undeclared qualified attribute still
    // fails strict.
    const char bad[] =
        "<w:ref xmlns:w=\"urn:w\" xmlns:r=\"urn:r\""
        " r:undeclared=\"x\" kind=\"even\"/>";
    LeptrisDocument b = leptris_parse_string(bad, strlen(bad), &st);
    ASSERT_NE(b, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, b), 0);
    leptris_document_free(b);
    leptris_xsd_free(s);
}

// leptris-ruby#440 shape A: the whole chain-compile face — a
// subfile's own schemaLocations resolve against ITS directory
// (sub/wrap.xsd reaching ../lib/base.xsd, and base.xsd's same-dir
// more.xsd), and extension bases defined AFTER their derived types
// (forward references) fold after the whole schema merges. The
// visited memo (#1644) removed the accidental double capture that
// masked both, truncating every model through a forward-ref chain
// (tcPr tcW shape).
TEST(XsdCompile, ForwardRefExtensionFoldsAndSubDirsResolve) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile_file(
        LEPTRIS_XSD_CASES_DIR "/fwd_ref_ext/root.xsd", &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0) << "status " << (int)st;
    // Model = base chain fromBase <- fromInner <- ownOuter: base
    // content first, derived content after, at every hop.
    const char doc[] =
        "<a:app xmlns:a=\"urn:a\"><outer><fromBase/>"
        "<fromInner/><ownOuter/></outer></a:app>";
    LeptrisDocument d = leptris_parse_string(doc, strlen(doc), &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, d), 1);
    leptris_document_free(d);
    // Strictness survives: an undeclared child still fails.
    const char bad[] =
        "<a:app xmlns:a=\"urn:a\"><outer><fromBase/>"
        "<bogus/></outer></a:app>";
    LeptrisDocument b = leptris_parse_string(bad, strlen(bad), &st);
    ASSERT_NE(b, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, b), 0);
    leptris_document_free(b);
    leptris_xsd_free(s);
}

// leptris-ruby#440 shape B: attribute type names resolve in the
// DECLARING unit's namespace first — imported namespaces carry
// same-name simpleTypes with different value spaces (the wml
// ST_Jc / shared-math ST_Jc shape: only the math variant lists
// centerGroup).
TEST(XsdValidate, AttrTypeResolvesInDeclaringNamespace) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile_file(
        LEPTRIS_XSD_CASES_DIR "/ns_simple_collision/w.xsd", &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0) << "status " << (int)st;
    // m's ST_Jc lists centerGroup — the (urn:m, ST_Jc) entry must
    // serve m's attribute row, not w's same-name type.
    const char mdoc[] =
        "<m:mDef xmlns:m=\"urn:m\" m:val=\"centerGroup\"/>";
    LeptrisDocument m = leptris_parse_string(mdoc, strlen(mdoc), &st);
    ASSERT_NE(m, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, m), 1);
    leptris_document_free(m);
    // w's ST_Jc does NOT list centerGroup — ns-keying must not
    // become a free-for-all.
    const char wbad[] =
        "<w:wDef xmlns:w=\"urn:w\" w:val=\"centerGroup\"/>";
    LeptrisDocument wb =
        leptris_parse_string(wbad, strlen(wbad), &st);
    ASSERT_NE(wb, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, wb), 0);
    leptris_document_free(wb);
    // ...while w's own value space stays valid.
    const char wok[] =
        "<w:wDef xmlns:w=\"urn:w\" w:val=\"a\"/>";
    LeptrisDocument wo = leptris_parse_string(wok, strlen(wok), &st);
    ASSERT_NE(wo, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, wo), 1);
    leptris_document_free(wo);
    leptris_xsd_free(s);
}

// leptris-ruby#440 (follow-up): a type reference on an instance
// element resolves in the namespace the REFERENCE declares, not
// the element's own — OOXML types every wp:/pic: particle with
// a:-prefixed main-namespace types (wp:extent ->
// a:CT_PositiveSize2D), and the strict (ns, name) lookup answered
// "type not found in the schema" for all six drawing particles.
// The reference ladder (element ns -> unstamped -> name-only)
// keeps #1665's priority: the element's own namespace still wins.
TEST(XsdValidate, CrossNamespaceTypeRefsResolve) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile_file(
        LEPTRIS_XSD_CASES_DIR "/xns_type_refs/root.xsd", &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0) << "status " << (int)st;
    const char doc[] =
        "<d:doc xmlns:d=\"urn:doc\" xmlns:x=\"urn:wp\">"
        "<x:inline><x:extent cx=\"990600\" cy=\"792480\"/>"
        "<x:docPr id=\"1\" name=\"pic\"/>"
        "<x:spPr/></x:inline></d:doc>";
    LeptrisDocument d = leptris_parse_string(doc, strlen(doc), &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, d), 1);
    leptris_document_free(d);
    // Strictness survives: a bad lexical still fails through the
    // foreign-namespace type.
    const char bad[] =
        "<d:doc xmlns:d=\"urn:doc\" xmlns:x=\"urn:wp\">"
        "<x:inline><x:extent cx=\"nope\" cy=\"792480\"/>"
        "<x:docPr id=\"1\" name=\"pic\"/></x:inline></d:doc>";
    LeptrisDocument b = leptris_parse_string(bad, strlen(bad), &st);
    ASSERT_NE(b, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, b), 0);
    leptris_document_free(b);
    leptris_xsd_free(s);
}

// leptris-ruby#434: the length family counts OCTETS for binary
// bases (XML Schema Part 2: hexBinary/base64Binary length is in
// bytes) — the wml ST_LongHexNumber shape (hexBinary + length 4)
// rejected every canonical 8-digit rsid.
TEST(XsdDatatypes, LengthFacetCountsOctetsForHexBinary) {
    const char xsd[] =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:simpleType name=\"ST_LongHexNumber\">"
        "<xs:restriction base=\"xs:hexBinary\">"
        "<xs:length value=\"4\"/></xs:restriction>"
        "</xs:simpleType>"
        "<xs:simpleType name=\"ST_Range\">"
        "<xs:restriction base=\"xs:hexBinary\">"
        "<xs:minLength value=\"1\"/><xs:maxLength value=\"4\"/>"
        "</xs:restriction>"
        "</xs:simpleType></xs:schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(xsd, strlen(xsd), &st);
    ASSERT_EQ(st, LEPTRIS_OK);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    // 8 hex digits = 4 octets
    EXPECT_EQ(leptris_xsd_simple_valid(s, "ST_LongHexNumber", "00A1B2C3"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "ST_LongHexNumber", "00A1B2C3FF"), 0);
    // 4 hex digits = 2 octets
    EXPECT_EQ(leptris_xsd_simple_valid(s, "ST_LongHexNumber", "00A1"), 0);
    // min/max in octets: 2..8 hex digits
    EXPECT_EQ(leptris_xsd_simple_valid(s, "ST_Range", "00A1"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "ST_Range", "00A1B2C3"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "ST_Range", "0"), 0);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "ST_Range", "00A1B2C3FF"), 0);
    // string-family length stays in characters
    const char xsd2[] =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:simpleType name=\"T\">"
        "<xs:restriction base=\"xs:string\">"
        "<xs:length value=\"4\"/></xs:restriction>"
        "</xs:simpleType></xs:schema>";
    LeptrisXsdSchema s2 = leptris_xsd_compile(xsd2, strlen(xsd2), &st);
    ASSERT_EQ(st, LEPTRIS_OK);
    EXPECT_EQ(leptris_xsd_simple_valid(s2, "T", "abcd"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s2, "T", "abcde"), 0);
    leptris_xsd_free(s);
    leptris_xsd_free(s2);
}

// leptris-ruby#434: XSD pattern property classes for the Latin-1
// byte world and character-class SUBTRACTION — the OPC
// ST_ContentType shape. A pattern that fails to parse rejects
// everything, so media types failed wholesale.
// leptris#1936 (stG/stH oracle pair): a restriction whose base is
// an ANONYMOUS inline simpleType must validate the value against
// that base before its own facets — length on a list-with-length-2
// counts items, not characters of the whole lexical.
// leptris#1936 (stG010/stH005, the REAL suite documents): a list
// value space is whitespace=collapse — element content "\n\tCA\n  "
// normalizes to "CA" before the enumeration/pattern facets run.
// leptris#1936 (the reV family, 39 rows): XSD \w is the COMPLEMENT
// of punctuation/separators/controls — letters (U+1D7C9 Lo), marks
// (U+20DD Me), No (U+00B2), Sm (U+2044), Sc (U+20A0) are all word
// chars, so \W must reject them; \W matches real punctuation.
TEST(XsdDatatypes, WComplementCoversUnicodeWordChars) {
    const char xsd[] =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:simpleType name=\"nonWord\"><xs:restriction base=\"xs:string\">"
        "<xs:pattern value=\"\\W\"/></xs:restriction></xs:simpleType>"
        "<xs:element name=\"r\" type=\"nonWord\"/></xs:schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(xsd, strlen(xsd), &st);
    ASSERT_EQ(st, LEPTRIS_OK);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
#ifdef LEPTRIS_HAS_UTF8PROC
    /* The complement runs over the utf8proc categories; builds
     * without the tables keep the ASCII word set (documented
     * degradation), so these rows are capability-pinned. */
    EXPECT_EQ(leptris_xsd_simple_valid(s, "nonWord", "\xF0\x9D\x9F\x89"), 0); // U+1D7C9 Lo
    EXPECT_EQ(leptris_xsd_simple_valid(s, "nonWord", "\xE2\x83\x9D"), 0);     // U+20DD Me
    EXPECT_EQ(leptris_xsd_simple_valid(s, "nonWord", "\xC2\xB2"), 0);          // U+00B2 No
    EXPECT_EQ(leptris_xsd_simple_valid(s, "nonWord", "\xE2\x81\x84"), 0);     // U+2044 Sm
    EXPECT_EQ(leptris_xsd_simple_valid(s, "nonWord", "\xE2\x82\xA0"), 0);     // U+20A0 Sc
#endif
    EXPECT_EQ(leptris_xsd_simple_valid(s, "nonWord", "#"), 1);                   // real punct
    EXPECT_EQ(leptris_xsd_simple_valid(s, "nonWord", " "), 1);                   // separator
    leptris_xsd_free(s);
}

TEST(XsdDatatypes, ListValueSpaceCollapsesBeforeFacets) {
    const char xsd[] =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:simpleType name=\"myToken\"><xs:list itemType=\"xs:NMTOKEN\"/>"
        "</xs:simpleType>"
        "<xs:simpleType name=\"fooType\"><xs:restriction base=\"myToken\">"
        "<xs:enumeration value=\"CA\"/><xs:enumeration value=\"OR\"/>"
        "</xs:restriction></xs:simpleType>"
        "<xs:element name=\"r\" type=\"fooType\"/></xs:schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(xsd, strlen(xsd), &st);
    ASSERT_EQ(st, LEPTRIS_OK);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "fooType", "\n\tCA\n  "), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "fooType", "CA"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "fooType", "  OR  "), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "fooType", "CA OR"), 0);
    leptris_xsd_free(s);
}

TEST(XsdDatatypes, RestrictionInlineBaseDrivesFacets) {
    const char xsd[] =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:simpleType name=\"twoInts\"><xs:restriction>"
        "<xs:simpleType><xs:list itemType=\"xs:int\"/></xs:simpleType>"
        "<xs:length value=\"2\"/></xs:restriction></xs:simpleType>"
        "<xs:element name=\"r\" type=\"twoInts\"/></xs:schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(xsd, strlen(xsd), &st);
    ASSERT_EQ(st, LEPTRIS_OK);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    // 2 items: valid per xmllint (the engine used to count chars)
    EXPECT_EQ(leptris_xsd_simple_valid(s, "twoInts", "1 2"), 1);
    // 3 items: over the length facet
    EXPECT_EQ(leptris_xsd_simple_valid(s, "twoInts", "1 2 3"), 0);
    // a member fails the item type
    EXPECT_EQ(leptris_xsd_simple_valid(s, "twoInts", "1 x"), 0);
    leptris_xsd_free(s);
}

// leptris#1936 (reS38/reT51): XSD 1.0 cites Unicode 3.1, where
// U+1369-1371 (Ethiopic digits one-nine) were Nd — \\d matches
// &#x1371; and \\D rejects it even though the host tables (4.0.1+)
// carry them as No.
TEST(XsdDatatypes, DigitClassPinsLegacyNd) {
    const char xsd[] =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:simpleType name=\"Digs\"><xs:restriction base=\"xs:string\">"
        "<xs:pattern value=\"\\d\"/></xs:restriction></xs:simpleType>"
        "<xs:simpleType name=\"NonDigs\"><xs:restriction base=\"xs:string\">"
        "<xs:pattern value=\"\\D\"/></xs:restriction></xs:simpleType>"
        "</xs:schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(xsd, strlen(xsd), &st);
    ASSERT_EQ(st, LEPTRIS_OK);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "Digs", "\xE1\x8D\xB1"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "Digs", "\xE1\x8D\xA9"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "Digs", "5"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "Digs", "x"), 0);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "NonDigs", "\xE1\x8D\xB1"), 0);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "NonDigs", "5"), 0);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "NonDigs", "x"), 1);
    leptris_xsd_free(s);
}

// W3C XSD suite msData/regex reG21/reG23 (+ reG-class): an
// IN-CLASS negated builtin (\D, \C, \W, \S) is the complement of
// the builtin unioned with the class's other members. The old
// in-class path uppercased the escape into cls_add_builtin (only
// the lowercase cases exist), built an EMPTY member set, and the
// "complement" memset accepted every byte: [\D]+ matched '1'.
TEST(XsdDatatypes, ClassNegatedBuiltinsComplement) {
    const char xsd[] =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:simpleType name=\"NonDigClass\"><xs:restriction"
        " base=\"xs:string\">"
        "<xs:pattern value=\"[\\D]+\"/></xs:restriction></xs:simpleType>"
        "<xs:simpleType name=\"reG23\"><xs:restriction"
        " base=\"xs:string\">"
        "<xs:pattern value=\"[\\D\\?a-c\\?]+\"/></xs:restriction>"
        "</xs:simpleType>"
        "<xs:simpleType name=\"reG21\"><xs:restriction"
        " base=\"xs:string\">"
        "<xs:pattern value=\"[\\C\\?a-c\\?]+\"/></xs:restriction>"
        "</xs:simpleType>"
        "<xs:simpleType name=\"SpaceClass\"><xs:restriction"
        " base=\"xs:string\">"
        "<xs:pattern value=\"[\\S]+\"/></xs:restriction></xs:simpleType>"
        "<xs:simpleType name=\"NonWordClass\"><xs:restriction"
        " base=\"xs:string\">"
        "<xs:pattern value=\"[\\W]+\"/></xs:restriction></xs:simpleType>"
        "</xs:schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(xsd, strlen(xsd), &st);
    ASSERT_EQ(st, LEPTRIS_OK);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    /* [\D]+ : digits reject, everything else (incl. astral-adjacent
     * unicode) accepts */
    EXPECT_EQ(leptris_xsd_simple_valid(s, "NonDigClass", "1"), 0);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "NonDigClass", "9"), 0);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "NonDigClass", "x"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "NonDigClass", "?"), 1);
    /* the legacy-Nd pin: U+1369 is a DIGIT, \D must reject */
    EXPECT_EQ(leptris_xsd_simple_valid(s, "NonDigClass",
                                       "\xE1\x8D\xA9"), 0);
    /* reG23 [\\D\\?a-c\\?]+ : suite value '?1?' [invalid] */
    EXPECT_EQ(leptris_xsd_simple_valid(s, "reG23", "?1?"), 0);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "reG23", "?d?"), 1);
    /* reG21 [\\C\\?a-c\\?]+ : suite value '?d?' [invalid] — 'd'
     * is a NameChar, \\C excludes it; '?a?' accepts (a in a-c) */
    EXPECT_EQ(leptris_xsd_simple_valid(s, "reG21", "?d?"), 0);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "reG21", "?a?"), 1);
    /* [\\S]+ : whitespace rejects */
    EXPECT_EQ(leptris_xsd_simple_valid(s, "SpaceClass", " "), 0);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "SpaceClass", "a"), 1);
    /* [\\W]+ : punctuation accepts, word chars reject */
    EXPECT_EQ(leptris_xsd_simple_valid(s, "NonWordClass", "!"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "NonWordClass", "a"), 0);
    leptris_xsd_free(s);
}

// W3C XSD suite msData/regex reG26-33/reH19 — the dash laws are
// DIALECT-SPLIT, and the suite metadata records BOTH verdicts
// (msMeta/Regex_w3c.xml reG26: <expected version="1.0"
// validity="invalid"/> AND <expected version="1.1"
// validity="valid"/> for the SAME schema):
//
//   - 1.0 (F.1.1 bullets): an unescaped '-' is a character range
//     only at the BEGINNING or END of a positive character group —
//     a '-' after a completed member with a following non-']' char
//     is a grammar error (the schema must fail to compile).
//   - 1.1 (§3.16.5 charGroup prose): the hyphen rules only fire
//     when a charGroupPart's singleChar is followed by a HYPHEN —
//     rule 4 makes x-y a charRange but an unescaped hyphen as
//     either range ENDPOINT is an error (excludes [--z]); a hyphen
//     followed by another hyphen that cannot range is "not
//     recognized as a regular expression" (excludes [!--]); a
//     standalone hyphen NOT followed by a hyphen is a plain
//     singleChar ([a-z-+], reG26's [a-c-1-4x-z-7-9] are legal).
//
// Dialect-independent (both RECs agree): [--z] and [!--] reject in
// BOTH dialects. Dialect-dependent: the mid-group standalone dash —
// error pinned to the 1.0 dialect, legal otherwise. The engine's
// key is the explicit 1.0 pin (@version="1.0" / vc:maxVersion),
// matching #2184's "syntax evidence never relaxes a rule the
// schema pinned to the 1.0 dialect" law.
TEST(XsdDatatypes, DashAfterRangeMemberIsGrammarError) {
    auto compile_pattern_d = [](const char* pat, const char* ver) {
        char buf[512];
        snprintf(buf, sizeof(buf),
            "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\"%s>"
            "<xs:simpleType name=\"t\"><xs:restriction"
            " base=\"xs:string\">"
            "<xs:pattern value=\"%s\"/></xs:restriction>"
            "</xs:simpleType></xs:schema>",
            ver ? ver : "", pat);
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisXsdSchema s = leptris_xsd_compile(
            buf, strlen(buf), &st);
        int err = st != LEPTRIS_OK ||
                  leptris_xsd_error(s) != NULL;
        leptris_xsd_free(s);
        return !err;
    };
    auto compile_pattern = [&compile_pattern_d](const char* pat) {
        return compile_pattern_d(pat, NULL);
    };
    auto compile_pattern_10 = [&compile_pattern_d](const char* pat) {
        return compile_pattern_d(pat, " version=\"1.0\"");
    };
    // [--z]/[!--] reject in BOTH dialects: the range endpoints are
    // unescaped hyphens (1.0: seRange s/e must be XmlChar or
    // SingleCharEsc; 1.1: the endpoint error clause + rule 5). The
    // saxonData/Simple simple041/042 fixtures pin this for 1.1.
    EXPECT_EQ(compile_pattern("[--z]*"), 0);
    EXPECT_EQ(compile_pattern("[!--]*"), 0);
    EXPECT_EQ(compile_pattern_10("[--z]*"), 0);
    EXPECT_EQ(compile_pattern_10("[!--]*"), 0);
    // reG26-33/reH19 (suite: invalid@1.0, valid@1.1) — the
    // mid-group standalone dash fails ONLY the pinned 1.0 dialect;
    // unmarked schemas ride the 1.1 reading and compile clean.
    EXPECT_EQ(compile_pattern_10("[a-c-1-4x-z-7-9]*"), 0);
    EXPECT_EQ(compile_pattern_10("[a-a-x-x]+"), 0);
    EXPECT_EQ(compile_pattern_10("[a-b-c]"), 0);
    EXPECT_EQ(compile_pattern("[a-c-1-4x-z-7-9]*"), 1);
    EXPECT_EQ(compile_pattern("[a-a-x-x]+"), 1);
    EXPECT_EQ(compile_pattern("[a-b-c]"), 1);
    // simple045 (saxonData/Simple, suite valid): the legal
    // hyphen-in-class form — a-z range, then '-' as a plain member
    // (not followed by a hyphen), then '+'
    EXPECT_EQ(compile_pattern("[a-z-+]*"), 1);
    // the LEGAL shapes stay legal in both dialects: dash first,
    // dash last, escaped
    EXPECT_EQ(compile_pattern("[-abc]"), 1);
    EXPECT_EQ(compile_pattern("[abc-]"), 1);
    EXPECT_EQ(compile_pattern("[a\\-b]"), 1);
    EXPECT_EQ(compile_pattern("[0-9-]"), 1);
    EXPECT_EQ(compile_pattern("[^abc]"), 1);
    EXPECT_EQ(compile_pattern_10("[-abc]"), 1);
    EXPECT_EQ(compile_pattern_10("[abc-]"), 1);
    EXPECT_EQ(compile_pattern_10("[a\\-b]"), 1);
    EXPECT_EQ(compile_pattern_10("[0-9-]"), 1);
    // reG17: [\\-\\{^] — the escaped-brace range end compiles
    EXPECT_EQ(compile_pattern("[\\\\-\\{^]"), 1);
    // value level (reG26.v/reG27.v, suite valid@1.1): the unmarked
    // mid-dash pattern MATCHES — the match-side parser rides the
    // same dialect as the compile-side gate
    char buf2[512];
    snprintf(buf2, sizeof(buf2),
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:simpleType name=\"t\"><xs:restriction"
        " base=\"xs:string\">"
        "<xs:pattern value=\"[a-c-1-4x-z-7-9]*\"/></xs:restriction>"
        "</xs:simpleType></xs:schema>");
    LeptrisStatus st2 = LEPTRIS_OK;
    LeptrisXsdSchema s2 = leptris_xsd_compile(buf2, strlen(buf2), &st2);
    ASSERT_NE(s2, nullptr) << "unmarked reG26 schema must compile";
    EXPECT_EQ(leptris_xsd_error(s2), nullptr);
    EXPECT_EQ(leptris_xsd_simple_valid(s2, "t", "a-1x-7"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s2, "t", ""), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s2, "t", "d"), 0);
    leptris_xsd_free(s2);
}

// F.1 [7] quantMin "{n,}" is OPEN-ENDED (the {n}-exact fix clobbered
// it: after the comma branch *q is at '}', so "{n,}" collapsed to
// {n,n}) and [2] branch ::= piece* — an EMPTY branch is legal and
// matches only "" (reE10: the pattern "|" is valid; reC57:
// (ab){2,}).
TEST(XsdDatatypes, OpenEndedRepeatAndEmptyBranch) {
    const char xsd[] =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:simpleType name=\"rep\"><xs:restriction base=\"xs:string\">"
        "<xs:pattern value=\"a{2,}\"/></xs:restriction></xs:simpleType>"
        "<xs:simpleType name=\"grp\"><xs:restriction base=\"xs:string\">"
        "<xs:pattern value=\"(ab){2,}\"/></xs:restriction>"
        "</xs:simpleType>"
        "<xs:simpleType name=\"alt\"><xs:restriction base=\"xs:string\">"
        "<xs:pattern value=\"|\"/></xs:restriction></xs:simpleType>"
        "<xs:simpleType name=\"altL\"><xs:restriction base=\"xs:string\">"
        "<xs:pattern value=\"a|\"/></xs:restriction></xs:simpleType>"
        "<xs:simpleType name=\"altR\"><xs:restriction base=\"xs:string\">"
        "<xs:pattern value=\"|b\"/></xs:restriction></xs:simpleType>"
        "</xs:schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(xsd, strlen(xsd), &st);
    ASSERT_EQ(st, LEPTRIS_OK);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "rep", "aaa"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "rep", "aa"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "rep", "a"), 0);
    /* reC57: (ab){2,} vs 'ababab' [valid] */
    EXPECT_EQ(leptris_xsd_simple_valid(s, "grp", "ababab"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "grp", "abab"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "grp", "ab"), 0);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "grp", "aba"), 0);
    /* reE10: "|" matches only the empty string */
    EXPECT_EQ(leptris_xsd_simple_valid(s, "alt", ""), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "alt", "a"), 0);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "altL", "a"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "altL", ""), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "altL", "b"), 0);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "altR", "b"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "altR", ""), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "altR", "a"), 0);
    leptris_xsd_free(s);
}

// reD3-6: a REP over a nullable body — the count loop must not end
// at the body's EMPTY first alternative while later alternatives
// consume ((a?|b)+ 'b'; the full reD3 shape 'woman1y').
TEST(XsdDatatypes, RepOverNullableBodyBacktracksToConsumingAlt) {
    const char xsd[] =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:simpleType name=\"d3\"><xs:restriction base=\"xs:string\">"
        "<xs:pattern value=\"(((((boy)|(girl))[0-1][x-z]{2})?)|"
        "(man|woman)[0-1]?[y|n])*\"/></xs:restriction>"
        "</xs:simpleType>"
        "<xs:simpleType name=\"red\"><xs:restriction base=\"xs:string\">"
        "<xs:pattern value=\"(a?|b)+\"/></xs:restriction>"
        "</xs:simpleType></xs:schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(xsd, strlen(xsd), &st);
    ASSERT_EQ(st, LEPTRIS_OK);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    /* reD3: suite value 'woman1y' [valid] */
    EXPECT_EQ(leptris_xsd_simple_valid(s, "d3", "woman1y"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "d3", "boy0xy"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "d3", "man1n"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "d3", "z"), 0);
    /* reduction: each iteration must find the consuming alt */
    EXPECT_EQ(leptris_xsd_simple_valid(s, "red", "b"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "red", "bb"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "red", "ab"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "red", "c"), 0);
    leptris_xsd_free(s);
}

// reZ003-006: an IN-CLASS positive [\w] carries the complement
// form — \w is NOT(P|Z|C), so [\w] accepts Sm/Sc/No/letters
// (U+2044, U+00B2, U+00E9, '<') and REJECTS punctuation
// ('[', '<' is Sm -> accept; '[' is Ps -> reject). The positive
// merge copied tmp's P|Z|C mask WITHOUT cat_neg, inverting the
// class: [\w] accepted punctuation and rejected word symbols.
TEST(XsdDatatypes, InClassWordComplementCarriesNeg) {
    const char xsd[] =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:simpleType name=\"wc\"><xs:restriction base=\"xs:string\">"
        "<xs:pattern value=\"[\\w]\"/></xs:restriction></xs:simpleType>"
        "<xs:simpleType name=\"wcd\"><xs:restriction base=\"xs:string\">"
        "<xs:pattern value=\"[\\w\\d]+\"/></xs:restriction>"
        "</xs:simpleType>"
        "<xs:simpleType name=\"mail\"><xs:restriction base=\"xs:string\">"
        "<xs:pattern value=\"[\\w\\-\\.]+@.*\"/></xs:restriction>"
        "</xs:simpleType></xs:schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(xsd, strlen(xsd), &st);
    ASSERT_EQ(st, LEPTRIS_OK);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    /* word chars: letters, digits, and the P/Z/C-excluded symbols */
    EXPECT_EQ(leptris_xsd_simple_valid(s, "wc", "a"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "wc", "5"), 1);
#ifdef LEPTRIS_HAS_UTF8PROC
    /* non-ASCII word chars need the category table; the no-utf8proc
     * build degrades \w to the ASCII byte set */
    EXPECT_EQ(leptris_xsd_simple_valid(s, "wc",
                                       "\xC3\xA9"), 1); /* U+00E9 Ll */
    EXPECT_EQ(leptris_xsd_simple_valid(s, "wc",
                                       "\xE1\x8D\xA9"), 1); /* U+1369 */
#endif
    /* punctuation is NOT a word char — and per the F.1 table \w
     * excludes ALL of P (Pc too): '_' is NOT a word char (reZ002:
     * the first_last email must fail [\w\-\.]+@.*) */
    EXPECT_EQ(leptris_xsd_simple_valid(s, "wc", "["), 0);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "wc", ","), 0);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "wc", " "), 0);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "wc", "_"), 0);
    /* [\w\d]: the digit member unions into the complement form */
    EXPECT_EQ(leptris_xsd_simple_valid(s, "wcd", "a5"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "wcd", ","), 0);
    /* reZ002's email shape: escaped dash/dot members still accept */
    EXPECT_EQ(leptris_xsd_simple_valid(s, "mail", "a.b-c@d"), 1);
    leptris_xsd_free(s);
}

// reZ004-006: the in-class builtin merge must carry tmp's UNI
// ranges (the \d legacy-Nd pin U+1369) and the XML 1.0
// explicit-list chars: U+212E (BaseChar in the XML Letter
// production; So in modern tables) for \i/\c, and U+06DD
// (CombiningChar: Mn in Unicode 3.1, demoted to Cf in 4.0.1 —
// the same vintage demotion as the 1369-1371 digit pin) for \c.
TEST(XsdDatatypes, InClassBuiltinsCarryUniRangesAndXmlPins) {
    const char xsd[] =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:simpleType name=\"d\"><xs:restriction base=\"xs:string\">"
        "<xs:pattern value=\"[\\d]\"/></xs:restriction></xs:simpleType>"
        "<xs:simpleType name=\"i\"><xs:restriction base=\"xs:string\">"
        "<xs:pattern value=\"[\\i]\"/></xs:restriction></xs:simpleType>"
        "<xs:simpleType name=\"c\"><xs:restriction base=\"xs:string\">"
        "<xs:pattern value=\"[\\c]\"/></xs:restriction></xs:simpleType>"
        "<xs:simpleType name=\"cs\"><xs:restriction base=\"xs:string\">"
        "<xs:pattern value=\"[\\c]+\"/></xs:restriction></xs:simpleType>"
        "</xs:schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(xsd, strlen(xsd), &st);
    ASSERT_EQ(st, LEPTRIS_OK);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    /* reZ004v: [\d] accepts the legacy-Nd pin IN-CLASS */
    EXPECT_EQ(leptris_xsd_simple_valid(s, "d",
                                       "\xE1\x8D\xA9"), 1); /* U+1369 */
    EXPECT_EQ(leptris_xsd_simple_valid(s, "d", "5"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "d", "x"), 0);
    /* reZ005v: [\i] accepts U+212E ESTIMATE SIGN */
    EXPECT_EQ(leptris_xsd_simple_valid(s, "i",
                                       "\xE2\x84\xAE"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "i", "a"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "i", "5"), 0);
    /* reZ006v: [\c] accepts U+212E, U+06DD, and the Extender
     * production's explicit Po members U+00B7/U+0387 */
    EXPECT_EQ(leptris_xsd_simple_valid(s, "c",
                                       "\xE2\x84\xAE"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "c",
                                       "\xDB\x9D"), 1); /* U+06DD */
    EXPECT_EQ(leptris_xsd_simple_valid(s, "c",
                                       "\xC2\xB7"), 1); /* U+00B7 */
    EXPECT_EQ(leptris_xsd_simple_valid(s, "c",
                                       "\xCE\x87"), 1); /* U+0387 */
    /* [\c]+ runs the name-char set across a name */
    EXPECT_EQ(leptris_xsd_simple_valid(s, "cs", "a5.:-_"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "cs", "!"), 0);
    /* [\c] alone matches exactly one char */
    EXPECT_EQ(leptris_xsd_simple_valid(s, "c", "a"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "c", "a5"), 0);
    leptris_xsd_free(s);
}

// reF39: `[a-z-[^a]]` = {a} (a-z minus complement-of-a) — 'a'
// accepts, 'b' rejects. The subtraction branch must win over the
// range read: a single-char member followed by `-[` is
// charClassSub, not a range toward '[' (F.1 [16]).
TEST(XsdDatatypes, SubtractionOfNegatedClass) {
    const char xsd[] =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:simpleType name=\"f39\"><xs:restriction base=\"xs:string\">"
        "<xs:pattern value=\"[a-z-[^a]]\"/></xs:restriction>"
        "</xs:simpleType>"
        "<xs:simpleType name=\"sub1\"><xs:restriction base=\"xs:string\">"
        "<xs:pattern value=\"[a-[b]]\"/></xs:restriction></xs:simpleType>"
        "</xs:schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(xsd, strlen(xsd), &st);
    ASSERT_EQ(st, LEPTRIS_OK);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    /* reF39: suite value 'b' [invalid], 'a' valid */
    EXPECT_EQ(leptris_xsd_simple_valid(s, "f39", "a"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "f39", "b"), 0);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "f39", "z"), 0);
    /* single-char member followed by subtraction */
    EXPECT_EQ(leptris_xsd_simple_valid(s, "sub1", "a"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "sub1", "b"), 0);
    leptris_xsd_free(s);
}

// RegexTest_430: [^cde-[ag]] = complement({c,d,e}) minus {a,g} —
// the subtraction applies to the NEGATED GROUP's set, so 'a'/'g'
// are excluded even though they are outside the raw {c,d,e}
// bitmap (value 'agbfxyzga' [invalid]: 'a' is not matchable).
TEST(XsdDatatypes, SubtractionAppliesToNegatedGroup) {
    const char xsd[] =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:simpleType name=\"t430\"><xs:restriction base=\"xs:string\">"
        "<xs:pattern value=\"[^cde-[ag]]+\"/></xs:restriction>"
        "</xs:simpleType></xs:schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(xsd, strlen(xsd), &st);
    ASSERT_EQ(st, LEPTRIS_OK);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "t430", "bfxyz"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "t430", "agbfxyzga"), 0);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "t430", "a"), 0);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "t430", "g"), 0);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "t430", "c"), 0);
    leptris_xsd_free(s);
}

TEST(XsdDatatypes, PatternPropertyClassesAndSubtraction) {
    // The OPC ST_ContentType shape, minus the quoted-string member
    // (same property-class + subtraction machinery): type/subtype
    // segments of IsBasicLatin minus Cc controls, split on '/'.
    const char xsd[] =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:simpleType name=\"ST_ContentType\">"
        "<xs:restriction base=\"xs:string\">"
        "<xs:pattern value="
        "\"[\\p{IsBasicLatin}-[\\p{Cc}\\s()&lt;&gt;@,;:]]+/"
        "[\\p{IsBasicLatin}-[\\p{Cc}\\s()&lt;&gt;@,;:]]+\"/>"
        "</xs:restriction></xs:simpleType></xs:schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(xsd, strlen(xsd), &st);
    ASSERT_EQ(st, LEPTRIS_OK);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "ST_ContentType", "application/xml"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(
                  s, "ST_ContentType",
                  "application/vnd.openxmlformats-officedocument"
                  ".wordprocessingml.document+xml"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "ST_ContentType", "text/plain"), 1);
    // a control char never matches
    EXPECT_EQ(leptris_xsd_simple_valid(s, "ST_ContentType", "app\x01xml"), 0);
    // the slash split is required by the pattern's /+ shape
    EXPECT_EQ(leptris_xsd_simple_valid(s, "ST_ContentType", "application"), 0);
    leptris_xsd_free(s);
}

// ---- slice 2: lexical validation ----------------------------------
namespace {

struct BuiltinCase {
    const char* type;
    const char* value;
    int expect; /* 1 valid, 0 invalid, -1 not-in-table */
};

TEST(XsdDatatypes, BuiltinsLexicalMatrix) {
    const BuiltinCase cases[] = {
        {"xs:integer", "42", 1},        {"xs:integer", "-7", 1},
        {"xs:integer", "+007", 1},       {"xs:integer", "3.5", 0},
        {"xs:integer", "", 0},           {"xs:integer", "12a", 0},
        {"xs:byte", "127", 1},           {"xs:byte", "128", 0},
        {"xs:unsignedInt", "0", 1},      {"xs:unsignedInt", "-1", 0},
        {"xs:positiveInteger", "1", 1},  {"xs:positiveInteger", "0", 0},
        {"xs:decimal", "-0.5", 1},       {"xs:decimal", ".5", 1},
        {"xs:decimal", "5.", 1},         {"xs:decimal", ".", 0},
        {"xs:boolean", "true", 1},       {"xs:boolean", "2", 0},
        {"xs:double", "1.5e10", 1},      {"xs:double", "INF", 1},
        {"xs:date", "2026-10-08", 1},    {"xs:date", "2026-13-01", 0},
        {"xs:dateTime", "2026-10-08T12:30:00", 1},
        {"xs:time", "23:59:59.123", 1},  {"xs:time", "24:00:00", 1},
        {"xs:duration", "P1Y2M3DT4H5M6S", 1},
        {"xs:duration", "P", 0},
        {"xs:hexBinary", "0A1F", 1},     {"xs:hexBinary", "0A1", 0},
        {"xs:base64Binary", "QUJD", 1},  {"xs:base64Binary", "!", 0},
        {"xs:NCName", "_a1", 1},         {"xs:NCName", "1a", 0},
        {"xs:token", "a b", 1},          {"xs:token", "a  b", 1},
        {"xs:language", "en", 1},        {"xs:language", "e!", 0},
        {"xs:anyURI", "http://x/y", 1},
        {"xs:notAThing", "x", -1},
    };
    for (const BuiltinCase& c : cases) {
        SCOPED_TRACE(std::string(c.type) + " : " + c.value);
        EXPECT_EQ(leptris_xsd_builtin_valid(c.type, c.value), c.expect)
            << c.type << " : " << c.value;
    }
}

/* leptris#1883 (the anyURI row): XSD Part 2 gives anyURI the
 * collapse whiteSpace facet - leading/trailing whitespace trims
 * before the lexical check, and the collapsed empty string is a
 * legal anyURI (Jing accepts space-padded and whitespace-only
 * values; the openmath CD-loading corpus pads CDURL elements). */
TEST(XsdDatatypes, AnyURICollapseFacet) {
    const BuiltinCase rows[] = {
        {"xs:anyURI", "http://x/y", 1},
        {"xs:anyURI", " http://x/y ", 1},
        {"xs:anyURI", "\thttp://x\n", 1},
        {"xs:anyURI", "  ", 1},
        {"xs:anyURI", "", 1},
        {"xs:anyURI", "ht\tp://x", 0},
        {"xs:anyURI", "http://x\n/y", 0},
    };
    for (const BuiltinCase& c : rows) {
        SCOPED_TRACE(std::string(c.type) + " : " + c.value);
        EXPECT_EQ(leptris_xsd_builtin_valid(c.type, c.value), c.expect)
            << c.type << " : " << c.value;
    }
}

/* leptris#1936: gMonth accepts BOTH XSD 1.0 spellings — the
 * errata's --MM and the first edition's --MM-- — each with the
 * optional timezone; and the g-regional/date family rejects
 * trailing garbage after an absent timezone. */
TEST(XsdDatatypes, GMonthSpellingsAndStrictTail) {
    const BuiltinCase rows[] = {
        {"xs:gMonth", "--03", 1},
        {"xs:gMonth", "--03--", 1},
        {"xs:gMonth", "--03Z", 1},
        {"xs:gMonth", "--03--Z", 1},
        {"xs:gMonth", "--03--+05:00", 1},
        {"xs:gMonth", "--03-05:00", 1},
        {"xs:gMonth", "--12", 1},
        {"xs:gMonth", "--13", 0},
        {"xs:gMonth", "--00", 0},
        {"xs:gMonth", "--03garbage", 0},
        {"xs:gMonth", "--03-x", 0},
        {"xs:gMonth", "--03--05:00", 0},
        {"xs:date", "2026-10-08garbage", 0},
        {"xs:gDay", "---05garbage", 0},
        {"xs:gYear", "2026x", 0},
    };
    for (const BuiltinCase& c : rows) {
        SCOPED_TRACE(std::string(c.type) + " : " + c.value);
        EXPECT_EQ(leptris_xsd_builtin_valid(c.type, c.value), c.expect)
            << c.type << " : " + std::string(c.value);
    }
}

/* leptris#1883: the builtin lexical table converges on Datatypes
 * Part 2 — collapse semantics, unbounded integers, +INF spelling,
 * 64-bit bounds, calendar/duration/binary grammars, xmlns prefix. */
TEST(XsdDatatypes, BuiltinTableConvergesOnPart2) {
    const BuiltinCase rows[] = {
        /* over-strict: valid lexicals must pass */
        {"xs:token", "a  b", 1},
        {"xs:ID", " id ", 1},
        {"xs:integer",
         "12345678901234567890123456789", 1},
        {"xs:positiveInteger",
         "12345678901234567890123456789", 1},
        {"xs:float", "+INF", 1},
        /* too lenient: invalid lexicals must fail */
        {"xs:long", "9223372036854775808", 0},
        {"xs:unsignedLong", "18446744073709551616", 0},
        {"xs:date", "1999-02-29", 0},
        {"xs:time", "25:20:00", 0},
        {"xs:time", "13:20:60", 0},
        {"xs:duration", "P1Y2MT", 0},
        {"xs:duration", "P200.5Y", 0},
        /* #2184 simple086: the seconds field's decimal point needs
         * digits on BOTH sides (§3.16.2's ISO 8601 spelling — a
         * trailing '12.S' or a leading '.5S' is invalid; '12.5S'
         * stays valid) */
        {"xs:duration", "PT12H30M12.S", 0},
        {"xs:duration", "PT12H30M.5S", 0},
        {"xs:dayTimeDuration", "PT1.S", 0},
        {"xs:dayTimeDuration", "PT.5S", 0},
        {"xs:base64Binary", "abcde", 0},
        {"xs:QName", "xmlns:xsi", 0},
        /* leptris-rs#28 (errE002): nonNegativeInteger allows an
         * OPTIONAL sign where zero may carry '-' (XSD §3.3.20) */
        {"xs:nonNegativeInteger", "-1", 0},
        /* the valid twins stay valid */
        {"xs:nonNegativeInteger", "+0", 1},
        {"xs:nonNegativeInteger", "-0", 1},
        {"xs:nonNegativeInteger", "00", 1},
        {"xs:long", "9223372036854775807", 1},
        {"xs:date", "2000-02-29", 1},
        {"xs:time", "23:59:60", 1},  /* leap second */
        {"xs:duration", "PT1.5S", 1},
        {"xs:duration", "PT12H30M12.5S", 1},
        {"xs:base64Binary", "QUJD", 1},
        {"xs:QName", "xsi:attr", 1},
    };
    for (const BuiltinCase& c : rows) {
        SCOPED_TRACE(std::string(c.type) + " : " + c.value);
        EXPECT_EQ(leptris_xsd_builtin_valid(c.type, c.value), c.expect)
            << c.type << " : " << c.value;
    }
}

TEST(XsdDatatypes, RestrictionFacetsApply) {
    const char* xsd =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:simpleType name=\"count\">"
        "<xs:restriction base=\"xs:integer\">"
        "<xs:minInclusive value=\"1\"/>"
        "<xs:maxInclusive value=\"10\"/>"
        "</xs:restriction></xs:simpleType>"
        "<xs:simpleType name=\"code\">"
        "<xs:restriction base=\"xs:string\">"
        "<xs:pattern value=\"[A-Z]{3}\"/>"
        "</xs:restriction></xs:simpleType>"
        "<xs:simpleType name=\"color\">"
        "<xs:restriction base=\"xs:string\">"
        "<xs:enumeration value=\"red\"/>"
        "<xs:enumeration value=\"green\"/>"
        "</xs:restriction></xs:simpleType>"
        "<xs:simpleType name=\"label\">"
        "<xs:restriction base=\"xs:string\">"
        "<xs:minLength value=\"2\"/>"
        "<xs:maxLength value=\"4\"/>"
        "</xs:restriction></xs:simpleType>"
        "</xs:schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(xsd, strlen(xsd), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    EXPECT_EQ(st, LEPTRIS_OK);

    EXPECT_EQ(leptris_xsd_simple_valid(s, "count", "5"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "count", "0"), 0);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "count", "11"), 0);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "count", "x"), 0);

    EXPECT_EQ(leptris_xsd_simple_valid(s, "code", "ABC"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "code", "ABCD"), 0);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "code", "abc"), 0);

    EXPECT_EQ(leptris_xsd_simple_valid(s, "color", "red"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "color", "blue"), 0);

    EXPECT_EQ(leptris_xsd_simple_valid(s, "label", "ab"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "label", "abcde"), 0);

    EXPECT_EQ(leptris_xsd_simple_valid(s, "missing", "x"), -1);
    leptris_xsd_free(s);
}

// W3C XSD suite msData/regex/p16: two patterns in one restriction
// are a DISJUNCTION — the lexical matches if ANY pattern matches
// ("should be same as [abc]+|[123]+", value "112233123" [valid]).
// Last-pattern-wins under-accepts every earlier pattern.
TEST(XsdDatatypes, MultiplePatternsAreDisjunction) {
    const char* xsd =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:simpleType name=\"p16\">"
        "<xs:restriction base=\"xs:string\">"
        "<xs:pattern value=\"[123]+\"/>"
        "<xs:pattern value=\"[abc]+\"/>"
        "</xs:restriction></xs:simpleType>"
        "</xs:schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(xsd, strlen(xsd), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "p16", "112233123"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "p16", "abc"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "p16", "x9"), 0);
    leptris_xsd_free(s);
}

TEST(XsdDatatypes, LocalBaseChainValidatesEveryHop) {
    const char* xsd =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:simpleType name=\"outer\">"
        "<xs:restriction base=\"inner\">"
        "<xs:maxInclusive value=\"100\"/>"
        "</xs:restriction></xs:simpleType>"
        "<xs:simpleType name=\"inner\">"
        "<xs:restriction base=\"xs:integer\">"
        "<xs:minInclusive value=\"10\"/>"
        "</xs:restriction></xs:simpleType>"
        "</xs:schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(xsd, strlen(xsd), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    /* Both hops' facets bind: 5 fails inner, 150 fails outer. */
    EXPECT_EQ(leptris_xsd_simple_valid(s, "outer", "50"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "outer", "5"), 0);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "outer", "150"), 0);
    leptris_xsd_free(s);
}

}  // namespace

// ---- slice 3: content models ---------------------------------------
namespace {

const char* k_cm_schema =
    "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
    " targetNamespace=\"urn:t\">"
    "<xs:complexType name=\"pairT\">"
    "<xs:sequence>"
    "<xs:element name=\"a\"/>"
    "<xs:element name=\"b\"/>"
    "</xs:sequence></xs:complexType>"
    "<xs:element name=\"pair\" type=\"pairT\"/>"

    "<xs:complexType name=\"pickT\">"
    "<xs:choice>"
    "<xs:element name=\"x\"/>"
    "<xs:element name=\"y\"/>"
    "</xs:choice></xs:complexType>"
    "<xs:element name=\"pick\" type=\"pickT\"/>"

    "<xs:complexType name=\"twoToThreeT\">"
    "<xs:sequence>"
    "<xs:element name=\"a\" minOccurs=\"2\" maxOccurs=\"3\"/>"
    "</xs:sequence></xs:complexType>"
    "<xs:element name=\"twoToThree\" type=\"twoToThreeT\"/>"

    "<xs:complexType name=\"listT\">"
    "<xs:sequence>"
    "<xs:element name=\"item\" maxOccurs=\"unbounded\"/>"
    "</xs:sequence></xs:complexType>"
    "<xs:element name=\"list\" type=\"listT\"/>"

    "<xs:complexType name=\"looseT\">"
    "<xs:sequence>"
    "<xs:any namespace=\"##other\" processContents=\"skip\"/>"
    "</xs:sequence></xs:complexType>"
    "<xs:element name=\"loose\" type=\"looseT\"/>"

    "<xs:complexType name=\"nestedT\">"
    "<xs:sequence>"
    "<xs:choice>"
    "<xs:element name=\"x\"/>"
    "<xs:element name=\"y\"/>"
    "</xs:choice>"
    "<xs:element name=\"c\"/>"
    "</xs:sequence></xs:complexType>"
    "<xs:element name=\"nested\" type=\"nestedT\"/>"

    "<xs:element name=\"text\" type=\"xs:string\"/>"
    "</xs:schema>";

LeptrisXsdSchema compile_cm() {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s =
        leptris_xsd_compile(k_cm_schema, strlen(k_cm_schema), &st);
    EXPECT_EQ(st, LEPTRIS_OK);
    return s;
}

TEST(XsdContent, SequenceInOrder) {
    LeptrisXsdSchema s = compile_cm();
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    const char* ab[] = {"a", "b"};
    EXPECT_EQ(leptris_xsd_content_valid(s, "pair", ab, NULL, 2), 1);
    const char* ba[] = {"b", "a"};
    EXPECT_EQ(leptris_xsd_content_valid(s, "pair", ba, NULL, 2), 0);
    EXPECT_EQ(leptris_xsd_content_valid(s, "pair", ab, NULL, 1), 0);
    EXPECT_EQ(leptris_xsd_content_valid(s, "pair", NULL, NULL, 0), 0);
    leptris_xsd_free(s);
}

TEST(XsdContent, ChoicePicksExactlyOne) {
    LeptrisXsdSchema s = compile_cm();
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    const char* x[] = {"x"};
    const char* y[] = {"y"};
    const char* xy[] = {"x", "y"};
    EXPECT_EQ(leptris_xsd_content_valid(s, "pick", x, NULL, 1), 1);
    EXPECT_EQ(leptris_xsd_content_valid(s, "pick", y, NULL, 1), 1);
    EXPECT_EQ(leptris_xsd_content_valid(s, "pick", xy, NULL, 2), 0);
    EXPECT_EQ(leptris_xsd_content_valid(s, "pick", NULL, NULL, 0), 0);
    leptris_xsd_free(s);
}

TEST(XsdContent, OccurrenceBoundsHold) {
    LeptrisXsdSchema s = compile_cm();
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    const char* a1[] = {"a"};
    const char* a2[] = {"a", "a"};
    const char* a3[] = {"a", "a", "a"};
    const char* a4[] = {"a", "a", "a", "a"};
    SCOPED_TRACE("a1");
    EXPECT_EQ(leptris_xsd_content_valid(s, "twoToThree", a1, NULL, 1), 0);
    SCOPED_TRACE("a2");
    EXPECT_EQ(leptris_xsd_content_valid(s, "twoToThree", a2, NULL, 2), 1);
    SCOPED_TRACE("a3");
    EXPECT_EQ(leptris_xsd_content_valid(s, "twoToThree", a3, NULL, 3), 1);
    SCOPED_TRACE("a4");
    EXPECT_EQ(leptris_xsd_content_valid(s, "twoToThree", a4, NULL, 4), 0);
    leptris_xsd_free(s);
}

TEST(XsdContent, UnboundedRepeats) {
    LeptrisXsdSchema s = compile_cm();
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    const char* i3[] = {"item", "item", "item"};
    const char* i30[30];
    for (int i = 0; i < 30; i++) i30[i] = "item";
    EXPECT_EQ(leptris_xsd_content_valid(s, "list", NULL, NULL, 0), 0);
    EXPECT_EQ(leptris_xsd_content_valid(s, "list", i3, NULL, 3), 1);
    EXPECT_EQ(leptris_xsd_content_valid(s, "list", i30, NULL, 30), 1);
    leptris_xsd_free(s);
}

TEST(XsdContent, WildcardNamespaceFilter) {
    LeptrisXsdSchema s = compile_cm();
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    /* ##other: anything qualified OUTSIDE urn:t */
    const char* w[] = {"widget"};
    const char* tns[] = {"urn:t"};
    const char* other[] = {"urn:elsewhere"};
    EXPECT_EQ(leptris_xsd_content_valid(s, "loose", w, other, 1), 1);
    EXPECT_EQ(leptris_xsd_content_valid(s, "loose", w, tns, 1), 0);
    EXPECT_EQ(leptris_xsd_content_valid(s, "loose", w, NULL, 1), 0);
    leptris_xsd_free(s);
}

TEST(XsdContent, NestedGroupsCompose) {
    LeptrisXsdSchema s = compile_cm();
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    const char* xc[] = {"x", "c"};
    const char* yc[] = {"y", "c"};
    const char* cc[] = {"c", "c"};
    EXPECT_EQ(leptris_xsd_content_valid(s, "nested", xc, NULL, 2), 1);
    EXPECT_EQ(leptris_xsd_content_valid(s, "nested", yc, NULL, 2), 1);
    EXPECT_EQ(leptris_xsd_content_valid(s, "nested", cc, NULL, 2), 0);
    leptris_xsd_free(s);
}

TEST(XsdContent, SimpleTypedElementTakesNoChildren) {
    LeptrisXsdSchema s = compile_cm();
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    const char* x[] = {"x"};
    EXPECT_EQ(leptris_xsd_content_valid(s, "text", NULL, NULL, 0), 1);
    EXPECT_EQ(leptris_xsd_content_valid(s, "text", x, NULL, 1), 0);
    EXPECT_EQ(leptris_xsd_content_valid(s, "noSuchElement", x, NULL, 1),
              -1);
    leptris_xsd_free(s);
}

}  // namespace

// ---- slice 4: instance validation ----------------------------------
namespace {

const char* k_v_schema =
    "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
    "<xs:complexType name=\"rowT\">"
    "<xs:sequence>"
    "<xs:element name=\"id\" type=\"xs:integer\"/>"
    "<xs:element name=\"name\" type=\"xs:string\"/>"
    "</xs:sequence>"
    "<xs:attribute name=\"status\" type=\"xs:string\"/>"
    "<xs:attribute name=\"version\" type=\"xs:integer\""
    " use=\"required\"/>"
    "</xs:complexType>"
    "<xs:element name=\"rows\" type=\"rowT\"/>"
    "<xs:element name=\"count\" type=\"xs:positiveInteger\"/>"
    "</xs:schema>";

int validate_doc(const char* schema, const char* xml) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s =
        leptris_xsd_compile(schema, strlen(schema), &st);
    if (!s) return -2;
    LeptrisDocument d = leptris_parse_string(xml, strlen(xml), &st);
    if (!d) {
        leptris_xsd_free(s);
        return -3;
    }
    int r = leptris_xsd_validate(s, d);
    leptris_document_free(d);
    leptris_xsd_free(s);
    return r;
}

// leptris#1964: the anyAttribute grammar rides attributeGroup
// REFS too — attgD019's ##any wildcard lives inside the referenced
// group, not the referencing complexType's direct children, so the
// type's grammar captured empty and strict admission rejected
// attributes the wildcard admits. compile-set variant: the head
// (no tns) + the foo-tns member; W3C attgD019 expects VALID.
TEST(XsdCompile, StrictAnyAttrGrammarRidesAttributeGroupRefs) {
    LeptrisStatus st = LEPTRIS_OK;
    const char* paths[] = {
        LEPTRIS_XSD_CASES_DIR "/attgD019-set/attgD019.xsd",
        LEPTRIS_XSD_CASES_DIR "/attgD019-set/attgD019a.xsd",
    };
    LeptrisXsdSchema s = leptris_xsd_compile_set(paths, 2, &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0) << "status " << (int)st;
    const char inst[] =
        "<doc xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\""
        " xmlns:x=\"foo\">"
        "<elem att1=\"123\" x:foo=\"foo\"/></doc>";
    LeptrisDocument d = leptris_parse_string(inst, strlen(inst), &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, d), 1)
        << leptris_xsd_error_at(s, 0);
    leptris_document_free(d);
    leptris_xsd_free(s);
}

// leptris#1976: the 1.9.409 ns-aware particle typing must not
// disturb the A(ns)/B(no-ns) import composition — W3C schG2 (valid).
// The no-ns global e1 types through B's ct-A (a1:boolean, a2:int);
// the ns-a e1 types through A's ct-A (a1:int, a2:boolean).
TEST(XsdValidate, SchG2ImportComposeStaysValid) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile_file(
        LEPTRIS_XSD_CASES_DIR
        "/schG2-import-compose/schG2_a.xsd", &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0) << "status " << (int)st;
    LeptrisDocument d = leptris_parse_file(
        LEPTRIS_XSD_CASES_DIR
        "/schG2-import-compose/schG2.xml", &st);
    ASSERT_NE(d, nullptr) << "status " << (int)st;
    EXPECT_EQ(leptris_xsd_validate(s, d), 1);
    for (size_t i = 0; i < leptris_xsd_error_count(s); i++)
        ADD_FAILURE() << leptris_xsd_error_at(s, i);
    leptris_document_free(d);
    leptris_xsd_free(s);
}

// #1976 variant: the same composition through leptris_xsd_compile_set
// (the lutaml-xsd EngineContext path) — both unit orders must stay valid.
TEST(XsdValidate, SchG2CompileSetBothOrdersValid) {
    LeptrisStatus st = LEPTRIS_OK;
    const char* paths_ab[] = {
        LEPTRIS_XSD_CASES_DIR "/schG2-import-compose/schG2_a.xsd",
        LEPTRIS_XSD_CASES_DIR "/schG2-import-compose/schG2_b.xsd",
    };
    const char* paths_ba[] = {
        LEPTRIS_XSD_CASES_DIR "/schG2-import-compose/schG2_b.xsd",
        LEPTRIS_XSD_CASES_DIR "/schG2-import-compose/schG2_a.xsd",
    };
    const char* doc_paths[] = {
        LEPTRIS_XSD_CASES_DIR "/schG2-import-compose/schG2.xml",
    };
    for (int order = 0; order < 2; order++) {
        LeptrisXsdSchema s = leptris_xsd_compile_set(
            order == 0 ? paths_ab : paths_ba, 2, &st);
        ASSERT_NE(s, (LeptrisXsdSchema)0) << "status " << (int)st;
        LeptrisDocument d = leptris_parse_file(doc_paths[0], &st);
        ASSERT_NE(d, nullptr) << "status " << (int)st;
        EXPECT_EQ(leptris_xsd_validate(s, d), 1) << "order " << order;
        for (size_t i = 0; i < leptris_xsd_error_count(s); i++)
            ADD_FAILURE() << "order " << order << ": "
                          << leptris_xsd_error_at(s, i);
        leptris_document_free(d);
        leptris_xsd_free(s);
    }
}

// #1976 root cause face: the lutaml-xsd roundtrip drops the import,
// so the engine compiles unit A ALONE (e1/ct-A/root, all ns-a; the
// default xmlns="ns-a" preserved). The instance's no-ns <e1> then
// meets ONLY ns-a declarations: the strict wildcard reports it
// undeclared, and its children a1/a2 typed... by whom? This pins
// whatever the engine does here so the fix has a regression gate.
TEST(XsdValidate, SchG2RoundtripUnitAAlone) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile_file(
        LEPTRIS_XSD_CASES_DIR
        "/schG2-import-compose/roundtrip_a.xsd", &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0) << "status " << (int)st;
    LeptrisDocument d = leptris_parse_file(
        LEPTRIS_XSD_CASES_DIR
        "/schG2-import-compose/schG2.xml", &st);
    ASSERT_NE(d, nullptr) << "status " << (int)st;
    EXPECT_EQ(leptris_xsd_validate(s, d), 1)
        << leptris_xsd_error_at(s, 0);
    for (size_t i = 0; i < leptris_xsd_error_count(s); i++)
        ADD_FAILURE() << leptris_xsd_error_at(s, i);
    leptris_document_free(d);
    leptris_xsd_free(s);
}

// leptris-rs#72 (W3C wildZ013b, msData/wildcards, expected VALID):
// the extension's wildcard lives inside a REFERENCED attributeGroup
// (attG2-51 under the extension element) — the deep capture must
// ride group refs in the extension branch too. The composed union
// (base ##other ∪ extension ##targetNamespace ##local b c) admits
// all five instance attribute namespaces.
TEST(XsdValidate, WildZ013bExtensionGroupRefWildcardValid) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile_file(
        LEPTRIS_XSD_CASES_DIR "/wildZ013-set/test328873.xsd", &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0) << "status " << (int)st;
    LeptrisDocument d = leptris_parse_file(
        LEPTRIS_XSD_CASES_DIR "/wildZ013-set/test328873b.xml", &st);
    ASSERT_NE(d, nullptr) << "status " << (int)st;
    EXPECT_EQ(leptris_xsd_validate(s, d), 1)
        << leptris_xsd_error_at(s, 0);
    for (size_t i = 0; i < leptris_xsd_error_count(s); i++)
        ADD_FAILURE() << leptris_xsd_error_at(s, i);
    leptris_document_free(d);
    leptris_xsd_free(s);
}

// leptris-rs#72 (W3C wildZ013c): BOTH wildcards live in the
// namespace-less IMPORT (attG1-61/attG2-61). Each resolves against
// its DECLARING unit's tns (absent), not the consuming schema's —
// ##other@absent ∪ {absent, b, c}@absent = ##any.
TEST(XsdValidate, WildZ013cCrossUnitImportUnionValid) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile_file(
        LEPTRIS_XSD_CASES_DIR "/wildZ013-set/test328873.xsd", &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0) << "status " << (int)st;
    LeptrisDocument d = leptris_parse_file(
        LEPTRIS_XSD_CASES_DIR "/wildZ013-set/test328873c.xml", &st);
    ASSERT_NE(d, nullptr) << "status " << (int)st;
    EXPECT_EQ(leptris_xsd_validate(s, d), 1)
        << leptris_xsd_error_at(s, 0);
    for (size_t i = 0; i < leptris_xsd_error_count(s); i++)
        ADD_FAILURE() << leptris_xsd_error_at(s, i);
    leptris_document_free(d);
    leptris_xsd_free(s);
}

// leptris-rs#73 (W3C attZ014a, version-contested): <xs:anyAttribute />
// without @namespace is a LIVE ##any (absent @namespace means ##any,
// the moxml#460 posture) — a and b admit through it and resolve
// against their global ID-typed declarations. XSD 1.0's
// one-ID-per-element rule then makes the instance INVALID (two
// ID-typed attributes on one element); XSD 1.1 lifted the rule.
TEST(XsdValidate, AttZ014aIdCountInvalid10) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile_file(
        LEPTRIS_XSD_CASES_DIR "/attZ014-set/attZ014a.xsd", &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0) << "status " << (int)st;
    LeptrisDocument d = leptris_parse_file(
        LEPTRIS_XSD_CASES_DIR "/attZ014-set/attZ014a.xml", &st);
    ASSERT_NE(d, nullptr) << "status " << (int)st;
    EXPECT_EQ(leptris_xsd_validate(s, d), 0);
    leptris_document_free(d);
    leptris_xsd_free(s);
}

// leptris-rs#73 (attZ014b): the declared att2 row is xs:ID and the
// wildcard-admitted b resolves to a global restriction of xs:ID —
// still two ID-typed attributes on the element. INVALID in 1.0.
TEST(XsdValidate, AttZ014bDeclaredAndAdmittedIdInvalid10) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile_file(
        LEPTRIS_XSD_CASES_DIR "/attZ014-set/attZ014b.xsd", &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0) << "status " << (int)st;
    LeptrisDocument d = leptris_parse_file(
        LEPTRIS_XSD_CASES_DIR "/attZ014-set/attZ014b.xml", &st);
    ASSERT_NE(d, nullptr) << "status " << (int)st;
    EXPECT_EQ(leptris_xsd_validate(s, d), 0);
    leptris_document_free(d);
    leptris_xsd_free(s);
}

// leptris-rs#73 (1.1 reading): the same shape under @version="1.1"
// is VALID — 1.1 lifted the one-ID-per-element constraint.
TEST(XsdValidate, AttZ014aVersion11ReadingIsValid) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile_file(
        LEPTRIS_XSD_CASES_DIR "/attZ014-set/attZ014a-11.xsd", &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0) << "status " << (int)st;
    LeptrisDocument d = leptris_parse_file(
        LEPTRIS_XSD_CASES_DIR "/attZ014-set/attZ014a.xml", &st);
    ASSERT_NE(d, nullptr) << "status " << (int)st;
    EXPECT_EQ(leptris_xsd_validate(s, d), 1)
        << leptris_xsd_error_at(s, 0);
    for (size_t i = 0; i < leptris_xsd_error_count(s); i++)
        ADD_FAILURE() << leptris_xsd_error_at(s, i);
    leptris_document_free(d);
    leptris_xsd_free(s);
}

// leptris-rs#74 (W3C stE065/066/096, msData/simpleType, valid): the
// element fixed constraint compares in the VALUE SPACE — a union
// maps each lexical through its first accepting member, so token
// collapse equates the trailing-blank fixed spelling, and a list
// itemizes on whitespace runs before per-item union comparison.
TEST(XsdValidate, Rs74UnionFixedValueSpaceValid) {
    LeptrisStatus st = LEPTRIS_OK;
    const char* cases[] = {"stE065", "stE066", "stE096"};
    for (const char* c : cases) {
        char path[256];
        snprintf(path, sizeof(path),
                 LEPTRIS_XSD_CASES_DIR "/rs74-union-fixed/%s.xsd", c);
        LeptrisXsdSchema s = leptris_xsd_compile_file(path, &st);
        ASSERT_NE(s, (LeptrisXsdSchema)0) << c << " status " << (int)st;
        snprintf(path, sizeof(path),
                 LEPTRIS_XSD_CASES_DIR "/rs74-union-fixed/%s.xml", c);
        LeptrisDocument d = leptris_parse_file(path, &st);
        ASSERT_NE(d, nullptr) << c << " status " << (int)st;
        EXPECT_EQ(leptris_xsd_validate(s, d), 1) << c << ": "
            << leptris_xsd_error_at(s, 0);
        leptris_document_free(d);
        leptris_xsd_free(s);
    }
}

// leptris-rs#74 teeth: a genuinely different value must still fail
// — the collapse reading equates whitespace spellings, not content.
TEST(XsdValidate, Rs74UnionFixedStillRejectsDifferentValues) {
    LeptrisStatus st = LEPTRIS_OK;
    const char* schema =
        "<xs:schema xmlns:xs='http://www.w3.org/2001/XMLSchema'>"
        "<xs:element name='root' fixed='abcd edfgh '>"
        " <xs:simpleType><xs:union memberTypes='xs:gYearMonth"
        " xs:token xs:normalizedString'/></xs:simpleType>"
        "</xs:element></xs:schema>";
    LeptrisXsdSchema s = leptris_xsd_compile(schema, strlen(schema), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0) << "status " << (int)st;
    const char* doc = "<root>wxyz pqrs</root>";
    LeptrisDocument d = leptris_parse_string(doc, strlen(doc), &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, d), 0);
    leptris_document_free(d);
    leptris_xsd_free(s);
}

// moxml#588 (issue #2207, suite simple001/simple002): the fixed
// value constraint is a VALUE constraint (XSD 1.0 §3.2.3/§4.3.1.2,
// 1.1 §3.2.3.1) — float/double compare in the datatype's VALUE
// space, so the infinity family's legal spellings all satisfy a
// fixed constraint naming any one of them ("INF"/"+INF"/"1E999"
// are one value; "-INF" is its own; NaN identifies with itself,
// the simple022 identity reading). Attributes and element content
// both ride the comparator; non-numeric types keep lexical
// comparison.
TEST(XsdValidate, AttrDoubleFixedInfAdmitsBothInfinitySpellings) {
    // the simple001.xsd shape (suite row v01: valid)
    const char* schema =
        "<xs:schema xmlns:xs='http://www.w3.org/2001/XMLSchema'>"
        "<xs:element name='doc'><xs:complexType><xs:sequence>"
        "<xs:element name='section'><xs:complexType>"
        "<xs:attribute name='ref' type='xs:double' fixed='+INF'/>"
        "</xs:complexType></xs:element>"
        "</xs:sequence></xs:complexType></xs:element>"
        "</xs:schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(schema, strlen(schema), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0) << "status " << (int)st;
    const char* valid[] = {"<doc><section ref='INF'/></doc>",
                           "<doc><section ref='+INF'/></doc>",
                           // overflow forms land on +infinity
                           "<doc><section ref='1E999'/></doc>"};
    for (const char* doc : valid) {
        LeptrisDocument d = leptris_parse_string(doc, strlen(doc), &st);
        ASSERT_NE(d, nullptr);
        EXPECT_EQ(leptris_xsd_validate(s, d), 1) << doc << ": "
            << leptris_xsd_error_at(s, 0);
        leptris_document_free(d);
    }
    const char* invalid[] = {"<doc><section ref='-INF'/></doc>",
                             "<doc><section ref='NaN'/></doc>",
                             "<doc><section ref='1'/></doc>"};
    for (const char* doc : invalid) {
        LeptrisDocument d = leptris_parse_string(doc, strlen(doc), &st);
        ASSERT_NE(d, nullptr);
        EXPECT_EQ(leptris_xsd_validate(s, d), 0) << doc;
        leptris_document_free(d);
    }
    leptris_xsd_free(s);
}

TEST(XsdValidate, AttrFloatFixedInfAdmitsBothInfinitySpellings) {
    // the simple002.xsd shape: xs:float rides the same value space
    const char* schema =
        "<xs:schema xmlns:xs='http://www.w3.org/2001/XMLSchema'>"
        "<xs:element name='doc'><xs:complexType><xs:sequence>"
        "<xs:element name='section'><xs:complexType>"
        "<xs:attribute name='ref' type='xs:float' fixed='INF'/>"
        "</xs:complexType></xs:element>"
        "</xs:sequence></xs:complexType></xs:element>"
        "</xs:schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(schema, strlen(schema), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0) << "status " << (int)st;
    const char* doc = "<doc><section ref='+INF'/></doc>";
    LeptrisDocument d = leptris_parse_string(doc, strlen(doc), &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, d), 1) << ": "
        << leptris_xsd_error_at(s, 0);
    leptris_document_free(d);
    const char* neg = "<doc><section ref='-INF'/></doc>";
    LeptrisDocument b = leptris_parse_string(neg, strlen(neg), &st);
    ASSERT_NE(b, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, b), 0);
    leptris_document_free(b);
    leptris_xsd_free(s);
}

TEST(XsdValidate, AttrDoubleFixedFiniteAndExponentialValueSpace) {
    const char* schema =
        "<xs:schema xmlns:xs='http://www.w3.org/2001/XMLSchema'>"
        "<xs:element name='r'><xs:complexType>"
        "<xs:attribute name='v' type='xs:double' fixed='1E30'/>"
        "</xs:complexType></xs:element>"
        "</xs:schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(schema, strlen(schema), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0) << "status " << (int)st;
    const char* valid[] = {"<r v='1e+30'/>", "<r v='10E29'/>",
                           "<r v='1000000000000000000000000000000'/>"};
    for (const char* doc : valid) {
        LeptrisDocument d = leptris_parse_string(doc, strlen(doc), &st);
        ASSERT_NE(d, nullptr);
        EXPECT_EQ(leptris_xsd_validate(s, d), 1) << doc << ": "
            << leptris_xsd_error_at(s, 0);
        leptris_document_free(d);
    }
    const char* neg = "<r v='1.5'/>";
    LeptrisDocument b = leptris_parse_string(neg, strlen(neg), &st);
    ASSERT_NE(b, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, b), 0);
    leptris_document_free(b);
    leptris_xsd_free(s);
}

TEST(XsdValidate, AttrDoubleFixedNaNAdmitsOnlyNaN) {
    const char* schema =
        "<xs:schema xmlns:xs='http://www.w3.org/2001/XMLSchema'>"
        "<xs:element name='r'><xs:complexType>"
        "<xs:attribute name='v' type='xs:double' fixed='NaN'/>"
        "</xs:complexType></xs:element>"
        "</xs:schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(schema, strlen(schema), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0) << "status " << (int)st;
    const char* doc = "<r v='NaN'/>";
    LeptrisDocument d = leptris_parse_string(doc, strlen(doc), &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, d), 1) << ": "
        << leptris_xsd_error_at(s, 0);
    leptris_document_free(d);
    const char* neg = "<r v='INF'/>";
    LeptrisDocument b = leptris_parse_string(neg, strlen(neg), &st);
    ASSERT_NE(b, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, b), 0);
    leptris_document_free(b);
    leptris_xsd_free(s);
}

TEST(XsdValidate, AttrRestrictionChainRidesTheNumericTerminal) {
    // a user simpleType restricting xs:double resolves its terminal —
    // the fixed compare stays in the datatype's value space
    const char* schema =
        "<xs:schema xmlns:xs='http://www.w3.org/2001/XMLSchema'>"
        "<xs:simpleType name='myDouble'>"
        "<xs:restriction base='xs:double'/>"
        "</xs:simpleType>"
        "<xs:element name='r'><xs:complexType>"
        "<xs:attribute name='v' type='myDouble' fixed='-INF'/>"
        "</xs:complexType></xs:element>"
        "</xs:schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(schema, strlen(schema), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0) << "status " << (int)st;
    // -1E999 overflows to -infinity: the same VALUE as the fixed
    // spelling, a different lexical — the chain's terminal governs
    const char* doc = "<r v='-1E999'/>";
    LeptrisDocument d = leptris_parse_string(doc, strlen(doc), &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, d), 1) << ": "
        << leptris_xsd_error_at(s, 0);
    leptris_document_free(d);
    const char* neg = "<r v='INF'/>";
    LeptrisDocument b = leptris_parse_string(neg, strlen(neg), &st);
    ASSERT_NE(b, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, b), 0);
    leptris_document_free(b);
    leptris_xsd_free(s);
}

TEST(XsdValidate, ElementDoubleFixedInfAdmitsBothInfinitySpellings) {
    // the element-content fixed constraint rides the same comparator
    const char* schema =
        "<xs:schema xmlns:xs='http://www.w3.org/2001/XMLSchema'>"
        "<xs:element name='p' type='xs:double' fixed='+INF'/>"
        "</xs:schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(schema, strlen(schema), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0) << "status " << (int)st;
    const char* valid[] = {"<p>INF</p>", "<p>+INF</p>", "<p>1E999</p>"};
    for (const char* doc : valid) {
        LeptrisDocument d = leptris_parse_string(doc, strlen(doc), &st);
        ASSERT_NE(d, nullptr);
        EXPECT_EQ(leptris_xsd_validate(s, d), 1) << doc << ": "
            << leptris_xsd_error_at(s, 0);
        leptris_document_free(d);
    }
    const char* invalid[] = {"<p>-INF</p>", "<p>NaN</p>"};
    for (const char* doc : invalid) {
        LeptrisDocument d = leptris_parse_string(doc, strlen(doc), &st);
        ASSERT_NE(d, nullptr);
        EXPECT_EQ(leptris_xsd_validate(s, d), 0) << doc;
        leptris_document_free(d);
    }
    leptris_xsd_free(s);
}

TEST(XsdValidate, NonNumericFixedKeepsLexicalComparison) {
    const char* schema =
        "<xs:schema xmlns:xs='http://www.w3.org/2001/XMLSchema'>"
        "<xs:element name='r'><xs:complexType>"
        "<xs:attribute name='v' type='xs:string' fixed='abc'/>"
        "</xs:complexType></xs:element>"
        "</xs:schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(schema, strlen(schema), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0) << "status " << (int)st;
    const char* doc = "<r v='abc'/>";
    LeptrisDocument d = leptris_parse_string(doc, strlen(doc), &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, d), 1);
    leptris_document_free(d);
    // a different string is a different value — no numeric reading
    const char* neg = "<r v='abd'/>";
    LeptrisDocument b = leptris_parse_string(neg, strlen(neg), &st);
    ASSERT_NE(b, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, b), 0);
    leptris_document_free(b);
    leptris_xsd_free(s);
}

// moxml#545 (W3C attgC035-038, msData/attributeGroup, valid): an
// attributeGroup-redefine body that refs its OWN name means the
// ORIGINAL group (XSD 1.0 §4.2.2) — the name-keyed slot holds the
// redefining body, and the original's members must splice into the
// composition (att1 reaches through the .red unit, imp:att4 through
// the imported bar; attgC038 chains two redefines).
TEST(XsdValidate, AttgCRedefineHookMembersAdmitted) {
    LeptrisStatus st = LEPTRIS_OK;
    const char* cases[] = {"attgC035", "attgC036", "attgC037",
                           "attgC038"};
    for (const char* c : cases) {
        char path[256];
        snprintf(path, sizeof(path),
                 LEPTRIS_XSD_CASES_DIR "/attgC-redefine/%s.xsd", c);
        LeptrisXsdSchema s = leptris_xsd_compile_file(path, &st);
        ASSERT_NE(s, (LeptrisXsdSchema)0) << c << " status " << (int)st;
        snprintf(path, sizeof(path),
                 LEPTRIS_XSD_CASES_DIR "/attgC-redefine/%s.xml", c);
        LeptrisDocument d = leptris_parse_file(path, &st);
        ASSERT_NE(d, nullptr) << c << " status " << (int)st;
        EXPECT_EQ(leptris_xsd_validate(s, d), 1) << c << ": "
            << leptris_xsd_error_at(s, 0);
        for (size_t i = 0; i < leptris_xsd_error_count(s); i++)
            ADD_FAILURE() << c << ": " << leptris_xsd_error_at(s, i);
        leptris_document_free(d);
        leptris_xsd_free(s);
    }
}

TEST(XsdValidate, ValidDocumentPasses) {
    EXPECT_EQ(validate_doc(k_v_schema,
                           "<rows version=\"2\" status=\"ok\">"
                           "<id>7</id><name>abc</name></rows>"), 1);
    EXPECT_EQ(validate_doc(k_v_schema, "<count>3</count>"), 1);
}

// moxml#466: an xs:all with minOccurs="0" may be ABSENT — an empty
// instance validates even when its particles carry min=1 (the
// mgAa003/mgD013 corpus shapes).
TEST(XsdValidate, AllMinOccursZeroMayBeAbsent) {
    const char* sch =
        "<xsd:schema xmlns:xsd=\"http://www.w3.org/2001/XMLSchema\">"
        "<xsd:element name=\"doc\" type=\"foo\"/>"
        "<xsd:complexType name=\"foo\">"
        "<xsd:all minOccurs=\"0\">"
        "<xsd:element name=\"t1\"/>"
        "</xsd:all></xsd:complexType>"
        "</xsd:schema>";
    EXPECT_EQ(validate_doc(sch, "<doc/>"), 1);
    EXPECT_EQ(validate_doc(sch, "<doc><t1/></doc>"), 1);
    EXPECT_EQ(validate_doc(sch, "<doc><t1/><t1/></doc>"), 0);
}

TEST(XsdValidate, AllMinOccursZeroAbsentWithRequiredParticles) {
    const char* sch =
        "<xsd:schema xmlns:xsd=\"http://www.w3.org/2001/XMLSchema\">"
        "<xsd:element name=\"root\">"
        "<xsd:complexType><xsd:choice minOccurs=\"1\""
        " maxOccurs=\"unbounded\">"
        "<xsd:element name=\"elt1\">"
        "<xsd:complexType>"
        "<xsd:all minOccurs=\"0\">"
        "<xsd:element name=\"elt2\"/>"
        "<xsd:element name=\"elt3\"/>"
        "<xsd:element name=\"elt4\"/>"
        "</xsd:all></xsd:complexType>"
        "</xsd:element>"
        "</xsd:choice></xsd:complexType>"
        "</xsd:element></xsd:schema>";
    EXPECT_EQ(validate_doc(sch, "<root><elt1/></root>"), 1);
    EXPECT_EQ(validate_doc(
                  sch, "<root><elt1><elt2/><elt3/><elt4/></elt1>"
                       "</root>"), 1);
    EXPECT_EQ(validate_doc(
                  sch, "<root><elt1><elt2/></elt1></root>"), 0);
}

// W3C XSD suite msData/regex/reG17: a simple-typed element's EMPTY
// content is still a lexical value — "" must face the pattern facet
// and the builtin path alike (xmllint: '' fails [a-z]+ and
// xs:integer; whitespace-only and self-closing shapes too). The
// `text && *text` guard silently accepted every empty simple-typed
// element.
TEST(XsdValidate, EmptyContentFacesSimpleTypeFacets) {
    const char* sch =
        "<xsd:schema xmlns:xsd=\"http://www.w3.org/2001/XMLSchema\">"
        "<xsd:element name=\"doc\"><xsd:complexType>"
        "<xsd:choice maxOccurs=\"unbounded\">"
        "<xsd:element name=\"e\" type=\"xsd:integer\"/>"
        "<xsd:element name=\"p\" type=\"pat\"/>"
        "</xsd:choice></xsd:complexType></xsd:element>"
        "<xsd:simpleType name=\"pat\"><xsd:restriction"
        " base=\"xsd:string\">"
        "<xsd:pattern value=\"[a-z]+\"/></xsd:restriction>"
        "</xsd:simpleType></xsd:schema>";
    EXPECT_EQ(validate_doc(sch, "<doc><e></e></doc>"), 0);
    EXPECT_EQ(validate_doc(sch, "<doc><e/></doc>"), 0);
    EXPECT_EQ(validate_doc(sch, "<doc><p></p></doc>"), 0);
    EXPECT_EQ(validate_doc(sch, "<doc><e>  </e></doc>"), 0);
    EXPECT_EQ(validate_doc(sch, "<doc><e>5</e></doc>"), 1);
    EXPECT_EQ(validate_doc(sch, "<doc><p>abc</p></doc>"), 1);
}

// W3C XSD suite msData/regex/p2: a complexType with attributes
// only has EMPTY content — character data violates it (XSD 1.0
// §3.3.4: whitespace-only text stays legal). The suite instance
// <elem>abc</elem> [invalid].
TEST(XsdValidate, EmptyContentModelRejectsText) {
    const char* sch =
        "<xsd:schema xmlns:xsd=\"http://www.w3.org/2001/XMLSchema\">"
        "<xsd:element name=\"doc\"><xsd:complexType>"
        "<xsd:sequence><xsd:element name=\"e\" type=\"att-only\"/>"
        "</xsd:sequence></xsd:complexType></xsd:element>"
        "<xsd:complexType name=\"att-only\">"
        "<xsd:attribute name=\"a\" type=\"xsd:integer\"/>"
        "</xsd:complexType></xsd:schema>";
    EXPECT_EQ(validate_doc(sch, "<doc><e a=\"9\"/></doc>"), 1);
    EXPECT_EQ(validate_doc(sch, "<doc><e/></doc>"), 1);
    /* the oracle rejects even whitespace-only character content
     * for an empty content type (libxml2-compat, #1691 law) */
    EXPECT_EQ(validate_doc(sch, "<doc><e>  </e></doc>"), 0);
    EXPECT_EQ(validate_doc(sch, "<doc><e>abc</e></doc>"), 0);
}

// leptris-rs#26 (XSD 1.0 §3.3.3): xsi:nil="true" requires EMPTY
// content — the content model is NOT applied to nilled elements
// (particlesIa002: e1 nillable minOccurs=2 under an all(a,b)
// model, both instances empty+nilled [valid]; QFE1700g2).
TEST(XsdValidate, NilledElementSkipsContentModel) {
    const char* sch =
        "<xsd:schema xmlns:xsd=\"http://www.w3.org/2001/XMLSchema\""
        " xmlns:x=\"http://xsdtesting\""
        " targetNamespace=\"http://xsdtesting\""
        " elementFormDefault=\"qualified\">"
        "<xsd:complexType name=\"t1\"><xsd:all>"
        "<xsd:element name=\"a\"/><xsd:element name=\"b\"/>"
        "</xsd:all></xsd:complexType>"
        "<xsd:element name=\"doc\"><xsd:complexType>"
        "<xsd:sequence>"
        "<xsd:element name=\"e1\" minOccurs=\"2\" maxOccurs=\"2\""
        " type=\"x:t1\" nillable=\"true\"/>"
        "</xsd:sequence></xsd:complexType></xsd:element>"
        "</xsd:schema>";
    const char* inst =
        "<?xml version=\"1.0\"?>\n"
        "<x:doc xmlns:x=\"http://xsdtesting\""
        " xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\">"
        "<x:e1 xsi:nil=\"true\"/><x:e1 xsi:nil=\"true\"/>"
        "</x:doc>";
    EXPECT_EQ(validate_doc(sch, inst), 1);
    /* nilled with content is a violation */
    EXPECT_EQ(validate_doc(sch,
        "<x:doc xmlns:x=\"http://xsdtesting\""
        " xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\">"
        "<x:e1 xsi:nil=\"true\">x</x:e1>"
        "<x:e1 xsi:nil=\"true\"/></x:doc>"), 0);
    /* non-nilled still faces the model */
    EXPECT_EQ(validate_doc(sch,
        "<x:doc xmlns:x=\"http://xsdtesting\""
        " xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\">"
        "<x:e1/><x:e1/></x:doc>"), 0);
}

// leptris-rs#29 (elemZ002): XSD §4.3.6 fixes whiteSpace=collapse
// on EVERY builtin except string (preserve) and normalizedString
// (replace) — the xsi:type override path must collapse integer
// content like the declared path (oracle validates the instance).
TEST(XsdValidate, BuiltinCollapseCoversNonStringBuiltins) {
    const char* sch =
        "<xsd:schema xmlns:xsd=\"http://www.w3.org/2001/XMLSchema\">"
        "<xsd:element name=\"root\" type=\"xsd:decimal\"/>"
        "</xsd:schema>";
    /* the exact elemZ002 shape: override + whitespace-wrapped */
    EXPECT_EQ(validate_doc(sch,
        "<?xml version=\"1.0\"?>\n"
        "<root xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\""
        " xmlns:xsd=\"http://www.w3.org/2001/XMLSchema\""
        " xsi:type=\"xsd:integer\">\n    123451234\n</root>"), 1);
    /* the declared path too (no override) */
    EXPECT_EQ(validate_doc(sch,
        "<root xmlns:xsd=\"http://www.w3.org/2001/XMLSchema\""
        ">  12345  </root>"), 1);
    /* collapse does not repair an internal double space into a
     * valid integer */
    EXPECT_EQ(validate_doc(sch,
        "<root xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\""
        " xmlns:xsd=\"http://www.w3.org/2001/XMLSchema\""
        " xsi:type=\"xsd:integer\">12  345</root>"), 0);
    /* #2184 (§3.3.4.3 cl. 4.2 substitutability): boolean does NOT
     * substitute for the decimal selected type (no derivation, no
     * cast arm) — the override fails and assessment falls back to
     * the selected type, where " true " is not a decimal. The
     * collapse-on-override intent stays pinned by the integer case
     * above (integer DERIVES from decimal). */
    EXPECT_EQ(validate_doc(sch,
        "<root xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\""
        " xmlns:xsd=\"http://www.w3.org/2001/XMLSchema\""
        " xsi:type=\"xsd:boolean\"> true </root>"), 0);
}

// leptris-rs#27 (XSD §4.3.5 + App. E): enumeration membership over
// the temporal value spaces compares VALUES, not lexicals —
// "2002-01-01T12:01:01+00:00" equals "2002-01-01T12:01:01Z"
// (dateTime_enumeration005a/b); time/date normalize the zero
// timezone spelling the same way.
TEST(XsdDatatypes, TemporalEnumerationComparesByValue) {
    const char xsd[] =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:simpleType name=\"dt\"><xs:restriction base=\"xs:dateTime\">"
        "<xs:enumeration value=\"2002-01-01T12:01:01Z\"/>"
        "</xs:restriction></xs:simpleType>"
        "<xs:simpleType name=\"tm\"><xs:restriction base=\"xs:time\">"
        "<xs:enumeration value=\"12:01:01Z\"/>"
        "</xs:restriction></xs:simpleType>"
        "</xs:schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(xsd, strlen(xsd), &st);
    ASSERT_EQ(st, LEPTRIS_OK);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    /* the exact 005a/005b shape: Z in the facet, +00:00 in the doc */
    EXPECT_EQ(leptris_xsd_simple_valid(
                  s, "dt", "2002-01-01T12:01:01+00:00"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "dt", "2002-01-01T12:01:01Z"),
              1);
    /* a shifted-but-equal instant is the same VALUE (App. E):
     * 07:01:01-05:00 == 12:01:01Z */
    EXPECT_EQ(leptris_xsd_simple_valid(
                  s, "dt", "2002-01-01T07:01:01-05:00"), 1);
    /* a different instant stays out */
    EXPECT_EQ(leptris_xsd_simple_valid(
                  s, "dt", "2002-01-01T12:01:02Z"), 0);
    /* time compares by INSTANT too (zone206: the enumerated
     * 07:00:00Z admits 02:00:00-05:00) — the tz is normalized
     * before the value comparison */
    EXPECT_EQ(leptris_xsd_simple_valid(s, "tm", "12:01:01+00:00"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "tm", "13:01:01+01:00"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "tm", "12:01:02+00:00"), 0);
    leptris_xsd_free(s);
}

// W3C XSD suite msData/element/elemZ020: particle typing is
// NAMESPACE-aware. A form="unqualified" local particle types only
// no-namespace children; a namespaced child of the same local name
// types through its own (substitution-member) declaration. The
// first-name-match DFS bound BOTH to whichever same-name particle
// it saw first (elemZ020: 'true' failed xsd:int, '123' failed
// xsd:boolean).
TEST(XsdValidate, ParticleTypingIsNamespaceAware) {
    const char* sch =
        "<xsd:schema xmlns:xsd=\"http://www.w3.org/2001/XMLSchema\""
        " elementFormDefault=\"qualified\" targetNamespace=\"foo\""
        " xmlns=\"foo\">"
        "<xsd:element name=\"e1\" type=\"xsd:boolean\"/>"
        "<xsd:element name=\"foo\" substitutionGroup=\"e1\""
        " type=\"xsd:boolean\"/>"
        "<xsd:element name=\"root\" type=\"B\"/>"
        "<xsd:complexType name=\"B\">"
        "<xsd:choice maxOccurs=\"1000\">"
        "<xsd:element ref=\"e1\"/>"
        "<xsd:element name=\"foo\" type=\"xsd:int\""
        " form=\"unqualified\"/>"
        "</xsd:choice></xsd:complexType></xsd:schema>";
    /* namespaced member: typed by its own boolean declaration */
    EXPECT_EQ(validate_doc(sch,
        "<?xml version=\"1.0\"?>\n"
        "<foo:root xmlns:foo=\"foo\"><foo:foo>true</foo:foo>"
        "</foo:root>"), 1);
    /* no-namespace child: typed by the unqualified local particle */
    EXPECT_EQ(validate_doc(sch,
        "<?xml version=\"1.0\"?>\n"
        "<foo:root xmlns:foo=\"foo\"><foo>123</foo></foo:root>"), 1);
    /* the full suite doc: both shapes interleaved [valid] */
    EXPECT_EQ(validate_doc(sch,
        "<?xml version=\"1.0\"?>\n"
        "<foo:root xmlns:foo=\"foo\"><foo:foo>true</foo:foo>"
        "<foo>123</foo><foo:foo>true</foo:foo><foo>123</foo>"
        "</foo:root>"), 1);
    /* wrong content for each binding still rejects */
    EXPECT_EQ(validate_doc(sch,
        "<?xml version=\"1.0\"?>\n"
        "<foo:root xmlns:foo=\"foo\"><foo:foo>123</foo:foo>"
        "</foo:root>"), 0);
    EXPECT_EQ(validate_doc(sch,
        "<?xml version=\"1.0\"?>\n"
        "<foo:root xmlns:foo=\"foo\"><foo>true</foo></foo:root>"), 0);
}

TEST(XsdValidate, ContentModelViolationReports) {
    EXPECT_EQ(validate_doc(k_v_schema,
                           "<rows version=\"1\">"
                           "<name>abc</name><id>7</id></rows>"), 0);
}

TEST(XsdValidate, RequiredAttributeAbsentReports) {
    int r = validate_doc(k_v_schema, "<rows><id>7</id><name>a</name></rows>");
    EXPECT_EQ(r, 0);
}

TEST(XsdValidate, AttributeTypeViolationReports) {
    EXPECT_EQ(validate_doc(k_v_schema,
                           "<rows version=\"x\"><id>7</id>"
                           "<name>a</name></rows>"), 0);
}

TEST(XsdValidate, ElementTextTypeViolationReports) {
    EXPECT_EQ(validate_doc(k_v_schema, "<count>-2</count>"), 0);
    EXPECT_EQ(validate_doc(k_v_schema, "<count>0</count>"), 0);
}

TEST(XsdValidate, ChildElementTypeViolationReports) {
    EXPECT_EQ(validate_doc(k_v_schema,
                           "<rows version=\"1\">"
                           "<id>nan</id><name>a</name></rows>"), 0);
}

TEST(XsdValidate, ErrorsEnumerate) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s =
        leptris_xsd_compile(k_v_schema, strlen(k_v_schema), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    const char* bad = "<rows><id>nan</id><name>a</name></rows>";
    LeptrisDocument d = leptris_parse_string(bad, strlen(bad), &st);
    ASSERT_NE(d, nullptr);
    int r = leptris_xsd_validate(s, d);
    EXPECT_EQ(r, 0);
    EXPECT_GE(leptris_xsd_error_count(s), 1u);
    const char* first = leptris_xsd_error_at(s, 0);
    EXPECT_NE(first, nullptr);
    EXPECT_EQ(leptris_xsd_error_at(s, 99), nullptr);
    leptris_document_free(d);
    leptris_xsd_free(s);
}

TEST(XsdValidate, NullTolerant) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s =
        leptris_xsd_compile(k_v_schema, strlen(k_v_schema), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    EXPECT_EQ(leptris_xsd_validate(NULL, NULL), -1);
    EXPECT_EQ(leptris_xsd_validate(s, NULL), -1);
    EXPECT_EQ(leptris_xsd_error_count(NULL), 0u);
    EXPECT_EQ(leptris_xsd_error_at(NULL, 0), nullptr);
    leptris_xsd_free(s);
}

}  // namespace

// ---- #1592: inline anonymous types ---------------------------------
namespace {

const char* k_anon_schema =
    "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
    "<xs:element name=\"book\">"
    "<xs:complexType>"
    "<xs:sequence>"
    "<xs:element name=\"title\" type=\"xs:token\"/>"
    "<xs:element name=\"author\" type=\"xs:token\"/>"
    "</xs:sequence>"
    "</xs:complexType>"
    "</xs:element>"
    "</xs:schema>";

TEST(XsdContent, AnonymousInlineComplexTypeCaptured) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s =
        leptris_xsd_compile(k_anon_schema, strlen(k_anon_schema), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    /* the issue's exact symptom: content_valid answered -1 */
    const char* good[] = {"title", "author"};
    EXPECT_EQ(leptris_xsd_content_valid(s, "book", good, NULL, 2), 1);
    const char* bad[] = {"author", "author", "isbn"};
    EXPECT_EQ(leptris_xsd_content_valid(s, "book", bad, NULL, 3), 0);
    const char* miss[] = {"author"};
    EXPECT_EQ(leptris_xsd_content_valid(s, "book", miss, NULL, 1), 0);
    leptris_xsd_free(s);
}

TEST(XsdValidate, AnonymousInlineValidatesEndToEnd) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s =
        leptris_xsd_compile(k_anon_schema, strlen(k_anon_schema), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    const char* good_x = "<book><title>t</title><author>a</author></book>";
    LeptrisDocument good =
        leptris_parse_string(good_x, strlen(good_x), &st);
    ASSERT_NE(good, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, good), 1);
    leptris_document_free(good);
    /* the issue's instance: missing title, out-of-model isbn */
    const char* bad_x =
        "<book><author/><author/><isbn>9</isbn></book>";
    LeptrisDocument bad = leptris_parse_string(bad_x, strlen(bad_x), &st);
    ASSERT_NE(bad, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, bad), 0);
    EXPECT_GE(leptris_xsd_error_count(s), 1u);
    leptris_document_free(bad);
    leptris_xsd_free(s);
}

/* leptris#1871: a local particle declaration is a component distinct
 * from a global element of the same name. Per Element Locally Valid
 * (Complex Type) the particle's own declaration governs its instance
 * element — an anonymous local type must not be assessed as the
 * global declaration's type. */
TEST(XsdValidate, LocalAnonymousTypeShadowsGlobalSameNameElement) {
    const char* sch =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
        " targetNamespace=\"urn:t\" xmlns:t=\"urn:t\""
        " elementFormDefault=\"qualified\">"
        "<xs:complexType name=\"full\"><xs:sequence>"
        "<xs:element name=\"code\" type=\"xs:string\"/>"
        "</xs:sequence></xs:complexType>"
        "<xs:element name=\"widget\" type=\"t:full\"/>"
        "<xs:complexType name=\"holder\"><xs:sequence>"
        "<xs:element name=\"widget\">"
        "<xs:complexType>"
        "<xs:attribute name=\"ref\" type=\"xs:IDREF\" use=\"optional\"/>"
        "</xs:complexType>"
        "</xs:element>"
        "</xs:sequence></xs:complexType>"
        "<xs:element name=\"holder\" type=\"t:holder\"/>"
        "</xs:schema>";
    /* the issue's instance: the local empty-content type still admits
     * the attribute-only shape — the shadowing verdict is unchanged;
     * the document is now INVALID only because #2184 enforces the
     * §C.4 ID/IDREF integrity the type declares (ref is xs:IDREF and
     * no ID w1 exists anywhere; libxml2 rejects the same shape). The
     * shadowing pins below are untouched. */
    EXPECT_EQ(validate_doc(
                  sch, "<t:holder xmlns:t=\"urn:t\">"
                       "<widget ref=\"w1\"/></t:holder>"), 0);
    /* the local type forbids children the global type would allow */
    EXPECT_EQ(validate_doc(
                  sch, "<t:holder xmlns:t=\"urn:t\">"
                       "<widget><code>c</code></widget></t:holder>"), 0);
    /* top-level widgets still assess against the global declaration */
    EXPECT_EQ(validate_doc(
                  sch, "<t:widget xmlns:t=\"urn:t\"><code>c</code>"
                       "</t:widget>"), 1);
    EXPECT_EQ(validate_doc(sch, "<t:widget xmlns:t=\"urn:t\"/>"), 0);
}

/* Two elements each declare an inline anonymous simpleType on an
 * attribute of the same name, with DIFFERENT enumerations (the NISO
 * STS TBX module shape: five elements, one @value each). The slots
 * must stay per declaration — a key on the attribute name alone
 * merged them, and every declaration but the last-captured assessed
 * its instances against the wrong enumeration. */
TEST(XsdValidate, InlineAttributeSimpleTypeSlotIsPerDeclaration) {
    const char* sch =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:element name=\"gender\"><xs:complexType>"
        "<xs:attribute name=\"value\" use=\"required\"><xs:simpleType>"
        "<xs:restriction base=\"xs:NMTOKEN\">"
        "<xs:enumeration value=\"masculine\"/>"
        "<xs:enumeration value=\"feminine\"/>"
        "</xs:restriction></xs:simpleType></xs:attribute>"
        "</xs:complexType></xs:element>"
        "<xs:element name=\"auth\"><xs:complexType>"
        "<xs:attribute name=\"value\" use=\"required\"><xs:simpleType>"
        "<xs:restriction base=\"xs:NMTOKEN\">"
        "<xs:enumeration value=\"admittedTerm\"/>"
        "<xs:enumeration value=\"preferredTerm\"/>"
        "</xs:restriction></xs:simpleType></xs:attribute>"
        "</xs:complexType></xs:element>"
        "<xs:element name=\"root\"><xs:complexType>"
        "<xs:choice minOccurs=\"0\" maxOccurs=\"unbounded\">"
        "<xs:element ref=\"gender\"/><xs:element ref=\"auth\"/>"
        "</xs:choice></xs:complexType></xs:element>"
        "</xs:schema>";
    /* each declaration's own enumeration admits its values */
    EXPECT_EQ(validate_doc(
                  sch, "<root><gender value=\"masculine\"/>"
                       "<auth value=\"preferredTerm\"/></root>"), 1);
    EXPECT_EQ(validate_doc(
                  sch, "<root><gender value=\"feminine\"/></root>"), 1);
    EXPECT_EQ(validate_doc(
                  sch, "<root><auth value=\"admittedTerm\"/></root>"), 1);
    /* and still rejects the other declaration's */
    EXPECT_EQ(validate_doc(
                  sch, "<root><gender value=\"preferredTerm\"/></root>"), 0);
    EXPECT_EQ(validate_doc(
                  sch, "<root><auth value=\"masculine\"/></root>"), 0);
}

TEST(XsdDatatypes, AnonymousInlineSimpleTypeOnParticle) {
    LeptrisStatus st = LEPTRIS_OK;
    const char* xsd =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:complexType name=\"t\">"
        "<xs:sequence>"
        "<xs:element name=\"score\">"
        "<xs:simpleType>"
        "<xs:restriction base=\"xs:integer\">"
        "<xs:minInclusive value=\"1\"/>"
        "</xs:restriction>"
        "</xs:simpleType>"
        "</xs:element>"
        "</xs:sequence></xs:complexType>"
        "<xs:element name=\"game\" type=\"t\"/>"
        "</xs:schema>";
    LeptrisXsdSchema s = leptris_xsd_compile(xsd, strlen(xsd), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    const char* good_x = "<game><score>9</score></game>";
    LeptrisDocument good = leptris_parse_string(good_x, strlen(good_x), &st);
    ASSERT_NE(good, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, good), 1);
    leptris_document_free(good);
    const char* bad_x = "<game><score>0</score></game>";
    LeptrisDocument bad = leptris_parse_string(bad_x, strlen(bad_x), &st);
    ASSERT_NE(bad, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, bad), 0);
    leptris_document_free(bad);
    /* the synthesized slot resolves directly too */
    EXPECT_EQ(leptris_xsd_simple_valid(s, "element:score", "9"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "element:score", "0"), 0);
    leptris_xsd_free(s);
}

}  // namespace

// ---- slice 6: identity constraints ---------------------------------
namespace {

const char* k_ic_schema =
    "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
    "<xs:element name=\"catalog\">"
    "<xs:complexType>"
    "<xs:sequence>"
    "<xs:element name=\"product\" maxOccurs=\"unbounded\">"
    "<xs:complexType>"
    "<xs:sequence>"
    "<xs:element name=\"partNum\" type=\"xs:string\"/>"
    "</xs:sequence>"
    "<xs:attribute name=\"id\" type=\"xs:string\" use=\"required\"/>"
    "</xs:complexType>"
    "</xs:element>"
    "</xs:sequence>"
    "</xs:complexType>"
    "<xs:key name=\"productId\">"
    "<xs:selector xpath=\"product\"/>"
    "<xs:field xpath=\"@id\"/>"
    "</xs:key>"
    "<xs:keyref name=\"productRef\" refer=\"productId\">"
    "<xs:selector xpath=\"product\"/>"
    "<xs:field xpath=\"partNum\"/>"
    "</xs:keyref>"
    "</xs:element>"
    "</xs:schema>";

TEST(XsdIc, UniqueKeysValidate) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s =
        leptris_xsd_compile(k_ic_schema, strlen(k_ic_schema), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    const char* xml =
        "<catalog>"
        "<product id=\"A1\"><partNum>A1</partNum></product>"
        "<product id=\"B2\"><partNum>B2</partNum></product>"
        "</catalog>";
    LeptrisDocument d = leptris_parse_string(xml, strlen(xml), &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, d), 1)
        << (leptris_xsd_error_count(s) ? leptris_xsd_error_at(s, 0) : "");
    leptris_document_free(d);
    leptris_xsd_free(s);
}

TEST(XsdIc, DuplicateKeyReports) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s =
        leptris_xsd_compile(k_ic_schema, strlen(k_ic_schema), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    const char* xml =
        "<catalog>"
        "<product id=\"A1\"><partNum>A1</partNum></product>"
        "<product id=\"A1\"><partNum>zz</partNum></product>"
        "</catalog>";
    LeptrisDocument d = leptris_parse_string(xml, strlen(xml), &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, d), 0);
    size_t n = leptris_xsd_error_count(s);
    int saw_dup = 0;
    for (size_t i = 0; i < n; i++) {
        const char* e = leptris_xsd_error_at(s, i);
        if (e && strstr(e, "duplicate")) saw_dup = 1;
    }
    EXPECT_TRUE(saw_dup);
    leptris_document_free(d);
    leptris_xsd_free(s);
}

TEST(XsdIc, UnresolvedKeyrefReports) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s =
        leptris_xsd_compile(k_ic_schema, strlen(k_ic_schema), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    const char* xml =
        "<catalog>"
        "<product id=\"A1\"><partNum>NOPE</partNum></product>"
        "</catalog>";
    LeptrisDocument d = leptris_parse_string(xml, strlen(xml), &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, d), 0);
    size_t n = leptris_xsd_error_count(s);
    int saw_ref = 0;
    for (size_t i = 0; i < n; i++) {
        const char* e = leptris_xsd_error_at(s, i);
        if (e && strstr(e, "keyref")) saw_ref = 1;
    }
    EXPECT_TRUE(saw_ref);
    leptris_document_free(d);
    leptris_xsd_free(s);
}

TEST(XsdIc, KeyRequiresFieldValues) {
    LeptrisStatus st = LEPTRIS_OK;
    const char* xsd =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:element name=\"r\">"
        "<xs:complexType><xs:sequence>"
        "<xs:element name=\"item\" maxOccurs=\"unbounded\"/>"
        "</xs:sequence></xs:complexType>"
        "<xs:key name=\"k\">"
        "<xs:selector xpath=\"item\"/>"
        "<xs:field xpath=\"@id\"/>"
        "</xs:key>"
        "</xs:element></xs:schema>";
    LeptrisXsdSchema s = leptris_xsd_compile(xsd, strlen(xsd), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    const char* xml = "<r><item/><item id=\"a\"/></r>";
    LeptrisDocument d = leptris_parse_string(xml, strlen(xml), &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, d), 0); /* missing field */
    leptris_document_free(d);
    leptris_xsd_free(s);
}

}  // namespace

// ---- local particle declarations -----------------------------------
namespace {

/* item is declared ONLY as a particle of orderT — no global
 * xs:element named item exists — so its attributes and children
 * must validate against itemT's rows through the particle's type. */
const char* k_local_schema =
    "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
    "<xs:complexType name=\"itemT\">"
    "<xs:sequence>"
    "<xs:element name=\"sku\" type=\"xs:token\"/>"
    "<xs:element name=\"qty\" type=\"xs:integer\"/>"
    "</xs:sequence>"
    "<xs:attribute name=\"id\" type=\"xs:integer\" use=\"required\"/>"
    "</xs:complexType>"
    "<xs:complexType name=\"orderT\">"
    "<xs:sequence>"
    "<xs:element name=\"item\" type=\"itemT\" maxOccurs=\"unbounded\"/>"
    "</xs:sequence>"
    "<xs:attribute name=\"ref\" type=\"xs:string\"/>"
    "</xs:complexType>"
    "<xs:element name=\"order\" type=\"orderT\"/>"
    "</xs:schema>";

TEST(XsdLocal, LocalChildAttributesValidate) {
    EXPECT_EQ(validate_doc(k_local_schema,
                           "<order><item id=\"5\"><sku>a</sku>"
                           "<qty>2</qty></item></order>"), 1);
    EXPECT_EQ(validate_doc(k_local_schema,
                           "<order><item id=\"nan\"><sku>a</sku>"
                           "<qty>2</qty></item></order>"), 0);
    EXPECT_EQ(validate_doc(k_local_schema,
                           "<order><item><sku>a</sku>"
                           "<qty>2</qty></item></order>"), 0);
}

TEST(XsdLocal, LocalChildContentModelValidates) {
    EXPECT_EQ(validate_doc(k_local_schema,
                           "<order><item id=\"5\"><qty>2</qty>"
                           "<sku>a</sku></item></order>"), 0);
    EXPECT_EQ(validate_doc(k_local_schema,
                           "<order><item id=\"5\"><sku>a</sku>"
                           "<qty>nan</qty></item></order>"), 0);
}

}  // namespace

// ---- tier-1 charter: union / list simple-type derivation -----------
namespace {

const char* k_ul_schema =
    "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
    "<xs:simpleType name=\"ints\">"
    "<xs:list itemType=\"xs:integer\"/>"
    "</xs:simpleType>"
    "<xs:simpleType name=\"alpha\">"
    "<xs:restriction base=\"xs:string\">"
    "<xs:pattern value=\"[a-z]+\"/>"
    "</xs:restriction>"
    "</xs:simpleType>"
    "<xs:simpleType name=\"code\">"
    "<xs:union memberTypes=\"xs:integer alpha\"/>"
    "</xs:simpleType>"
    "<xs:element name=\"vals\" type=\"ints\"/>"
    "<xs:element name=\"c\" type=\"code\"/>"
    "</xs:schema>";

TEST(XsdDatatypes, ListDerivationValidatesEveryItem) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s =
        leptris_xsd_compile(k_ul_schema, strlen(k_ul_schema), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "ints", "1 2 3"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "ints", "1 x 3"), 0);
    leptris_xsd_free(s);
}

TEST(XsdDatatypes, UnionDerivationAcceptsAnyMember) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s =
        leptris_xsd_compile(k_ul_schema, strlen(k_ul_schema), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "code", "42"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "code", "abc"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "code", "42x"), 0);
    leptris_xsd_free(s);
}

TEST(XsdValidate, UnionAndListValidateInDocuments) {
    EXPECT_EQ(validate_doc(k_ul_schema, "<vals>1 2 3</vals>"), 1);
    EXPECT_EQ(validate_doc(k_ul_schema, "<vals>1 x</vals>"), 0);
    EXPECT_EQ(validate_doc(k_ul_schema, "<c>abc</c>"), 1);
    EXPECT_EQ(validate_doc(k_ul_schema, "<c>99</c>"), 1);
    EXPECT_EQ(validate_doc(k_ul_schema, "<c>1.5</c>"), 0);
}

/* inline anonymous union member (no memberTypes for it) */
TEST(XsdDatatypes, UnionInlineAnonymousMember) {
    const char* x =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:simpleType name=\"combo\">"
        "<xs:union memberTypes=\"xs:integer\">"
        "<xs:simpleType><xs:restriction base=\"xs:string\">"
        "<xs:enumeration value=\"yes\"/>"
        "<xs:enumeration value=\"no\"/>"
        "</xs:restriction></xs:simpleType>"
        "</xs:union>"
        "</xs:simpleType>"
        "<xs:element name=\"q\" type=\"combo\"/>"
        "</xs:schema>";
    EXPECT_EQ(validate_doc(x, "<q>3</q>"), 1);
    EXPECT_EQ(validate_doc(x, "<q>yes</q>"), 1);
    EXPECT_EQ(validate_doc(x, "<q>maybe</q>"), 0);
}


}  // namespace

// ---- tier-1 charter: named groups + attribute groups + attr refs --
namespace {

const char* k_grp_schema =
    "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
    "<xs:group name=\"meta\">"
    "<xs:sequence>"
    "<xs:element name=\"title\" type=\"xs:token\"/>"
    "<xs:element name=\"date\" type=\"xs:date\"/>"
    "</xs:sequence>"
    "</xs:group>"
    "<xs:attribute name=\"rev\" type=\"xs:integer\"/>"
    "<xs:attributeGroup name=\"common\">"
    "<xs:attribute name=\"id\" type=\"xs:integer\" use=\"required\"/>"
    "<xs:attribute name=\"lang\" type=\"xs:string\"/>"
    "</xs:attributeGroup>"
    "<xs:complexType name=\"docT\">"
    "<xs:sequence>"
    "<xs:group ref=\"meta\"/>"
    "<xs:element name=\"body\" type=\"xs:string\"/>"
    "</xs:sequence>"
    "<xs:attributeGroup ref=\"common\"/>"
    "<xs:attribute ref=\"rev\"/>"
    "</xs:complexType>"
    "<xs:element name=\"doc\" type=\"docT\"/>"
    "</xs:schema>";

TEST(XsdContent, NamedModelGroupSplices) {
    EXPECT_EQ(validate_doc(k_grp_schema,
                           "<doc id=\"1\" lang=\"en\" rev=\"2\">"
                           "<title>t</title><date>2026-01-01</date>"
                           "<body>b</body></doc>"), 1);
    /* body before the spliced group content */
    EXPECT_EQ(validate_doc(k_grp_schema,
                           "<doc id=\"1\"><body>b</body>"
                           "<title>t</title><date>2026-01-01</date>"
                           "</doc>"), 0);
    /* missing a group member */
    EXPECT_EQ(validate_doc(k_grp_schema,
                           "<doc id=\"1\"><title>t</title>"
                           "<body>b</body></doc>"), 0);
    /* group member text types ride the splice */
    EXPECT_EQ(validate_doc(k_grp_schema,
                           "<doc id=\"1\"><title>t</title>"
                           "<date>not-a-date</date><body>b</body>"
                           "</doc>"), 0);
}

TEST(XsdValidate, AttributeGroupRowsApply) {
    EXPECT_EQ(validate_doc(k_grp_schema,
                           "<doc><title>t</title>"
                           "<date>2026-01-01</date><body>b</body></doc>"), 0);
    EXPECT_EQ(validate_doc(k_grp_schema,
                           "<doc id=\"x\"><title>t</title>"
                           "<date>2026-01-01</date><body>b</body></doc>"),
              0);
    /* the referenced top-level attribute enforces its type */
    EXPECT_EQ(validate_doc(k_grp_schema,
                           "<doc id=\"1\" rev=\"x\"><title>t</title>"
                           "<date>2026-01-01</date><body>b</body></doc>"),
              0);
}

}  // namespace

// ---- tier-1 charter: complexContent / simpleContent derivation -----
namespace {

const char* k_deriv_schema =
    "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
    "<xs:complexType name=\"baseT\">"
    "<xs:sequence>"
    "<xs:element name=\"a\" type=\"xs:token\"/>"
    "<xs:element name=\"b\" type=\"xs:token\"/>"
    "</xs:sequence>"
    "<xs:attribute name=\"x\" type=\"xs:integer\"/>"
    "</xs:complexType>"
    "<xs:complexType name=\"extT\">"
    "<xs:complexContent>"
    "<xs:extension base=\"baseT\">"
    "<xs:sequence>"
    "<xs:element name=\"c\" type=\"xs:integer\"/>"
    "</xs:sequence>"
    "<xs:attribute name=\"y\" type=\"xs:string\"/>"
    "</xs:extension>"
    "</xs:complexContent>"
    "</xs:complexType>"
    "<xs:complexType name=\"rstrT\">"
    "<xs:complexContent>"
    "<xs:restriction base=\"baseT\">"
    "<xs:sequence>"
    "<xs:element name=\"a\" type=\"xs:token\"/>"
    "</xs:sequence>"
    "</xs:restriction>"
    "</xs:complexContent>"
    "</xs:complexType>"
    "<xs:complexType name=\"labelT\">"
    "<xs:simpleContent>"
    "<xs:extension base=\"xs:string\">"
    "<xs:attribute name=\"lang\" type=\"xs:string\" use=\"required\"/>"
    "</xs:extension>"
    "</xs:simpleContent>"
    "</xs:complexType>"
    "<xs:element name=\"e\" type=\"extT\"/>"
    "<xs:element name=\"r\" type=\"rstrT\"/>"
    "<xs:element name=\"l\" type=\"labelT\"/>"
    "</xs:schema>";

TEST(XsdValidate, ExtensionSplicesBaseContentAndAttrs) {
    EXPECT_EQ(validate_doc(k_deriv_schema,
                           "<e x=\"1\" y=\"s\"><a>t</a><b>u</b>"
                           "<c>3</c></e>"), 1);
    /* base child still required after extension */
    EXPECT_EQ(validate_doc(k_deriv_schema,
                           "<e x=\"1\" y=\"s\"><a>t</a>"
                           "<c>3</c></e>"), 0);
    /* derived child appends after the base sequence */
    EXPECT_EQ(validate_doc(k_deriv_schema,
                           "<e x=\"1\" y=\"s\"><c>3</c><a>t</a>"
                           "<b>u</b></e>"), 0);
    /* base attribute rows ride the derivation */
    EXPECT_EQ(validate_doc(k_deriv_schema,
                           "<e x=\"z\" y=\"s\"><a>t</a><b>u</b>"
                           "<c>3</c></e>"), 0);
    /* derived-only attribute optional */
    EXPECT_EQ(validate_doc(k_deriv_schema,
                           "<e x=\"1\"><a>t</a><b>u</b>"
                           "<c>3</c></e>"), 1);
}

TEST(XsdValidate, RestrictionReplacesContentModel) {
    EXPECT_EQ(validate_doc(k_deriv_schema,
                           "<r x=\"1\"><a>t</a></r>"), 1);
    /* the restricted-away child is no longer allowed */
    EXPECT_EQ(validate_doc(k_deriv_schema,
                           "<r x=\"1\"><a>t</a><b>u</b></r>"), 0);
}

TEST(XsdValidate, SimpleContentTextAndAttrs) {
    EXPECT_EQ(validate_doc(k_deriv_schema,
                           "<l lang=\"en\">hello</l>"), 1);
    EXPECT_EQ(validate_doc(k_deriv_schema,
                           "<l>hello</l>"), 0);
    EXPECT_EQ(validate_doc(k_deriv_schema,
                           "<l lang=\"en\">42</l>"), 1);
}

}  // namespace


// ---- tier-1 charter: fixed/default + substitutionGroup -------------
namespace {

const char* k_fd_schema =
    "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
    "<xs:complexType name=\"orderT\">"
    "<xs:sequence>"
    "<xs:element name=\"item\" type=\"xs:token\"/>"
    "</xs:sequence>"
    "<xs:attribute name=\"country\" type=\"xs:string\" fixed=\"US\"/>"
    "<xs:attribute name=\"prio\" type=\"xs:integer\" default=\"2\"/>"
    "</xs:complexType>"
    "<xs:element name=\"order\" type=\"orderT\"/>"
    "<xs:element name=\"ship\" type=\"xs:string\" fixed=\"air\"/>"
    "</xs:schema>";

TEST(XsdValidate, FixedAttributeValueEnforced) {
    EXPECT_EQ(validate_doc(k_fd_schema,
                           "<order country=\"US\"><item>x</item>"
                           "</order>"), 1);
    EXPECT_EQ(validate_doc(k_fd_schema,
                           "<order country=\"US\" prio=\"7\">"
                           "<item>x</item></order>"), 1);
    EXPECT_EQ(validate_doc(k_fd_schema,
                           "<order country=\"DE\"><item>x</item>"
                           "</order>"), 0);
    EXPECT_EQ(validate_doc(k_fd_schema,
                           "<order><item>x</item></order>"), 1);
}

TEST(XsdValidate, FixedElementTextEnforced) {
    EXPECT_EQ(validate_doc(k_fd_schema, "<ship>air</ship>"), 1);
    EXPECT_EQ(validate_doc(k_fd_schema, "<ship>sea</ship>"), 0);
}

// leptris-rs#25 (v1.9.402 regression; XSD 1.0 §3.12.2/§4.3.1.2):
// an element with a fixed value and EMPTY instance content is
// VALID — the fixed value supplies the content. Only non-empty
// content that differs violates (msData/additional/isDefault001:
// <root/> with fixed="abc" [valid]; nine suite rows flipped on
// the 1.9.402 ride).
TEST(XsdValidate, FixedElementEmptyContentSatisfiedByFixed) {
    const char* sch =
        "<xsd:schema xmlns:xsd=\"http://www.w3.org/2001/XMLSchema\">"
        "<xsd:element name=\"root\" type=\"xsd:string\" fixed=\"abc\"/>"
        "</xsd:schema>";
    EXPECT_EQ(validate_doc(sch, "<root/>"), 1);
    EXPECT_EQ(validate_doc(sch, "<root></root>"), 1);
    EXPECT_EQ(validate_doc(sch, "<root>abc</root>"), 1);
    EXPECT_EQ(validate_doc(sch, "<root>  </root>"), 1);
    EXPECT_EQ(validate_doc(sch, "<root>xyz</root>"), 0);
    /* the FIXED-attribute facet keeps its strict reading */
    EXPECT_EQ(validate_doc(k_fd_schema, "<ship>air</ship>"), 1);
    EXPECT_EQ(validate_doc(k_fd_schema, "<ship>sea</ship>"), 0);
}

const char* k_subst_schema =
    "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
    "<xs:complexType name=\"boxT\">"
    "<xs:sequence>"
    "<xs:element name=\"head\" type=\"xs:token\"/>"
    "</xs:sequence>"
    "</xs:complexType>"
    "<xs:element name=\"head\" type=\"xs:token\"/>"
    "<xs:element name=\"alt\" type=\"xs:token\" substitutionGroup=\"head\"/>"
    "<xs:element name=\"box\" type=\"boxT\"/>"
    "</xs:schema>";

TEST(XsdValidate, SubstitutionGroupMembersBind) {
    EXPECT_EQ(validate_doc(k_subst_schema,
                           "<box><head>x</head></box>"), 1);
    EXPECT_EQ(validate_doc(k_subst_schema,
                           "<box><alt>y</alt></box>"), 1);
    EXPECT_EQ(validate_doc(k_subst_schema,
                           "<box><other>z</other></box>"), 0);
}

// moxml#466 class 1: a member of a substitution group binds a
// ref-particle in a NAMESPACED schema (particlesDc001 family) —
// elementFormDefault="qualified" + targetNamespace, head reached
// through x:elem1.
const char* k_subst_ns_schema =
    "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
    " xmlns=\"http://xsdtesting\""
    " xmlns:x=\"http://xsdtesting\""
    " targetNamespace=\"http://xsdtesting\""
    " elementFormDefault=\"qualified\">"
    "<xs:element name=\"doc\">"
    "<xs:complexType><xs:sequence>"
    "<xs:element ref=\"x:elem1\"/>"
    "</xs:sequence></xs:complexType>"
    "</xs:element>"
    "<xs:element name=\"elem1\" abstract=\"false\"/>"
    "<xs:element name=\"elem2\" substitutionGroup=\"x:elem1\"/>"
    "</xs:schema>";

TEST(XsdValidate, SubstitutionGroupMemberBindsRefParticleQualified) {
    EXPECT_EQ(validate_doc(
                  k_subst_ns_schema,
                  "<x:doc xmlns:x=\"http://xsdtesting\">"
                  "<x:elem1/></x:doc>"), 1);
    EXPECT_EQ(validate_doc(
                  k_subst_ns_schema,
                  "<x:doc xmlns:x=\"http://xsdtesting\">"
                  "<x:elem2/></x:doc>"), 1);
    EXPECT_EQ(validate_doc(
                  k_subst_ns_schema,
                  "<x:doc xmlns:x=\"http://xsdtesting\">"
                  "<x:other/></x:doc>"), 0);
}

// moxml#466 class 2: a complexContent RESTRICTION whose base is a
// forward reference must not defer-fold — the derived model
// REPLACES the base's. The fold prepended the base's particles and
// demanded the base content next to the derived content
// (instance <e1/> rejected against SEQ(e1) restriction of
// SEQ(e1) base because the fold produced SEQ(SEQ(e1), SEQ(e1))).
TEST(XsdValidate, RestrictionReplacesForwardBaseModel) {
    const char* fwd =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:element name=\"doc\" type=\"foo\"/>"
        "<xs:complexType name=\"foo\"><xs:complexContent>"
        "<xs:restriction base=\"bar\">"
        "<xs:sequence><xs:element name=\"e1\"/></xs:sequence>"
        "</xs:restriction></xs:complexContent></xs:complexType>"
        "<xs:complexType name=\"bar\"><xs:sequence>"
        "<xs:element name=\"e1\"/><xs:element name=\"e2\"/>"
        "</xs:sequence></xs:complexType>"
        "</xs:schema>";
    EXPECT_EQ(validate_doc(fwd, "<doc><e1/></doc>"), 1);
    /* the base's model must NOT ride along */
    EXPECT_EQ(validate_doc(fwd, "<doc><e1/><e2/></doc>"), 0);
    /* resolved (non-forward) base: same replace semantics */
    const char* resolved =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:element name=\"doc\" type=\"foo\"/>"
        "<xs:complexType name=\"bar\"><xs:sequence>"
        "<xs:element name=\"e1\"/><xs:element name=\"e2\"/>"
        "</xs:sequence></xs:complexType>"
        "<xs:complexType name=\"foo\"><xs:complexContent>"
        "<xs:restriction base=\"bar\">"
        "<xs:sequence><xs:element name=\"e1\"/></xs:sequence>"
        "</xs:restriction></xs:complexContent></xs:complexType>"
        "</xs:schema>";
    EXPECT_EQ(validate_doc(resolved, "<doc><e1/></doc>"), 1);
    EXPECT_EQ(validate_doc(resolved, "<doc><e1/><e2/></doc>"), 0);
}

/* mgO008 family: restriction through a group-ref particle — the
 * derived model (the group's all) is the whole content model. */
TEST(XsdValidate, RestrictionGroupRefParticleReplaces) {
    const char* grp =
        "<xsd:schema xmlns:xsd=\"http://www.w3.org/2001/XMLSchema\">"
        "<xsd:element name=\"doc\" type=\"foo\"/>"
        "<xsd:complexType name=\"foo\"><xsd:complexContent>"
        "<xsd:restriction base=\"bar\">"
        "<xsd:group ref=\"group\"/>"
        "</xsd:restriction></xsd:complexContent></xsd:complexType>"
        "<xsd:complexType name=\"bar\">"
        "<xsd:all minOccurs=\"1\" maxOccurs=\"1\">"
        "<xsd:element name=\"e1\"/><xsd:element name=\"e2\"/>"
        "</xsd:all></xsd:complexType>"
        "<xsd:group name=\"group\"><xsd:all>"
        "<xsd:element name=\"e1\"/></xsd:all></xsd:group>"
        "</xsd:schema>";
    EXPECT_EQ(validate_doc(grp, "<doc><e1/></doc>"), 1);
    EXPECT_EQ(validate_doc(grp, "<doc><e1/><e2/></doc>"), 0);
}

}  // namespace

// ---- tier-1 charter: include/import via compile_file ---------------
namespace {

TEST(XsdCompileFile, IncludeResolvesRelativeSchemaLocation) {
    std::string dir = ::testing::TempDir();
    std::string common = dir + "xsdcommon.xsd";
    std::string main = dir + "xsdmain.xsd";
    FILE* f1 = fopen(common.c_str(), "wb");
    ASSERT_NE(f1, nullptr);
    const char* common_text =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:complexType name=\"itemT\">"
        "<xs:sequence>"
        "<xs:element name=\"sku\" type=\"xs:token\"/>"
        "</xs:sequence>"
        "<xs:attribute name=\"id\" type=\"xs:integer\" use=\"required\"/>"
        "</xs:complexType>"
        "</xs:schema>";
    fwrite(common_text, 1, strlen(common_text), f1);
    fclose(f1);
    FILE* f2 = fopen(main.c_str(), "wb");
    ASSERT_NE(f2, nullptr);
    const char* main_text =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:include schemaLocation=\"xsdcommon.xsd\"/>"
        "<xs:complexType name=\"listT\">"
        "<xs:sequence>"
        "<xs:element name=\"item\" type=\"itemT\""
        " maxOccurs=\"unbounded\"/>"
        "</xs:sequence>"
        "</xs:complexType>"
        "<xs:element name=\"list\" type=\"listT\"/>"
        "</xs:schema>";
    fwrite(main_text, 1, strlen(main_text), f2);
    fclose(f2);

    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile_file(main.c_str(), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    /* the included declaration participates: itemT's rows type the
     * particle's attributes and its content model applies */
    const char* good =
        "<list><item id=\"5\"><sku>a</sku></item></list>";
    LeptrisDocument d =
        leptris_parse_string(good, strlen(good), &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, d), 1);
    const char* badx =
        "<list><item id=\"x\"><sku>a</sku></item></list>";
    LeptrisDocument bad =
        leptris_parse_string(badx, strlen(badx), &st);
    ASSERT_NE(bad, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, bad), 0);
    leptris_document_free(d);
    leptris_document_free(bad);
    leptris_xsd_free(s);
    remove(common.c_str());
    remove(main.c_str());
}

TEST(XsdCompileFile, MissingFileIsNullWithStatus) {
    LeptrisStatus st = LEPTRIS_OK;
    EXPECT_EQ(leptris_xsd_compile_file("/no/such/schema.xsd", &st),
              (LeptrisXsdSchema)0);
    EXPECT_NE(st, LEPTRIS_OK);
    EXPECT_EQ(leptris_xsd_compile_file(NULL, &st), (LeptrisXsdSchema)0);
}

}  // namespace

// ---- tier 2 (#1075): xs:assert --------------------------------------
namespace {

const char* k_assert_schema =
    "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
    " version=\"1.1\">"
    "<xs:complexType name=\"boxT\">"
    "<xs:sequence>"
    "<xs:element name=\"item\" type=\"xs:token\" minOccurs=\"0\""
    " maxOccurs=\"unbounded\"/>"
    "</xs:sequence>"
    "<xs:attribute name=\"qty\" type=\"xs:integer\"/>"
    "<xs:assert test=\"count(item) &lt;= 2\"/>"
    "</xs:complexType>"
    "<xs:element name=\"box\" type=\"boxT\"/>"
    "</xs:schema>";

TEST(XsdAssert11, ComplexTypeAssertionEnforces) {
    EXPECT_EQ(validate_doc(k_assert_schema,
                           "<box qty=\"1\"><item>a</item>"
                           "</box>"), 1);
    EXPECT_EQ(validate_doc(k_assert_schema,
                           "<box qty=\"1\"><item>a</item><item>b</item>"
                           "</box>"), 1);
    /* the assertion fails at three items */
    EXPECT_EQ(validate_doc(k_assert_schema,
                           "<box qty=\"1\"><item>a</item><item>b</item>"
                           "<item>c</item></box>"), 0);
    /* attributes ride the assertion context too */
    EXPECT_EQ(validate_doc(k_assert_schema,
                           "<box qty=\"9\"><item>a</item>"
                           "<item>b</item><item>c</item></box>"), 0);
}

const char* k_assert_attr_schema =
    "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
    " version=\"1.1\">"
    "<xs:complexType name=\"pairT\">"
    "<xs:attribute name=\"lo\" type=\"xs:integer\"/>"
    "<xs:attribute name=\"hi\" type=\"xs:integer\"/>"
    "<xs:assert test=\"number(@lo) &lt;= number(@hi)\"/>"
    "</xs:complexType>"
    "<xs:element name=\"p\" type=\"pairT\"/>"
    "</xs:schema>";

TEST(XsdAssert11, AttributeComparisonAssertion) {
    EXPECT_EQ(validate_doc(k_assert_attr_schema,
                           "<p lo=\"1\" hi=\"3\"/>"), 1);
    EXPECT_EQ(validate_doc(k_assert_attr_schema,
                           "<p lo=\"4\" hi=\"3\"/>"), 0);
}

/* assertions nested under complexContent/extension also bind */
TEST(XsdAssert11, ExtensionAssertionEnforces) {
    const char* x =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
        " version=\"1.1\">"
        "<xs:complexType name=\"baseT\">"
        "<xs:sequence><xs:element name=\"a\" type=\"xs:token\"/>"
        "</xs:sequence>"
        "</xs:complexType>"
        "<xs:complexType name=\"extT\">"
        "<xs:complexContent>"
        "<xs:extension base=\"baseT\">"
        "<xs:sequence><xs:element name=\"b\" type=\"xs:token\"/>"
        "</xs:sequence>"
        "<xs:assert test=\"a = b\"/>"
        "</xs:extension>"
        "</xs:complexContent>"
        "</xs:complexType>"
        "<xs:element name=\"e\" type=\"extT\"/>"
        "</xs:schema>";
    EXPECT_EQ(validate_doc(x, "<e><a>t</a><b>t</b></e>"), 1);
    EXPECT_EQ(validate_doc(x, "<e><a>t</a><b>u</b></e>"), 0);
}

/* 1.0-labelled schemas ignore the construct (XSD 1.0 validators
 * see unknown elements) — no assertion enforcement */
// moxml#556: the vc:minVersion spelling marks 1.1 too — the
// versioning namespace is http://www.w3.org/2007/XMLSchema-versioning
// (the engine probed 2001 and silently skipped every vc-marked
// schema's asserts and alternatives)
TEST(XsdAssert11, VcMinVersionMarksSchema11) {
    const char* x =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
        " vc:minVersion=\"1.1\""
        " xmlns:vc=\"http://www.w3.org/2007/XMLSchema-versioning\">"
        "<xs:element name=\"doc\"><xs:complexType>"
        "<xs:sequence><xs:element name=\"a\" type=\"xs:int\""
        " maxOccurs=\"unbounded\"/></xs:sequence>"
        "<xs:assert test=\"sum(a) &gt; 0\"/>"
        "</xs:complexType></xs:element></xs:schema>";
    EXPECT_EQ(validate_doc(x, "<doc><a>5</a></doc>"), 1);
    EXPECT_EQ(validate_doc(x, "<doc><a>-5</a></doc>"), 0);
}

TEST(XsdAssert11, AssertSyntaxArmsEnforcementRegardlessOfVersion) {
    /* #2154: the assert capture keys on the ASSERT SYNTAX ITSELF —
     * the suite's 1.1 assertion corpora are marked version="1.0"
     * (or unmarked), so a schema whose authors wrote asserts gets
     * them enforced whatever the @version spelling reads. The old
     * pin (a 1.0-labelled schema ignores the construct) was the
     * gap the 85-row assertion-facet class measured. */
    const char* x =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
        " version=\"1.0\">"
        "<xs:complexType name=\"boxT\">"
        "<xs:sequence>"
        "<xs:element name=\"item\" type=\"xs:token\" minOccurs=\"0\""
        " maxOccurs=\"unbounded\"/>"
        "</xs:sequence>"
        "<xs:assert test=\"count(item) &lt;= 1\"/>"
        "</xs:complexType>"
        "<xs:element name=\"box\" type=\"boxT\"/>"
        "</xs:schema>";
    EXPECT_EQ(validate_doc(x,
                           "<box><item>a</item><item>b</item></box>"), 0);
    EXPECT_EQ(validate_doc(x, "<box><item>a</item></box>"), 1);
}

}  // namespace

// ---- tier 2 (#1075): xs:assertion on simpleTypes -------------------
namespace {

const char* k_sa_schema =
    "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
    " version=\"1.1\">"
    "<xs:simpleType name=\"small\">"
    "<xs:restriction base=\"xs:integer\">"
    "<xs:assertion test=\"$value &lt; 10\"/>"
    "</xs:restriction>"
    "</xs:simpleType>"
    "<xs:simpleType name=\"word\">"
    "<xs:restriction base=\"xs:string\">"
    "<xs:assertion test=\"string-length($value) &lt;= 3\"/>"
    "</xs:restriction>"
    "</xs:simpleType>"
    "<xs:element name=\"n\" type=\"small\"/>"
    "<xs:element name=\"w\" type=\"word\"/>"
    "</xs:schema>";

TEST(XsdAssertion11, SimpleTypeValueAssertions) {
    EXPECT_EQ(validate_doc(k_sa_schema, "<n>5</n>"), 1);
    EXPECT_EQ(validate_doc(k_sa_schema, "<n>50</n>"), 0);
    EXPECT_EQ(validate_doc(k_sa_schema, "<w>abc</w>"), 1);
    EXPECT_EQ(validate_doc(k_sa_schema, "<w>abcd</w>"), 0);
}

}  // namespace

// ---- tier 2 (#1075): open content ----------------------------------
namespace {

const char* k_oc_interleave =
    "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
    " version=\"1.1\">"
    "<xs:complexType name=\"tT\">"
    "<xs:sequence>"
    "<xs:element name=\"a\" type=\"xs:token\"/>"
    "<xs:element name=\"b\" type=\"xs:token\"/>"
    "</xs:sequence>"
    "<xs:openContent mode=\"interleave\">"
    "<xs:any namespace=\"##any\" processContents=\"lax\"/>"
    "</xs:openContent>"
    "</xs:complexType>"
    "<xs:element name=\"e\" type=\"tT\"/>"
    "</xs:schema>";

TEST(XsdOpenContent11, InterleavedWildcardsBindAnywhere) {
    /* the plain sequence */
    EXPECT_EQ(validate_doc(k_oc_interleave,
                           "<e><a>1</a><b>2</b></e>"), 1);
    /* foreign element before, between, after */
    EXPECT_EQ(validate_doc(k_oc_interleave,
                           "<e><q/><a>1</a><b>2</b></e>"), 1);
    EXPECT_EQ(validate_doc(k_oc_interleave,
                           "<e><a>1</a><q/><b>2</b></e>"), 1);
    EXPECT_EQ(validate_doc(k_oc_interleave,
                           "<e><a>1</a><b>2</b><q/></e>"), 1);
    /* the sequence itself still enforces order */
    EXPECT_EQ(validate_doc(k_oc_interleave,
                           "<e><b>2</b><a>1</a></e>"), 0);
}

const char* k_oc_suffix =
    "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
    " version=\"1.1\">"
    "<xs:complexType name=\"tT\">"
    "<xs:sequence>"
    "<xs:element name=\"a\" type=\"xs:token\"/>"
    "</xs:sequence>"
    "<xs:openContent mode=\"suffix\">"
    "<xs:any namespace=\"##any\" processContents=\"lax\"/>"
    "</xs:openContent>"
    "</xs:complexType>"
    "<xs:element name=\"e\" type=\"tT\"/>"
    "</xs:schema>";

TEST(XsdOpenContent11, SuffixWildcardsBindOnlyAtTheEnd) {
    EXPECT_EQ(validate_doc(k_oc_suffix, "<e><a>1</a><q/></e>"), 1);
    EXPECT_EQ(validate_doc(k_oc_suffix, "<e><a>1</a><q/><r/></e>"), 1);
    EXPECT_EQ(validate_doc(k_oc_suffix, "<e><q/><a>1</a></e>"), 0);
}

const char* k_oc_default =
    "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
    " version=\"1.1\">"
    "<xs:defaultOpenContent mode=\"interleave\">"
    "<xs:any namespace=\"##any\" processContents=\"lax\"/>"
    "</xs:defaultOpenContent>"
    "<xs:complexType name=\"tT\">"
    "<xs:sequence>"
    "<xs:element name=\"a\" type=\"xs:token\"/>"
    "</xs:sequence>"
    "</xs:complexType>"
    "<xs:element name=\"e\" type=\"tT\"/>"
    "</xs:schema>";

TEST(XsdOpenContent11, DefaultOpenContentApplies) {
    EXPECT_EQ(validate_doc(k_oc_default, "<e><a>1</a></e>"), 1);
    EXPECT_EQ(validate_doc(k_oc_default, "<e><a>1</a><q/></e>"), 1);
    EXPECT_EQ(validate_doc(k_oc_default, "<e><q/><a>1</a></e>"), 1);
}

}  // namespace

// ---- tier 2 (#1075): conditional type assignment --------------
namespace {

const char* k_alt_schema =
    "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
    " version=\"1.1\">"
    "<xs:complexType name=\"circleT\">"
    "<xs:sequence><xs:element name=\"r\" type=\"xs:integer\"/>"
    "</xs:sequence>"
    "</xs:complexType>"
    "<xs:complexType name=\"squareT\">"
    "<xs:sequence><xs:element name=\"s\" type=\"xs:string\"/>"
    "</xs:sequence>"
    "</xs:complexType>"
    "<xs:complexType name=\"fallbackT\">"
    "<xs:sequence><xs:element name=\"u\" type=\"xs:token\"/>"
    "</xs:sequence>"
    "</xs:complexType>"
    "<xs:element name=\"shape\" type=\"fallbackT\">"
    "<xs:alternative test=\"@kind = 'circle'\" type=\"circleT\"/>"
    "<xs:alternative test=\"@kind = 'square'\" type=\"squareT\"/>"
    "</xs:element>"
    "</xs:schema>";

TEST(XsdAlternative11, FirstMatchingAlternativeTypes) {
    /* circle alternative */
    EXPECT_EQ(validate_doc(k_alt_schema,
                           "<shape kind=\"circle\"><r>2</r></shape>"), 1);
    EXPECT_EQ(validate_doc(k_alt_schema,
                           "<shape kind=\"circle\"><r>x</r></shape>"), 0);
    /* square alternative */
    EXPECT_EQ(validate_doc(k_alt_schema,
                           "<shape kind=\"square\"><s>hi</s></shape>"), 1);
    EXPECT_EQ(validate_doc(k_alt_schema,
                           "<shape kind=\"square\"><r>2</r></shape>"), 0);
    /* no alternative matches: the declared fallback type applies —
     * its content typing governs (u ok, r not). #2182: the
     * fallback's assessment is STRICT (no alternative matched, so
     * nothing is exempt — the moxml#579 posture), and an
     * attribute-less type rejects the undeclared selector. */
    EXPECT_EQ(validate_doc(k_alt_schema,
                           "<shape><u>t</u></shape>"), 1);
    EXPECT_EQ(validate_doc(k_alt_schema,
                           "<shape><r>2</r></shape>"), 0);
    EXPECT_EQ(validate_doc(k_alt_schema,
                           "<shape kind=\"blob\"><u>t</u></shape>"), 0);
    EXPECT_EQ(validate_doc(k_alt_schema,
                           "<shape kind=\"blob\"><r>2</r></shape>"), 0);
}

}  // namespace

/* #1615 regression pin: a union combining memberTypes with inline
 * anonymous members consults BOTH member sets (the issue reported
 * over-acceptance through a stale binding binary; the engine was
 * verified correct on main, the tag, and every published gem —
 * this pins the behavior in CI, binary-independent). */
TEST(XsdDatatypes, UnionMixesNamedAndInlineMembers) {
    const char* x =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:simpleType name=\"intOrAuto\">"
        "<xs:union memberTypes=\"xs:integer\">"
        "<xs:simpleType>"
        "<xs:restriction base=\"xs:token\">"
        "<xs:enumeration value=\"auto\"/>"
        "</xs:restriction>"
        "</xs:simpleType>"
        "</xs:union>"
        "</xs:simpleType>"
        "<xs:element name=\"v\" type=\"intOrAuto\"/>"
        "</xs:schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(x, strlen(x), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "intOrAuto", "42"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "intOrAuto", "auto"), 1);
    EXPECT_EQ(leptris_xsd_simple_valid(s, "intOrAuto", "zz"), 0);
    leptris_xsd_free(s);
    EXPECT_EQ(validate_doc(x, "<v>zz</v>"), 0);
    EXPECT_EQ(validate_doc(x, "<v>42</v>"), 1);
    EXPECT_EQ(validate_doc(x, "<v>auto</v>"), 1);
}

// ---- completion wave: xs:all order-free semantics ------------------
namespace {

const char* k_all_schema =
    "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
    "<xs:complexType name=\"aT\">"
    "<xs:all>"
    "<xs:element name=\"x\" type=\"xs:token\"/>"
    "<xs:element name=\"y\" type=\"xs:token\" minOccurs=\"0\"/>"
    "</xs:all>"
    "</xs:complexType>"
    "<xs:element name=\"r\" type=\"aT\"/>"
    "</xs:schema>";

TEST(XsdContent, AllGroupIsOrderFree) {
    /* declaration order */
    EXPECT_EQ(validate_doc(k_all_schema, "<r><x>1</x><y>2</y></r>"), 1);
    /* reversed order: xs:all is order-free */
    EXPECT_EQ(validate_doc(k_all_schema, "<r><y>2</y><x>1</x></r>"), 1);
    /* optional member absent */
    EXPECT_EQ(validate_doc(k_all_schema, "<r><x>1</x></r>"), 1);
    /* a member appears twice: at most once in xs:all */
    EXPECT_EQ(validate_doc(k_all_schema, "<r><x>1</x><x>1</x></r>"), 0);
    /* required member missing */
    EXPECT_EQ(validate_doc(k_all_schema, "<r><y>2</y></r>"), 0);
    /* undeclared child inside xs:all */
    EXPECT_EQ(validate_doc(k_all_schema, "<r><x>1</x><z/></r>"), 0);
}

}  // namespace

// ---- completion wave: loud unresolved types ------------------------
namespace {

TEST(XsdValidate, UnresolvedTypeIsALoudFailure) {
    /* the schema references a type that does not exist — the
     * instance must not silently validate (the #1615 symptom
     * class: stale engines accepted unresolved types) */
    const char* x =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:element name=\"v\" type=\"noSuchType\"/>"
        "</xs:schema>";
    EXPECT_EQ(validate_doc(x, "<v>anything</v>"), 0);
}

}  // namespace

// ---- completion wave: strict undeclared elements/attributes -------
namespace {

TEST(XsdValidate, UndeclaredElementIsStrict) {
    const char* x =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:element name=\"r\">"
        "<xs:complexType><xs:sequence>"
        "<xs:element name=\"a\" type=\"xs:token\"/>"
        "</xs:sequence></xs:complexType>"
        "</xs:element>"
        "</xs:schema>";
    EXPECT_EQ(validate_doc(x, "<r><a>1</a></r>"), 1);
    /* a child the schema never declared */
    EXPECT_EQ(validate_doc(x, "<r><a>1</a><ghost/></r>"), 0);
    /* an element outside the sequence */
    EXPECT_EQ(validate_doc(x, "<r><ghost/><a>1</a></r>"), 0);
    /* an undeclared ROOT element */
    EXPECT_EQ(validate_doc(x, "<ghost/>"), 0);
}

TEST(XsdValidate, UndeclaredAttributeIsStrictUnlessAnyAttribute) {
    const char* strict =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:element name=\"r\">"
        "<xs:complexType><xs:sequence>"
        "<xs:element name=\"a\" type=\"xs:token\"/>"
        "</xs:sequence>"
        "<xs:attribute name=\"id\" type=\"xs:integer\"/>"
        "</xs:complexType>"
        "</xs:element>"
        "</xs:schema>";
    EXPECT_EQ(validate_doc(strict, "<r id=\"1\"><a>x</a></r>"), 1);
    /* an attribute the schema never declared */
    EXPECT_EQ(validate_doc(strict, "<r id=\"1\" note=\"hi\"><a>x</a></r>"),
              0);

    /* xs:anyAttribute opens the wildcard: undeclared attrs pass */
    const char* open_attrs =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:element name=\"r\">"
        "<xs:complexType><xs:sequence>"
        "<xs:element name=\"a\" type=\"xs:token\"/>"
        "</xs:sequence>"
        "<xs:attribute name=\"id\" type=\"xs:integer\"/>"
        "<xs:anyAttribute namespace=\"##any\" processContents=\"lax\"/>"
        "</xs:complexType>"
        "</xs:element>"
        "</xs:schema>";
    EXPECT_EQ(validate_doc(open_attrs,
                           "<r id=\"1\" note=\"hi\" tag=\"x\"><a>x</a></r>"),
              1);
}

}  // namespace

// ---- #1626: cross-ns imports, prefixed refs, error cascade -----
namespace {

/* 1. cross-namespace xs:import registers its declarations when the
 * compiling schema carries its own targetNamespace (the wml-2010
 * shape). Chameleon/same-ns worked; foreign imports were skipped. */
TEST(XsdImport1626, CrossNamespaceImportRegisters) {
    std::string dir = ::testing::TempDir();
    FILE* f1 = fopen((dir + "x6shared.xsd").c_str(), "wb");
    ASSERT_NE(f1, nullptr);
    const char* shared =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
        " xmlns:w=\"urn:shared\""
        " targetNamespace=\"urn:shared\">"
        "<xs:complexType name=\"CT_Border\">"
        "<xs:attribute name=\"val\" type=\"xs:token\"/>"
        "</xs:complexType>"
        "</xs:schema>";
    fwrite(shared, 1, strlen(shared), f1);
    fclose(f1);
    FILE* f2 = fopen((dir + "x6main.xsd").c_str(), "wb");
    ASSERT_NE(f2, nullptr);
    /* the importing schema has ITS OWN target namespace and
     * references the imported type through the shared prefix */
    const char* mainx =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
        " xmlns:w=\"urn:shared\""
        " targetNamespace=\"urn:main\">"
        "<xs:import namespace=\"urn:shared\""
        " schemaLocation=\"x6shared.xsd\"/>"
        "<xs:element name=\"b\">"
        "<xs:complexType>"
        "<xs:attribute name=\"id\" type=\"xs:integer\"/>"
        "<xs:attribute name=\"bd\" type=\"w:CT_Border\"/>"
        "</xs:complexType>"
        "</xs:element>"
        "</xs:schema>";
    fwrite(mainx, 1, strlen(mainx), f2);
    fclose(f2);

    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s =
        leptris_xsd_compile_file((dir + "x6main.xsd").c_str(), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    /* the imported type resolves: the attribute types. The root
     * carries the target namespace — the root-resolution ladder
     * binds the global declaration whose (ns, name) matches exactly
     * (leptris-ruby#679). */
    LeptrisDocument d = leptris_parse_string(
        "<b xmlns=\"urn:main\" id=\"1\" bd=\"x\"/>",
        strlen("<b xmlns=\"urn:main\" id=\"1\" bd=\"x\"/>"), &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, d), 1);
    leptris_document_free(d);
    leptris_xsd_free(s);
    remove((dir + "x6shared.xsd").c_str());
    remove((dir + "x6main.xsd").c_str());
}

/* 3. prefixed type refs resolve by local name (uniword's
 * default-xmlns spelling always worked; the w: spelling did not) */
TEST(XsdImport1626, PrefixedTypeRefsResolve) {
    const char* x =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
        " xmlns:w=\"urn:x\" targetNamespace=\"urn:x\">"
        "<xs:complexType name=\"CT_Border\">"
        "<xs:attribute name=\"v\" type=\"xs:integer\"/>"
        "</xs:complexType>"
        "<xs:complexType name=\"CT_Wrap\">"
        "<xs:sequence>"
        "<xs:element name=\"b\" type=\"w:CT_Border\"/>"
        "</xs:sequence>"
        "</xs:complexType>"
        "<xs:element name=\"r\" type=\"w:CT_Wrap\"/>"
        "</xs:schema>";
    /* the root is namespaced: globals require the target namespace
     * (leptris-ruby#679) */
    EXPECT_EQ(validate_doc(x, "<r xmlns=\"urn:x\"><b v=\"1\"/></r>"), 1);
    EXPECT_EQ(validate_doc(x, "<r xmlns=\"urn:x\"><b v=\"z\"/></r>"), 0);
    EXPECT_EQ(validate_doc(x, "<r><b v=\"1\"/></r>"), 0)
        << "an unqualified root binds no global declaration when the "
           "schema declares a targetNamespace";
}

/* 2. error amplification: one misordered child reports ONCE, with
 * the offending child named — not once per ancestor (~175x) */
TEST(XsdImport1626, MisorderReportsOnceNamed) {
    const char* x =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:complexType name=\"CT_TblBorders\">"
        "<xs:sequence>"
        "<xs:element name=\"top\" type=\"xs:token\"/>"
        "<xs:element name=\"right\" type=\"xs:token\"/>"
        "<xs:element name=\"insideH\" type=\"xs:token\"/>"
        "</xs:sequence>"
        "</xs:complexType>"
        "<xs:complexType name=\"CT_TblPr\">"
        "<xs:sequence>"
        "<xs:element name=\"borders\" type=\"CT_TblBorders\"/>"
        "<xs:element name=\"width\" type=\"xs:integer\"/>"
        "</xs:sequence>"
        "</xs:complexType>"
        "<xs:complexType name=\"CT_Tbl\">"
        "<xs:sequence>"
        "<xs:element name=\"tblPr\" type=\"CT_TblPr\"/>"
        "<xs:element name=\"row\" type=\"xs:token\"/>"
        "</xs:sequence>"
        "</xs:complexType>"
        "<xs:element name=\"tbl\" type=\"CT_Tbl\"/>"
        "</xs:schema>";
    /* insideH before right: the classic wml minimal case */
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(x, strlen(x), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    const char* bad =
        "<tbl><tblPr><borders><top/><insideH/><right/>"
        "</borders><width>5</width></tblPr><row/></tbl>";
    LeptrisDocument d = leptris_parse_string(bad, strlen(bad), &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, d), 0);
    size_t n = leptris_xsd_error_count(s);
    EXPECT_LE(n, 3u) << "amplified: " << n << " errors";
    if (n > 0) {
        const char* e = leptris_xsd_error_at(s, 0);
        EXPECT_NE(e, nullptr);
        EXPECT_NE(strstr(e, "insideH"), nullptr)
            << "first error names the offending child: " << e;
    }
    leptris_document_free(d);
    leptris_xsd_free(s);
}

}  // namespace

// ---- leptris-ruby#419: error context (element + location) -------
namespace {

TEST(XsdErrorContext, AttributeErrorCarriesElementAndPosition) {
    const char* x =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:complexType name=\"CT_PgMar\">"
        "<xs:attribute name=\"header\" type=\"xs:integer\""
        " use=\"required\"/>"
        "<xs:attribute name=\"gutter\" type=\"xs:integer\""
        " use=\"required\"/>"
        "</xs:complexType>"
        "<xs:element name=\"pgMar\" type=\"CT_PgMar\"/>"
        "</xs:schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(x, strlen(x), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    const char* doc =
        "\n  <pgMar/>\n";
    LeptrisDocument d = leptris_parse_string(doc, strlen(doc), &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, d), 0);
    size_t n = leptris_xsd_error_count(s);
    ASSERT_GE(n, 1u);
    const char* e = leptris_xsd_error_at(s, 0);
    ASSERT_NE(e, nullptr);
    EXPECT_NE(strstr(e, "pgMar"), nullptr) << e;
    EXPECT_NE(strstr(e, "@2:"), nullptr) << e;
    leptris_document_free(d);
    leptris_xsd_free(s);
}

TEST(XsdErrorContext, ContentModelErrorCarriesPosition) {
    const char* x =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:complexType name=\"T\">"
        "<xs:sequence>"
        "<xs:element name=\"a\" type=\"xs:token\"/>"
        "<xs:element name=\"b\" type=\"xs:token\"/>"
        "</xs:sequence>"
        "</xs:complexType>"
        "<xs:element name=\"r\" type=\"T\"/>"
        "</xs:schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(x, strlen(x), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    const char* doc = "<r>\n  <a/>\n  <b/>\n  <c/>\n</r>\n";
    LeptrisDocument d = leptris_parse_string(doc, strlen(doc), &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, d), 0);
    const char* e = leptris_xsd_error_at(s, 0);
    ASSERT_NE(e, nullptr);
    EXPECT_NE(strstr(e, "@1:"), nullptr) << e;
    leptris_document_free(d);
    leptris_xsd_free(s);
}

}  // namespace

/* ---- #1691 slice 4: oracle-rejected schemas the engine must refuse
 * to compile. File-based: the shapes need on-disk include graphs and
 * global-declaration resolution. Each fixture is a measured
 * schema-error row of the differential lane. */
TEST(XsdConformanceClauses, TransitiveIncludeTnsMismatchRejected) {
    /* 582906-2: the root IMPORTS prog1/prog2 (cross-namespace
     * imports are legal); the src-include.1 violation lives one hop
     * deeper — prog1/prog2 INCLUDE common, whose targetNamespace
     * differs from THEIRS. The include-tns check must recurse into
     * every loaded document, not just the root. */
    LeptrisStatus st = (LeptrisStatus)0;
    std::string p = std::string(LEPTRIS_XSD_CASES_DIR) + "/582906-2_0.xsd";
    LeptrisXsdSchema s = leptris_xsd_compile_file(p.c_str(), &st);
    /* failure contract: an error-carrying handle + non-OK status */
    EXPECT_NE(st, LEPTRIS_OK)
        << "src-include.1 must fire transitively";
    EXPECT_NE(leptris_xsd_error(s), nullptr);
    leptris_xsd_free(s);
}

TEST(XsdConformanceClauses, ExtensionContentTypeMismatchRejected) {
    /* issue491 (cos-ct-derived-ok, libxml2: "the content type of
     * both, the type and its base type, must either mixed or
     * element-only"): complexContent extension of a simpleContent
     * base. */
    LeptrisStatus st = (LeptrisStatus)0;
    std::string p = std::string(LEPTRIS_XSD_CASES_DIR) + "/issue491_0.xsd";
    LeptrisXsdSchema s = leptris_xsd_compile_file(p.c_str(), &st);
    EXPECT_NE(st, LEPTRIS_OK)
        << "content-type mismatch on extension must be rejected";
    EXPECT_NE(leptris_xsd_error(s), nullptr);
    leptris_xsd_free(s);
}

TEST(XsdConformanceClauses, RestrictionWildcardNeedsBaseWildcard) {
    /* derivation-ok-restriction-4-1: a restricted complex type with
     * an attribute wildcard requires the base type to carry one
     * (and the derived wildcard must be a subset). */
    LeptrisStatus st = (LeptrisStatus)0;
    std::string p = std::string(LEPTRIS_XSD_CASES_DIR) +
                    "/derivation-ok-restriction-4-1-err_0.xsd";
    LeptrisXsdSchema s = leptris_xsd_compile_file(p.c_str(), &st);
    EXPECT_NE(st, LEPTRIS_OK)
        << "attribute-wildcard restriction without a base wildcard "
           "must be rejected";
    EXPECT_NE(leptris_xsd_error(s), nullptr);
    leptris_xsd_free(s);
}

TEST(XsdConformanceClauses, NonDeterministicSequenceRejected) {
    /* deter0_0: (odd,even)* followed by odd? — after the loop, the
     * trailing odd? collides with the loop restart. UPA violation. */
    LeptrisStatus st = (LeptrisStatus)0;
    std::string p = std::string(LEPTRIS_XSD_CASES_DIR) + "/deter0_0.xsd";
    LeptrisXsdSchema s = leptris_xsd_compile_file(p.c_str(), &st);
    EXPECT_NE(st, LEPTRIS_OK) << "UPA violation must be rejected";
    leptris_xsd_free(s);
}

TEST(XsdConformanceClauses, WildcardChoiceOverlapRejected) {
    /* any4_0: a choice branch wildcard whose namespace covers the
     * other branch's explicit element — ambiguous. */
    LeptrisStatus st = (LeptrisStatus)0;
    std::string p = std::string(LEPTRIS_XSD_CASES_DIR) + "/any4_0.xsd";
    LeptrisXsdSchema s = leptris_xsd_compile_file(p.c_str(), &st);
    EXPECT_NE(st, LEPTRIS_OK) << "ambiguous wildcard choice must be rejected";
    leptris_xsd_free(s);
}

TEST(XsdConformanceClauses, DeterministicRepeatStillLoads) {
    /* (a, a) is DETERMINISTIC (both required); the UPA check must
     * not fire on required adjacency, and ##other must not cover
     * targetNamespace elements (any5_1's (boo, other*, boo)). */
    LeptrisStatus st = (LeptrisStatus)0;
    std::string p =
        std::string(LEPTRIS_XSD_CASES_DIR) + "/seq-dubl-elem1_0.xsd";
    LeptrisXsdSchema s = leptris_xsd_compile_file(p.c_str(), &st);
    EXPECT_EQ(st, LEPTRIS_OK);
    leptris_xsd_free(s);
    std::string p2 = std::string(LEPTRIS_XSD_CASES_DIR) + "/any5_1.xsd";
    LeptrisXsdSchema s2 = leptris_xsd_compile_file(p2.c_str(), &st);
    EXPECT_EQ(st, LEPTRIS_OK);
    leptris_xsd_free(s2);
}

TEST(XsdConformanceClauses, DerivationOkExtensionDuplicateAttrUseRejected) {
    /* #2185 (derivation-ok-extension-err): an extension re-declaring
     * a base attribute use by expanded name is a duplicate attribute
     * use — the schema fails. The twin derivation-ok-extension_0
     * spells the same re-declaration use="prohibited", which REMOVES
     * the base use instead of duplicating it: that schema stays
     * legal (its manifest row is a valid instance row). */
    LeptrisStatus st = (LeptrisStatus)0;
    std::string p = std::string(LEPTRIS_XSD_CASES_DIR) +
                    "/derivation-ok-extension-err_0.xsd";
    LeptrisXsdSchema s = leptris_xsd_compile_file(p.c_str(), &st);
    EXPECT_NE(st, LEPTRIS_OK)
        << "an extension re-declaring a base attribute use must be "
           "rejected";
    EXPECT_NE(leptris_xsd_error(s), nullptr);
    leptris_xsd_free(s);
    LeptrisStatus st2 = (LeptrisStatus)0;
    std::string p2 = std::string(LEPTRIS_XSD_CASES_DIR) +
                     "/derivation-ok-extension_0.xsd";
    LeptrisXsdSchema s2 = leptris_xsd_compile_file(p2.c_str(), &st2);
    EXPECT_EQ(st2, LEPTRIS_OK) << leptris_xsd_error(s2);
    leptris_xsd_free(s2);
}

TEST(XsdConformanceClauses, DerivationOkRestrictionAttrUseGridRejected) {
    /* #2185 (derivation-ok-restriction-2-1-1 + 2.2): the derived
     * grid against base typeA — barB_1 optional and barB_3
     * prohibited weaken a REQUIRED base use (2.1.1); barC_1/barC_2
     * and barD_1/barD_2 carry optional/required uses with NO
     * matching base use (2.2 — the base's prohibited rows are not
     * in its {attribute uses}). */
    LeptrisStatus st = (LeptrisStatus)0;
    std::string p = std::string(LEPTRIS_XSD_CASES_DIR) +
                    "/derivation-ok-restriction-2-1-1_0.xsd";
    LeptrisXsdSchema s = leptris_xsd_compile_file(p.c_str(), &st);
    EXPECT_NE(st, LEPTRIS_OK)
        << "the restriction attribute-use grid must be rejected";
    EXPECT_NE(leptris_xsd_error(s), nullptr);
    leptris_xsd_free(s);
}

TEST(XsdConformanceClauses, RestrictionWeakenedRequiredUseRejected) {
    /* #2185 (restriction-attr1): a derived use="optional" against a
     * base use="required". The sibling grids keep compiling — their
     * manifest rows are instance-invalid, not schema-error
     * (restriction-enum-1_1 restricts a simpleType; restriction0_0
     * restricts particle content with no attribute rows). */
    LeptrisStatus st = (LeptrisStatus)0;
    std::string p = std::string(LEPTRIS_XSD_CASES_DIR) +
                    "/restriction-attr1_0.xsd";
    LeptrisXsdSchema s = leptris_xsd_compile_file(p.c_str(), &st);
    EXPECT_NE(st, LEPTRIS_OK)
        << "a derived optional use against a required base use must "
           "be rejected";
    leptris_xsd_free(s);
    const char* keeps[] = {"restriction-enum-1_1.xsd",
                           "restriction0_0.xsd"};
    for (const char* n : keeps) {
        LeptrisStatus st2 = (LeptrisStatus)0;
        std::string p2 = std::string(LEPTRIS_XSD_CASES_DIR) + "/" + n;
        LeptrisXsdSchema s2 = leptris_xsd_compile_file(p2.c_str(), &st2);
        EXPECT_EQ(st2, LEPTRIS_OK) << n << " must keep compiling";
        leptris_xsd_free(s2);
    }
}

TEST(XsdConformanceClauses, ProhibitedAttrUsePresentRejected) {
    /* #2185 (attruse): barC's attr is use="prohibited" — present in
     * attruse_0_2 (invalid), absent in attruse_0_0 (valid);
     * attruse_0_1 drops barA's required attr (invalid). */
    LeptrisStatus st = (LeptrisStatus)0;
    std::string sp = std::string(LEPTRIS_XSD_CASES_DIR) + "/attruse_0_0.xsd";
    LeptrisXsdSchema s = leptris_xsd_compile_file(sp.c_str(), &st);
    ASSERT_EQ(st, LEPTRIS_OK) << leptris_xsd_error(s);
    const std::pair<const char*, int> cases[] = {
        {"attruse_0_0.xml", 1}, {"attruse_0_1.xml", 0},
        {"attruse_0_2.xml", 0}};
    for (const auto& c : cases) {
        std::string ip =
            std::string(LEPTRIS_XSD_CASES_DIR) + "/" + c.first;
        LeptrisStatus vst = (LeptrisStatus)0;
        LeptrisDocument d = leptris_parse_file(ip.c_str(), &vst);
        ASSERT_NE(d, nullptr) << c.first;
        EXPECT_EQ(leptris_xsd_validate(s, d), c.second) << c.first;
        leptris_document_free(d);
    }
    leptris_xsd_free(s);
}

TEST(XsdConformanceClauses, UnresolvableRefQNameRejected) {
    /* import1_0 (src-element.2): an xs:element/@ref whose QName
     * resolves to no declaration (the import target file is
     * missing) is a schema-load error. Resolution is by
     * DECLARATION across the include/import graph (chameleon
     * includes adopt the includer's namespace); namespace-only
     * imports and missing files provide nothing. */
    LeptrisStatus st = (LeptrisStatus)0;
    std::string p = std::string(LEPTRIS_XSD_CASES_DIR) + "/import1_0.xsd";
    LeptrisXsdSchema s = leptris_xsd_compile_file(p.c_str(), &st);
    EXPECT_NE(st, LEPTRIS_OK)
        << "an unresolved ref QName must be rejected";
    EXPECT_NE(leptris_xsd_error(s), nullptr);
    leptris_xsd_free(s);
}

TEST(XsdConformanceClauses, ChameleonIncludeDeclaresResolve) {
    /* The counterpart contract: declarations inside a chameleon
     * include (no targetNamespace) resolve under the INCLUDING
     * schema's namespace — include1_0's ref="foo:bar" resolves to
     * the .inc's element bar, and the schema must load. */
    LeptrisStatus st = (LeptrisStatus)0;
    std::string p = std::string(LEPTRIS_XSD_CASES_DIR) + "/include1_0.xsd";
    LeptrisXsdSchema s = leptris_xsd_compile_file(p.c_str(), &st);
    EXPECT_EQ(st, LEPTRIS_OK);
    leptris_xsd_free(s);
}

/* ---- #1075: the differential conformance lane ---------------------
 *
 * MANIFEST.tsv is generated by scripts/gen_xsd_manifest.py: the
 * system libxml2 oracle (the Nokogiri-parity target, 2.9.13 at
 * generation) verdicts every (schema, instance) pair in the corpus —
 * valid / invalid / schema-error. The engine must converge on the
 * oracle. The pass floor is pinned from the first measured run and
 * is monotonic: raising it is progress, lowering it is a regression.
 */
TEST(XsdConformanceClauses, ImplicitXmlPrefixRefResolves) {
    /* leptris-ruby#478 repro 1: the slice-5 ref check resolved
     * QNames strictly through in-scope declarations, but the xml
     * prefix is PREDECLARED (XML Namespaces §3) — OOXML schemas
     * carry <xs:attribute ref="xml:lang"/> (dc.xsd, dcterms.xsd,
     * wml.xsd's xml:space) with only a locationless
     * <xs:import namespace="...XML/1998/namespace"/>. The failed
     * resolution aborted the ref check mid-graph and left the
     * schema poisoned: the doc's own root then reported "not
     * declared (strict)". */
    const char schema[] =
        "<?xml version=\"1.0\"?>"
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
        " targetNamespace=\"urn:t\" xmlns=\"urn:t\""
        " xmlns:xml=\"http://www.w3.org/XML/1998/namespace\""
        " elementFormDefault=\"qualified\">"
        " <xs:import namespace=\"http://www.w3.org/XML/1998/namespace\"/>"
        " <xs:complexType name=\"T\">"
        "  <xs:sequence><xs:element name=\"t\" type=\"xs:string\"/></xs:sequence>"
        "  <xs:attribute ref=\"xml:lang\" use=\"optional\"/>"
        " </xs:complexType>"
        " <xs:element name=\"root\" type=\"T\"/>"
        "</xs:schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(schema, strlen(schema), &st);
    ASSERT_NE(s, nullptr);
    EXPECT_EQ(st, LEPTRIS_OK) << leptris_xsd_error(s);
    EXPECT_EQ(leptris_xsd_error_count(s), 0u)
        << leptris_xsd_error_at(s, 0);
    leptris_xsd_free(s);
}

TEST(XsdConformance, ManifestExpectationsMatchOracle) {
    const std::string manifest_path =
        std::string(LEPTRIS_XSD_CASES_DIR) + "/MANIFEST.tsv";
    FILE* f = fopen(manifest_path.c_str(), "rb");
    ASSERT_NE(f, nullptr) << "manifest missing";
    const bool verbose = getenv("LEPTRIS_XSD_VERBOSE") != nullptr;
    char line[512];
    int pass = 0, fail = 0, total = 0;
    int pass_valid = 0, pass_invalid = 0, pass_schema_error = 0;
    while (fgets(line, sizeof(line), f)) {
        if (line[0] == '#' || line[0] == '\n') continue;
        char inst[256], schema[256], expect[32];
        if (std::sscanf(line, "%255[^\t]\t%255[^\t]\t%31s", inst, schema,
                        expect) != 3)
            continue;
        total++;
        std::string ipath =
            std::string(LEPTRIS_XSD_CASES_DIR) + "/" + inst;
        std::string spath =
            std::string(LEPTRIS_XSD_CASES_DIR) + "/" + schema;

        LeptrisStatus st = (LeptrisStatus)0;
        LeptrisXsdSchema s = leptris_xsd_compile_file(spath.c_str(), &st);
        bool ok;
        if (std::strcmp(expect, "schema-error") == 0) {
            /* the oracle cannot even load the schema: the engine must
             * reject it too (a clean parse-or-schema error, no crash) */
            ok = (s == (LeptrisXsdSchema)0) || st != LEPTRIS_OK;
            if (s != (LeptrisXsdSchema)0) leptris_xsd_free(s);
        } else if (s == (LeptrisXsdSchema)0) {
            ok = false; /* the oracle compiled it; we must too */
        } else {
            LeptrisDocument d =
                leptris_parse_file(ipath.c_str(), &st);
            if (!d) {
                ok = false;
            } else {
                int v = leptris_xsd_validate(s, d);
                ok = (std::strcmp(expect, "valid") == 0) ? (v == 1)
                                                          : (v != 1);
                leptris_document_free(d);
            }
            leptris_xsd_free(s);
        }
        if (ok) {
            pass++;
            if (std::strcmp(expect, "valid") == 0) pass_valid++;
            else if (std::strcmp(expect, "invalid") == 0) pass_invalid++;
            else pass_schema_error++;
        } else {
            fail++;
            if (verbose)
                printf("XSD-RED %s\t%s\t%s\n", inst, schema, expect);
        }
    }
    fclose(f);
    EXPECT_EQ(total, 1056) << "corpus shrank — regenerate the manifest";
    RecordProperty("pass", std::to_string(pass));
    RecordProperty("fail", std::to_string(fail));
    printf("XSD-CONF-BASELINE pass=%d fail=%d (valid=%d invalid=%d schema_error=%d)\n",
           pass, fail, pass_valid, pass_invalid, pass_schema_error);
    /* The floor: pinned at the first measured run (2026-10-14,
     * oracle libxml 2.9.13): 769/1056 — 36 false rejections of
     * valid documents, 45 false acceptances of invalid ones, and
     * all 206 schema-error fixtures compiling clean (the engine's
     * schema-constraint gate is laxer than the oracle's; see the
     * divergence tracker). Monotonically rising — each fix here
     * retires oracle divergences wholesale.
     * leptris-ruby#679 (targetNamespace qualification on validated
     * documents: the root-resolution ladder binds the global
     * declaration whose (namespaceURI, localName) matches exactly,
     * and form-qualified attribute declarations require the
     * namespace): 1020/1056 — nine root-mismatch / ns-grid rows
     * flipped (measured 2026-11-24). Raised by #2156 (the 1.1
     * identity-constraint work rides the shared engine:
     * schema-side selector/field namespace resolution,
     * per-scoping-element uniqueness, vacuous key tables, strict
     * keyref target tables): 1022/1056 — bug322411_0 (per-scope
     * uniqueness makes the engine agree with the oracle),
     * idc-keyref-err1 and changelog093 (the prefixed selectors now
     * match); bug322411_1 flips red on a stale pinned expectation
     * its own cited oracle no longer holds (see
     * xsd-dispositions/README.md). Measured 2026-11-24.
     * Raised by #2185 (the derivation-ok attribute-use clauses:
     * duplicate attribute use on the extension-folded table,
     * restriction derived-vs-base consistency with the
     * prohibited-row capture, and the prohibited instance-side
     * enforcement): 1041/1056 — the derivation-ok grid rows and
     * attruse_0_2 flip to their oracle verdicts (measured
     * 2026-11-26). Raised by the #2184 all lane (the relaxed xs:all
     * engine rides the shared paths: the xsi:nil="1" boolean
     * spelling, the order-free all matcher, the element-only
     * character-content gate): 1044/1056 — three rows flip to their
     * oracle verdicts (measured 2026-11-27 on the #2215 base).
     * Raised by the xsd11-wild-all wave (the chameleon-include
     * effective tns law on the ref-particle capture and the
     * xsi-attribute law): 1045/1056 (measured 2026-11-28). */
    EXPECT_GE(pass, 1045) << "conformance floor regressed";
    EXPECT_GE(pass_valid, 186);
    EXPECT_GE(pass_invalid, 657);
    EXPECT_GE(pass_schema_error, 202);
    RecordProperty("pass_valid", std::to_string(pass_valid));
    RecordProperty("pass_invalid", std::to_string(pass_invalid));
    RecordProperty("pass_schema_error", std::to_string(pass_schema_error));
}

// ---- #1735: unit-relative wildcard provenance across imports ----
// ##targetNamespace / ##other resolve against the target namespace
// of the unit the wildcard is DECLARED in, not the merged schema's
// main tns.
namespace {

int validate_compiled(LeptrisXsdSchema s, const char* xml) {
    LeptrisStatus vst = LEPTRIS_OK;
    LeptrisDocument d = leptris_parse_string(xml, strlen(xml), &vst);
    if (!d) return 0;
    int ok = leptris_xsd_validate(s, d);
    leptris_document_free(d);
    return ok;
}

/* Writable scratch directory for the on-disk compile specs. The
 * environment normally provides TMPDIR/TEMP/TMP (CI, dev shells,
 * windows runners); the #2199 ASAN+LSan container lane defines NONE
 * of them and runs the binary from a read-only mount, where the old
 * "." fallback silently failed every ofstream write — compile_set
 * then failed and the specs' early-return paths leaked the live
 * schema handle it returns. Fall through to POSIX /tmp before
 * giving up. */
static std::string xsd_scratch_dir() {
    const char* dir = std::getenv("TMPDIR");
    if (!dir) dir = std::getenv("TEMP"); /* windows runners define TEMP/TMP */
    if (!dir) dir = std::getenv("TMP");
    return dir ? std::string(dir) : std::string("/tmp");
}

/* XSD 1.0 §3.2.7: the xsi namespace's four attributes — xsi:type,
 * xsi:nil, xsi:schemaLocation, xsi:noNamespaceSchemaLocation — are
 * PROCESSOR-HONORED instance attributes, not schema-validated ones:
 * they pass through content models regardless of attribute
 * declarations or wildcards. The strict-attribute gate rejected them
 * as "not declared" (the bug141333/anyAttr-derive2/nvdcve
 * false-rejection family). */
TEST(XsdConformanceClauses, XsiNamespaceAttributesExemptFromStrictCheck) {
    const char schema[] =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
        " targetNamespace=\"urn:t\" xmlns=\"urn:t\">"
        " <xs:complexType name=\"T\">"
        "  <xs:sequence><xs:element name=\"t\" type=\"xs:string\"/></xs:sequence>"
        " </xs:complexType>"
        " <xs:element name=\"root\" type=\"T\"/>"
        "</xs:schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(schema, strlen(schema), &st);
    ASSERT_NE(s, nullptr);
    EXPECT_EQ(st, LEPTRIS_OK) << leptris_xsd_error(s);
    EXPECT_EQ(validate_compiled(
                  s,
                  "<root xmlns=\"urn:t\""
                  " xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\""
                  " xsi:schemaLocation=\"urn:t x.xsd\""
                  " xsi:noNamespaceSchemaLocation=\"y.xsd\"><t>x</t></root>"),
              1)
        << leptris_xsd_error_at(s, 0)
        << " (xsi:schemaLocation/noNamespaceSchemaLocation must pass "
           "a wildcard-less content model)";
    leptris_xsd_free(s);
}

/* The exemption is scoped to the xsi namespace: a foreign-namespace
 * attribute stays rejected by the strict gate (pinned on a type that
 * carries a declared attribute row — the gate walks types with
 * captured attribute tables). */
TEST(XsdConformanceClauses, ForeignNamespaceAttributeStillStrict) {
    const char schema[] =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
        " targetNamespace=\"urn:t\" xmlns=\"urn:t\">"
        " <xs:complexType name=\"T\">"
        "  <xs:sequence><xs:element name=\"t\" type=\"xs:string\"/></xs:sequence>"
        "  <xs:attribute name=\"id\" type=\"xs:string\"/>"
        " </xs:complexType>"
        " <xs:element name=\"root\" type=\"T\"/>"
        "</xs:schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(schema, strlen(schema), &st);
    ASSERT_NE(s, nullptr);
    EXPECT_EQ(st, LEPTRIS_OK) << leptris_xsd_error(s);
    EXPECT_EQ(validate_compiled(
                  s,
                  "<root xmlns=\"urn:t\" xmlns:f=\"urn:foreign\""
                  " f:note=\"hi\" id=\"x\"><t>x</t></root>"),
              0)
        << "a foreign-namespace attribute without a wildcard is still "
           "undeclared";
    leptris_xsd_free(s);
}

/* libxml2-compat: an UNPREFIXED type reference whose local name
 * matches a built-in datatype resolves to that built-in (the oracle
 * validates ns1_0's <element name='my' type='string'/> and
 * seq-dubl-elem1's type='base64Binary' exactly this way). Per QName
 * rules the name is namespace-less; the strict ladder correctly
 * fails it, the builtin fallback is the oracle's reading. */
TEST(XsdConformanceClauses, UnprefixedBuiltinTypeReferenceResolves) {
    /* the ns1_0 shape: unprefixed 'string' in a namespaced schema */
    const char schema[] =
        "<schema xmlns='http://www.w3.org/2001/XMLSchema'"
        " targetNamespace='http://my.ns/'>"
        " <element name='my' type='string'/>"
        "</schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(schema, strlen(schema), &st);
    ASSERT_NE(s, nullptr);
    EXPECT_EQ(st, LEPTRIS_OK) << leptris_xsd_error(s);
    EXPECT_EQ(validate_compiled(s, "<my xmlns='http://my.ns/'>some</my>"),
              1)
        << leptris_xsd_error_at(s, 0)
        << " (unprefixed type='string' must reach the builtin)";
    /* the lexical gate still applies: base64Binary rejects garbage */
    const char schema2[] =
        "<schema xmlns='http://www.w3.org/2001/XMLSchema'>"
        " <element name='PGPKeyID' type='base64Binary'/>"
        "</schema>";
    LeptrisXsdSchema s2 =
        leptris_xsd_compile(schema2, strlen(schema2), &st);
    ASSERT_NE(s2, nullptr);
    EXPECT_EQ(st, LEPTRIS_OK) << leptris_xsd_error(s2);
    EXPECT_EQ(validate_compiled(s2, "<PGPKeyID>!!!</PGPKeyID>"), 0)
        << "the unprefixed builtin's lexical gate must bite";
    leptris_xsd_free(s);
    leptris_xsd_free(s2);
}

/* An unprefixed type name that matches NO builtin stays loud. */
TEST(XsdConformanceClauses, UnprefixedUnknownTypeStillLoud) {
    const char schema[] =
        "<schema xmlns='http://www.w3.org/2001/XMLSchema'"
        " targetNamespace='http://my.ns/'>"
        " <element name='my' type='nosuchtype'/>"
        "</schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(schema, strlen(schema), &st);
    ASSERT_NE(s, nullptr);
    LeptrisDocument d =
        leptris_parse_string("<my xmlns='http://my.ns/'/>", strlen("<my xmlns='http://my.ns/'/>"), &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, d), 0)
        << "an unresolved unprefixed type must reject the instance";
    leptris_document_free(d);
    leptris_xsd_free(s);
}

/* SRC-attribute declaration clauses the oracle enforces at load
 * (3.2.3) — the 55-row schema-error family (src-attribute2,
 * 3-2-form, 3-2-type, 3-2-st, src-attribute4):
 *   .2  @default requires use=optional (or absent)
 *   .3  @ref excludes @type, @form and any non-annotation child
 *   .4  @type excludes the inline <simpleType>/<complexType> child
 */
TEST(XsdConformanceClauses, AttributeUseRequiredWithDefaultRejected) {
    const char* xsd =
        "<schema xmlns=\"http://www.w3.org/2001/XMLSchema\">"
        "<element name=\"foo\"><complexType>"
        "<attribute name=\"bar\" type=\"string\" use=\"required\""
        " default=\"moo\"/></complexType></element></schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(xsd, strlen(xsd), &st);
    EXPECT_NE(st, LEPTRIS_OK)
        << "src-attribute.2: default requires use=optional";
    EXPECT_NE(leptris_xsd_error(s), nullptr);
    leptris_xsd_free(s);
}

TEST(XsdConformanceClauses, AttributeRefWithTypeOrFormOrChildRejected) {
    const char* t =
        "<schema xmlns=\"http://www.w3.org/2001/XMLSchema\""
        " targetNamespace=\"urn:f\" xmlns:f=\"urn:f\">"
        "<element name=\"foo\"><complexType>"
        "<attribute ref=\"f:bar\" %s/></complexType></element>"
        "<attribute name=\"bar\" type=\"string\"/></schema>";
    char buf[512];
    const char* variants[] = {"type=\"string\"", "form=\"qualified\""};
    for (const char* v : variants) {
        snprintf(buf, sizeof(buf), t, v);
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisXsdSchema s =
            leptris_xsd_compile(buf, strlen(buf), &st);
        EXPECT_NE(st, LEPTRIS_OK)
            << "src-attribute.3: @ref must exclude '" << v << "'";
        leptris_xsd_free(s);
    }
    /* the inline <simpleType> child spelling (src-attribute3-2-st) */
    const char* stchild =
        "<schema xmlns=\"http://www.w3.org/2001/XMLSchema\""
        " targetNamespace=\"urn:f\" xmlns:f=\"urn:f\">"
        "<element name=\"foo\"><complexType>"
        "<attribute ref=\"f:bar\"><simpleType>"
        "<restriction base=\"string\"><maxLength value=\"20\"/>"
        "</restriction></simpleType></attribute>"
        "</complexType></element>"
        "<attribute name=\"bar\" type=\"string\"/></schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s =
        leptris_xsd_compile(stchild, strlen(stchild), &st);
    EXPECT_NE(st, LEPTRIS_OK)
        << "src-attribute.3: @ref must exclude the inline simpleType";
    leptris_xsd_free(s);
}

TEST(XsdConformanceClauses, AttributeTypeWithInlineChildRejected) {
    const char* xsd =
        "<schema xmlns=\"http://www.w3.org/2001/XMLSchema\">"
        "<attribute name=\"bar\" type=\"string\"><simpleType>"
        "<restriction base=\"string\"><maxLength value=\"20\"/>"
        "</restriction></simpleType></attribute>"
        "<element name=\"foo\"/></schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(xsd, strlen(xsd), &st);
    EXPECT_NE(st, LEPTRIS_OK)
        << "src-attribute.4: @type excludes the inline type child";
    EXPECT_NE(leptris_xsd_error(s), nullptr);
    leptris_xsd_free(s);
}

/* An attribute with @ref and NO forbidden extras still loads. */
TEST(XsdConformanceClauses, AttributeRefPlainStillLoads) {
    const char* xsd =
        "<schema xmlns=\"http://www.w3.org/2001/XMLSchema\""
        " targetNamespace=\"urn:f\" xmlns:f=\"urn:f\">"
        "<element name=\"foo\"><complexType>"
        "<attribute ref=\"f:bar\"/></complexType></element>"
        "<attribute name=\"bar\" type=\"string\"/></schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(xsd, strlen(xsd), &st);
    EXPECT_EQ(st, LEPTRIS_OK) << leptris_xsd_error(s);
    leptris_xsd_free(s);
}

/* An xs:-prefixed type reference must name a real builtin (the
 * length3 corpus schema's type='xs:non-positive-integer' — a
 * 1999-draft name that never shipped — must fail the schema, not
 * compile into an untyped declaration). The ur-types (anyType,
 * anySimpleType) and NOTATION stay legal. */
TEST(XsdConformanceClauses, UnknownBuiltinTypeReferenceRejected) {
    const char* t =
        "<schema xmlns=\"http://www.w3.org/2001/XMLSchema\">"
        " <complexType name=\"c\">"
        "  <sequence><element name=\"size\" type=\"%s\"/></sequence>"
        " </complexType>"
        " <element name=\"depth\" type=\"c\"/>"
        "</schema>";
    char buf[512];
    /* the 1999-draft spelling is not an XSD 1.0 builtin */
    snprintf(buf, sizeof(buf), t, "xs:non-positive-integer");
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(buf, strlen(buf), &st);
    EXPECT_NE(st, LEPTRIS_OK)
        << "xs:non-positive-integer does not resolve";
    EXPECT_NE(leptris_xsd_error(s), nullptr);
    leptris_xsd_free(s);
    /* the ur-types stay legal */
    snprintf(buf, sizeof(buf), t, "xs:anyType");
    LeptrisXsdSchema s2 = leptris_xsd_compile(buf, strlen(buf), &st);
    EXPECT_EQ(st, LEPTRIS_OK) << leptris_xsd_error(s2);
    leptris_xsd_free(s2);
}

/* The token family (everything derived from xs:token) validates
 * against the COLLAPSED value: element content " xy " against an
 * NMTOKEN-derived maxLength=2 restriction is valid (the import0_0
 * corpus row — the oracle collapses before the lexical and facet
 * checks; we compared the raw text). */
TEST(XsdConformanceClauses, TokenFamilyCollapsesElementWhitespace) {
    const char* xsd =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
        " targetNamespace=\"urn:i\" xmlns=\"urn:i\">"
        " <xs:simpleType name=\"tfoo\">"
        "  <xs:restriction base=\"xs:NMTOKEN\">"
        "   <xs:maxLength value=\"2\"/>"
        "  </xs:restriction>"
        " </xs:simpleType>"
        " <xs:element name=\"foo1\" type=\"tfoo\"/>"
        "</xs:schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(xsd, strlen(xsd), &st);
    ASSERT_NE(s, nullptr);
    EXPECT_EQ(st, LEPTRIS_OK) << leptris_xsd_error(s);
    EXPECT_EQ(validate_compiled(s,
                  "<foo1 xmlns=\"urn:i\">\n    xy\n  </foo1>"), 1)
        << leptris_xsd_error_at(s, 0)
        << " (collapsed 'xy' fits maxLength 2)";
    EXPECT_EQ(validate_compiled(s,
                  "<foo1 xmlns=\"urn:i\"> xyz </foo1>"), 0)
        << "collapsed 'xyz' exceeds maxLength 2";
    leptris_xsd_free(s);
}

/* The g-regional types all carry the optional timezone (Datatypes
 * §3.2.14-16: gYearMonth/gYear/gMonthDay/gDay/gMonth end with
 * timezone?) — --05Z, --01-01, ---31, --02-28Z, --12-31-06:00 (the
 * date_0 corpus family rejected the zoned spellings). */
TEST(XsdConformanceClauses, GRegionalLexicalsCarryOptionalTimezone) {
    const char* xsd =
        "<schema xmlns=\"http://www.w3.org/2001/XMLSchema\">"
        " <element name=\"m\" type=\"gMonth\"/>"
        " <element name=\"md\" type=\"gMonthDay\"/>"
        " <element name=\"d\" type=\"gDay\"/>"
        "</schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(xsd, strlen(xsd), &st);
    ASSERT_NE(s, nullptr);
    EXPECT_EQ(st, LEPTRIS_OK) << leptris_xsd_error(s);
    EXPECT_EQ(validate_compiled(s, "<m>--05Z</m>"), 1)
        << leptris_xsd_error_at(s, 0);
    EXPECT_EQ(validate_compiled(s, "<md>--12-31-06:00</md>"), 1);
    EXPECT_EQ(validate_compiled(s, "<d>---31</d>"), 1);
    /* garbage still rejects */
    EXPECT_EQ(validate_compiled(s, "<m>--5Z</m>"), 0);
    EXPECT_EQ(validate_compiled(s, "<m>--13Z</m>"), 0)
        << "month 13 is out of range even zoned";
    EXPECT_EQ(validate_compiled(s, "<m>--05</m>"), 1);
    EXPECT_EQ(validate_compiled(s, "<d>--31</d>"), 0)
        << "two leading dashes is not a gDay";
    leptris_xsd_free(s);
}

/* A no-tns unit's ##other wildcard: it excludes only the ABSENT
 * namespace — every attribute that HAS a
 * namespace matches (the anyAttr-derive1 family: the base type
 * lives in a no-tns imported unit, the derived type's own ##other
 * excludes urn:FOO, and the base's must still admit foo:barC).
 * The unit-tns capture recorded NULL for both "no tns" and "not
 * captured", so the fallback stamped the MERGED schema's tns onto
 * the wildcard and the exclusion fired against the wrong
 * namespace. */
TEST(XsdConformanceClauses, OtherWildcardInNoTnsUnitMatchesForeignNs) {
    std::string dir = ::testing::TempDir();
    FILE* f1 = fopen((dir + "x_notns_base.xsd").c_str(), "wb");
    ASSERT_NE(f1, nullptr);
    const char* base =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:complexType name=\"baseT\">"
        "<xs:anyAttribute namespace=\"##other\" processContents=\"lax\"/>"
        "</xs:complexType>"
        "</xs:schema>";
    fwrite(base, 1, strlen(base), f1);
    fclose(f1);
    FILE* f2 = fopen((dir + "x_notns_main.xsd").c_str(), "wb");
    ASSERT_NE(f2, nullptr);
    const char* mainx =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
        " xmlns:b=\"urn:base\" targetNamespace=\"urn:t\""
        " xmlns=\"urn:t\">"
        "<xs:import namespace=\"urn:base\""
        " schemaLocation=\"x_notns_base.xsd\"/>"
        "<xs:complexType name=\"derT\">"
        "<xs:complexContent>"
        "<xs:extension base=\"b:baseT\">"
        "<xs:anyAttribute namespace=\"##other\" processContents=\"lax\"/>"
        "</xs:extension>"
        "</xs:complexContent>"
        "</xs:complexType>"
        "<xs:element name=\"r\" type=\"derT\"/>"
        "</xs:schema>";
    fwrite(mainx, 1, strlen(mainx), f2);
    fclose(f2);

    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s =
        leptris_xsd_compile_file((dir + "x_notns_main.xsd").c_str(), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0) << "status " << (int)st;
    /* the DERIVED ##other (relative to urn:t) rejects urn:t; the
     * BASE ##other (relative to the ABSENT tns of urn:base's unit)
     * must admit it through the extension union — the fix target */
    EXPECT_EQ(validate_compiled(
                  s, "<r xmlns=\"urn:t\" xmlns:t=\"urn:t\" t:a=\"1\"/>"),
              1)
        << leptris_xsd_error_at(s, 0)
        << " (##other in the no-tns base unit must match urn:t)";
    /* an attribute in a THIRD namespace passes the derived wildcard
     * directly (##other relative to urn:t matches urn:f) */
    EXPECT_EQ(validate_compiled(
                  s, "<r xmlns=\"urn:t\" xmlns:f=\"urn:f\" f:a=\"1\"/>"),
              1)
        << leptris_xsd_error_at(s, 0);
    /* a NO-NAMESPACE attribute matches neither: ##other never
     * matches ##local, and the derived wildcard is tns-scoped */
    EXPECT_EQ(validate_compiled(s, "<r xmlns=\"urn:t\" a=\"1\"/>"), 0)
        << "##other excludes no-namespace attributes";
    leptris_xsd_free(s);
    remove((dir + "x_notns_base.xsd").c_str());
    remove((dir + "x_notns_main.xsd").c_str());
}

/* An EMPTY content model (a complexType with no particles —
 * attribute-only or attributeGroup-only) allows NO element children:
 * the anyAttr-derive2 family accepted whole foreign subtrees there. */
TEST(XsdConformanceClauses, EmptyContentModelRejectsElementChildren) {
    const char schema[] =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
        " targetNamespace=\"urn:t\" xmlns=\"urn:t\">"
        " <xs:complexType name=\"T\">"
        "  <xs:attribute name=\"id\" type=\"xs:string\"/>"
        " </xs:complexType>"
        " <xs:element name=\"root\" type=\"T\"/>"
        "</xs:schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(schema, strlen(schema), &st);
    ASSERT_NE(s, nullptr);
    EXPECT_EQ(st, LEPTRIS_OK) << leptris_xsd_error(s);
    EXPECT_EQ(validate_compiled(
                  s, "<root id=\"x\"><child/></root>"), 0)
        << "element children of an attribute-only complexType are "
           "not allowed";
    leptris_xsd_free(s);
}

/* imp.xsd carries tns urn:imp and a type whose wildcard uses
 * ##targetNamespace; main.xsd (tns urn:main) imports it. An
 * instance child in urn:imp satisfies the wildcard (declaring
 * unit's tns), one in urn:other never does. */
TEST(XsdWildcardUnitTns1735, ElementTargetNamespaceInImportedUnit) {
    std::string dir = ::testing::TempDir();
    FILE* f1 = fopen((dir + "x1735imp.xsd").c_str(), "wb");
    ASSERT_NE(f1, nullptr);
    const char* imp =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
        " targetNamespace=\"urn:imp\">"
        "<xs:complexType name=\"CT_Open\">"
        "<xs:sequence>"
        "<xs:any namespace=\"##targetNamespace\" processContents=\"skip\""
        " minOccurs=\"0\" maxOccurs=\"unbounded\"/>"
        "</xs:sequence>"
        "</xs:complexType>"
        "</xs:schema>";
    fwrite(imp, 1, strlen(imp), f1);
    fclose(f1);
    FILE* f2 = fopen((dir + "x1735main.xsd").c_str(), "wb");
    ASSERT_NE(f2, nullptr);
    const char* mainx =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
        " xmlns:i=\"urn:imp\""
        " targetNamespace=\"urn:main\">"
        "<xs:import namespace=\"urn:imp\""
        " schemaLocation=\"x1735imp.xsd\"/>"
        "<xs:element name=\"r\" type=\"i:CT_Open\"/>"
        "</xs:schema>";
    fwrite(mainx, 1, strlen(mainx), f2);
    fclose(f2);

    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s =
        leptris_xsd_compile_file((dir + "x1735main.xsd").c_str(), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0) << "status " << (int)st;
    /* child in the IMPORTED unit's tns: the wildcard's
     * ##targetNamespace is urn:imp (the declaring unit). The root is
     * namespaced — globals require the target namespace
     * (leptris-ruby#679). */
    EXPECT_EQ(validate_compiled(
                  s, "<r xmlns=\"urn:main\"><x xmlns=\"urn:imp\"/></r>"),
              1)
        << "##targetNamespace must resolve against urn:imp";
    /* a third namespace matches neither reading */
    EXPECT_EQ(
        validate_compiled(s, "<r xmlns=\"urn:main\"><x xmlns=\"urn:other\"/></r>"),
        0);
    leptris_xsd_free(s);
    remove((dir + "x1735imp.xsd").c_str());
    remove((dir + "x1735main.xsd").c_str());
}

/* ##other in the imported unit excludes the declaring unit's tns
 * (urn:imp) only — the MAIN unit's tns (urn:main) is "other". */
TEST(XsdWildcardUnitTns1735, ElementOtherInImportedUnit) {
    std::string dir = ::testing::TempDir();
    FILE* f1 = fopen((dir + "x1735oimp.xsd").c_str(), "wb");
    ASSERT_NE(f1, nullptr);
    const char* imp =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
        " targetNamespace=\"urn:imp\">"
        "<xs:complexType name=\"CT_Open\">"
        "<xs:sequence>"
        "<xs:any namespace=\"##other\" processContents=\"skip\""
        " minOccurs=\"0\" maxOccurs=\"unbounded\"/>"
        "</xs:sequence>"
        "</xs:complexType>"
        "</xs:schema>";
    fwrite(imp, 1, strlen(imp), f1);
    fclose(f1);
    FILE* f2 = fopen((dir + "x1735omain.xsd").c_str(), "wb");
    ASSERT_NE(f2, nullptr);
    const char* mainx =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
        " xmlns:i=\"urn:imp\""
        " targetNamespace=\"urn:main\">"
        "<xs:import namespace=\"urn:imp\""
        " schemaLocation=\"x1735oimp.xsd\"/>"
        "<xs:element name=\"r\" type=\"i:CT_Open\"/>"
        "</xs:schema>";
    fwrite(mainx, 1, strlen(mainx), f2);
    fclose(f2);

    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s =
        leptris_xsd_compile_file((dir + "x1735omain.xsd").c_str(), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0) << "status " << (int)st;
    /* the declaring unit's own tns is what ##other excludes */
    EXPECT_EQ(validate_compiled(s, "<r xmlns=\"urn:main\"><x xmlns=\"urn:imp\"/></r>"),
              0);
    /* the main unit's tns is OTHER relative to urn:imp */
    EXPECT_EQ(validate_compiled(s, "<r xmlns=\"urn:main\"><x xmlns=\"urn:main\"/></r>"),
              1)
        << "##other is relative to urn:imp, not the main tns";
    leptris_xsd_free(s);
    remove((dir + "x1735oimp.xsd").c_str());
    remove((dir + "x1735omain.xsd").c_str());
}

/* attribute wildcards carry the same unit-relative provenance */
TEST(XsdWildcardUnitTns1735, AnyAttrTargetNamespaceInImportedUnit) {
    std::string dir = ::testing::TempDir();
    FILE* f1 = fopen((dir + "x1735aimp.xsd").c_str(), "wb");
    ASSERT_NE(f1, nullptr);
    const char* imp =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
        " targetNamespace=\"urn:imp\">"
        "<xs:complexType name=\"CT_Open\">"
        "<xs:sequence>"
        "<xs:element name=\"a\" type=\"xs:token\"/>"
        "</xs:sequence>"
        "<xs:anyAttribute namespace=\"##targetNamespace\""
        " processContents=\"skip\"/>"
        "</xs:complexType>"
        "</xs:schema>";
    fwrite(imp, 1, strlen(imp), f1);
    fclose(f1);
    FILE* f2 = fopen((dir + "x1735amain.xsd").c_str(), "wb");
    ASSERT_NE(f2, nullptr);
    const char* mainx =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
        " xmlns:i=\"urn:imp\""
        " targetNamespace=\"urn:main\">"
        "<xs:import namespace=\"urn:imp\""
        " schemaLocation=\"x1735aimp.xsd\"/>"
        "<xs:element name=\"r\" type=\"i:CT_Open\"/>"
        "</xs:schema>";
    fwrite(mainx, 1, strlen(mainx), f2);
    fclose(f2);

    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s =
        leptris_xsd_compile_file((dir + "x1735amain.xsd").c_str(), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0) << "status " << (int)st;
    /* the extra attribute lives in urn:imp = the declaring unit's
     * ##targetNamespace (root namespaced per leptris-ruby#679) */
    EXPECT_EQ(validate_compiled(
                  s, "<r xmlns=\"urn:main\" xmlns:x=\"urn:imp\" x:note=\"hi\"><a>x</a></r>"),
              1)
        << "anyAttribute ##targetNamespace must resolve against urn:imp";
    /* a foreign-namespace attribute never matches */
    EXPECT_EQ(validate_compiled(
                  s,
                  "<r xmlns=\"urn:main\" xmlns:y=\"urn:other\" y:note=\"hi\"><a>x</a></r>"),
              0);
    leptris_xsd_free(s);
    remove((dir + "x1735aimp.xsd").c_str());
    remove((dir + "x1735amain.xsd").c_str());
}

// ---- XSD 1.0 §2.6.2/§3.3.4: xsi:type instance type substitution --
// (moxml#433) An element carrying xsi:type is assessed against the
// NAMED type, not the declared one. The engine ignored the
// attribute, so a valid xsi:type-derived instance (Derived extends
// Base with a required particle) was rejected against Base's
// content model.
namespace {

const char* const k_xsi_type_schema =
    "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
    " elementFormDefault=\"qualified\">"
    " <xs:complexType name=\"Base\">"
    "  <xs:sequence><xs:element name=\"a\" type=\"xs:string\"/></xs:sequence>"
    " </xs:complexType>"
    " <xs:complexType name=\"Derived\">"
    "  <xs:complexContent>"
    "   <xs:extension base=\"Base\">"
    "    <xs:sequence><xs:element name=\"b\" type=\"xs:string\"/></xs:sequence>"
    "   </xs:extension>"
    "  </xs:complexContent>"
    " </xs:complexType>"
    " <xs:element name=\"doc\" type=\"Base\"/>"
    "</xs:schema>";

LeptrisXsdSchema compile_string(const char* xsd) {
    LeptrisStatus st = LEPTRIS_OK;
    return leptris_xsd_compile(xsd, strlen(xsd), &st);
}

}  // namespace

TEST(XsdConformanceClauses, XsiTypeDerivedInstanceValidates) {
    LeptrisXsdSchema s = compile_string(k_xsi_type_schema);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    /* xsi:type="Derived" (unprefixed — no-namespace schema): a then
     * b is exactly Derived's particle sequence. */
    EXPECT_EQ(validate_compiled(
                  s,
                  "<doc xmlns:xsi=\"http://www.w3.org/2001/"
                  "XMLSchema-instance\" xsi:type=\"Derived\">"
                  "<a>x</a><b>y</b></doc>"),
              1)
        << "xsi:type must replace the declared type for assessment";
    /* The named type's own constraints apply: Derived requires b. */
    EXPECT_EQ(validate_compiled(
                  s,
                  "<doc xmlns:xsi=\"http://www.w3.org/2001/"
                  "XMLSchema-instance\" xsi:type=\"Derived\">"
                  "<a>x</a></doc>"),
              0);
    /* Declared Base governs without xsi:type: the extension's b
     * particle is out of model. */
    EXPECT_EQ(validate_compiled(
                  s, "<doc><a>x</a><b>y</b></doc>"),
              0);
    leptris_xsd_free(s);
}

TEST(XsdConformanceClauses, XsiTypePrefixedResolvesInScope) {
    const char schema[] =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
        " xmlns=\"urn:t\" targetNamespace=\"urn:t\">"
        " <xs:complexType name=\"Base\">"
        "  <xs:sequence><xs:element name=\"a\" type=\"xs:string\"/></xs:sequence>"
        " </xs:complexType>"
        " <xs:complexType name=\"Derived\">"
        "  <xs:complexContent>"
        "   <xs:extension base=\"Base\">"
        "    <xs:sequence><xs:element name=\"b\" type=\"xs:string\"/></xs:sequence>"
        "   </xs:extension>"
        "  </xs:complexContent>"
        " </xs:complexType>"
        " <xs:element name=\"doc\" type=\"Base\"/>"
        "</xs:schema>";
    LeptrisXsdSchema s = compile_string(schema);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    /* The instance binds its own prefix to the target namespace —
     * xsi:type resolves through the INSTANCE's in-scope
     * declarations (the OOXML shape), not the schema document's.
     * The root itself is namespaced: globals require the target
     * namespace (leptris-ruby#679). */
    EXPECT_EQ(validate_compiled(
                  s,
                  "<i:doc xmlns:i=\"urn:t\" xmlns:xsi=\"http://www.w3.org/"
                  "2001/XMLSchema-instance\" xsi:type=\"i:Derived\">"
                  "<a>x</a><b>y</b></i:doc>"),
              1)
        << "prefixed xsi:type resolves through in-scope bindings";
    leptris_xsd_free(s);
}

TEST(XsdConformanceClauses, XsiTypeSimpleTypeRestrictsText) {
    const char schema[] =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        " <xs:element name=\"v\" type=\"xs:string\"/>"
        "</xs:schema>";
    LeptrisXsdSchema s = compile_string(schema);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    /* xsi:type to a builtin lexical space: the integer gate fires
     * where the declared string gate would pass anything. The xs
     * prefix resolves through the instance's own binding. */
    EXPECT_EQ(validate_compiled(
                  s,
                  "<v xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
                  " xmlns:xsi=\"http://www.w3.org/2001/"
                  "XMLSchema-instance\" xsi:type=\"xs:integer\">42</v>"),
              1);
    EXPECT_EQ(validate_compiled(
                  s,
                  "<v xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
                  " xmlns:xsi=\"http://www.w3.org/2001/"
                  "XMLSchema-instance\" xsi:type=\"xs:integer\">nope</v>"),
              0)
        << "xsi:type to a builtin must enforce that builtin's lexical"
           " space";
    leptris_xsd_free(s);
}

TEST(XsdConformanceClauses, XsiTypeUnknownTypeIsLoud) {
    LeptrisXsdSchema s = compile_string(k_xsi_type_schema);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    /* xsi:type naming a type the compiled schema never declared:
     * loud, never a silent accept (#1615 class). */
    EXPECT_EQ(validate_compiled(
                  s,
                  "<doc xmlns:xsi=\"http://www.w3.org/2001/"
                  "XMLSchema-instance\" xsi:type=\"Missing\">"
                  "<a>x</a></doc>"),
              0);
    /* An unbound prefix cannot resolve: loud as well. */
    EXPECT_EQ(validate_compiled(
                  s,
                  "<doc xmlns:xsi=\"http://www.w3.org/2001/"
                  "XMLSchema-instance\" xsi:type=\"u:Derived\">"
                  "<a>x</a></doc>"),
              0);
    leptris_xsd_free(s);
}

TEST(XsdConformanceClauses, XsiTypeAtDepthGlobalChild) {
  const char schema[] =
      "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
      " targetNamespace=\"urn:t\" xmlns=\"urn:t\""
      " elementFormDefault=\"qualified\">"
      " <xs:complexType name=\"Base\">"
      "  <xs:sequence><xs:element name=\"a\" type=\"xs:string\"/></xs:sequence>"
      " </xs:complexType>"
      " <xs:complexType name=\"Derived\">"
      "  <xs:complexContent>"
      "   <xs:extension base=\"Base\">"
      "    <xs:sequence><xs:element name=\"b\" type=\"xs:string\"/></xs:sequence>"
      "   </xs:extension>"
      "  </xs:complexContent>"
      " </xs:complexType>"
      " <xs:element name=\"doc\" type=\"Base\"/>"
      " <xs:element name=\"wrap\">"
      "  <xs:complexType>"
      "   <xs:sequence><xs:element ref=\"doc\"/></xs:sequence>"
      "  </xs:complexType>"
      " </xs:element>"
      "</xs:schema>";
  LeptrisXsdSchema s = compile_string(schema);
  ASSERT_NE(s, (LeptrisXsdSchema)0);
  /* leptris-ruby#535 depth case, global-declaration child: the
   * child walk re-enters validate_element, which reads xsi:type.
   * The prefix resolves through the ROOT's declaration -- in
   * scope, not just the bearing element's own. */
  EXPECT_EQ(validate_compiled(
                s,
                "<wrap xmlns=\"urn:t\" xmlns:i=\"urn:t\""
                " xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\">"
                "<doc xsi:type=\"i:Derived\"><a>x</a><b>y</b></doc></wrap>"),
            1)
      << "xsi:type must be honored on a global child below the root";
  /* the declared type governs without xsi:type: b is out of Base. */
  EXPECT_EQ(validate_compiled(
                s, "<wrap xmlns=\"urn:t\"><doc><a>x</a><b>y</b></doc></wrap>"),
            0);
  leptris_xsd_free(s);
}

TEST(XsdConformanceClauses, XsiTypeAtDepthParticleTypedChild) {
  const char schema[] =
      "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
      " targetNamespace=\"urn:t\" xmlns=\"urn:t\""
      " elementFormDefault=\"qualified\">"
      " <xs:complexType name=\"Base\">"
      "  <xs:sequence><xs:element name=\"a\" type=\"xs:string\"/></xs:sequence>"
      " </xs:complexType>"
      " <xs:complexType name=\"Derived\">"
      "  <xs:complexContent>"
      "   <xs:extension base=\"Base\">"
      "    <xs:sequence><xs:element name=\"b\" type=\"xs:string\"/></xs:sequence>"
      "   </xs:extension>"
      "  </xs:complexContent>"
      " </xs:complexType>"
      " <xs:element name=\"wrap\">"
      "  <xs:complexType>"
      "   <xs:sequence><xs:element name=\"doc\" type=\"Base\"/></xs:sequence>"
      "  </xs:complexType>"
      " </xs:element>"
      "</xs:schema>";
  LeptrisXsdSchema s = compile_string(schema);
  ASSERT_NE(s, (LeptrisXsdSchema)0);
  /* leptris-ruby#535 depth case, local particle: no global `doc`
   * exists, so the child is typed by wrap's particle -- xsi:type
   * must still substitute Derived's model at that depth. */
  EXPECT_EQ(validate_compiled(
                s,
                "<wrap xmlns=\"urn:t\" xmlns:i=\"urn:t\""
                " xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\">"
                "<doc xsi:type=\"i:Derived\"><a>x</a><b>y</b></doc></wrap>"),
            1)
      << "xsi:type must substitute on a particle-typed child too";
  /* the named type's own constraint applies: Derived needs b. */
  EXPECT_EQ(validate_compiled(
                s,
                "<wrap xmlns=\"urn:t\" xmlns:i=\"urn:t\""
                " xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\">"
                "<doc xsi:type=\"i:Derived\"><a>x</a></doc></wrap>"),
            0);
  /* without xsi:type the declared particle type governs: b is out
   * of Base's model. */
  EXPECT_EQ(validate_compiled(
                s, "<wrap xmlns=\"urn:t\"><doc><a>x</a><b>y</b></doc></wrap>"),
            0);
  leptris_xsd_free(s);
}

}  // namespace

// #1841: structured error rows — {kind, component, line, column,
// message} mirrors the RNG report shape (#1126). The message text
// stays byte-identical to leptris_xsd_error_at (compat); the new
// fields carry what verrf already knew at push time, un-flattened.
TEST(XsdErrorReport, StructuredRowsCarryKindComponentPosition) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xsd[] =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:element name=\"note\">"
        "<xs:complexType>"
        "<xs:sequence>"
        "<xs:element name=\"to\" type=\"xs:string\"/>"
        "<xs:element name=\"from\" type=\"xs:string\"/>"
        "</xs:sequence>"
        "<xs:attribute name=\"id\" type=\"xs:integer\" use=\"required\"/>"
        "</xs:complexType>"
        "</xs:element>"
        "</xs:schema>";
    LeptrisXsdSchema s = leptris_xsd_compile(xsd, strlen(xsd), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0) << "status " << (int)st;
    // id="abc" fails the integer lexical; <to> is missing from the
    // sequence — two findings, two classes, same instance position.
    const char doc[] =
        "<note id=\"abc\"><from>a</from></note>";
    LeptrisDocument d = leptris_parse_string(doc, strlen(doc), &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, d), 0);
    size_t n = leptris_xsd_error_count(s);
    ASSERT_EQ(n, (size_t)2);

    const LeptrisXsdErrorRecord* rows = NULL;
    size_t rn = leptris_xsd_error_report(s, &rows);
    ASSERT_EQ(rn, (size_t)2);
    ASSERT_NE(rows, (const LeptrisXsdErrorRecord*)0);

    int saw_attr = 0, saw_model = 0;
    for (size_t i = 0; i < rn; i++) {
        // message compat: the row text IS the enumerated string
        EXPECT_STREQ(rows[i].message, leptris_xsd_error_at(s, i));
        // instance position carried structurally, not just in prose
        EXPECT_EQ(rows[i].line, 1u);
        EXPECT_GT(rows[i].column, 0u);
        if (strcmp(rows[i].kind, "attribute-use") == 0) {
            saw_attr = 1;
            EXPECT_STREQ(rows[i].component, "id");
        } else if (strcmp(rows[i].kind, "content-model") == 0) {
            saw_model = 1;
            EXPECT_STREQ(rows[i].component, "note");
        } else {
            ADD_FAILURE() << "unexpected kind " << rows[i].kind;
        }
    }
    EXPECT_TRUE(saw_attr);
    EXPECT_TRUE(saw_model);
    leptris_document_free(d);
    leptris_xsd_free(s);
}

// A valid document reports zero rows and leaves the out-pointer
// untouched-NULL; the handle stays reusable for the next validate.
TEST(XsdErrorReport, ValidDocumentYieldsZeroRows) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xsd[] =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:element name=\"note\" type=\"xs:string\"/>"
        "</xs:schema>";
    LeptrisXsdSchema s = leptris_xsd_compile(xsd, strlen(xsd), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0) << "status " << (int)st;
    const char doc[] = "<note>hi</note>";
    LeptrisDocument d = leptris_parse_string(doc, strlen(doc), &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, d), 1);
    const LeptrisXsdErrorRecord* rows = (const LeptrisXsdErrorRecord*)1;
    EXPECT_EQ(leptris_xsd_error_report(s, &rows), (size_t)0);
    EXPECT_EQ(rows, (const LeptrisXsdErrorRecord*)0);
    // NULL schema tolerated like the count accessor.
    EXPECT_EQ(leptris_xsd_error_report(NULL, &rows), (size_t)0);
    leptris_document_free(d);
    leptris_xsd_free(s);
}

// #2541: a content-model error names the instance element it was
// raised on. The report row must stay readable after the validated
// document is freed — component is copied at push time (under ASan
// the old borrowed pointer is a heap-use-after-free here).
TEST(XsdErrorReport, ComponentOutlivesTheValidatedDocument) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xsd[] =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:element name=\"book\">"
        "<xs:complexType>"
        "<xs:sequence>"
        "<xs:element name=\"title\" type=\"xs:string\"/>"
        "<xs:element name=\"author\" type=\"xs:string\"/>"
        "</xs:sequence>"
        "</xs:complexType>"
        "</xs:element>"
        "</xs:schema>";
    LeptrisXsdSchema s = leptris_xsd_compile(xsd, strlen(xsd), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0) << "status " << (int)st;
    const char doc[] = "<book><author>a</author></book>";
    LeptrisDocument d = leptris_parse_string(doc, strlen(doc), &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, d), 0);
    leptris_document_free(d);

    const LeptrisXsdErrorRecord* rows = NULL;
    size_t rn = leptris_xsd_error_report(s, &rows);
    ASSERT_GT(rn, (size_t)0);
    int saw_model = 0;
    for (size_t i = 0; i < rn; i++) {
        if (strcmp(rows[i].kind, "content-model") == 0) {
            saw_model = 1;
            EXPECT_STREQ(rows[i].component, "book");
        }
    }
    EXPECT_TRUE(saw_model);
    leptris_xsd_free(s);
}

// moxml#460 (1): version reporting — the facade and lutaml-xsd scope
// 1.0-only checks against the effective version. "1.1" when the
// schema root carries @version="1.1" (the engine applies 1.1
// semantics for that flag: xs:alternative CTA, xs:assert), else
// "1.0". The strings are static; NULL schema tolerated.
TEST(XsdVersion, ReportsEffectiveVersion) {
    LeptrisStatus st = LEPTRIS_OK;
    const char v11[] =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
        " version=\"1.1\">"
        "<xs:element name=\"e\" type=\"xs:string\"/>"
        "</xs:schema>";
    LeptrisXsdSchema s11 = leptris_xsd_compile(v11, strlen(v11), &st);
    ASSERT_NE(s11, (LeptrisXsdSchema)0) << "status " << (int)st;
    EXPECT_STREQ(leptris_xsd_version(s11), "1.1");
    leptris_xsd_free(s11);

    const char v10[] =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:element name=\"e\" type=\"xs:string\"/>"
        "</xs:schema>";
    LeptrisXsdSchema s10 = leptris_xsd_compile(v10, strlen(v10), &st);
    ASSERT_NE(s10, (LeptrisXsdSchema)0) << "status " << (int)st;
    EXPECT_STREQ(leptris_xsd_version(s10), "1.0");
    leptris_xsd_free(s10);

    // a 1.0-style non-1.1 version string stays "1.0"
    const char vother[] =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
        " version=\"1.0\">"
        "<xs:element name=\"e\" type=\"xs:string\"/>"
        "</xs:schema>";
    LeptrisXsdSchema so = leptris_xsd_compile(vother, strlen(vother), &st);
    ASSERT_NE(so, (LeptrisXsdSchema)0) << "status " << (int)st;
    EXPECT_STREQ(leptris_xsd_version(so), "1.0");
    leptris_xsd_free(so);

    EXPECT_EQ(leptris_xsd_version(NULL), (const char*)0);
}

// moxml#460: XSD 1.1 negative wildcards — notQName on xs:any and
// xs:anyAttribute. A name hit on the negative list rejects the
// particle REGARDLESS of the positive namespace filter; ##defined
// resolves against the schema's own declarations. Prefixed literal
// QNames need instance-side prefix resolution and are deferred.
TEST(XsdNegativeWildcard, NotQNameDefinedRejectsDeclaredElement) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xsd[] =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:element name=\"known\" type=\"xs:string\"/>"
        "<xs:element name=\"holder\">"
        "<xs:complexType>"
        "<xs:sequence>"
        "<xs:any namespace=\"##any\" notQName=\"##defined\""
        " minOccurs=\"0\" maxOccurs=\"unbounded\"/>"
        "</xs:sequence>"
        "</xs:complexType>"
        "</xs:element>"
        "</xs:schema>";
    LeptrisXsdSchema s = leptris_xsd_compile(xsd, strlen(xsd), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0) << "status " << (int)st;

    // an UNDEFINED foreign element passes the wildcard
    const char ok[] = "<holder><undefined/></holder>";
    LeptrisDocument d = leptris_parse_string(ok, strlen(ok), &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, d), 1);
    leptris_document_free(d);

    // the DECLARED element is excluded by notQName="##defined"
    const char bad[] = "<holder><known/></holder>";
    LeptrisDocument b = leptris_parse_string(bad, strlen(bad), &st);
    ASSERT_NE(b, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, b), 0);
    leptris_document_free(b);
    leptris_xsd_free(s);
}

TEST(XsdNegativeWildcard, NotQNameLiteralExcludesNoNamespaceName) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xsd[] =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:element name=\"holder\">"
        "<xs:complexType>"
        "<xs:sequence>"
        "<xs:any namespace=\"##any\" notQName=\"banned\""
        " minOccurs=\"0\" maxOccurs=\"unbounded\"/>"
        "</xs:sequence>"
        "</xs:complexType>"
        "</xs:element>"
        "</xs:schema>";
    LeptrisXsdSchema s = leptris_xsd_compile(xsd, strlen(xsd), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0) << "status " << (int)st;

    const char ok[] = "<holder><fine/></holder>";
    LeptrisDocument d = leptris_parse_string(ok, strlen(ok), &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, d), 1);
    leptris_document_free(d);

    const char bad[] = "<holder><banned/></holder>";
    LeptrisDocument b = leptris_parse_string(bad, strlen(bad), &st);
    ASSERT_NE(b, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, b), 0);
    leptris_document_free(b);
    leptris_xsd_free(s);
}

TEST(XsdNegativeWildcard, AnyAttributeNotQNameDefined) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xsd[] =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:attribute name=\"kind\" type=\"xs:string\"/>"
        "<xs:element name=\"holder\">"
        "<xs:complexType>"
        "<xs:attribute name=\"own\" type=\"xs:string\"/>"
        "<xs:anyAttribute notQName=\"##defined\"/>"
        "</xs:complexType>"
        "</xs:element>"
        "</xs:schema>";
    LeptrisXsdSchema s = leptris_xsd_compile(xsd, strlen(xsd), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0) << "status " << (int)st;

    // an undefined foreign attribute passes the wildcard
    const char ok[] = "<holder own=\"1\" foreign=\"2\"/>";
    LeptrisDocument d = leptris_parse_string(ok, strlen(ok), &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, d), 1);
    leptris_document_free(d);

    // the DECLARED global attribute is excluded by ##defined
    const char bad[] = "<holder own=\"1\" kind=\"x\"/>";
    LeptrisDocument b = leptris_parse_string(bad, strlen(bad), &st);
    ASSERT_NE(b, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, b), 0);
    leptris_document_free(b);
    leptris_xsd_free(s);
}

// moxml#464-adjacent false-valid: an EMPTY instance against a
// required-particle content model must fail — the walk's `!n`
// early-return let it pass (the NFA never saw the instance).
TEST(XsdContentModel, EmptyInstanceAgainstRequiredSequenceFails) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xsd[] =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:element name=\"note\">"
        "<xs:complexType>"
        "<xs:sequence>"
        "<xs:element name=\"to\" type=\"xs:string\"/>"
        "</xs:sequence>"
        "</xs:complexType>"
        "</xs:element>"
        "</xs:schema>";
    LeptrisXsdSchema s = leptris_xsd_compile(xsd, strlen(xsd), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0) << "status " << (int)st;

    const char empty[] = "<note/>";
    LeptrisDocument d = leptris_parse_string(empty, strlen(empty), &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, d), 0);
    leptris_document_free(d);

    // the satisfied model stays valid
    const char full[] = "<note><to>x</to></note>";
    LeptrisDocument f = leptris_parse_string(full, strlen(full), &st);
    ASSERT_NE(f, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, f), 1);
    leptris_document_free(f);
    leptris_xsd_free(s);
}

/* leptris#1879: processContents="skip" imposes NO constraint on the
 * matched element — even when a global declaration exists (XSD 1.0
 * section 3.9.4.2). The engine found the declaration and validated
 * its lexical type anyway. */
TEST(XsdValidate, SkipWildcardSuppressesChildValidation) {
    const char* sch =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:element name=\"root\"><xs:complexType><xs:sequence>"
        "<xs:any processContents=\"skip\" minOccurs=\"0\""
        " maxOccurs=\"unbounded\"/>"
        "</xs:sequence></xs:complexType></xs:element>"
        "<xs:element name=\"a\" type=\"xs:ID\"/>"
        "</xs:schema>";
    /* '1' is not a valid ID — but the skip wildcard forbids the check */
    EXPECT_EQ(validate_doc(sch, "<root><a>1</a></root>"), 1);
    EXPECT_EQ(validate_doc(sch, "<root><x><y/></x></root>"), 1);
    EXPECT_EQ(validate_doc(sch, "<root/>"), 1);

    /* control: the default (strict) still validates a DECLARED child
     * through the global declaration; wildcard-admitted undeclared
     * names pass under every processContents (the pinned moxml#460
     * semantics) */
    const char* strict =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:element name=\"root\"><xs:complexType><xs:sequence>"
        "<xs:any minOccurs=\"0\" maxOccurs=\"unbounded\"/>"
        "</xs:sequence></xs:complexType></xs:element>"
        "<xs:element name=\"a\" type=\"xs:ID\"/>"
        "</xs:schema>";
    EXPECT_EQ(validate_doc(strict, "<root><a>1</a></root>"), 0);
    EXPECT_EQ(validate_doc(strict, "<root><x><y/></x></root>"), 1);

    /* lax validates DECLARED children, skips undeclared ones */
    const char* lax =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:element name=\"root\"><xs:complexType><xs:sequence>"
        "<xs:any processContents=\"lax\" minOccurs=\"0\""
        " maxOccurs=\"unbounded\"/>"
        "</xs:sequence></xs:complexType></xs:element>"
        "<xs:element name=\"a\" type=\"xs:ID\"/>"
        "</xs:schema>";
    EXPECT_EQ(validate_doc(lax, "<root><a>1</a></root>"), 0);
    EXPECT_EQ(validate_doc(lax, "<root><undeclared><y/></undeclared></root>"),
              1);
}

/* leptris#1881: schema-SET compilation — a head document cannot see
 * substitution-group members declared in schemas that IMPORT it,
 * because nothing loads those. leptris_xsd_compile_set merges every
 * listed document into one schema; the member (g:foo1) then rides
 * the head's content model (f:bar's choice over f:foo). */
TEST(XsdCompile, SchemaSetSeesImportingDocumentsMembers) {
    LeptrisStatus st = LEPTRIS_OK;
    const char* paths[] = {
        LEPTRIS_XSD_CASES_DIR "/schema_set/f.xsd",
        LEPTRIS_XSD_CASES_DIR "/schema_set/g.xsd",
    };
    LeptrisXsdSchema s =
        leptris_xsd_compile_set(paths, 2, &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0) << "status " << (int)st;
    const char* inst =
        "<f:foo xmlns:f=\"f\" xmlns:g=\"g\">"
        "<f:bar><g:foo1 x=\"1\"><f:bar/></g:foo1></f:bar></f:foo>";
    LeptrisDocument d = leptris_parse_string(inst, strlen(inst), &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s, d), 1);
    leptris_document_free(d);

    /* order independence: the importing document first */
    const char* paths2[] = {
        LEPTRIS_XSD_CASES_DIR "/schema_set/g.xsd",
        LEPTRIS_XSD_CASES_DIR "/schema_set/f.xsd",
    };
    LeptrisXsdSchema s2 = leptris_xsd_compile_set(paths2, 2, &st);
    ASSERT_NE(s2, (LeptrisXsdSchema)0) << "status " << (int)st;
    d = leptris_parse_string(inst, strlen(inst), &st);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(leptris_xsd_validate(s2, d), 1);
    leptris_document_free(d);
    leptris_xsd_free(s);
    leptris_xsd_free(s2);
}

/* leptris#1878: an element declaration with no type= and no inline
 * type has {type definition} = xs:anyType (XSD 1.0 section 3.3.2) —
 * any attributes, lax content. It must not be reported undeclared. */
TEST(XsdValidate, TypelessElementDeclarationIsAnyType) {
    const char* sch =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:element name=\"root\"/>"
        "</xs:schema>";
    EXPECT_EQ(validate_doc(sch, "<root/>"), 1);
    /* anyType accepts any attributes and any lax content */
    EXPECT_EQ(validate_doc(sch, "<root anything='1'><x/></root>"), 1);
    EXPECT_EQ(validate_doc(sch, "<root>text<Y a='b'/></root>"), 1);
    /* spelling the default explicitly keeps working */
    const char* sch2 =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:element name=\"root\" type=\"xs:anyType\"/>"
        "</xs:schema>";
    EXPECT_EQ(validate_doc(sch2, "<root/>"), 1);
    EXPECT_EQ(validate_doc(sch2, "<root a='1'><x/></root>"), 1);
    /* a wrong root name is still undeclared */
    EXPECT_EQ(validate_doc(sch, "<other/>"), 0);
}

/* leptris#1880: top-level declarations form one symbol space — an
 * attributeGroup ref must resolve regardless of declaration order
 * (W3C suite addB096). The ref was expanded at capture time against
 * the groups captured so far, so a group declared AFTER the
 * referencing type vanished. */
TEST(XsdValidate, AttributeGroupRefResolvesRegardlessOfOrder) {
    const char* before =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:attributeGroup name=\"g\"><xs:attribute name=\"b\"/>"
        "</xs:attributeGroup>"
        "<xs:complexType name=\"base\"><xs:attribute name=\"a\"/>"
        "</xs:complexType>"
        "<xs:element name=\"root\"><xs:complexType><xs:complexContent>"
        "<xs:extension base=\"base\"><xs:attributeGroup ref=\"g\"/>"
        "</xs:extension>"
        "</xs:complexContent></xs:complexType></xs:element>"
        "</xs:schema>";
    const char* after =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:complexType name=\"base\"><xs:attribute name=\"a\"/>"
        "</xs:complexType>"
        "<xs:element name=\"root\"><xs:complexType><xs:complexContent>"
        "<xs:extension base=\"base\"><xs:attributeGroup ref=\"g\"/>"
        "</xs:extension>"
        "</xs:complexContent></xs:complexType></xs:element>"
        "<xs:attributeGroup name=\"g\"><xs:attribute name=\"b\"/>"
        "</xs:attributeGroup>"
        "</xs:schema>";
    EXPECT_EQ(validate_doc(before, "<root/>"), 1);
    EXPECT_EQ(validate_doc(after, "<root/>"), 1);
    /* the group's rows actually apply in both orders */
    EXPECT_EQ(validate_doc(before, "<root b='1'/>"), 1);
    EXPECT_EQ(validate_doc(after, "<root b='1'/>"), 1);
}

/* leptris#1882: length facets on LIST types count items, not
 * characters; on QName/NOTATION the length family does not apply. */
TEST(XsdValidate, LengthFacetsCountListItemsNotCharacters) {
    /* IDREFS list: "a b" is 2 items (3 characters) */
    const char* t2 =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:element name=\"test\"><xs:complexType>"
        "<xs:attribute name=\"a\"><xs:simpleType>"
        "<xs:restriction base=\"xs:IDREFS\"><xs:length value=\"2\"/>"
        "</xs:restriction></xs:simpleType></xs:attribute>"
        "</xs:complexType></xs:element></xs:schema>";
    EXPECT_EQ(validate_doc(t2, "<test a='a b'/>"), 1);
    /* length=3 rejects the 2-item list */
    const char* t3 =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:element name=\"test\"><xs:complexType>"
        "<xs:attribute name=\"a\"><xs:simpleType>"
        "<xs:restriction base=\"xs:IDREFS\"><xs:length value=\"3\"/>"
        "</xs:restriction></xs:simpleType></xs:attribute>"
        "</xs:complexType></xs:element></xs:schema>";
    EXPECT_EQ(validate_doc(t3, "<test a='a b'/>"), 0);
    /* minLength/maxLength on NMTOKENS count items */
    const char* mn =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:element name=\"test\"><xs:complexType>"
        "<xs:attribute name=\"a\"><xs:simpleType>"
        "<xs:restriction base=\"xs:NMTOKENS\"><xs:minLength value=\"3\"/>"
        "</xs:restriction></xs:simpleType></xs:attribute>"
        "</xs:complexType></xs:element></xs:schema>";
    EXPECT_EQ(validate_doc(mn, "<test a='foofo more'/>"), 0);
    const char* mx =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:element name=\"test\"><xs:complexType>"
        "<xs:attribute name=\"a\"><xs:simpleType>"
        "<xs:restriction base=\"xs:NMTOKENS\"><xs:maxLength value=\"5\"/>"
        "</xs:restriction></xs:simpleType></xs:attribute>"
        "</xs:complexType></xs:element></xs:schema>";
    EXPECT_EQ(validate_doc(mx, "<test a='foofo more'/>"), 1);
}

TEST(XsdValidate, QNameNotationIgnoreLengthFacets) {
    const char* qn =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:element name=\"test\"><xs:complexType>"
        "<xs:attribute name=\"a\"><xs:simpleType>"
        "<xs:restriction base=\"xs:QName\"><xs:length value=\"4\"/>"
        "</xs:restriction></xs:simpleType></xs:attribute>"
        "</xs:complexType></xs:element></xs:schema>";
    EXPECT_EQ(validate_doc(qn, "<test a='foofo'/>"), 1);
    const char* nt =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
        " xmlns:t=\"urn:t\">"
        "<xs:notation name=\"g\" public=\"p\" system=\"s\"/>"
        "<xs:element name=\"test\"><xs:complexType>"
        "<xs:attribute name=\"a\"><xs:simpleType>"
        "<xs:restriction base=\"xs:NOTATION\">"
        "<xs:enumeration value=\"g\"/>"
        "<xs:length value=\"4\"/>"
        "</xs:restriction></xs:simpleType></xs:attribute>"
        "</xs:complexType></xs:element></xs:schema>";
    EXPECT_EQ(validate_doc(nt, "<test a='g'/>"), 1);
    /* user LIST type: facets count items too */
    const char* ul =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:simpleType name=\"two\"><xs:list itemType=\"xs:token\"/>"
        "</xs:simpleType>"
        "<xs:element name=\"test\"><xs:complexType>"
        "<xs:attribute name=\"a\"><xs:simpleType>"
        "<xs:restriction base=\"two\"><xs:length value=\"2\"/>"
        "</xs:restriction></xs:simpleType></xs:attribute>"
        "</xs:complexType></xs:element></xs:schema>";
    EXPECT_EQ(validate_doc(ul, "<test a='x y'/>"), 1);
    EXPECT_EQ(validate_doc(ul, "<test a='x'/>"), 0);
}

/* leptris#1894: pathological occurrence products. A counted particle
 * multiplies the expanded NFA (finite maxOccurs copies the subtree per
 * copy), so nested large bounds grow the automaton exponentially and a
 * huge finite bound walks the copy loop until the process dies. The
 * compile-time size guard fails LOUDLY — a structured report row and a
 * -1 (not evaluable) from the public face — instead of consuming the
 * machine. */
TEST(XsdContent, PathologicalProductFailsLoudlyNotOom) {
    std::string xsd =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:element name=\"r\"><xs:complexType><xs:sequence"
        " minOccurs=\"0\" maxOccurs=\"2000\"><xs:element name=\"e\""
        " minOccurs=\"0\" maxOccurs=\"2000\"/></xs:sequence>"
        "</xs:complexType></xs:element></xs:schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s =
        leptris_xsd_compile(xsd.data(), xsd.size(), &st);
    ASSERT_EQ(st, LEPTRIS_OK);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    /* 2000 x 2000 = 4e6 expanded copies — over the cap. Zero children
     * keep the simulation cheap; the BUILD is what the guard bounds. */
    EXPECT_EQ(leptris_xsd_content_valid(s, "r", NULL, NULL, 0), -1);
    /* the loud message rides the schema error face (validator rows
     * carry it on the instance-validation path instead) */
    const char* err = leptris_xsd_error(s);
    ASSERT_NE(err, nullptr);
    EXPECT_NE(std::string(err).find("size cap"), std::string::npos)
        << "error: " << err;
    leptris_xsd_free(s);
}

/* lutaml/moxml#514: the cap is a resource guard, not a validity
 * verdict. A content model whose NFA crosses the cap is engine-INERT
 * at INSTANCE validation — no structured row flips a suite-valid
 * document to invalid (the compile-time loud face above is the one
 * place the guard reports). */
TEST(XsdContent, Issue514CapIsInertAtInstanceValidation) {
    std::string xsd =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:element name=\"r\"><xs:complexType><xs:sequence"
        " minOccurs=\"0\" maxOccurs=\"2000\"><xs:element name=\"e\""
        " minOccurs=\"0\" maxOccurs=\"2000\"/></xs:sequence>"
        "</xs:complexType></xs:element></xs:schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s =
        leptris_xsd_compile(xsd.data(), xsd.size(), &st);
    ASSERT_EQ(st, LEPTRIS_OK);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    LeptrisDocument d = leptris_parse_string("<r><e/><e/></r>", 15, &st);
    ASSERT_NE(d, nullptr);
    /* The instance is suite-valid and stays valid: the capped model
     * is skipped, not failed. */
    EXPECT_EQ(leptris_xsd_validate(s, d), 1);
    EXPECT_EQ(leptris_xsd_error_count(s), 0u);
    leptris_document_free(d);
    leptris_xsd_free(s);
}

TEST(XsdContent, Issue1894ReproStaysUnderCapAndCorrect) {
    /* The issue's exact shape — seq maxOccurs=100 x element
     * unbounded — lowers to a loop region (not copies) and must stay
     * far under the cap with normal answers. */
    const char xsd[] =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
        "<xs:element name=\"r\"><xs:complexType><xs:sequence"
        " maxOccurs=\"100\"><xs:element name=\"e\""
        " maxOccurs=\"unbounded\"/></xs:sequence></xs:complexType>"
        "</xs:element></xs:schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s =
        leptris_xsd_compile(xsd, strlen(xsd), &st);
    ASSERT_EQ(st, LEPTRIS_OK);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    const char* e[] = {"e"};
    EXPECT_EQ(leptris_xsd_content_valid(s, "r", e, NULL, 1), 1);
    /* minOccurs defaults to 1 on the inner element: empty violates */
    EXPECT_EQ(leptris_xsd_content_valid(s, "r", NULL, NULL, 0), 0);
    const char* x[] = {"x"};
    EXPECT_EQ(leptris_xsd_content_valid(s, "r", x, NULL, 1), 0);
    EXPECT_EQ(leptris_xsd_error_count(s), 0u);
    leptris_xsd_free(s);
}


/* leptris-ruby#569 family: cross-namespace references into an
 * IMPORTED unit. The importing schema must declare xmlns="urn:a"
 * as the DEFAULT namespace — unprefixed ref QNames resolve to
 * no-namespace otherwise (spec behavior, the #1901 repro lesson). */
TEST(XsdCrossNs, AttributeRefIntoImportedUnitResolves) {
    const char* rel =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
        " targetNamespace=\"urn:r\" elementFormDefault=\"qualified\">"
        "<xs:simpleType name=\"ST_RelId\">"
        "<xs:restriction base=\"xs:string\"/></xs:simpleType>"
        "<xs:attribute name=\"embed\" type=\"ST_RelId\"/>"
        "</xs:schema>";
    const char* main =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
        " xmlns:r=\"urn:r\" xmlns=\"urn:a\" targetNamespace=\"urn:a\""
        " elementFormDefault=\"qualified\">"
        "<xs:import namespace=\"urn:r\" schemaLocation=\"blip_repro_rel.xsd\"/>"
        "<xs:attributeGroup name=\"AG_Blob\">"
        "<xs:attribute ref=\"r:embed\" use=\"optional\"/>"
        "</xs:attributeGroup>"
        "<xs:complexType name=\"CT_Blip\">"
        "<xs:sequence><xs:element name=\"e\" type=\"xs:string\""
        " minOccurs=\"0\"/></xs:sequence>"
        "<xs:attributeGroup ref=\"AG_Blob\"/>"
        "</xs:complexType>"
        "<xs:element name=\"blip\" type=\"CT_Blip\"/>"
        "</xs:schema>";

    std::string base = xsd_scratch_dir();
    std::string rel_path = base + "/blip_repro_rel.xsd";
    std::string main_path = base + "/blip_repro_main.xsd";
    {
        std::ofstream f(rel_path);
        f << rel;
    }
    {
        std::ofstream f(main_path);
        f << main;
    }
    const char* paths[2] = {rel_path.c_str(), main_path.c_str()};
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s =
        leptris_xsd_compile_set(paths, 2, &st);
    if (st != LEPTRIS_OK || s == (LeptrisXsdSchema)0) {
        /* compile_set returns a live handle even on failure (the
         * parked error rides it) — free it before the early return
         * (#2199: this GTEST_FAIL used to leak the schema). */
        const char* err = s ? leptris_xsd_error(s) : "(no handle)";
        std::string err_msg = err ? err : "(null)";
        if (s) leptris_xsd_free(s);
        GTEST_FAIL() << "compile_set failed st=" << (int)st
                     << " err=" << err_msg;
    }

    EXPECT_EQ(validate_compiled(s,
                "<a:blip xmlns:a=\"urn:a\" xmlns:r=\"urn:r\""
                " r:embed=\"rId2\"><e>x</e></a:blip>"),
              1)
        << "cross-unit attribute ref must resolve: "
        << leptris_xsd_error(s);
    std::remove(rel_path.c_str());
    std::remove(main_path.c_str());
    leptris_xsd_free(s);
}

/* Same shape through the single-document import chase. */
TEST(XsdCrossNs, SingleDocImportChaseResolves) {
    const char* rel =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
        " targetNamespace=\"urn:r\" elementFormDefault=\"qualified\">"
        "<xs:simpleType name=\"ST_RelId\">"
        "<xs:restriction base=\"xs:string\"/></xs:simpleType>"
        "<xs:attribute name=\"embed\" type=\"ST_RelId\"/>"
        "</xs:schema>";
    const char* main =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
        " xmlns:r=\"urn:r\" xmlns=\"urn:a\" targetNamespace=\"urn:a\""
        " elementFormDefault=\"qualified\">"
        "<xs:import namespace=\"urn:r\""
        " schemaLocation=\"blip_chase_rel.xsd\"/>"
        "<xs:attributeGroup name=\"AG_Blob\">"
        "<xs:attribute ref=\"r:embed\" use=\"optional\"/>"
        "</xs:attributeGroup>"
        "<xs:complexType name=\"CT_Blip\">"
        "<xs:sequence><xs:element name=\"e\" type=\"xs:string\""
        " minOccurs=\"0\"/></xs:sequence>"
        "<xs:attributeGroup ref=\"AG_Blob\"/>"
        "</xs:complexType>"
        "<xs:element name=\"blip\" type=\"CT_Blip\"/>"
        "</xs:schema>";

    std::string base = xsd_scratch_dir();
    std::string rel_path = base + "/blip_chase_rel.xsd";
    std::string main_path = base + "/blip_chase_main.xsd";
    {
        std::ofstream f(rel_path);
        f << rel;
    }
    {
        std::ofstream f(main_path);
        f << main;
    }
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s =
        leptris_xsd_compile_file(main_path.c_str(), &st);
    if (st != LEPTRIS_OK || s == (LeptrisXsdSchema)0) {
        const char* err = s ? leptris_xsd_error(s) : "(no handle)";
        GTEST_FAIL() << "single-doc compile failed st=" << (int)st
                     << " err=" << (err ? err : "(null)");
    }

    EXPECT_EQ(validate_compiled(s,
                "<a:blip xmlns:a=\"urn:a\" xmlns:r=\"urn:r\""
                " r:embed=\"rId2\"><e>x</e></a:blip>"),
              1)
        << "import-chase attribute ref must resolve: "
        << leptris_xsd_error(s);
    std::remove(rel_path.c_str());
    std::remove(main_path.c_str());
    leptris_xsd_free(s);
}

/* The #569 regression itself: the #1880 attributeGroup pre-pass
 * captured AG_Blob and resolved its <xs:attribute ref="r:embed"/>
 * row BEFORE the import chase registered the referenced unit's
 * r:embed — the row used to be silently dropped, so whole-instance
 * validation then rejected every a:blip @r:embed ("not declared
 * (strict)") on the real DrawingML chain. The row must survive as
 * pending and resolve once the full capture has run. */
TEST(XsdCrossNs, AttrGroupRefRowResolvedAfterImportChase) {
    const char* rel =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
        " targetNamespace=\"urn:r\" elementFormDefault=\"qualified\">"
        "<xs:attribute name=\"embed\" type=\"xs:string\"/>"
        "</xs:schema>";
    const char* main =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
        " xmlns:r=\"urn:r\" xmlns=\"urn:a\" targetNamespace=\"urn:a\""
        " elementFormDefault=\"qualified\">"
        "<xs:import namespace=\"urn:r\" schemaLocation=\"ag569_rel.xsd\"/>"
        "<xs:attributeGroup name=\"AG_Blob\">"
        "<xs:attribute ref=\"r:embed\"/>"
        "</xs:attributeGroup>"
        "<xs:complexType name=\"CT_Blip\">"
        "<xs:sequence><xs:element name=\"e\" type=\"xs:string\""
        " minOccurs=\"0\"/></xs:sequence>"
        "<xs:attributeGroup ref=\"AG_Blob\"/>"
        "</xs:complexType>"
        "<xs:element name=\"blip\" type=\"CT_Blip\"/>"
        "</xs:schema>";

    std::string base = xsd_scratch_dir();
    std::string rel_path = base + "/ag569_rel.xsd";
    std::string main_path = base + "/ag569_main.xsd";
    {
        std::ofstream f(rel_path);
        f << rel;
    }
    {
        std::ofstream f(main_path);
        f << main;
    }
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s =
        leptris_xsd_compile_file(main_path.c_str(), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    const char* err = leptris_xsd_error(s);
    ASSERT_EQ(st, LEPTRIS_OK)
        << "compile failed: " << (err ? err : "(null)");

    EXPECT_EQ(validate_compiled(s,
                "<a:blip xmlns:a=\"urn:a\" xmlns:r=\"urn:r\""
                " r:embed=\"rId2\"><e>x</e></a:blip>"),
              1)
        << "pre-pass ref row must resolve after the import chase: "
        << leptris_xsd_error(s);
    std::remove(rel_path.c_str());
    std::remove(main_path.c_str());
    leptris_xsd_free(s);
}

/* leptris-ruby#569: compiling the REAL wml.xsd (ISO transitional,
 * 790 element decls, import chain to the drawing units) must yield
 * a cleanly compiled schema — a missing import file poisons the
 * graph (the '{mce}Ignorable' class), and the merged capture must
 * carry every unit. The schema set is bundled at $BLIP_CHAIN_DIR
 * in dev; CI skips when the fixture is absent so the suite stays
 * hermetic. */
TEST(XsdCrossNs, RealWmlChainCompilesDeclarations) {
    const char* dir = std::getenv("BLIP_CHAIN_DIR");
    if (!dir || *dir == '\0') {
        GTEST_SKIP() << "BLIP_CHAIN_DIR not set";
    }
    std::string wml = std::string(dir) + "/wml.xsd";
    std::ifstream f(wml);
    ASSERT_TRUE(f.good()) << wml;
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile_file(wml.c_str(), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    const char* err = leptris_xsd_error(s);
    EXPECT_EQ(st, LEPTRIS_OK)
        << "compile status " << (int)st
        << " decls=" << leptris_xsd_declaration_count(s)
        << " err=" << (err ? err : "(clean)");
    leptris_xsd_free(s);
}

/* leptris#1911: vc:minVersion="1.1" marks the schema as XSD 1.1
 * (the W3C suite and moxml both use the versioning namespace; the
 * plain version attribute is the other legal spelling). The
 * alternative's test selects the type — validation must run the
 * SELECTED type's content model, in both directions. */
TEST(Xsd11Gate, CtaSelectsAlternativeType) {
    const char xsd[] =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
        " vc:minVersion=\"1.1\""
        " xmlns:vc=\"http://www.w3.org/2007/XMLSchema-versioning\">"
        "<xs:element name=\"shape\" type=\"Shape\">"
        "<xs:alternative test=\"@kind='circle'\" type=\"Circle\"/>"
        "</xs:element>"
        "<xs:complexType name=\"Shape\" abstract=\"true\">"
        "<xs:attribute name=\"kind\" type=\"xs:string\"/>"
        "</xs:complexType>"
        "<xs:complexType name=\"Circle\">"
        "<xs:complexContent><xs:extension base=\"Shape\">"
        "<xs:sequence><xs:element name=\"r\" type=\"xs:integer\"/>"
        "</xs:sequence></xs:extension></xs:complexContent>"
        "</xs:complexType></xs:schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(xsd, strlen(xsd), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    ASSERT_EQ(st, LEPTRIS_OK) << leptris_xsd_error(s);
    EXPECT_STREQ(leptris_xsd_version(s), "1.1")
        << "vc:minVersion must gate the 1.1 feature set";
    EXPECT_EQ(validate_compiled(s,
                "<shape kind=\"circle\"><r>4</r></shape>"),
              1)
        << "the selected Circle type admits <r>: "
        << leptris_xsd_error(s);
    EXPECT_EQ(validate_compiled(s, "<shape kind=\"circle\"/>"), 0)
        << "the selected Circle type REQUIRES <r>";
    leptris_xsd_free(s);
}

/* leptris#1910: an xs:assert in a vc:minVersion="1.1" schema must
 * be evaluated — a violating instance produces an assertion row. */
TEST(Xsd11Gate, AssertIsEvaluated) {
    const char xsd[] =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
        " vc:minVersion=\"1.1\""
        " xmlns:vc=\"http://www.w3.org/2007/XMLSchema-versioning\">"
        "<xs:element name=\"size\">"
        "<xs:complexType><xs:sequence>"
        "<xs:element name=\"w\" type=\"xs:integer\"/>"
        "<xs:element name=\"h\" type=\"xs:integer\"/>"
        "</xs:sequence><xs:assert test=\"w le h\"/></xs:complexType>"
        "</xs:element></xs:schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(xsd, strlen(xsd), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    ASSERT_EQ(st, LEPTRIS_OK) << leptris_xsd_error(s);
    EXPECT_EQ(validate_compiled(s, "<size><w>3</w><h>5</h></size>"), 1)
        << "satisfying assert must stay valid: "
        << leptris_xsd_error(s);
    EXPECT_EQ(validate_compiled(s, "<size><w>9</w><h>5</h></size>"), 0)
        << "violating assert must produce a finding";
    leptris_xsd_free(s);
}

/* leptris#1913: xs:override (XSD 1.1 Structures §I.4) — the base
 * document's declarations load (xs:override is an include-family
 * chase), then the override body's same-named declarations REPLACE
 * them. Previously override was absent from the chase condition:
 * the base never loaded and the body's nested declarations were
 * never captured — an empty symbol space (decls=0). */
TEST(Xsd11Gate, OverrideLoadsBaseAndReplacesComponents) {
    const char* base =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
        " targetNamespace=\"urn:b\" xmlns=\"urn:b\""
        " elementFormDefault=\"qualified\">"
        "<xs:element name=\"doc\" type=\"Doc\"/>"
        "<xs:complexType name=\"Doc\">"
        "<xs:sequence><xs:element name=\"a\" type=\"xs:string\"/>"
        "</xs:sequence></xs:complexType></xs:schema>";
    const char* ovr =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
        " targetNamespace=\"urn:b\" xmlns=\"urn:b\""
        " elementFormDefault=\"qualified\" vc:minVersion=\"1.1\""
        " xmlns:vc=\"http://www.w3.org/2007/XMLSchema-versioning\">"
        "<xs:override schemaLocation=\"ovr1913_base.xsd\">"
        "<xs:complexType name=\"Doc\">"
        "<xs:sequence><xs:element name=\"b\" type=\"xs:integer\"/>"
        "</xs:sequence></xs:complexType>"
        "</xs:override></xs:schema>";
    std::string tmp = xsd_scratch_dir();
    std::string base_path = tmp + "/ovr1913_base.xsd";
    std::string ovr_path = tmp + "/ovr1913_ovr.xsd";
    {
        std::ofstream f(base_path);
        f << base;
    }
    {
        std::ofstream f(ovr_path);
        f << ovr;
    }
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile_file(ovr_path.c_str(), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    ASSERT_EQ(st, LEPTRIS_OK) << leptris_xsd_error(s);
    EXPECT_GT(leptris_xsd_declaration_count(s), 0u)
        << "override must not produce an empty symbol space";
    EXPECT_EQ(validate_compiled(s, "<doc xmlns=\"urn:b\"><b>1</b></doc>"),
              1)
        << "the overridden Doc admits <b>: " << leptris_xsd_error(s);
    EXPECT_EQ(validate_compiled(s, "<doc xmlns=\"urn:b\"><a>x</a></doc>"),
              0)
        << "the overridden Doc no longer admits <a>";
    std::remove(base_path.c_str());
    std::remove(ovr_path.c_str());
    leptris_xsd_free(s);
}

/* leptris#1920: a strict wildcard's declaration lookup must see the
 * merged set — the imported document's globals. Both vehicles (the
 * set compile and the single-document import chase) validate the
 * matched element; pinned so the document-local regression cannot
 * return silently. */
TEST(XsdCrossNs, StrictWildcardSeesImportedDeclarations) {
    const char* head =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
        " targetNamespace=\"http://foobar\" xmlns=\"http://foobar\">"
        "<xs:import namespace=\"http://foo\""
        " schemaLocation=\"w1920_decl.xsd\"/>"
        "<xs:element name=\"foo\"><xs:complexType><xs:sequence>"
        "<xs:any namespace=\"##any\" processContents=\"strict\"/>"
        "</xs:sequence></xs:complexType></xs:element></xs:schema>";
    const char* decl =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
        " targetNamespace=\"http://foo\" xmlns=\"http://foo\">"
        "<xs:element name=\"bar\" type=\"xs:string\"/></xs:schema>";
    std::string base = xsd_scratch_dir();
    std::string head_path = base + "/w1920_head.xsd";
    std::string decl_path = base + "/w1920_decl.xsd";
    {
        std::ofstream f(head_path);
        f << head;
    }
    {
        std::ofstream f(decl_path);
        f << decl;
    }
    const char* paths[2] = {head_path.c_str(), decl_path.c_str()};
    const char* xml =
        "<foo xmlns=\"http://foobar\" xmlns:b=\"http://foo\">"
        "<b:bar>hi</b:bar></foo>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile_set(paths, 2, &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    if (st != LEPTRIS_OK) {
        /* compile_set returns a live handle even on failure — free
         * it before the early return (#2199: the ASSERT_EQ here used
         * to leak the schema). */
        std::string err_msg =
            leptris_xsd_error(s) ? leptris_xsd_error(s) : "(null)";
        leptris_xsd_free(s);
        GTEST_FAIL() << "status " << (int)st << " err=" << err_msg;
    }
    EXPECT_EQ(validate_compiled(s, xml), 1)
        << "set compile: strict wildcard admits the imported bar: "
        << leptris_xsd_error(s);
    leptris_xsd_free(s);

    s = leptris_xsd_compile_file(head_path.c_str(), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    ASSERT_EQ(st, LEPTRIS_OK) << leptris_xsd_error(s);
    EXPECT_EQ(validate_compiled(s, xml), 1)
        << "single-doc chase: strict wildcard admits the imported bar: "
        << leptris_xsd_error(s);
    leptris_xsd_free(s);
    std::remove(head_path.c_str());
    std::remove(decl_path.c_str());
}

/* leptris#1923 (W3C msData ctE019, oracle: libxml2 validates): a
 * chameleon-included document's global attributes — referenced by
 * the derived type's restriction — must be admitted at validation.
 * fooType restricts mytype1 keeping attrTest1; the instance carries
 * attrTest2 as well, and libxml2 admits it (the restriction chain's
 * declarations remain visible for strict admission). */
TEST(XsdCrossNs, ChameleonRestrictionAdmitsBaseChainAttributes) {
    const char* head =
        "<?xml version=\"1.0\"?>\n"
        "<xsd:schema xmlns:xsd=\"http://www.w3.org/2001/XMLSchema\""
        " targetNamespace=\"a\" xmlns=\"a\">"
        "<xsd:include schemaLocation=\"cte019_b.xsd\"/>"
        "<xsd:element name=\"doc\" type=\"fooType\"/>"
        "</xsd:schema>";
    const char* chameleon =
        "<?xml version=\"1.0\"?>\n"
        "<xsd:schema xmlns:xsd=\"http://www.w3.org/2001/XMLSchema\">"
        "<xsd:simpleType name=\"myType\">"
        "<xsd:restriction base=\"xsd:string\"/></xsd:simpleType>"
        "<xsd:complexType name=\"mytype1\"><xsd:simpleContent>"
        "<xsd:extension base=\"myType\">"
        "<xsd:attribute ref=\"attrTest1\"/>"
        "<xsd:attribute ref=\"attrTest2\"/>"
        "</xsd:extension></xsd:simpleContent></xsd:complexType>"
        "<xsd:complexType name=\"fooType\"><xsd:simpleContent>"
        "<xsd:restriction base=\"mytype1\">"
        "<xsd:attribute ref=\"attrTest1\"/>"
        "</xsd:restriction></xsd:simpleContent></xsd:complexType>"
        "<xsd:attribute name=\"attrTest1\" type=\"xsd:int\"/>"
        "<xsd:attribute name=\"attrTest2\" type=\"xsd:ID\"/>"
        "</xsd:schema>";
    std::string base = xsd_scratch_dir();
    std::string head_path = base + "/cte019_a.xsd";
    std::string ch_path = base + "/cte019_b.xsd";
    {
        std::ofstream f(head_path);
        f << head;
    }
    {
        std::ofstream f(ch_path);
        f << chameleon;
    }
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile_file(head_path.c_str(), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    ASSERT_EQ(st, LEPTRIS_OK) << leptris_xsd_error(s);
    EXPECT_EQ(validate_compiled(s,
                "<a:doc xmlns:a=\"a\" a:attrTest1=\"1\""
                " a:attrTest2=\"b\" />"),
              1)
        << "the restriction chain's attribute must be admitted: "
        << leptris_xsd_error(s);
    std::remove(head_path.c_str());
    std::remove(ch_path.c_str());
    leptris_xsd_free(s);
}

/* leptris#1926 (W3C msData idF030): an xs:redefine that EXTENDS the
 * redefined type keeps the extension in the compiled model — the
 * body's own definitions replace the base's name bindings (capture
 * after the base; the ladder sees the new head), and the body's
 * extension folds against the base at capture time. Pinned with the
 * fixture's shape: tabletype(r?) extended by (c); the instance
 * carries r+c per t. */
TEST(XsdCrossNs, RedefineExtensionKeepsTheExtensionModel) {
    const char* base =
        "<?xml version=\"1.0\"?>\n"
        "<xsd:schema xmlns:xsd=\"http://www.w3.org/2001/XMLSchema\">"
        "<xsd:complexType name=\"tabletype\"><xsd:sequence>"
        "<xsd:element name=\"r\" type=\"xsd:string\" minOccurs=\"0\"/>"
        "</xsd:sequence></xsd:complexType></xsd:schema>";
    const char* redef =
        "<?xml version=\"1.0\"?>\n"
        "<xsd:schema xmlns:xsd=\"http://www.w3.org/2001/XMLSchema\">"
        "<xsd:redefine schemaLocation=\"f030_base.xsd\">"
        "<xsd:complexType name=\"tabletype\"><xsd:complexContent>"
        "<xsd:extension base=\"tabletype\"><xsd:sequence>"
        "<xsd:element name=\"c\" type=\"xsd:string\"/>"
        "</xsd:sequence></xsd:extension></xsd:complexContent>"
        "</xsd:complexType></xsd:redefine>"
        "<xsd:element name=\"root\"><xsd:complexType><xsd:sequence>"
        "<xsd:element name=\"t\" type=\"tabletype\""
        " maxOccurs=\"unbounded\"/>"
        "</xsd:sequence></xsd:complexType></xsd:element>"
        "</xsd:schema>";
    std::string base_p = xsd_scratch_dir() + "/f030_base.xsd";
    std::string redef_p = xsd_scratch_dir() + "/f030_red.xsd";
    {
        std::ofstream f(base_p);
        f << base;
    }
    {
        std::ofstream f(redef_p);
        f << redef;
    }
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile_file(redef_p.c_str(), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    ASSERT_EQ(st, LEPTRIS_OK) << leptris_xsd_error(s);
    EXPECT_EQ(validate_compiled(s,
                "<root><t><r>1</r><c>1</c></t>"
                "<t><r>2</r><c>2</c></t></root>"),
              1)
        << "the redefined+extended model admits r and c: "
        << leptris_xsd_error(s);
    std::remove(base_p.c_str());
    std::remove(redef_p.c_str());
    leptris_xsd_free(s);
}

/* leptris#1979: the schG2 corpus shape through an import-RESOLVED
 * compile (compile_file, so the import's schemaLocation loads).
 * Both units define same-named components with SWAPPED member
 * types — ns-a's ct-A (a1 int, a2 bool) vs the no-targetNamespace
 * unit's ct-A (a1 bool, a2 int). The instance's no-ns <e1> must
 * bind ITS OWN unit's ct-A; resolving the unprefixed type="
 * ct-A" reference against the importing namespace's same-name
 * type (which sits ahead in the merged table) types a1 as
 * xsd:int and manufactures a false lexical row on a1=true. */
/* leptris#1979: the schG2 corpus shape through an import-RESOLVED
 * compile (compile_file on the vendored corpus case, so the
 * import's schemaLocation chain loads: a imports b, b imports c).
 * THREE units define same-named ct-A/e1 with different member
 * types — ns-a (a1 int, a2 bool), the no-targetNamespace unit
 * (a1 bool, a2 int), ns-c (a1 int, a2 int). The instance's no-ns
 * <e1> must bind ITS OWN unit's ct-A; the no-ns unit's unprefixed
 * type="ct-A" reference resolving against an earlier same-name
 * entry in the merged table types a1 as xsd:int and manufactures
 * a false lexical row on a1=true. The 1.9.410 fix (#1976) covered
 * the roundtrip (location-less) lane; this is the resolved lane. */
/* #1979 variant: the lutaml-xsd EngineContext passes ALL resolved
 * units to compile_set (hints) — the three-unit orders. The merged
 * table order differs from the import-chase order; every permutation
 * must keep the W3C oracle (valid). */
TEST(XsdCrossNs, SchG2CompileSetThreeUnitOrdersValid) {
    const char* units[] = {
        LEPTRIS_XSD_CASES_DIR "/schG2-import-compose/schG2_a.xsd",
        LEPTRIS_XSD_CASES_DIR "/schG2-import-compose/schG2_b.xsd",
        LEPTRIS_XSD_CASES_DIR "/schG2-import-compose/schG1_c.xsd",
    };
    const int perms[6][3] = {{0,1,2},{0,2,1},{1,0,2},{1,2,0},{2,0,1},{2,1,0}};
    for (int pi = 0; pi < 6; pi++) {
        const char* paths[3];
        for (int u = 0; u < 3; u++) paths[u] = units[perms[pi][u]];
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisXsdSchema s = leptris_xsd_compile_set(paths, 3, &st);
        ASSERT_NE(s, (LeptrisXsdSchema)0) << "perm " << pi;
        LeptrisDocument d = leptris_parse_file(
            LEPTRIS_XSD_CASES_DIR "/schG2-import-compose/schG2.xml", &st);
        ASSERT_NE(d, nullptr) << "perm " << pi;
        EXPECT_EQ(leptris_xsd_validate(s, d), 1) << "perm " << pi;
        for (size_t i = 0; i < leptris_xsd_error_count(s); i++)
            ADD_FAILURE() << "perm " << pi << ": "
                          << leptris_xsd_error_at(s, i);
        leptris_document_free(d);
        leptris_xsd_free(s);
    }
}

TEST(XsdCrossNs, SchG2ImportResolvedNoNsUnitBindsOwnTypes) {
    std::string dir = LEPTRIS_XSD_CASES_DIR;
    std::string main_path = dir + "/schG2-import-compose/schG2_a.xsd";
    std::string inst;
    {
        std::ifstream f(dir + "/schG2-import-compose/schG2.xml");
        ASSERT_TRUE(f.is_open()) << "corpus instance missing";
        std::stringstream ss;
        ss << f.rdbuf();
        inst = ss.str();
    }
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile_file(main_path.c_str(), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    ASSERT_EQ(st, LEPTRIS_OK) << leptris_xsd_error(s);

    /* W3C oracle: the whole instance is VALID. */
    EXPECT_EQ(validate_compiled(s, inst.c_str()), 1)
        << "schG2 import-resolved lane: "
        << leptris_xsd_error(s);
    leptris_xsd_free(s);
}

// #2470: a schema that binds the XSD namespace as its DEFAULT xmlns
// spells its type references unprefixed ("anySimpleType", "integer").
// That spelling is legal (KML 2.2 declares its *SimpleExtensionGroup
// heads this way), and the member-vs-head cos-elt-substs check must
// read the bare spellings exactly as the xs:-prefixed ones: the
// ur-type anySimpleType accepts every simple member, and integer's
// derivation chain runs through the builtin table.
TEST(XsdSubst2470, UnprefixedBuiltinSubstitutionGroupCompiles) {
    const char* unprefixed =
        "<schema xmlns=\"http://www.w3.org/2001/XMLSchema\""
        " xmlns:a=\"urn:a\" targetNamespace=\"urn:a\">"
        "<element name=\"head\" abstract=\"true\""
        " type=\"anySimpleType\"/>"
        "<element name=\"member\" type=\"integer\""
        " substitutionGroup=\"a:head\"/>"
        "</schema>";
    const char* prefixed =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
        " xmlns:a=\"urn:a\" targetNamespace=\"urn:a\">"
        "<xs:element name=\"head\" abstract=\"true\""
        " type=\"xs:anySimpleType\"/>"
        "<xs:element name=\"member\" type=\"xs:integer\""
        " substitutionGroup=\"a:head\"/>"
        "</xs:schema>";
    const char* schemas[] = {unprefixed, prefixed};
    for (const char* xsd : schemas) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisXsdSchema s = leptris_xsd_compile(xsd, strlen(xsd), &st);
        ASSERT_NE(s, (LeptrisXsdSchema)0);
        EXPECT_EQ(st, LEPTRIS_OK)
            << (leptris_xsd_error(s) ? leptris_xsd_error(s) : "");
        leptris_xsd_free(s);
    }
}

// #2470: the builtin derivation TABLE hop must also fire on the bare
// spellings — integer derives from decimal, so the same bare default
// xmlns spelling must not lose the ancestor walk either.
TEST(XsdSubst2470, UnprefixedBuiltinDerivationChainCompiles) {
    const char* xsd =
        "<schema xmlns=\"http://www.w3.org/2001/XMLSchema\""
        " xmlns:a=\"urn:a\" targetNamespace=\"urn:a\">"
        "<element name=\"head\" abstract=\"true\" type=\"decimal\"/>"
        "<element name=\"member\" type=\"integer\""
        " substitutionGroup=\"a:head\"/>"
        "</schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(xsd, strlen(xsd), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    EXPECT_EQ(st, LEPTRIS_OK)
        << (leptris_xsd_error(s) ? leptris_xsd_error(s) : "");
    leptris_xsd_free(s);
}

// #2470 negative control: the canon must not weaken cos-elt-substs —
// a member whose bare-named builtin is genuinely NOT derived from
// the head still fails the same schema error.
TEST(XsdSubst2470, NonDerivedUnprefixedMemberStillRejected) {
    const char* xsd =
        "<schema xmlns=\"http://www.w3.org/2001/XMLSchema\""
        " xmlns:a=\"urn:a\" targetNamespace=\"urn:a\">"
        "<element name=\"head\" abstract=\"true\" type=\"integer\"/>"
        "<element name=\"member\" type=\"string\""
        " substitutionGroup=\"a:head\"/>"
        "</schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(xsd, strlen(xsd), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);
    ASSERT_NE(leptris_xsd_error(s), nullptr);
    EXPECT_NE(strstr(leptris_xsd_error(s), "cos-elt-substs"), nullptr)
        << leptris_xsd_error(s);
    leptris_xsd_free(s);
}

// #2470 preservation: a bare name that names a user type in the
// target namespace still resolves to that type — the builtin canon
// must not hijack a local "string" complexType into xs:string. The
// member extends the head's local complex type, so the check passes
// only when both sides resolve as the user types (kind 3, not the
// builtin kind 2).
TEST(XsdSubst2470, BareNamePrefersTargetNamespaceUserType) {
    const char* xsd =
        "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\""
        " xmlns:a=\"urn:a\" targetNamespace=\"urn:a\">"
        "<xs:complexType name=\"string\">"
        "<xs:sequence><xs:element name=\"x\" type=\"xs:int\"/>"
        "</xs:sequence></xs:complexType>"
        "<xs:complexType name=\"string2\">"
        "<xs:complexContent><xs:extension base=\"a:string\">"
        "<xs:sequence><xs:element name=\"y\" type=\"xs:int\"/>"
        "</xs:sequence></xs:extension></xs:complexContent>"
        "</xs:complexType>"
        "<xs:element name=\"head\" abstract=\"true\" type=\"a:string\"/>"
        "<xs:element name=\"member\" type=\"a:string2\""
        " substitutionGroup=\"a:head\"/>"
        "</xs:schema>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile(xsd, strlen(xsd), &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    EXPECT_EQ(st, LEPTRIS_OK)
        << (leptris_xsd_error(s) ? leptris_xsd_error(s) : "");
    leptris_xsd_free(s);
}
