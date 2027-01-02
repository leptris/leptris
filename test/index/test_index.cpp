// test/index/test_index.cpp — structural index (leptris/leptris#2611 phase 2).
//
// Contract: one leptris_index_parse call scans the full XML 1.0 grammar
// into flat arrays (16-byte element records + side tables) with no DOM
// allocation; every view is an (off,len) range into the parser-owned
// buffer; the derived relations (subtree, sibling, depth) and the
// string-value / query facade agree with the document text.

#include <gtest/gtest.h>
extern "C" {
#include "leptris.h"
#include "leptris/index/index.h"
/* Phase 13 internal test hook (index.c): 0 forces the generic attribute
 * path, 1 restores the runtime verdict; returns the effective state. */
int leptris_index_avx2_for_tests(int mode);
}
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#ifndef _WIN32
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace {

std::string view(const LeptrisIndex* ix, uint32_t off, uint32_t len) {
    const char* b = leptris_index_buffer(ix);
    return std::string(b + off, len);
}

std::string tag_name(const LeptrisIndex* ix, uint32_t tag) {
    const LeptrisIndexTag* tags = leptris_index_tags(ix);
    size_t len = 0;
    const char* p = leptris_index_name_str(ix, tags[tag].name_id, &len);
    return p ? std::string(p, len) : std::string();
}

std::string strv(const char* s) { return std::string(s); }

LeptrisIndex* parse_ok(const std::string& xml) {
    LeptrisIndex* ix = nullptr;
    LeptrisStatus st = leptris_index_parse(xml.data(), xml.size(), 0, &ix);
    EXPECT_EQ(st, LEPTRIS_OK) << xml;
    EXPECT_NE(ix, nullptr);
    return ix;
}

void expect_parse_error(const std::string& xml) {
    LeptrisIndex* ix = reinterpret_cast<LeptrisIndex*>(1);
    LeptrisStatus st = leptris_index_parse(xml.data(), xml.size(), 0, &ix);
    EXPECT_EQ(st, LEPTRIS_ERROR_PARSE) << xml;
    EXPECT_EQ(ix, nullptr) << xml;
}

TEST(StructuralIndex, SimpleTreeShape) {
    const std::string xml = "<root><a id=\"1\">text</a><b/></root>";
    LeptrisIndex* ix = parse_ok(xml);
    ASSERT_NE(ix, nullptr);

    EXPECT_EQ(leptris_index_tag_count(ix), 3u);
    EXPECT_EQ(leptris_index_root(ix), 0u);
    const LeptrisIndexTag* t = leptris_index_tags(ix);
    ASSERT_NE(t, nullptr);

    EXPECT_EQ(tag_name(ix, 0), "root");
    EXPECT_EQ(tag_name(ix, 1), "a");
    EXPECT_EQ(tag_name(ix, 2), "b");

    EXPECT_EQ(t[0].parent, LEPTRIS_INDEX_NONE);
    EXPECT_EQ(t[1].parent, 0u);
    EXPECT_EQ(t[2].parent, 0u);

    EXPECT_EQ(view(ix, t[0].open_off, 5), "<root");
    EXPECT_EQ(view(ix, t[1].open_off, 2), "<a");
    EXPECT_EQ(view(ix, t[2].open_off, 4), "<b/>");

    const size_t a_end = xml.find("</a>") + 4;
    EXPECT_EQ(t[1].end_off, a_end);
    EXPECT_EQ(t[2].end_off, t[2].open_off + 4u);
    EXPECT_EQ(t[0].end_off, xml.size());

    EXPECT_EQ(leptris_index_depth(ix, 0), 0u);
    EXPECT_EQ(leptris_index_depth(ix, 1), 1u);
    EXPECT_EQ(leptris_index_depth(ix, 2), 1u);

    EXPECT_EQ(leptris_index_next_sibling(ix, 0), LEPTRIS_INDEX_NONE);
    EXPECT_EQ(leptris_index_next_sibling(ix, 1), 2u);
    EXPECT_EQ(leptris_index_next_sibling(ix, 2), LEPTRIS_INDEX_NONE);

    /* attributes */
    size_t nattr = 0;
    const LeptrisIndexAttr* attrs = leptris_index_attrs(ix, &nattr);
    ASSERT_EQ(nattr, 1u);
    EXPECT_EQ(attrs[0].owner, 1u);
    EXPECT_EQ(view(ix, attrs[0].name_off, attrs[0].name_len), "id");
    EXPECT_EQ(view(ix, attrs[0].value_off, attrs[0].value_len), "1");
    EXPECT_EQ(attrs[0].flags, 0u);

    size_t ea_n = 0;
    const LeptrisIndexAttr* ea = leptris_index_element_attrs(ix, 1, &ea_n);
    ASSERT_NE(ea, nullptr);
    EXPECT_EQ(ea_n, 1u);
    EXPECT_EQ(ea, &attrs[0]);
    EXPECT_EQ(leptris_index_element_attrs(ix, 0, &ea_n), nullptr);
    EXPECT_EQ(ea_n, 0u);

    /* text runs */
    size_t ntext = 0;
    const LeptrisIndexText* texts = leptris_index_texts(ix, &ntext);
    ASSERT_EQ(ntext, 1u);
    EXPECT_EQ(texts[0].owner, 1u);
    EXPECT_EQ(view(ix, texts[0].off, texts[0].len), "text");
    EXPECT_EQ(texts[0].kind, LEPTRIS_INDEX_TEXT_CHARACTER);

    /* string values */
    size_t slen = 0;
    char* sv = leptris_index_string_value(ix, 1, &slen);
    ASSERT_NE(sv, nullptr);
    EXPECT_EQ(strv(sv), "text");
    EXPECT_EQ(slen, 4u);
    leptris_free_string(sv);
    sv = leptris_index_string_value(ix, 0, &slen);
    ASSERT_NE(sv, nullptr);
    EXPECT_EQ(strv(sv), "text"); /* descendant text */
    leptris_free_string(sv);

    /* name table lookups */
    EXPECT_EQ(leptris_index_name_id(ix, "a"), t[1].name_id);
    EXPECT_EQ(leptris_index_name_id(ix, "nope"), LEPTRIS_INDEX_NONE);
    size_t nnames = 0;
    leptris_index_names(ix, &nnames);
    EXPECT_EQ(nnames, 3u);

    leptris_index_free(ix);
}

TEST(StructuralIndex, AllNodeKinds) {
    const std::string xml =
        "<?xml version=\"1.0\"?>"
        "<!-- prolog comment -->"
        "<?pi target data?>"
        "<r xmlns:x=\"urn:x\" x:a=\"1\">"
        "<!-- inner --><![CDATA[<raw & text>]]><?pi2 d?><b/><c>t</c>"
        "</r>"
        "<!-- after -->";
    LeptrisIndex* ix = parse_ok(xml);
    ASSERT_NE(ix, nullptr);

    EXPECT_EQ(leptris_index_tag_count(ix), 3u); /* r, b, c */
    EXPECT_EQ(leptris_index_root(ix), 0u);
    EXPECT_EQ(tag_name(ix, 0), "r");
    EXPECT_EQ(tag_name(ix, 1), "b");
    EXPECT_EQ(tag_name(ix, 2), "c");

    size_t nmisc = 0;
    const LeptrisIndexMisc* m = leptris_index_miscs(ix, &nmisc);
    ASSERT_EQ(nmisc, 6u);
    EXPECT_EQ(m[0].kind, LEPTRIS_INDEX_MISC_XML_DECL);
    EXPECT_EQ(m[0].owner, LEPTRIS_INDEX_NONE);
    EXPECT_EQ(view(ix, m[0].off, 3), "xml");
    EXPECT_EQ(m[1].kind, LEPTRIS_INDEX_MISC_COMMENT);
    EXPECT_EQ(view(ix, m[1].off, m[1].len), " prolog comment ");
    EXPECT_EQ(m[2].kind, LEPTRIS_INDEX_MISC_PI);
    EXPECT_EQ(view(ix, m[2].off, m[2].len), "pi target data");
    EXPECT_EQ(m[3].kind, LEPTRIS_INDEX_MISC_COMMENT);
    EXPECT_EQ(m[3].owner, 0u);
    EXPECT_EQ(view(ix, m[3].off, m[3].len), " inner ");
    EXPECT_EQ(m[4].kind, LEPTRIS_INDEX_MISC_PI);
    EXPECT_EQ(m[4].owner, 0u);
    EXPECT_EQ(view(ix, m[4].off, m[4].len), "pi2 d");
    EXPECT_EQ(m[5].kind, LEPTRIS_INDEX_MISC_COMMENT);
    EXPECT_EQ(m[5].owner, LEPTRIS_INDEX_NONE);
    EXPECT_EQ(view(ix, m[5].off, m[5].len), " after ");

    /* attributes on r: xmlns:x and x:a */
    size_t na = 0;
    const LeptrisIndexAttr* a = leptris_index_element_attrs(ix, 0, &na);
    ASSERT_EQ(na, 2u);
    EXPECT_EQ(view(ix, a[0].name_off, a[0].name_len), "xmlns:x");
    EXPECT_EQ(view(ix, a[0].value_off, a[0].value_len), "urn:x");
    EXPECT_EQ(view(ix, a[1].name_off, a[1].name_len), "x:a");
    EXPECT_EQ(view(ix, a[1].value_off, a[1].value_len), "1");

    /* texts: the CDATA run in r, then "t" in c */
    size_t nt = 0;
    const LeptrisIndexText* tx = leptris_index_texts(ix, &nt);
    ASSERT_EQ(nt, 2u);
    EXPECT_EQ(tx[0].owner, 0u);
    EXPECT_EQ(tx[0].kind, LEPTRIS_INDEX_TEXT_CDATA);
    EXPECT_EQ(view(ix, tx[0].off, tx[0].len), "<raw & text>");
    EXPECT_EQ(tx[1].owner, 2u);
    EXPECT_EQ(tx[1].kind, LEPTRIS_INDEX_TEXT_CHARACTER);
    EXPECT_EQ(view(ix, tx[1].off, tx[1].len), "t");

    /* string value of r = CDATA + descendant text (comments/PIs excluded) */
    size_t slen = 0;
    char* sv = leptris_index_string_value(ix, 0, &slen);
    ASSERT_NE(sv, nullptr);
    EXPECT_EQ(strv(sv), "<raw & text>t");
    leptris_free_string(sv);

    /* the backing buffer is a verbatim copy of the input */
    ASSERT_EQ(leptris_index_buffer(ix)[xml.size()], '\0');
    EXPECT_EQ(std::memcmp(leptris_index_buffer(ix), xml.data(), xml.size()), 0);

    leptris_index_free(ix);
}

TEST(StructuralIndex, DoctypeWithInternalSubset) {
    const std::string xml =
        "<!DOCTYPE root [ <!ELEMENT root (#PCDATA)> <!ENTITY e \"x>y\"> "
        "<!-- c --> <?p q?> <!ATTLIST root a CDATA #IMPLIED> ]>"
        "<root a=\"&e;\">&e; &amp; x</root>";
    LeptrisIndex* ix = parse_ok(xml);
    ASSERT_NE(ix, nullptr);

    EXPECT_EQ(leptris_index_tag_count(ix), 1u);
    EXPECT_EQ(tag_name(ix, 0), "root");
    size_t nmisc = 0;
    const LeptrisIndexMisc* m = leptris_index_miscs(ix, &nmisc);
    ASSERT_TRUE(nmisc >= 1u);
    EXPECT_EQ(m[0].kind, LEPTRIS_INDEX_MISC_DOCTYPE);
    EXPECT_EQ(view(ix, m[0].off, 7), "<!DOCTY");
    EXPECT_EQ(leptris_index_buffer(ix)[m[0].off + m[0].len - 1], '>');

    size_t na = 0;
    const LeptrisIndexAttr* a = leptris_index_element_attrs(ix, 0, &na);
    ASSERT_EQ(na, 1u);
    EXPECT_EQ(view(ix, a[0].value_off, a[0].value_len), "&e;");
    EXPECT_EQ(a[0].flags & LEPTRIS_INDEX_ATTR_HAS_ENTITY,
              LEPTRIS_INDEX_ATTR_HAS_ENTITY);

    size_t slen = 0;
    char* sv = leptris_index_string_value(ix, 0, &slen);
    ASSERT_NE(sv, nullptr);
    EXPECT_EQ(strv(sv), "&e; & x"); /* &amp; decoded; unknown &e; verbatim */
    leptris_free_string(sv);

    leptris_index_free(ix);

    /* external IDs parse too */
    LeptrisIndex* i2 = parse_ok("<!DOCTYPE r SYSTEM \"r.dtd\"><r/>");
    ASSERT_NE(i2, nullptr);
    EXPECT_EQ(leptris_index_tag_count(i2), 1u);
    leptris_index_free(i2);
    LeptrisIndex* i3 = parse_ok(
        "<!DOCTYPE r PUBLIC \"-//X//Y//EN\" \"r.dtd\" ><r/>");
    ASSERT_NE(i3, nullptr);
    EXPECT_EQ(leptris_index_tag_count(i3), 1u);
    leptris_index_free(i3);
}

TEST(StructuralIndex, AttributeHeavy) {
    std::string xml = "<root>";
    for (int i = 0; i < 1000; i++) {
        xml += "<rec";
        for (int k = 0; k < 8; k++) {
            xml += " k" + std::to_string(k) + "=\"v" + std::to_string(i) +
                   "_" + std::to_string(k) + "\"";
        }
        xml += "/>";
    }
    xml += "</root>";
    LeptrisIndex* ix = parse_ok(xml);
    ASSERT_NE(ix, nullptr);
    EXPECT_EQ(leptris_index_tag_count(ix), 1001u);
    size_t na = 0;
    leptris_index_attrs(ix, &na);
    EXPECT_EQ(na, 8000u);

    /* binary search over owners (first, middle, last element) */
    for (uint32_t tag : {1u, 501u, 1000u}) {
        size_t n = 0;
        const LeptrisIndexAttr* a = leptris_index_element_attrs(ix, tag, &n);
        ASSERT_NE(a, nullptr) << tag;
        ASSERT_EQ(n, 8u) << tag;
        EXPECT_EQ(a[0].owner, tag);
        EXPECT_EQ(view(ix, a[0].name_off, a[0].name_len), "k0");
        EXPECT_EQ(view(ix, a[0].value_off, a[0].value_len),
                  "v" + std::to_string(tag - 1) + "_0");
        EXPECT_EQ(view(ix, a[7].name_off, a[7].name_len), "k7");
        EXPECT_EQ(view(ix, a[7].value_off, a[7].value_len),
                  "v" + std::to_string(tag - 1) + "_7");
    }
    EXPECT_EQ(leptris_index_element_attrs(ix, 0, nullptr), nullptr);
    leptris_index_free(ix);
}

TEST(StructuralIndex, AttributeFlags) {
    const std::string xml =
        "<r plain=\"x\" ent=\"a&amp;b\" ws=\"a\tb\" both=\"&lt;\n\"/>";
    LeptrisIndex* ix = parse_ok(xml);
    ASSERT_NE(ix, nullptr);
    size_t n = 0;
    const LeptrisIndexAttr* a = leptris_index_element_attrs(ix, 0, &n);
    ASSERT_EQ(n, 4u);
    EXPECT_EQ(a[0].flags, 0u);
    EXPECT_EQ(a[1].flags & LEPTRIS_INDEX_ATTR_HAS_ENTITY,
              LEPTRIS_INDEX_ATTR_HAS_ENTITY);
    EXPECT_EQ(a[1].flags & LEPTRIS_INDEX_ATTR_HAS_WS, 0u);
    EXPECT_EQ(a[2].flags, LEPTRIS_INDEX_ATTR_HAS_WS);
    EXPECT_EQ(a[3].flags,
              LEPTRIS_INDEX_ATTR_HAS_ENTITY | LEPTRIS_INDEX_ATTR_HAS_WS);
    leptris_index_free(ix);
}

TEST(StructuralIndex, DeepNesting) {
    const int depth = 4000;
    std::string xml;
    for (int i = 0; i < depth; i++) xml += "<e>";
    xml += "leaf";
    for (int i = 0; i < depth; i++) xml += "</e>";
    LeptrisIndex* ix = parse_ok(xml);
    ASSERT_NE(ix, nullptr);
    EXPECT_EQ(leptris_index_tag_count(ix), (size_t)depth);
    const LeptrisIndexTag* t = leptris_index_tags(ix);
    for (int i = 1; i < depth; i++) {
        ASSERT_EQ(t[i].parent, (uint32_t)(i - 1));
    }
    EXPECT_EQ(leptris_index_depth(ix, (uint32_t)(depth - 1)),
              (uint32_t)(depth - 1));
    EXPECT_EQ(leptris_index_next_sibling(ix, (uint32_t)(depth - 1)),
              LEPTRIS_INDEX_NONE);
    EXPECT_EQ(leptris_index_next_sibling(ix, 0), LEPTRIS_INDEX_NONE);

    size_t slen = 0;
    char* sv = leptris_index_string_value(ix, 0, &slen);
    ASSERT_NE(sv, nullptr);
    EXPECT_EQ(strv(sv), "leaf");
    leptris_free_string(sv);
    leptris_index_free(ix);
}

TEST(StructuralIndex, EmptyElementsAndWhitespace) {
    const std::string xml = "<r><a/><b></b><c>  </c></r>";
    LeptrisIndex* ix = parse_ok(xml);
    ASSERT_NE(ix, nullptr);
    const LeptrisIndexTag* t = leptris_index_tags(ix);
    ASSERT_EQ(leptris_index_tag_count(ix), 4u);
    EXPECT_EQ(view(ix, t[1].open_off, t[1].end_off - t[1].open_off), "<a/>");
    EXPECT_EQ(view(ix, t[2].open_off, t[2].end_off - t[2].open_off),
              "<b></b>");
    EXPECT_EQ(view(ix, t[3].open_off, t[3].end_off - t[3].open_off),
              "<c>  </c>");
    size_t slen = 0;
    char* sv = leptris_index_string_value(ix, 3, &slen);
    ASSERT_NE(sv, nullptr);
    EXPECT_EQ(strv(sv), "  "); /* whitespace kept verbatim */
    leptris_free_string(sv);
    EXPECT_EQ(leptris_index_next_sibling(ix, 1), 2u);
    EXPECT_EQ(leptris_index_next_sibling(ix, 2), 3u);
    EXPECT_EQ(leptris_index_next_sibling(ix, 3), LEPTRIS_INDEX_NONE);
    leptris_index_free(ix);
}

TEST(StructuralIndex, UnicodeBytesAndNames) {
    const std::string xml =
        "<caf\xC3\xA9 attr=\"na\xC3\xAFve \xE2\x80\x94 \xE2\x9C\x93\">"
        "B\xC3\xB6hm \xE2\x9C\x93 \xE2\x80\x94 \xC2\xABx\xC2\xBB</caf\xC3\xA9>";
    LeptrisIndex* ix = parse_ok(xml);
    ASSERT_NE(ix, nullptr);
    ASSERT_EQ(leptris_index_tag_count(ix), 1u);
    EXPECT_EQ(tag_name(ix, 0), "caf\xC3\xA9");
    size_t na = 0;
    const LeptrisIndexAttr* a = leptris_index_element_attrs(ix, 0, &na);
    ASSERT_EQ(na, 1u);
    EXPECT_EQ(view(ix, a[0].name_off, a[0].name_len), "attr");
    EXPECT_EQ(view(ix, a[0].value_off, a[0].value_len),
              "na\xC3\xAFve \xE2\x80\x94 \xE2\x9C\x93");
    size_t slen = 0;
    char* sv = leptris_index_string_value(ix, 0, &slen);
    ASSERT_NE(sv, nullptr);
    EXPECT_EQ(strv(sv), "B\xC3\xB6hm \xE2\x9C\x93 \xE2\x80\x94 \xC2\xABx\xC2\xBB");
    EXPECT_EQ(slen, strv(sv).size());
    leptris_free_string(sv);
    leptris_index_free(ix);
}

TEST(StructuralIndex, BomAndPrologWhitespace) {
    const std::string xml = "\xEF\xBB\xBF  \n<r/>\n";
    LeptrisIndex* ix = parse_ok(xml);
    ASSERT_NE(ix, nullptr);
    ASSERT_EQ(leptris_index_tag_count(ix), 1u);
    EXPECT_EQ(leptris_index_tags(ix)[0].open_off, 6u);
    leptris_index_free(ix);
}

TEST(StructuralIndex, MalformedInputsRejected) {
    expect_parse_error("<r><a></b></r>");
    expect_parse_error("<r><a/>");
    expect_parse_error("<r a=\"x></r>");
    expect_parse_error("<a/><b/>");
    expect_parse_error("junk<a/>");
    expect_parse_error("<a/>junk");
    expect_parse_error("<");
    expect_parse_error("<!X><a/>");
    expect_parse_error("<!-- x");
    expect_parse_error("<r><![CDATA[x");
    expect_parse_error("<r a/>");
    expect_parse_error("");
    expect_parse_error("   ");
    expect_parse_error("<r a=<b/></r>");
    expect_parse_error("<r></r >x</r>");
}

TEST(StructuralIndex, NullAndFlagContracts) {
    LeptrisIndex* ix = nullptr;
    EXPECT_EQ(leptris_index_parse(nullptr, 5, 0, &ix), LEPTRIS_ERROR_NULL_ARG);
    EXPECT_EQ(ix, nullptr);
    EXPECT_EQ(leptris_index_parse("<a/>", 4, 0, nullptr),
              LEPTRIS_ERROR_NULL_ARG);
    EXPECT_EQ(leptris_index_parse("<a/>", 4, 0x80000000u, &ix),
              LEPTRIS_ERROR_INVALID_ARG);
    EXPECT_EQ(ix, nullptr);
    /* the two SKIP bits are accepted no-ops (flag uniformity) */
    EXPECT_EQ(leptris_index_parse("<a/>", 4,
                                  LEPTRIS_PARSE_SKIP_DUP_DETECTION |
                                      LEPTRIS_PARSE_SKIP_SOURCE_POSITIONS,
                                  &ix),
              LEPTRIS_OK);
    ASSERT_NE(ix, nullptr);
    leptris_index_free(ix);
    leptris_index_free(nullptr);

    /* accessors tolerate NULL */
    EXPECT_EQ(leptris_index_tag_count(nullptr), 0u);
    EXPECT_EQ(leptris_index_root(nullptr), LEPTRIS_INDEX_NONE);
    EXPECT_EQ(leptris_index_tags(nullptr), nullptr);
    EXPECT_EQ(leptris_index_name_id(nullptr, "a"), LEPTRIS_INDEX_NONE);
    EXPECT_EQ(leptris_index_count_name(nullptr, "a"), 0u);
    EXPECT_EQ(leptris_index_string_value(nullptr, 0, nullptr), nullptr);
    EXPECT_EQ(leptris_index_memory_bytes(nullptr), 0u);
}

TEST(StructuralIndex, QueryFacade) {
    const std::string xml =
        "<r><m>Hello</m><m>W&amp;orld &lt;x&gt; &#65;&#x42;</m>"
        "<n><m>nest</m></n></r>";
    LeptrisIndex* ix = parse_ok(xml);
    ASSERT_NE(ix, nullptr);

    const LeptrisIndexTag* t = leptris_index_tags(ix);
    EXPECT_EQ(leptris_index_tag_count(ix), 5u); /* r m m n m */

    EXPECT_EQ(leptris_index_count_name(ix, "m"), 3u);
    EXPECT_EQ(leptris_index_count_name(ix, "zzz"), 0u);

    uint32_t tags[4] = {0, 0, 0, 0};
    size_t total = leptris_index_find_name(ix, "m", tags, 2);
    EXPECT_EQ(total, 3u);
    EXPECT_EQ(tags[0], 1u);
    EXPECT_EQ(tags[1], 2u);
    EXPECT_EQ(t[1].name_id, t[2].name_id);

    LeptrisIndexValue v;
    uint32_t out_tags[4] = {0, 0, 0, 0};

    /* //m nodeset, capped */
    ASSERT_EQ(leptris_index_eval(ix, "//m", out_tags, 2, &v), LEPTRIS_OK);
    EXPECT_EQ(v.type, LEPTRIS_INDEX_VALUE_NODESET);
    EXPECT_EQ(v.count, 3u);
    EXPECT_EQ(v.written, 2u);
    EXPECT_EQ(out_tags[0], 1u);
    EXPECT_EQ(out_tags[1], 2u);

    // wildcard path (double-slash star): all tags
    ASSERT_EQ(leptris_index_eval(ix, "//*", out_tags, 4, &v), LEPTRIS_OK);
    EXPECT_EQ(v.type, LEPTRIS_INDEX_VALUE_NODESET);
    EXPECT_EQ(v.count, 5u);
    EXPECT_EQ(v.written, 4u);
    for (int i = 0; i < 4; i++) EXPECT_EQ(out_tags[i], (uint32_t)i);

    /* count(//m) */
    ASSERT_EQ(leptris_index_eval(ix, "count(//m)", nullptr, 0, &v),
              LEPTRIS_OK);
    EXPECT_EQ(v.type, LEPTRIS_INDEX_VALUE_NUMBER);
    EXPECT_DOUBLE_EQ(v.number, 3.0);
    ASSERT_EQ(leptris_index_eval(ix, "count(//*)", nullptr, 0, &v),
              LEPTRIS_OK);
    EXPECT_DOUBLE_EQ(v.number, 5.0);
    ASSERT_EQ(leptris_index_eval(ix, "count(//zzz)", nullptr, 0, &v),
              LEPTRIS_OK);
    EXPECT_DOUBLE_EQ(v.number, 0.0);

    /* string(//m) = first match */
    ASSERT_EQ(leptris_index_eval(ix, "string(//m)", nullptr, 0, &v),
              LEPTRIS_OK);
    EXPECT_EQ(v.type, LEPTRIS_INDEX_VALUE_STRING);
    ASSERT_NE(v.string, nullptr);
    EXPECT_EQ(strv(v.string), "Hello");
    leptris_free_string(v.string);

    ASSERT_EQ(leptris_index_eval(ix, "string(//m[2])", nullptr, 0, &v),
              LEPTRIS_OK);
    ASSERT_NE(v.string, nullptr);
    EXPECT_EQ(strv(v.string), "W&orld <x> AB");
    leptris_free_string(v.string);

    ASSERT_EQ(leptris_index_eval(ix, "string(//n)", nullptr, 0, &v),
              LEPTRIS_OK);
    EXPECT_EQ(strv(v.string), "nest");
    leptris_free_string(v.string);

    /* Nth-match predicate: //m[3] is the nested m inside n */
    ASSERT_EQ(leptris_index_eval(ix, "string(//m[3])", nullptr, 0, &v),
              LEPTRIS_OK);
    ASSERT_NE(v.string, nullptr);
    EXPECT_EQ(strv(v.string), "nest");
    leptris_free_string(v.string);
    ASSERT_EQ(leptris_index_eval(ix, "string(//m[4])", nullptr, 0, &v),
              LEPTRIS_OK);
    EXPECT_EQ(strv(v.string), "");
    leptris_free_string(v.string);
    EXPECT_EQ(leptris_index_eval(ix, "string(//m[0])", nullptr, 0, &v),
              LEPTRIS_ERROR_NOT_SUPPORTED);

    ASSERT_EQ(leptris_index_eval(ix, "string(//zzz)", nullptr, 0, &v),
              LEPTRIS_OK);
    EXPECT_EQ(strv(v.string), "");
    EXPECT_EQ(v.string_len, 0u);
    leptris_free_string(v.string);

    /* contains() */
    ASSERT_EQ(leptris_index_eval(
                  ix, "contains(string(//m[2]), '&')", nullptr, 0, &v),
              LEPTRIS_OK);
    EXPECT_EQ(v.type, LEPTRIS_INDEX_VALUE_BOOLEAN);
    EXPECT_EQ(v.boolean, 1);
    ASSERT_EQ(leptris_index_eval(
                  ix, "contains(string(//m[2]), '<x>')", nullptr, 0, &v),
              LEPTRIS_OK);
    EXPECT_EQ(v.boolean, 1);
    ASSERT_EQ(leptris_index_eval(ix, "contains(string(//m), \"Hell\")",
                                 nullptr, 0, &v),
              LEPTRIS_OK);
    EXPECT_EQ(v.boolean, 1);
    ASSERT_EQ(leptris_index_eval(
                  ix, "contains(string(//m), 'zzz')", nullptr, 0, &v),
              LEPTRIS_OK);
    EXPECT_EQ(v.boolean, 0);
    ASSERT_EQ(leptris_index_eval(ix, "contains(string(//m), '')", nullptr, 0,
                                 &v),
              LEPTRIS_OK);
    EXPECT_EQ(v.boolean, 1);
    ASSERT_EQ(leptris_index_eval(
                  ix, "contains(string(//zzz), 'x')", nullptr, 0, &v),
              LEPTRIS_OK);
    EXPECT_EQ(v.boolean, 0);

    /* outside the subset */
    EXPECT_EQ(leptris_index_eval(ix, "//m/@id", nullptr, 0, &v),
              LEPTRIS_ERROR_NOT_SUPPORTED);
    EXPECT_EQ(leptris_index_eval(ix, "count(//m) + 1", nullptr, 0, &v),
              LEPTRIS_ERROR_NOT_SUPPORTED);
    EXPECT_EQ(leptris_index_eval(ix, "/r/m", nullptr, 0, &v),
              LEPTRIS_ERROR_NOT_SUPPORTED);
    EXPECT_EQ(leptris_index_eval(ix, nullptr, nullptr, 0, &v),
              LEPTRIS_ERROR_NULL_ARG);
    EXPECT_EQ(leptris_index_eval(nullptr, "//m", nullptr, 0, &v),
              LEPTRIS_ERROR_NULL_ARG);
    EXPECT_EQ(leptris_index_eval(ix, "//m", nullptr, 0, nullptr),
              LEPTRIS_ERROR_NULL_ARG);

    leptris_index_free(ix);
}

TEST(StructuralIndex, FootprintIsSixteenBytesPerTag) {
    EXPECT_EQ(sizeof(LeptrisIndexTag), 16u);
    std::string xml = "<root>";
    for (int i = 0; i < 10000; i++)
        xml += "<item k=\"v\">x</item>";
    xml += "</root>";
    LeptrisIndex* ix = parse_ok(xml);
    ASSERT_NE(ix, nullptr);
    const size_t n = leptris_index_tag_count(ix);
    ASSERT_EQ(n, 10001u);
    /* core array: 16 bytes per element exactly */
    const size_t core_bytes = n * sizeof(LeptrisIndexTag);
    EXPECT_LE(core_bytes / n, 16u);
    /* names are interned: 2 distinct names, not 10001 */
    size_t nnames = 0;
    leptris_index_names(ix, &nnames);
    EXPECT_EQ(nnames, 2u);
    /* total memory is sane and bounded */
    const size_t mem = leptris_index_memory_bytes(ix);
    EXPECT_GT(mem, core_bytes);
    EXPECT_LT(mem, xml.size() * 4 + core_bytes + (1u << 20));
    leptris_index_free(ix);
}

TEST(StructuralIndex, SiblingAndDepthDerivation) {
    /* r -> (a -> (a1, a2), b, c) */
    const std::string xml = "<r><a><a1/><a2/></a><b/><c/></r>";
    LeptrisIndex* ix = parse_ok(xml);
    ASSERT_NE(ix, nullptr);
    const LeptrisIndexTag* t = leptris_index_tags(ix);
    ASSERT_EQ(leptris_index_tag_count(ix), 6u);
    /* document order: r a a1 a2 b c */
    EXPECT_EQ(tag_name(ix, 0), "r");
    EXPECT_EQ(tag_name(ix, 1), "a");
    EXPECT_EQ(tag_name(ix, 2), "a1");
    EXPECT_EQ(tag_name(ix, 3), "a2");
    EXPECT_EQ(tag_name(ix, 4), "b");
    EXPECT_EQ(tag_name(ix, 5), "c");
    EXPECT_EQ(leptris_index_next_sibling(ix, 1), 4u); /* a -> b */
    EXPECT_EQ(leptris_index_next_sibling(ix, 2), 3u); /* a1 -> a2 */
    EXPECT_EQ(leptris_index_next_sibling(ix, 3), LEPTRIS_INDEX_NONE);
    EXPECT_EQ(leptris_index_next_sibling(ix, 4), 5u); /* b -> c */
    EXPECT_EQ(leptris_index_next_sibling(ix, 5), LEPTRIS_INDEX_NONE);
    EXPECT_EQ(leptris_index_next_sibling(ix, 0), LEPTRIS_INDEX_NONE);
    EXPECT_EQ(leptris_index_depth(ix, 0), 0u);
    EXPECT_EQ(leptris_index_depth(ix, 1), 1u);
    EXPECT_EQ(leptris_index_depth(ix, 2), 2u);
    EXPECT_EQ(leptris_index_depth(ix, 3), 2u);
    EXPECT_EQ(leptris_index_depth(ix, 4), 1u);
    EXPECT_EQ(leptris_index_depth(ix, 5), 1u);
    leptris_index_free(ix);
}

TEST(StructuralIndex, StringValueMixedAndCdata) {
    const std::string xml =
        "<p>a<b>b</b>c<![CDATA[<d>]]>e<!-- x -->f<?pi d?>g</p>";
    LeptrisIndex* ix = parse_ok(xml);
    ASSERT_NE(ix, nullptr);
    size_t slen = 0;
    char* sv = leptris_index_string_value(ix, 0, &slen);
    ASSERT_NE(sv, nullptr);
    EXPECT_EQ(strv(sv), "abc<d>efg");
    leptris_free_string(sv);
    leptris_index_free(ix);
}

/* ------------------------------------------------------------------ */
/* Phase 3: borrowed input, parallel parse, streaming pushdown        */
/* ------------------------------------------------------------------ */

/* Two indexes must be indistinguishable: every table byte-identical,
 * the same names in the same ids, the same root. */
void expect_same_index(const LeptrisIndex* a, const LeptrisIndex* b) {
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);
    ASSERT_EQ(leptris_index_tag_count(a), leptris_index_tag_count(b));
    ASSERT_EQ(leptris_index_root(a), leptris_index_root(b));
    const size_t nt = leptris_index_tag_count(a);
    if (nt) {
        EXPECT_EQ(std::memcmp(leptris_index_tags(a), leptris_index_tags(b),
                              nt * sizeof(LeptrisIndexTag)), 0);
    }
    size_t na = 0, nb = 0;
    const LeptrisIndexAttr* aa = leptris_index_attrs(a, &na);
    const LeptrisIndexAttr* ab = leptris_index_attrs(b, &nb);
    ASSERT_EQ(na, nb);
    if (na) EXPECT_EQ(std::memcmp(aa, ab, na * sizeof(LeptrisIndexAttr)), 0);
    const LeptrisIndexText* xa = leptris_index_texts(a, &na);
    const LeptrisIndexText* xb = leptris_index_texts(b, &nb);
    ASSERT_EQ(na, nb);
    if (na) EXPECT_EQ(std::memcmp(xa, xb, na * sizeof(LeptrisIndexText)), 0);
    const LeptrisIndexMisc* ma = leptris_index_miscs(a, &na);
    const LeptrisIndexMisc* mb = leptris_index_miscs(b, &nb);
    ASSERT_EQ(na, nb);
    if (na) EXPECT_EQ(std::memcmp(ma, mb, na * sizeof(LeptrisIndexMisc)), 0);
    const LeptrisIndexName* qa = leptris_index_names(a, &na);
    const LeptrisIndexName* qb = leptris_index_names(b, &nb);
    ASSERT_EQ(na, nb);
    for (size_t i = 0; i < na; i++) {
        size_t la = 0, lb = 0;
        const char* sa = leptris_index_name_str(a, (uint32_t)i, &la);
        const char* sb = leptris_index_name_str(b, (uint32_t)i, &lb);
        ASSERT_EQ(la, lb) << "name " << i;
        EXPECT_EQ(std::memcmp(sa, sb, la), 0) << "name " << i;
    }
    /* string-value of the root and of a middle tag must agree too */
    size_t la = 0, lb = 0;
    char* sa = leptris_index_string_value(a, leptris_index_root(a), &la);
    char* sb = leptris_index_string_value(b, leptris_index_root(b), &lb);
    ASSERT_NE(sa, nullptr);
    ASSERT_NE(sb, nullptr);
    EXPECT_EQ(la, lb);
    EXPECT_EQ(std::memcmp(sa, sb, la), 0);
    leptris_free_string(sa);
    leptris_free_string(sb);
    if (nt > 1) {
        sa = leptris_index_string_value(a, 1, &la);
        sb = leptris_index_string_value(b, 1, &lb);
        ASSERT_NE(sa, nullptr);
        ASSERT_NE(sb, nullptr);
        EXPECT_EQ(la, lb);
        EXPECT_EQ(std::memcmp(sa, sb, la), 0);
        leptris_free_string(sa);
        leptris_free_string(sb);
    }
}

TEST(StructuralIndex, BorrowedInputMode) {
    /* LEPTRIS_INDEX_BORROW_INPUT: no copy; views point into the caller's
     * buffer; the free must not touch it. */
    const std::string xml =
        "<r><a k=\"1\">hello &amp; bye</a><b><![CDATA[raw]]></b><c/></r>";
    LeptrisIndex* copy = parse_ok(xml);
    ASSERT_NE(copy, nullptr);
    LeptrisIndex* bor = nullptr;
    ASSERT_EQ(leptris_index_parse(xml.data(), xml.size(),
                                  LEPTRIS_INDEX_BORROW_INPUT, &bor),
              LEPTRIS_OK);
    ASSERT_NE(bor, nullptr);
    EXPECT_EQ(leptris_index_buffer(bor), xml.data());
    expect_same_index(copy, bor);
    /* The borrowed index does not own a buffer copy: smaller footprint. */
    EXPECT_LT(leptris_index_memory_bytes(bor),
              leptris_index_memory_bytes(copy));
    /* Query facade works the same over the borrowed buffer. */
    LeptrisIndexValue v;
    std::memset(&v, 0, sizeof v);
    ASSERT_EQ(leptris_index_eval(bor, "string(//a)", nullptr, 0, &v),
              LEPTRIS_OK);
    ASSERT_NE(v.string, nullptr);
    EXPECT_EQ(strv(v.string), "hello & bye");
    leptris_free_string(v.string);
    leptris_index_free(bor);
    leptris_index_free(copy);
    /* Unknown flag bits are still rejected. */
    LeptrisIndex* bad = nullptr;
    EXPECT_EQ(leptris_index_parse(xml.data(), xml.size(), 0x8000u, &bad),
              LEPTRIS_ERROR_INVALID_ARG);
    EXPECT_EQ(bad, nullptr);
}

std::string make_big_doc() {
    std::string d =
        "<?xml version=\"1.0\"?>\n<!-- prolog comment -->\n<?pi data?>\n"
        "<root>\n";
    for (int i = 0; i < 1500; i++) {
        d += "  <item id=\"" + std::to_string(i) +
             "\" kind=\"k\"><label>value " + std::to_string(i) +
             " &amp; more</label><note/><![CDATA[raw <tag> " +
             std::to_string(i) + "]]></item>\n";
    }
    d += "</root>\n<!-- epilog -->\n";
    return d;
}

std::string make_mixed_doc() {
    std::string d = "<r>lead";
    for (int i = 0; i < 1200; i++) {
        std::string n = "a" + std::to_string(i % 7);
        d += "alpha";
        d += "<" + n + ">x</" + n + ">";
        d += "beta<!-- c -->gamma<?pi z?>delta<![CDATA[cd]]>epsilon";
        if (i % 5 == 0) d += "<s/>";
    }
    d += "tail</r>";
    return d;
}

TEST(StructuralIndex, ParallelParseMatchesSingleThread) {
    const std::string big = make_big_doc();
    ASSERT_GT(big.size(), 64u * 1024u);   /* above the parallel threshold */
    const std::string mixed = make_mixed_doc();
    ASSERT_GT(mixed.size(), 64u * 1024u);

    struct Case {
        const char* what;
        std::string xml;
    };
    Case cases[] = {
        {"big", big},
        {"mixed", mixed},
        /* one child + long whitespace: still split HEAD/TAIL */
        {"single-child",
         "<r>" + std::string(70000, ' ') +
             "<only><deep>x</deep></only>      </r>"},
        /* zero children: no boundary, single-thread fallback */
        {"empty-root", "<r>   </r>"},
        /* DOCTYPE with internal subset in the prolog (HEAD chunk) */
        {"doctype",
         "<!DOCTYPE root [<!ENTITY e \"v\">]>\n<root>"
         + big.substr(big.find("<item"), big.size() - big.find("<item") -
                                              std::string("\n</root>\n<!-- epilog -->\n").size())
         + "</root>"},
    };
    for (const Case& c : cases) {
        LeptrisIndex* base = nullptr;
        ASSERT_EQ(leptris_index_parse(c.xml.data(), c.xml.size(), 0, &base),
                  LEPTRIS_OK)
            << c.what;
        ASSERT_NE(base, nullptr) << c.what;
        const unsigned threads[] = {2, 3, 4, 8};
        for (unsigned nt : threads) {
            LeptrisIndex* par = nullptr;
            ASSERT_EQ(leptris_index_parse_parallel(c.xml.data(), c.xml.size(),
                                                   0, nt, &par),
                      LEPTRIS_OK)
                << c.what << " threads=" << nt;
            ASSERT_NE(par, nullptr) << c.what;
            EXPECT_NO_FATAL_FAILURE(expect_same_index(base, par))
                << c.what << " threads=" << nt;
            /* The parallel result answers the query facade identically. */
            LeptrisIndexValue va, vb;
            std::memset(&va, 0, sizeof va);
            std::memset(&vb, 0, sizeof vb);
            ASSERT_EQ(leptris_index_eval(base, "count(//item)", nullptr, 0, &va),
                      LEPTRIS_OK);
            ASSERT_EQ(leptris_index_eval(par, "count(//item)", nullptr, 0, &vb),
                      LEPTRIS_OK);
            EXPECT_DOUBLE_EQ(va.number, vb.number) << c.what;
            leptris_index_free(par);
        }
        leptris_index_free(base);
    }

    /* Borrow + parallel: buffer stays the caller's, result identical. */
    const std::string doc = make_big_doc();
    LeptrisIndex* bor = nullptr;
    ASSERT_EQ(leptris_index_parse_parallel(doc.data(), doc.size(),
                                           LEPTRIS_INDEX_BORROW_INPUT, 4, &bor),
              LEPTRIS_OK);
    ASSERT_NE(bor, nullptr);
    EXPECT_EQ(leptris_index_buffer(bor), doc.data());
    LeptrisIndex* ref = parse_ok(doc);
    ASSERT_NE(ref, nullptr);
    EXPECT_NO_FATAL_FAILURE(expect_same_index(ref, bor));
    leptris_index_free(bor);
    leptris_index_free(ref);
}

TEST(StructuralIndex, ParallelParseErrorsAndFallbacks) {
    /* n_threads 0 and 1 are the single-thread path. */
    const std::string small = "<r><a/><b>x</b></r>";
    LeptrisIndex* ix = nullptr;
    ASSERT_EQ(leptris_index_parse_parallel(small.data(), small.size(), 0, 1,
                                           &ix),
              LEPTRIS_OK);
    ASSERT_NE(ix, nullptr);
    EXPECT_EQ(leptris_index_tag_count(ix), 3u);
    leptris_index_free(ix);
    ASSERT_EQ(leptris_index_parse_parallel(small.data(), small.size(), 0, 0,
                                           &ix),
              LEPTRIS_OK);
    ASSERT_NE(ix, nullptr);
    EXPECT_EQ(leptris_index_tag_count(ix), 3u);
    leptris_index_free(ix);

    /* Malformed input is rejected on the parallel path too. */
    std::string bad = make_big_doc();
    size_t tail = bad.rfind("</root>");
    ASSERT_NE(tail, std::string::npos);
    bad.replace(tail, 7, "</roox>");
    LeptrisIndex* perr = reinterpret_cast<LeptrisIndex*>(1);
    EXPECT_EQ(leptris_index_parse_parallel(bad.data(), bad.size(), 0, 4,
                                           &perr),
              LEPTRIS_ERROR_PARSE);
    EXPECT_EQ(perr, nullptr);

    /* Unknown flag bits and NULL arguments. */
    EXPECT_EQ(leptris_index_parse_parallel(small.data(), small.size(), 0,
                                           0, nullptr),
              LEPTRIS_ERROR_NULL_ARG);
    EXPECT_EQ(leptris_index_parse_parallel(nullptr, 0, 0, 4, &perr),
              LEPTRIS_ERROR_NULL_ARG);
    EXPECT_EQ(leptris_index_parse_parallel(small.data(), small.size(), 0x8000u,
                                           4, &perr),
              LEPTRIS_ERROR_INVALID_ARG);
}

/* The streaming scalar pushdown must agree with leptris_index_eval on
 * every supported expression, and reject what the facade rejects. */
void expect_stream_matches_index(const std::string& xml, const char* expr) {
    LeptrisIndex* ix = parse_ok(xml);
    ASSERT_NE(ix, nullptr) << expr;
    LeptrisIndexValue a;
    std::memset(&a, 0, sizeof a);
    ASSERT_EQ(leptris_index_eval(ix, expr, nullptr, 0, &a), LEPTRIS_OK) << expr;
    LeptrisIndexValue b;
    std::memset(&b, 0, sizeof b);
    ASSERT_EQ(leptris_index_stream_eval(xml.data(), xml.size(), expr, &b),
              LEPTRIS_OK)
        << expr;
    EXPECT_EQ(a.type, b.type) << expr;
    if (a.type == LEPTRIS_INDEX_VALUE_NUMBER)
        EXPECT_DOUBLE_EQ(a.number, b.number) << expr;
    if (a.type == LEPTRIS_INDEX_VALUE_BOOLEAN)
        EXPECT_EQ(a.boolean, b.boolean) << expr;
    if (a.type == LEPTRIS_INDEX_VALUE_STRING) {
        EXPECT_EQ(a.string_len, b.string_len) << expr;
        ASSERT_NE(b.string, nullptr) << expr;
        EXPECT_EQ(std::string(a.string, a.string_len),
                  std::string(b.string, b.string_len))
            << expr;
    }
    if (a.string) leptris_free_string(a.string);
    if (b.string) leptris_free_string(b.string);
    leptris_index_free(ix);
}

TEST(StructuralIndex, StreamEvalMatchesIndexEval) {
    const std::string docs[] = {
        "<r><m>Hello</m><m>W&amp;orld &lt;x&gt; &#65;&#x42;</m>"
        "<n><m>nest</m></n><selfc/></r>",
        "<r><m>a<m>b</m>c</m><x><![CDATA[lit<eral>]]></x></r>",
        "<?xml version=\"1.0\"?>\n<!-- c --><r>t<q>1</q>u<q>2</q>v</r>\n",
    };
    const char* exprs[] = {
        "count(//m)",
        "count(//*)",
        "count(//q)",
        "count(//zzz)",
        "string(//m)",
        "string(//m[2])",
        "string(//m[3])",
        "string(//m[4])",
        "string(//n)",
        "string(//x)",
        "string(//selfc)",
        "string(//zzz)",
        "string(//*)",
        "string(//q[2])",
        "contains(string(//m[2]), '&')",
        "contains(string(//m[2]), 'orld')",
        "contains(string(//m[2]), '<x>')",
        "contains(string(//m), \"Hell\")",
        "contains(string(//m), 'zzz')",
        "contains(string(//x), '<eral>')",
        "contains(string(//zzz), 'x')",
        "contains(string(//m), '')",
        "contains(string(//q[2]), '2')",
    };
    for (const std::string& doc : docs) {
        for (const char* e : exprs)
            EXPECT_NO_FATAL_FAILURE(expect_stream_matches_index(doc, e))
                << doc << " | " << e;
    }

    /* Outside the scalar subset -> NOT_SUPPORTED. */
    LeptrisIndexValue v;
    std::memset(&v, 0, sizeof v);
    const std::string tiny = "<r><m>1</m></r>";
    for (const char* bad : {"//m", "/r/m", "count(//m) + 1", "string(//m",
                            "contains(string(//m))"}) {
        EXPECT_EQ(leptris_index_stream_eval(tiny.data(), tiny.size(), bad, &v),
                  LEPTRIS_ERROR_NOT_SUPPORTED)
            << bad;
    }
    /* Malformed input: count() scans to EOF and rejects; a malformed
     * document with no match is rejected too. */
    const std::string broken = "<r><m>1</m><m>2</r>";
    EXPECT_EQ(leptris_index_stream_eval(broken.data(), broken.size(),
                                        "count(//m)", &v),
              LEPTRIS_ERROR_PARSE);
    EXPECT_EQ(leptris_index_stream_eval(broken.data(), broken.size(),
                                        "string(//zzz)", &v),
              LEPTRIS_ERROR_PARSE);
    /* NULL contracts. */
    EXPECT_EQ(leptris_index_stream_eval(nullptr, 0, "count(//m)", &v),
              LEPTRIS_ERROR_NULL_ARG);
    EXPECT_EQ(leptris_index_stream_eval(tiny.data(), tiny.size(), nullptr, &v),
              LEPTRIS_ERROR_NULL_ARG);
    EXPECT_EQ(leptris_index_stream_eval(tiny.data(), tiny.size(), "count(//m)",
                                        nullptr),
              LEPTRIS_ERROR_NULL_ARG);
}

/* leptris/leptris#2611 phase 4: the end-tag check compares the bytes
 * against the open name directly (no separate name scan); the close
 * name must equal the open name byte-for-byte, a longer or shorter name
 * is a mismatch, and optional S before '>' stays well-formed. */
TEST(StructuralIndex, CloseTagMustMatchOpenNameExactly) {
    expect_parse_error("<r><a></aX></r>");
    expect_parse_error("<r><a></ab></r>");
    expect_parse_error("<r><ab></a></r>");
    expect_parse_error("<r><a></></r>");
    expect_parse_error("<r></rX>");
    expect_parse_error("<r></r x>");
    expect_parse_error("<r><a></a b></r>");
    /* S? before '>' is allowed by the XML grammar. */
    const std::string xml = "<r><longname >x</longname ></r >";
    LeptrisIndex* ix = parse_ok(xml);
    ASSERT_NE(ix, nullptr);
    EXPECT_EQ(leptris_index_tag_count(ix), 2u);
    EXPECT_EQ(tag_name(ix, 1), "longname");
    const LeptrisIndexTag* t = leptris_index_tags(ix);
    EXPECT_EQ(t[0].end_off, (uint32_t)xml.size());
    LeptrisIndexValue v;
    std::memset(&v, 0, sizeof v);
    const std::string bad = "<r><longname>x</longnameX></r>";
    EXPECT_EQ(leptris_index_stream_eval(bad.data(), bad.size(),
                                        "count(//longname)", &v),
              LEPTRIS_ERROR_PARSE);
    EXPECT_EQ(leptris_index_stream_eval(xml.data(), xml.size(),
                                        "count(//longname)", &v),
              LEPTRIS_OK);
    EXPECT_DOUBLE_EQ(v.number, 1.0);
    leptris_index_free(ix);
}

/* Name classifier prefix (8 bytes) and SIMD block (16/32) boundaries:
 * names of every length 1..40 over the full NameChar ASCII set must
 * scan to the same end as the scalar table; UTF-8 name bytes stay name
 * characters past the block boundaries. */
TEST(StructuralIndex, LongNameBoundaries) {
    const std::string alphabet = "abcXYZ019_:-.";
    std::string xml = "<root>";
    std::vector<std::string> names;
    for (int len = 1; len <= 40; len++) {
        std::string nm;
        for (int i = 0; i < len; i++)
            nm += alphabet[(size_t)((i * 7 + len) % (int)alphabet.size())];
        if (!((nm[0] >= 'a' && nm[0] <= 'z') || (nm[0] >= 'A' && nm[0] <= 'Z') ||
              nm[0] == '_' || nm[0] == ':'))
            nm[0] = 'n';   /* NameStartChar */
        names.push_back(nm);
        xml += "<" + nm + " at" + nm + "=\"" + std::string((size_t)len, 'v') +
               "\"/>";
    }
    xml += "</root>";
    LeptrisIndex* ix = parse_ok(xml);
    ASSERT_NE(ix, nullptr);
    EXPECT_EQ(leptris_index_tag_count(ix), names.size() + 1);
    for (size_t i = 0; i < names.size(); i++) {
        EXPECT_EQ(tag_name(ix, (uint32_t)(i + 1)), names[i])
            << "len=" << names[i].size();
        size_t na = 0;
        const LeptrisIndexAttr* a =
            leptris_index_element_attrs(ix, (uint32_t)(i + 1), &na);
        ASSERT_EQ(na, 1u) << names[i];
        EXPECT_EQ(view(ix, a[0].name_off, a[0].name_len), "at" + names[i]);
        EXPECT_EQ(a[0].value_len, (uint32_t)names[i].size());
        EXPECT_EQ(a[0].flags, 0u);
    }
    leptris_index_free(ix);

    const std::string u = "\xC3\xA9";   /* é: 2 UTF-8 bytes, >= 0x80 */
    const std::string nm = u + std::string(20, 'x') + u;
    const std::string x2 = "<r><" + nm + ">t</" + nm + "></r>";
    LeptrisIndex* ix2 = parse_ok(x2);
    ASSERT_NE(ix2, nullptr);
    EXPECT_EQ(tag_name(ix2, 1), nm);
    leptris_index_free(ix2);
}

/* The '<' scan has an 8-byte scalar prefix, 64-byte unrolled SIMD
 * blocks and a 16-byte tail; every run length 1..80 lands in each
 * (a zero-length run records no text entry). */
TEST(StructuralIndex, TextRunBoundaries) {
    std::string xml = "<r>";
    for (int len = 1; len <= 80; len++)
        xml += "<t>" + std::string((size_t)len, 'a') + "</t>";
    xml += "</r>";
    LeptrisIndex* ix = parse_ok(xml);
    ASSERT_NE(ix, nullptr);
    EXPECT_EQ(leptris_index_tag_count(ix), 81u);
    size_t nt = 0;
    const LeptrisIndexText* tx = leptris_index_texts(ix, &nt);
    ASSERT_EQ(nt, 80u);
    for (size_t i = 0; i < nt; i++) {
        ASSERT_EQ(tx[i].len, (uint32_t)(i + 1)) << "len=" << (i + 1);
        EXPECT_EQ(view(ix, tx[i].off, tx[i].len), std::string(i + 1, 'a'));
        EXPECT_EQ(tx[i].owner, (uint32_t)(i + 1));
        EXPECT_EQ(tx[i].kind, (uint32_t)LEPTRIS_INDEX_TEXT_CHARACTER);
    }
    leptris_index_free(ix);
    LeptrisIndexValue v;
    std::memset(&v, 0, sizeof v);
    ASSERT_EQ(leptris_index_stream_eval(xml.data(), xml.size(), "count(//t)",
                                        &v),
              LEPTRIS_OK);
    EXPECT_DOUBLE_EQ(v.number, 80.0);
}

/* Values of length 0..70 put the closing quote on every SIMD block
 * boundary; an '&' or tab at each position before the quote sets its
 * flag (and ONLY the bytes before the quote count). */
TEST(StructuralIndex, AttributeValueScanBoundaries) {
    std::string xml = "<r>";
    std::vector<std::string> vals;
    for (int len = 0; len <= 70; len++) {
        std::string v((size_t)len, 'a');
        vals.push_back(v);
        xml += "<e a=\"" + v + "\"/>";
    }
    const int positions[] = {7, 8, 9, 15, 16, 17, 31, 32, 33};
    for (int pos : positions) {
        std::string v((size_t)(pos + 6), 'b');
        v[(size_t)pos] = '&';
        vals.push_back(v);
        xml += "<e a='" + v + "'/>";
        std::string w((size_t)(pos + 6), 'c');
        w[(size_t)pos] = '\t';
        vals.push_back(w);
        xml += "<e a=\"" + w + "\"/>";
    }
    xml += "</r>";
    LeptrisIndex* ix = parse_ok(xml);
    ASSERT_NE(ix, nullptr);
    ASSERT_EQ(leptris_index_tag_count(ix), vals.size() + 1);
    for (size_t i = 0; i < vals.size(); i++) {
        size_t na = 0;
        const LeptrisIndexAttr* a =
            leptris_index_element_attrs(ix, (uint32_t)(i + 1), &na);
        ASSERT_EQ(na, 1u) << i;
        EXPECT_EQ(a[0].value_len, (uint32_t)vals[i].size()) << i;
        EXPECT_EQ(view(ix, a[0].value_off, a[0].value_len), vals[i]) << i;
        uint32_t want = 0;
        if (vals[i].find('&') != std::string::npos)
            want |= LEPTRIS_INDEX_ATTR_HAS_ENTITY;
        if (vals[i].find('\t') != std::string::npos)
            want |= LEPTRIS_INDEX_ATTR_HAS_WS;
        EXPECT_EQ(a[0].flags, want) << i;
    }
    leptris_index_free(ix);
}

/* Phase 5: the NEON quoted scan's suspect mask flags every control byte
 * (c < 0x20) plus '&' and then runs the scalar classifier over the
 * flagged span; the recorded flags must stay exact — only '&' sets
 * HAS_ENTITY and only tab/LF/CR set HAS_WS. Exercise block positions
 * for each byte class: non-whitespace control bytes record no flag,
 * real whitespace does, and bytes >= 0x80 are never suspect. */
TEST(StructuralIndex, AttributeValueSuspectMaskExactness) {
    struct Case {
        unsigned char ch;
        uint32_t want;
    };
    const Case cases[] = {
        {0x01, 0}, {0x0b, 0}, {0x1f, 0}, {0x7f, 0},
        {'\t', LEPTRIS_INDEX_ATTR_HAS_WS},
        {'\n', LEPTRIS_INDEX_ATTR_HAS_WS},
        {'\r', LEPTRIS_INDEX_ATTR_HAS_WS},
        {'&', LEPTRIS_INDEX_ATTR_HAS_ENTITY},
    };
    const int positions[] = {0, 1, 7, 8, 15, 16, 17, 31, 32};
    for (const Case& cs : cases) {
        for (int pos : positions) {
            std::string v((size_t)(pos + 4), 'x');
            v[(size_t)pos] = (char)cs.ch;
            std::string xml = "<r><e a=\"" + v + "\"/></r>";
            LeptrisIndex* ix = parse_ok(xml);
            ASSERT_NE(ix, nullptr) << (int)cs.ch << " at " << pos;
            size_t na = 0;
            const LeptrisIndexAttr* a =
                leptris_index_element_attrs(ix, 1, &na);
            ASSERT_EQ(na, 1u);
            EXPECT_EQ(a[0].flags, cs.want) << (int)cs.ch << " at " << pos;
            EXPECT_EQ(a[0].value_len, (uint32_t)v.size());
            leptris_index_free(ix);
        }
    }
    /* UTF-8 lead/continuation bytes are >= 0x80: neither suspect nor ws. */
    LeptrisIndex* ix = parse_ok("<r><e a=\"caf\xc3\xa9 &amp;\"/></r>");
    ASSERT_NE(ix, nullptr);
    size_t na = 0;
    const LeptrisIndexAttr* a = leptris_index_element_attrs(ix, 1, &na);
    ASSERT_EQ(na, 1u);
    EXPECT_EQ(a[0].flags, LEPTRIS_INDEX_ATTR_HAS_ENTITY);
    leptris_index_free(ix);
}

/* >32 distinct names (the direct-mapped intern cache size) repeated
 * across chunks; parallel stays byte-identical to single-thread. */
TEST(StructuralIndex, ManyDistinctNamesParallelDeterminism) {
    std::string body;
    for (int rep = 0; rep < 400; rep++) {
        for (int k = 0; k < 40; k++) {
            std::string nm = "n" + std::to_string(k) + "_" +
                             std::string((size_t)(k % 12), 'x');
            body += "<" + nm + " a=\"" + std::string((size_t)(rep % 7), 'v') +
                    "\">t</" + nm + ">";
        }
    }
    const std::string xml = "<root>" + body + "</root>";
    ASSERT_GT(xml.size(), 64u * 1024u);
    LeptrisIndex* base = parse_ok(xml);
    ASSERT_NE(base, nullptr);
    size_t nn = 0;
    leptris_index_names(base, &nn);
    EXPECT_EQ(nn, 41u);
    const unsigned threads[] = {2, 4, 8};
    for (unsigned nt : threads) {
        LeptrisIndex* par = nullptr;
        ASSERT_EQ(leptris_index_parse_parallel(xml.data(), xml.size(), 0, nt,
                                               &par),
                  LEPTRIS_OK)
            << "threads=" << nt;
        ASSERT_NE(par, nullptr);
        EXPECT_NO_FATAL_FAILURE(expect_same_index(base, par))
            << "threads=" << nt;
        leptris_index_free(par);
    }
    leptris_index_free(base);
}

/* Phase 6: the quoted-value scan starts with a scalar SWAR pass over the
 * first two 8-byte words of the value (quote + suspect masks per word);
 * values that close inside 16 bytes never touch the block SIMD loop.
 * Pin that path's boundaries: a closing quote at every byte offset
 * 0..17 of both quote styles (word split at 8, SWAR window at 16), the
 * non-delimiter quote inside a value, suspect bytes ('&', tab/LF/CR,
 * non-whitespace controls) at offsets straddling both word boundaries
 * (exact flags recorded, a flagged span rescanned scalar), and a value
 * whose '&' sits in the first SWAR word while the closing quote is
 * past byte 16 (the no-quote branch must carry the flags into the SIMD
 * loop). */
TEST(StructuralIndex, SwarShortValueBoundaries) {
    std::string xml = "<r>";
    std::vector<std::string> vals;
    for (int len = 0; len <= 17; len++) {
        /* both quote styles, including the other quote inside */
        std::string v((size_t)len, 'q');
        if (len >= 2) v[(size_t)(len / 2)] = '\'';
        vals.push_back(v);
        xml += "<e a=\"" + v + "\"/>";
        std::string w((size_t)len, 'p');
        if (len >= 2) w[(size_t)(len / 2)] = '"';
        vals.push_back(w);
        xml += "<e a='" + w + "'/>";
    }
    struct FlagCase {
        int len;
        int pos;
        char ch;
        uint32_t want;
    };
    const FlagCase fcs[] = {
        {10, 0, '&', LEPTRIS_INDEX_ATTR_HAS_ENTITY},
        {10, 7, '&', LEPTRIS_INDEX_ATTR_HAS_ENTITY},
        {10, 8, '&', LEPTRIS_INDEX_ATTR_HAS_ENTITY},
        {10, 9, '&', LEPTRIS_INDEX_ATTR_HAS_ENTITY},
        {16, 15, '&', LEPTRIS_INDEX_ATTR_HAS_ENTITY},
        {17, 16, '&', LEPTRIS_INDEX_ATTR_HAS_ENTITY},
        {10, 0, '\t', LEPTRIS_INDEX_ATTR_HAS_WS},
        {10, 7, '\n', LEPTRIS_INDEX_ATTR_HAS_WS},
        {10, 8, '\r', LEPTRIS_INDEX_ATTR_HAS_WS},
        {10, 9, '\t', LEPTRIS_INDEX_ATTR_HAS_WS},
        {16, 15, '\n', LEPTRIS_INDEX_ATTR_HAS_WS},
        {17, 16, '\r', LEPTRIS_INDEX_ATTR_HAS_WS},
        /* control bytes outside tab/LF/CR: suspect, no flag recorded */
        {10, 0, '\x01', 0},
        {10, 7, '\x0b', 0},
        {10, 8, '\x1f', 0},
        {10, 9, '\x7f', 0},
        {16, 15, '\x01', 0},
        {17, 16, '\x0b', 0},
        /* '&' in the first SWAR word, closing quote past the 16-byte
         * window (SWAR no-quote branch -> SIMD loop) */
        {24, 3, '&', LEPTRIS_INDEX_ATTR_HAS_ENTITY},
        {24, 15, '&', LEPTRIS_INDEX_ATTR_HAS_ENTITY},
        {24, 8, '\t', LEPTRIS_INDEX_ATTR_HAS_WS},
        {32, 0, '&', LEPTRIS_INDEX_ATTR_HAS_ENTITY},
        {33, 31, '&', LEPTRIS_INDEX_ATTR_HAS_ENTITY},
    };
    std::vector<uint32_t> fwant;
    for (const FlagCase& fc : fcs) {
        std::string v((size_t)fc.len, 'x');
        v[(size_t)fc.pos] = fc.ch;
        vals.push_back(v);
        fwant.push_back(fc.want);
        xml += std::string("<e a=\"") + v + "\"/>";
    }
    xml += "</r>";
    LeptrisIndex* ix = parse_ok(xml);
    ASSERT_NE(ix, nullptr);
    ASSERT_EQ(leptris_index_tag_count(ix), vals.size() + 1);
    for (size_t i = 0; i < vals.size(); i++) {
        size_t na = 0;
        const LeptrisIndexAttr* a =
            leptris_index_element_attrs(ix, (uint32_t)(i + 1), &na);
        ASSERT_EQ(na, 1u) << i;
        EXPECT_EQ(a[0].value_len, (uint32_t)vals[i].size()) << i;
        EXPECT_EQ(view(ix, a[0].value_off, a[0].value_len), vals[i]) << i;
        uint32_t want = 0;
        if (i < vals.size() - (sizeof(fcs) / sizeof(fcs[0]))) {
            /* generated values: flags from the content itself ('&' none,
             * tab none; quote chars are not suspects) */
            want = 0;
        } else {
            want = fwant[i - (vals.size() - (sizeof(fcs) / sizeof(fcs[0])))];
        }
        EXPECT_EQ(a[0].flags, want) << i;
    }
    leptris_index_free(ix);
}

/* Phase 7: the single-load fast attribute scanner (short 16-byte and
 * long 32-byte windows) must record exactly what the generic loop
 * records: name/value spans, attribute order and the
 * HAS_ENTITY/HAS_WS flags (any suspect byte anywhere in the window runs
 * the exact scalar classifier over the value span only). The cases below
 * interleave fast and generic steps inside one start tag: names of
 * length 1..14, values of length 0..26 closing at every word boundary,
 * single-quoted values (generic), whitespace around '=' (generic),
 * tab-separated attributes, UTF-8 name bytes, and '&' / tab / LF in
 * values (short and long windows). */
static uint32_t expected_attr_flags(const std::string& v) {
    uint32_t fl = 0;
    for (char c : v) {
        if (c == '&') fl |= LEPTRIS_INDEX_ATTR_HAS_ENTITY;
        else if (c == '\t' || c == '\n' || c == '\r')
            fl |= LEPTRIS_INDEX_ATTR_HAS_WS;
    }
    return fl;
}

TEST(StructuralIndex, FastAttributeScannerShortAndLong) {
    struct AttrCase {
        const char* name;
        const char* value;
        char quote;        /* '"' fast path, '\'' generic fallback */
        const char* sep;   /* separator before the attribute */
        bool eq_ws;        /* whitespace around '=' -> generic fallback */
    };
    const AttrCase cases[] = {
        /* short window: names 1..6, closing quote in the 16-byte window */
        {"a", "1", '"', " ", false},
        {"id", "1234", '"', " ", false},
        {"a0", "gzzawtsawk", '"', " ", false},   /* quote in word 2 */
        {"a7", "voutjs yyc", '"', " ", false},
        {"abcdef", "0123456789", '"', " ", false},
        {"nm", "", '"', " ", false},             /* empty value */
        {"ab", "a&amp;b", '"', " ", false},      /* entity flag, short */
        {"cd", "x\ty", '"', " ", false},         /* ws flag, short */
        /* long window: names 7..14 and values up to 26 bytes */
        {"abcdefg", "7", '"', " ", false},
        {"version", "1234567890", '"', " ", false},
        {"NlmCategory", "BACKGROUND", '"', " ", false},
        {"MajorTopicYN", "N", '"', " ", false},
        {"abcdefghijklmn", "x", '"', " ", false},
        {"key", "conf/icse/2026abcdefghij", '"', " ", false}, /* quote at 31 */
        {"longvalue", "0123456789abcdef0123", '"', " ", false}, /* closes at 31 */
        {"abcdefghijkl", "a&amp;\tb", '"', " ", false},  /* flags, long */
        {"efgh", "01234567890123456789", '"', " ", false}, /* short name, long value */
        /* generic fallbacks interleaved between fast steps */
        {"sq", "single", '\'', " ", false},
        {"sq2", "quoted 'inner'", '"', " ", false},
        {"wsv", "span", '"', " ", true},          /* a = "span" */
        {"tabbed", "t", '"', "\t", false},        /* tab separator */
        {"double", "d", '"', "  ", false},        /* two spaces */
        /* UTF-8 name bytes in a long-window name (6 x U+00E9 = 12 bytes) */
        {"\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9", "u", '"', " ", false},
        /* after the generic fallbacks, fast steps still apply */
        {"z9", "last", '"', " ", false},
    };
    std::string xml = "<r";
    for (const AttrCase& ac : cases) {
        xml += ac.sep;
        xml += ac.name;
        if (ac.eq_ws) xml += " = ";
        else xml += "=";
        xml += ac.quote;
        xml += ac.value;
        xml += ac.quote;
    }
    xml += "/>";
    LeptrisIndex* ix = parse_ok(xml);
    ASSERT_NE(ix, nullptr);
    const size_t na = sizeof(cases) / sizeof(cases[0]);
    size_t got = 0;
    const LeptrisIndexAttr* a = leptris_index_element_attrs(ix, 0, &got);
    ASSERT_EQ(got, na);
    ASSERT_NE(a, nullptr);
    for (size_t i = 0; i < na; i++) {
        EXPECT_EQ(view(ix, a[i].name_off, a[i].name_len), cases[i].name)
            << "name case " << i;
        EXPECT_EQ(view(ix, a[i].value_off, a[i].value_len), cases[i].value)
            << "value case " << i;
        EXPECT_EQ(a[i].flags, expected_attr_flags(cases[i].value))
            << "flags case " << i;
        EXPECT_EQ(a[i].owner, 0u) << i;
    }
    leptris_index_free(ix);

    /* Buffer-boundary shapes: a short attribute near the end of the input
     * (len - p < 17) and long attributes that end within or past the
     * 32-byte window all fall back cleanly to the generic loop. */
    const struct { const char* xml; const char* value; } boundary[] = {
        {"<r a=\"1\"/>", "1"},
        {"<r a=\"1234567890123456\"/>", "1234567890123456"},
        {"<r key=\"12345678901234567890123456\"/>",
         "12345678901234567890123456"},
        {"<r key=\"123456789012345678901234567890\"/>",
         "123456789012345678901234567890"},
        {"<r longvaluename=\"v\"/>", "v"},
    };
    for (const auto& b : boundary) {
        LeptrisIndex* bx = parse_ok(b.xml);
        ASSERT_NE(bx, nullptr);
        size_t bn = 0;
        const LeptrisIndexAttr* ba = leptris_index_element_attrs(bx, 0, &bn);
        ASSERT_EQ(bn, 1u) << b.xml;
        EXPECT_EQ(view(bx, ba[0].value_off, ba[0].value_len), b.value)
            << b.xml;
        EXPECT_EQ(ba[0].flags, 0u) << b.xml;
        leptris_index_free(bx);
    }
}

TEST(StructuralIndex, FastAttributeScannerRejectsInvalidNames) {
    expect_parse_error("<r a$b=\"1\"/>");
    expect_parse_error("<r abcdef$=\"1\"/>");
    expect_parse_error("<r abc=\"1\" d$e=\"2\"/>");
    expect_parse_error("<r abcdefghijklm$n=\"1\"/>");
    expect_parse_error("<r =\"1\"/>");
    expect_parse_error("<r a b=\"1\"/>");
    expect_parse_error("<r abc=\"1\"=\"2\"/>");
}

/* Phase 12: the exact 16-byte row path (` a0="<10 bytes>"`) is taken by
 * 2-char-name attributes whose closing quote sits at byte 14. It must
 * record the exact name/value/flags for every 10-byte value shape
 * (suspects, leading '#', single quotes inside a double-quoted value,
 * empty/short values fall back to the template/scan paths) and reject
 * malformed rows where a quote hides inside the 10-byte window. */
TEST(StructuralIndex, ExactSixteenByteRowAttributes) {
    struct Row {
        const char* name;
        const char* value;
    };
    const Row rows[] = {
        {"a0", "1234567890"},
        {"a1", "1234&67890"},   /* entity flag, 10 bytes */
        {"a2", "1234\t67890"},  /* literal tab flag, 10 bytes */
        {"a3", "1234\r67890"},  /* literal CR flag, 10 bytes */
        {"a4", "1234\n67890"},  /* literal LF flag, 10 bytes */
        {"a5", "#123456789"},   /* leading '#' (SWAR borrow case) */
        {"a6", "1234'67890"},   /* single quote inside double quotes */
        {"a7", "a&amp;bxyz"},   /* entity flag near the middle */
        {"b0", "x y z w uv"},   /* spaces are not suspect flags */
        {"b1", ""},             /* empty value (not the 16-byte row) */
        {"id", "7"},            /* short value (template SWAR path) */
        {"c3", "0123456789"},
    };
    std::string xml = "<r";
    for (const Row& r : rows) {
        xml += ' ';
        xml += r.name;
        xml += "=\"";
        xml += r.value;
        xml += '"';
    }
    xml += "/>";
    LeptrisIndex* ix = parse_ok(xml);
    ASSERT_NE(ix, nullptr);
    size_t na = 0;
    const LeptrisIndexAttr* a = leptris_index_attrs(ix, &na);
    ASSERT_EQ(na, sizeof(rows) / sizeof(rows[0]));
    ASSERT_NE(a, nullptr);
    for (size_t i = 0; i < na; i++) {
        EXPECT_EQ(view(ix, a[i].name_off, a[i].name_len), rows[i].name)
            << i;
        EXPECT_EQ(view(ix, a[i].value_off, a[i].value_len), rows[i].value)
            << i;
        EXPECT_EQ(a[i].flags, expected_attr_flags(rows[i].value)) << i;
        EXPECT_EQ(a[i].owner, 0u) << i;
    }
    leptris_index_free(ix);

    /* Long run of exact 16-byte rows (with the varying short `id` first
     * in each record) must agree with the generic classification. */
    std::string run = "<data>\n";
    for (int i = 1; i <= 500; i++) {
        char line[256];
        std::snprintf(line, sizeof line,
                      "  <record id=\"%d\" a0=\"v%09d\" a1=\"%s\" "
                      "a2=\"v%09d\" a3=\"v%09d\" a4=\"v%09d\" a5=\"v%09d\" "
                      "a6=\"v%09d\" a7=\"v%09d\"/>\n",
                      i, i, (i % 7 == 0) ? "1234&67890" : "w000000000",
                      i, i, i, i, i, i);
        run += line;
    }
    run += "</data>\n";
    LeptrisIndex* rix = parse_ok(run);
    ASSERT_NE(rix, nullptr);
    size_t rna = 0;
    const LeptrisIndexAttr* ra = leptris_index_attrs(rix, &rna);
    ASSERT_EQ(rna, 500u * 9u);
    for (int i = 1; i <= 500; i++) {
        const size_t base = (size_t)(i - 1) * 9u;
        EXPECT_EQ(view(rix, ra[base].name_off, ra[base].name_len), "id")
            << i;
        EXPECT_EQ(view(rix, ra[base].value_off, ra[base].value_len),
                  std::to_string(i))
            << i;
        EXPECT_EQ(view(rix, ra[base + 1].name_off, ra[base + 1].name_len),
                  "a0")
            << i;
        char want[32];
        std::snprintf(want, sizeof want, "v%09d", i);
        EXPECT_EQ(view(rix, ra[base + 1].value_off, ra[base + 1].value_len),
                  want)
            << i;
        EXPECT_EQ(ra[base + 1].value_len, 10u) << i;
        EXPECT_EQ(ra[base + 2].flags,
                  (i % 7 == 0) ? LEPTRIS_INDEX_ATTR_HAS_ENTITY : 0u)
            << i;
    }
    for (unsigned threads : {2u, 4u, 8u}) {
        LeptrisIndex* rpar = nullptr;
        ASSERT_EQ(leptris_index_parse_parallel(run.data(), run.size(), 0,
                                               threads, &rpar),
                  LEPTRIS_OK)
            << threads;
        ASSERT_NE(rpar, nullptr) << threads;
        EXPECT_NO_FATAL_FAILURE(expect_same_index(rix, rpar)) << threads;
        leptris_index_free(rpar);
    }
    leptris_index_free(rix);

    /* Malformed: an embedded quote at byte 14 with an earlier closing
     * quote must not be accepted as a 10-byte row. */
    expect_parse_error("<r a0=\"12\"4567890\"/>");
    expect_parse_error("<r a0=\"1234\"567890\"/>");
    expect_parse_error("<r a0=\"\"\"/>");
    expect_parse_error("<r a0=\"1234567890\"\"/>");
}

/* Phase 13 (x86_64 AVX2 attribute/long-value fast paths) helpers. */
struct WantAttr {
    std::string name;
    std::string value;
    uint32_t flags;
};

WantAttr want_attr(const std::string& name, const std::string& value) {
    WantAttr w;
    w.name = name;
    w.value = value;
    w.flags = expected_attr_flags(value);
    return w;
}

std::string attr_frag(const std::string& name, const std::string& value,
                      char quote = '"') {
    std::string s = " ";
    s += name;
    s += "=";
    s += quote;
    s += value;
    s += quote;
    return s;
}

void expect_root_attrs(const LeptrisIndex* ix,
                       const std::vector<WantAttr>& want) {
    size_t na = 0;
    const LeptrisIndexAttr* a = leptris_index_element_attrs(ix, 0, &na);
    ASSERT_EQ(na, want.size());
    for (size_t i = 0; i < na; i++) {
        EXPECT_EQ(view(ix, a[i].name_off, a[i].name_len), want[i].name)
            << "attr " << i;
        EXPECT_EQ(view(ix, a[i].value_off, a[i].value_len), want[i].value)
            << "attr " << i;
        EXPECT_EQ(a[i].flags, want[i].flags) << "attr " << i;
        EXPECT_EQ(a[i].owner, 0u) << "attr " << i;
    }
}

struct Avx2ModeGuard {
    int active;
    explicit Avx2ModeGuard(int mode)
        : active(leptris_index_avx2_for_tests(mode)) {}
    ~Avx2ModeGuard() { (void)leptris_index_avx2_for_tests(1); }
    Avx2ModeGuard(const Avx2ModeGuard&) = delete;
    Avx2ModeGuard& operator=(const Avx2ModeGuard&) = delete;
};

/* Exact 16-byte rows (` aN="<10 bytes>"`), the short 16-byte window
 * (names 1..6, closing quote at every offset 4..15, suspects at every
 * value byte), buffer-boundary tags, and malformed row/short shapes.
 * On x86_64 with AVX2 these exercise idx_fast_attr_run_avx2; on other
 * targets the NEON/SWAR paths, with identical expected records. */
TEST(StructuralIndex, Avx2ShortAttrAndExactRowBoundaries) {
    std::string xml = "<r";
    std::vector<WantAttr> want;
    auto add = [&](const std::string& name, const std::string& value) {
        xml += attr_frag(name, value);
        want.push_back(want_attr(name, value));
    };
    auto ten = [](char c, size_t pos) {
        std::string s = "0123456789";
        s[pos] = c;
        return s;
    };
    std::vector<std::string> rows;
    rows.push_back("0123456789");
    rows.push_back(ten('&', 0));
    rows.push_back(ten('&', 4));
    rows.push_back(ten('&', 9));
    rows.push_back(ten('\t', 4));
    rows.push_back(ten('\n', 9));
    rows.push_back(ten('\r', 0));
    rows.push_back(ten('\x01', 4));
    rows.push_back(ten('\x1f', 5));
    rows.push_back(ten('\x0b', 2));
    rows.push_back(ten('\x7f', 7));
    rows.push_back(ten('#', 0));
    rows.push_back(ten('\'', 4));
    rows.push_back(ten('=', 4));
    rows.push_back(ten('>', 4));
    rows.push_back(ten(' ', 4));
    rows.push_back("\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9");
    {
        std::string hi(10, 'x');
        for (int i = 0; i < 10; i++) hi[(size_t)i] = (char)(0x80 + i);
        rows.push_back(hi);
    }
    for (size_t i = 0; i < rows.size(); i++) {
        std::string name;
        name += (char)('a' + (int)((i / 10) % 26));
        name += (char)('0' + (int)(i % 10));
        add(name, rows[i]);
    }
    /* Non-row short attributes and the first long-window values in the
     * same attribute run. */
    const struct { const char* name; const char* value; } extras[] = {
        {"\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9", "u2"}, /* 12-byte UTF-8 name */
        {"\xc3\xa9\xc3\xa9", "u1"},       /* 4-byte UTF-8 name, short */
        {"x", "v"},                       /* 1-char name */
        {"ya", "v"},                      /* 2-char name */
        {"zab", "0123456789"},            /* rel = 3 + 2 + 10 = 15 */
        {"wabc", "012345678"},            /* rel = 4 + 2 + 9 = 15 */
        {"vabcd", "01234567"},            /* rel = 5 + 2 + 8 = 15 */
        {"uabcde", "1234567"},            /* rel = 6 + 2 + 7 = 15 */
        {"t1", ""},                       /* empty value */
        {"t2", "a&amp;b"},                /* entity flag */
        {"t3", "x\ty"},                   /* whitespace flag */
        {"e1", "0123456789ab"},           /* rel = 16: long window */
        {"e2", "0123456789abcdefghij"},   /* rel = 24 */
        {"e3", "0123456789abcdefghijklmnop"},     /* rel = 30 */
        {"e4", "0123456789abcdefghijklmnopq"},    /* rel = 31 */
        {"e5", "0123456789abcdefghijklmnopqr"},   /* rel = 32: beyond */
    };
    for (const auto& ex : extras) add(ex.name, ex.value);
    xml += "/>";
    LeptrisIndex* ix = parse_ok(xml);
    ASSERT_NE(ix, nullptr);
    ASSERT_NO_FATAL_FAILURE(expect_root_attrs(ix, want));
    leptris_index_free(ix);

    /* Short-window sweep: name lengths 1..6, closing quote at every
     * offset 4..15, then a suspect byte ('&', whitespace, controls) at
     * every value position of the longest short value. */
    std::string sweep = "<r>";
    std::vector<WantAttr> swant;
    for (size_t nlen = 1; nlen <= 6; nlen++) {
        std::string name(nlen, 'm');
        for (size_t vlen = 0; nlen + 2 + vlen <= 15; vlen++) {
            std::string v(vlen, 'a');
            for (size_t k = 0; k < vlen; k++)
                v[k] = (char)('0' + (int)(k % 10));
            sweep += "<e" + attr_frag(name, v) + "/>";
            swant.push_back(want_attr(name, v));
        }
    }
    const char suspects[] = {'&', '\t', '\n', '\r', '\x01', '\x1f'};
    for (size_t nlen = 1; nlen <= 6; nlen++) {
        std::string name(nlen, 'q');
        size_t vlen = 15 - nlen - 2;
        for (size_t pos = 0; pos < vlen; pos++) {
            for (char sc : suspects) {
                std::string v(vlen, 'b');
                v[pos] = sc;
                sweep += "<e" + attr_frag(name, v) + "/>";
                swant.push_back(want_attr(name, v));
            }
        }
    }
    sweep += "</r>";
    LeptrisIndex* six = parse_ok(sweep);
    ASSERT_NE(six, nullptr);
    ASSERT_EQ(leptris_index_tag_count(six), swant.size() + 1u);
    {
        size_t na = 0;
        const LeptrisIndexAttr* a = leptris_index_attrs(six, &na);
        ASSERT_EQ(na, swant.size());
        for (size_t i = 0; i < na; i++) {
            EXPECT_EQ(view(six, a[i].name_off, a[i].name_len), swant[i].name)
                << "sweep " << i;
            EXPECT_EQ(view(six, a[i].value_off, a[i].value_len),
                      swant[i].value)
                << "sweep " << i;
            EXPECT_EQ(a[i].flags, swant[i].flags) << "sweep " << i;
            EXPECT_EQ(a[i].owner, (uint32_t)(i + 1)) << "sweep " << i;
        }
    }
    leptris_index_free(six);

    /* Buffer-boundary shapes: the last attribute sits within the short
     * (len - p ~ 17), long (len - p ~ 33) and beyond-window guards. */
    const struct { const char* xml; const char* name; const char* value; } edges[] = {
        {"<r a=\"1\"/>", "a", "1"},
        {"<r a=\"\"/>", "a", ""},
        {"<r a0=\"0123456789\"/>", "a0", "0123456789"},
        {"<r a0=\"012345678\"/>", "a0", "012345678"},
        {"<r a0=\"0123456789a\"/>", "a0", "0123456789a"},
        {"<r a0=\"0123456789ab\"/>", "a0", "0123456789ab"},
        {"<r abcdef=\"1234567\"/>", "abcdef", "1234567"},
        {"<r abcdef=\"12345678\"/>", "abcdef", "12345678"},
        {"<r key=\"0123456789012345678901234567890123\"/>", "key",
         "0123456789012345678901234567890123"},
        {"<r a0=\"1234567890\" x=\"y\"/>", "a0", "1234567890"},
        {"<r x=\"y\" a0=\"1234567890\"/>", "a0", "1234567890"},
        {"<r longattribute=\"0123456789012345678901234567890123456789\"/>",
         "longattribute", "0123456789012345678901234567890123456789"},
    };
    for (const auto& e : edges) {
        LeptrisIndex* ex = parse_ok(e.xml);
        ASSERT_NE(ex, nullptr) << e.xml;
        size_t ena = 0;
        const LeptrisIndexAttr* ea = leptris_index_element_attrs(ex, 0, &ena);
        bool found = false;
        for (size_t k = 0; k < ena; k++) {
            if (view(ex, ea[k].name_off, ea[k].name_len) == e.name) {
                EXPECT_EQ(view(ex, ea[k].value_off, ea[k].value_len),
                          e.value) << e.xml;
                EXPECT_EQ(ea[k].flags, expected_attr_flags(e.value)) << e.xml;
                found = true;
            }
        }
        EXPECT_TRUE(found) << e.xml;
        leptris_index_free(ex);
    }

    /* Malformed exact-row / short-attribute shapes. */
    expect_parse_error("<r a0=\"12\"4567890\"/>");
    expect_parse_error("<r a0=\"1234\"567890\"/>");
    expect_parse_error("<r a0=\"\"\"/>");
    expect_parse_error("<r a0=\"1234567890\"\"/>");
    expect_parse_error("<r a0=\"1234567890'/>");
    expect_parse_error("<r a0='1234567890\"/>");
    expect_parse_error("<r a0=\"1234567890");
    expect_parse_error("<r ab$=\"1\"/>");
    expect_parse_error("<r abcdef$=\"1234567\"/>");
    expect_parse_error("<r a\"b=\"1\"/>");
    expect_parse_error("<r =\"1\"/>");
    expect_parse_error("<r a b=\"1\"/>");
    expect_parse_error("<r abc=\"1\"=\"2\"/>");
}

/* Long values: closing quote at every boundary around the 16-byte short
 * window and the 32-byte long window, suspects at boundary positions
 * across the AVX2 chunks, single-quoted and whitespace-around-'=' forms
 * (generic quoted scan), buffer-boundary tags, and malformed long
 * attributes. */
TEST(StructuralIndex, Avx2LongValueBoundaries) {
    std::string doc = "<r>";
    std::vector<WantAttr> want;
    const std::string pat = "0123456789abcdef'=ghij";
    auto mkval = [&](size_t n, size_t off = 0) {
        std::string s;
        s.reserve(n);
        for (size_t i = 0; i < n; i++)
            s += pat[(i + off) % pat.size()];
        return s;
    };
    const std::string pat2 = "0123456789abcdef";
    auto mkval2 = [&](size_t n) {
        std::string s;
        s.reserve(n);
        for (size_t i = 0; i < n; i++) s += pat2[i % pat2.size()];
        return s;
    };
    auto add_child = [&](const std::string& name, const std::string& value,
                         char q = '"') {
        doc += "<e" + attr_frag(name, value, q) + "/>";
        want.push_back(want_attr(name, value));
    };
    const size_t lens[] = {0, 1, 2, 13, 14, 15, 16, 17, 18, 24, 25, 26, 27,
                           28, 29, 30, 31, 32, 33, 34, 47, 48, 49, 62, 63,
                           64, 65, 66, 95, 96, 97, 127, 128};
    for (size_t nlen : {1u, 2u, 6u, 7u, 8u, 14u, 15u, 16u, 20u}) {
        std::string name(nlen, 'a');
        for (size_t L : lens) add_child(name, mkval(L));
    }
    /* Suspects across the short/long windows and the 32/64-byte AVX2
     * loop boundaries (controls, whitespace, '&', DEL, a UTF-8 byte). */
    const size_t flens[] = {17, 31, 32, 33, 48, 63, 64, 65, 96};
    const char fchars[] = {'&', '\t', '\n', '\r', '\x01', '\x1f', '\x7f',
                           (char)0xc3};
    const size_t fpos[] = {0, 1, 13, 14, 15, 16, 17, 28, 29, 30, 31, 32,
                           33, 47, 48, 62, 63, 64, 65, 95};
    for (size_t nlen : {1u, 2u, 7u, 14u}) {
        std::string name(nlen, 'b');
        for (size_t L : flens) {
            for (size_t pos : fpos) {
                if (pos >= L) continue;
                for (size_t ci = 0;
                     ci < sizeof(fchars) / sizeof(fchars[0]); ci++) {
                    std::string v(L, 'x');
                    v[pos] = fchars[ci];
                    add_child(name, v);
                }
            }
        }
    }
    {
        std::string v(97, 'a');
        v[0] = '&';
        v[31] = '\t';
        v[32] = '\r';
        v[63] = '\n';
        v[64] = '&';
        v[96] = '&';
        add_child("multi", v);
    }
    for (size_t L : {32u, 33u, 64u, 65u, 100u}) {
        std::string v(L, 'a');
        v[0] = '&';
        v[L / 2] = '\t';
        v[L - 1] = '\r';
        add_child("multi", v);
    }
    /* Single-quoted long values and whitespace around '=' take the
     * generic loop's quoted-value scan (which also dispatches AVX2). */
    for (size_t nlen : {1u, 7u}) {
        std::string name(nlen, 'c');
        for (size_t L : {0u, 1u, 15u, 16u, 17u, 31u, 32u, 33u, 47u, 48u,
                         49u, 63u, 64u, 65u, 80u, 100u}) {
            add_child(name, mkval2(L), '\'');
        }
    }
    for (size_t L : {17u, 32u, 33u, 64u, 65u}) {
        std::string v = mkval2(L);
        v[0] = '&';
        v[L / 2] = '"';
        v[L - 1] = '\t';
        add_child("sqflag", v, '\'');
    }
    for (size_t L : {0u, 17u, 32u, 33u, 65u}) {
        doc += "<e name = \"" + mkval2(L) + "\"/>";
        want.push_back(want_attr("name", mkval2(L)));
        doc += "<e name= \"" + mkval2(L) + "\"/>";
        want.push_back(want_attr("name", mkval2(L)));
        doc += "<e name =\"" + mkval2(L) + "\"/>";
        want.push_back(want_attr("name", mkval2(L)));
    }
    doc += "</r>";
    LeptrisIndex* ix = parse_ok(doc);
    ASSERT_NE(ix, nullptr);
    ASSERT_EQ(leptris_index_tag_count(ix), want.size() + 1u);
    {
        size_t na = 0;
        const LeptrisIndexAttr* a = leptris_index_attrs(ix, &na);
        ASSERT_EQ(na, want.size());
        for (size_t i = 0; i < na; i++) {
            EXPECT_EQ(view(ix, a[i].name_off, a[i].name_len), want[i].name)
                << i;
            EXPECT_EQ(view(ix, a[i].value_off, a[i].value_len), want[i].value)
                << i;
            EXPECT_EQ(a[i].flags, want[i].flags) << i;
            EXPECT_EQ(a[i].owner, (uint32_t)(i + 1)) << i;
        }
    }
    leptris_index_free(ix);

    /* Minimal-buffer long shapes: the long step's `len - p < 33` guard
     * hands these to the generic loop, and whichever path runs must
     * record the exact value/flags without reading past the tag. */
    struct LongEdge { std::string name; std::string value; };
    std::vector<LongEdge> ledges;
    for (size_t nlen : {1u, 2u, 6u, 7u, 14u}) {
        std::string name(nlen, 'd');
        for (size_t L : {0u, 13u, 14u, 15u, 16u, 17u, 26u, 27u, 28u, 29u,
                         30u, 31u, 32u, 33u, 40u}) {
            ledges.push_back({name, mkval2(L)});
        }
    }
    for (size_t L : {17u, 31u, 32u, 33u, 40u}) {
        for (size_t pos : {(size_t)0, L - 1}) {
            std::string v(L, 'e');
            v[pos] = '&';
            ledges.push_back({"ef", v});
        }
    }
    for (const auto& le : ledges) {
        std::string sx = "<r";
        sx += attr_frag(le.name, le.value);
        sx += "/>";
        LeptrisIndex* lex = parse_ok(sx);
        ASSERT_NE(lex, nullptr) << sx;
        ASSERT_NO_FATAL_FAILURE(expect_root_attrs(
            lex, {want_attr(le.name, le.value)})) << sx;
        leptris_index_free(lex);
    }

    /* Malformed long-attribute shapes. */
    expect_parse_error("<r a=\"123456789012345678901234567890/>");
    expect_parse_error(
        "<r a=\"1234567890123456789012345678901234567890/>");
    expect_parse_error(
        "<r abcdefg=\"123456789012345678901234567890/>");
    expect_parse_error(
        "<r abcdefg='123456789012345678901234567890\"/>");
    expect_parse_error("<r abcdefg=/>");
    expect_parse_error("<r abcdefg/>");
    expect_parse_error("<r abcdefg \"v\"/>");
    expect_parse_error(
        "<r abcdefg$=\"123456789012345678901234567890\"/>");
    expect_parse_error(
        "<r abcdef$=\"123456789012345678901234567890\"/>");
    expect_parse_error(
        "<r abc=def=\"123456789012345678901234567890\"/>");
    expect_parse_error(
        "<r \"longname\"=\"123456789012345678901234567890\"/>");
    expect_parse_error(
        "<r abcdefghijklm$n=\"123456789012345678901234567890\"/>");
}

/* Differential: on an x86_64 host with AVX2, parse a >64 KiB corpus of
 * mixed exact-row/short/long/suspect attributes with the AVX2 path and
 * with the generic SWAR path, assert every table byte-identical, and
 * assert the active path's single/parallel tables agree. On other
 * targets the generic/NEON paths are checked against the same expected
 * attributes. */
TEST(StructuralIndex, Avx2AttributePathMatchesGeneric) {
    Avx2ModeGuard guard(1);
    const int active = guard.active;
    const std::string pat = "0123456789abcdef'=ghij";
    const std::string pat2 = "0123456789abcdef";
    auto mk = [&](const std::string& p, size_t n, size_t off) {
        std::string s;
        s.reserve(n);
        for (size_t i = 0; i < n; i++) s += p[(i + off) % p.size()];
        return s;
    };
    std::string corpus = "<data>\n";
    std::vector<WantAttr> all;
    all.reserve(420u * 7u);
    for (int i = 0; i < 420; i++) {
        std::string rec = "  <record";
        auto put = [&](const std::string& n, const std::string& v) {
            rec += attr_frag(n, v);
            all.push_back(want_attr(n, v));
        };
        put("id", std::to_string(i));
        {
            char buf[32];
            std::snprintf(buf, sizeof buf, "v%09d", i);
            put("a0", buf);                       /* exact 16-byte row */
            std::string rowv = buf;
            if (i % 5 == 0) rowv[4] = '&';
            put("a1", rowv);                      /* exact row + flag */
        }
        {
            std::string v = mk(pat, 17u + (size_t)(i % 40), (size_t)i);
            if (i % 3 == 0) v[v.size() / 2] = '\t';
            put("longattribute", v);
        }
        {
            std::string v = mk(pat2, 1u + (size_t)(i % 70), (size_t)(i * 3));
            put("sq", v);
            rec += attr_frag("sq1", v, '\'');
            all.push_back(want_attr("sq1", v));
        }
        put("utf8", std::string("\xc3\xa9") + mk(pat2, (size_t)(i % 23), 0));
        corpus += rec + "/>\n";
    }
    corpus += "</data>\n";
    ASSERT_GT(corpus.size(), 65536u);

    LeptrisIndex* ix = parse_ok(corpus);
    ASSERT_NE(ix, nullptr);
    ASSERT_EQ(leptris_index_tag_count(ix), 421u);
    {
        size_t na = 0;
        const LeptrisIndexAttr* a = leptris_index_attrs(ix, &na);
        ASSERT_EQ(na, all.size());
        for (size_t i = 0; i < na; i++) {
            EXPECT_EQ(view(ix, a[i].name_off, a[i].name_len), all[i].name)
                << i;
            EXPECT_EQ(view(ix, a[i].value_off, a[i].value_len), all[i].value)
                << i;
            EXPECT_EQ(a[i].flags, all[i].flags) << i;
            EXPECT_EQ(a[i].owner, (uint32_t)(i / 7u + 1u)) << i;
        }
    }
    for (unsigned threads : {2u, 4u}) {
        LeptrisIndex* par = nullptr;
        ASSERT_EQ(leptris_index_parse_parallel(corpus.data(), corpus.size(),
                                               0, threads, &par),
                  LEPTRIS_OK)
            << threads;
        ASSERT_NE(par, nullptr);
        EXPECT_NO_FATAL_FAILURE(expect_same_index(ix, par)) << threads;
        leptris_index_free(par);
    }
    if (active) {
        ASSERT_EQ(leptris_index_avx2_for_tests(0), 0);
        LeptrisIndex* gen = parse_ok(corpus);
        ASSERT_NE(gen, nullptr);
        EXPECT_EQ(leptris_index_avx2_for_tests(1), active);
        EXPECT_NO_FATAL_FAILURE(expect_same_index(ix, gen));
        leptris_index_free(gen);
    }
    leptris_index_free(ix);
}

/* Phase 12: table arrays above the big-allocation threshold are
 * mmap/VirtualAlloc-backed on some builds; single-thread and parallel
 * parses must fill, merge, chunk-release and free them identically. */
TEST(StructuralIndex, LargeTableAllocationRoundTrip) {
    std::string xml;
    xml.reserve(13u * 1024u * 1024u);
    xml += "<?xml version=\"1.0\"?>\n<data>\n";
    const int nrecords = 80000;
    char line[320];
    for (int i = 1; i <= nrecords; i++) {
        std::snprintf(line, sizeof line,
                      "  <record id=\"%d\" a0=\"v%09d\" a1=\"v%09d\" "
                      "a2=\"v%09d\" a3=\"v%09d\" a4=\"v%09d\" a5=\"v%09d\" "
                      "a6=\"v%09d\" a7=\"v%09d\"/>\n",
                      i, i, i, i, i, i, i, i, i);
        xml += line;
    }
    xml += "</data>\n";
    LeptrisIndex* single = parse_ok(xml);
    ASSERT_NE(single, nullptr);
    ASSERT_EQ(leptris_index_tag_count(single), (size_t)nrecords + 1u);
    size_t na = 0;
    const LeptrisIndexAttr* a = leptris_index_attrs(single, &na);
    ASSERT_EQ(na, (size_t)nrecords * 9u);
    ASSERT_NE(a, nullptr);
    EXPECT_EQ(a[0].owner, 1u);
    EXPECT_EQ(view(single, a[0].name_off, a[0].name_len), "id");
    EXPECT_EQ(a[na - 1].owner, (uint32_t)nrecords);
    EXPECT_EQ(view(single, a[na - 1].name_off, a[na - 1].name_len), "a7");
    EXPECT_EQ(a[na - 1].value_len, 10u);
    for (unsigned threads : {2u, 4u, 8u}) {
        LeptrisIndex* par = nullptr;
        ASSERT_EQ(leptris_index_parse_parallel(xml.data(), xml.size(), 0,
                                               threads, &par),
                  LEPTRIS_OK)
            << threads;
        ASSERT_NE(par, nullptr) << threads;
        EXPECT_NO_FATAL_FAILURE(expect_same_index(single, par))
            << threads;
        leptris_index_free(par);
    }
    LeptrisIndex* copy = nullptr;
    ASSERT_EQ(leptris_index_parse(xml.data(), xml.size(), 0, &copy),
              LEPTRIS_OK);
    EXPECT_NO_FATAL_FAILURE(expect_same_index(single, copy));
    leptris_index_free(copy);
    leptris_index_free(single);
}

/* Phase 9: a '#' directly after an opening quote was taken as the
 * closing quote by the SWAR quote mask (the borrow out of the opening
 * quote's zero lane raises the next lane when that byte xors to 1:
 * '"' ^ '#' == 0x01). Every fast attribute path (16-byte short step,
 * short-name/long-value arm, 32-byte long step) and the generic loop
 * must record the exact value and flags — including the concrete
 * regressions `<g id="g2" fill="#0"/>` and a long `version="#..."`. */
TEST(StructuralIndex, HashAfterOpeningQuoteValue) {
    /* Explicit regression shapes (previously LEPTRIS_ERROR_PARSE). */
    {
        LeptrisIndex* ix = parse_ok("<svg><g id=\"g2\" fill=\"#0\"/></svg>");
        ASSERT_NE(ix, nullptr);
        size_t na = 0;
        const LeptrisIndexAttr* a = leptris_index_element_attrs(ix, 1, &na);
        ASSERT_EQ(na, 2u);
        EXPECT_EQ(view(ix, a[1].name_off, a[1].name_len), "fill");
        EXPECT_EQ(view(ix, a[1].value_off, a[1].value_len), "#0");
        EXPECT_EQ(a[1].flags, 0u);
        leptris_index_free(ix);
    }
    const char* tail_cases[] = {
        "<r a=\"1\" fill=\"#000\" b=\"2\"/>",
        "<r a=\"1\" key=\"#0123456789abcdefghij\"/>",
        "<r a=\"1\" version=\"#0123456789abcdefghij\"/>",
        "<r a=\"1\" fill=\"#&x\" b=\"2\"/>",
        "<r a=\"1\" fill='#0' b=\"2\"/>",
    };
    for (const char* doc : tail_cases) {
        LeptrisIndex* ix = parse_ok(doc);
        ASSERT_NE(ix, nullptr) << doc;
        leptris_index_free(ix);
    }

    /* Sweep: value starts with '#' (and a few with '&' / tab / newline
     * after it), every short/long name length 1..14 and value length
     * 1..30, both quote styles, so the opening quote falls at every word
     * position in the 16- and 32-byte windows. Each element has a
     * leading `id="0"` attribute so the fast attribute run is active. */
    struct Rec {
        std::string name;
        std::string value;
        char quote;
    };
    std::vector<Rec> recs;
    const int vlens[] = {1, 2, 3, 5, 8, 10, 13, 16, 17, 20, 26, 30};
    for (int nlen = 1; nlen <= 14; nlen++) {
        for (int vlen : vlens) {
            Rec r;
            r.name = std::string((size_t)nlen, 'a');
            r.value = "#" + std::string((size_t)(vlen - 1), 'v');
            r.quote = '"';
            recs.push_back(r);
            if (vlen % 3 == 0) {
                r.value[(size_t)(vlen - 1)] = '&';
                recs.push_back(r);
            }
        }
    }
    /* Flag bytes right after the '#' in short and long windows. */
    for (int nlen = 1; nlen <= 14; nlen++) {
        for (char ch : {'\t', '\n', '\r'}) {
            Rec r;
            r.name = std::string((size_t)nlen, 'b');
            r.value = "#";
            r.value += ch;
            r.value += "xyz";
            r.quote = '"';
            recs.push_back(r);
        }
        Rec sq;
        sq.name = std::string((size_t)nlen, 'c');
        sq.value = "#single";
        sq.quote = '\'';
        recs.push_back(sq);
    }
    std::string xml = "<root>";
    for (const Rec& r : recs) {
        xml += "<e id=\"0\" ";
        xml += r.name;
        xml += "=";
        xml += r.quote;
        xml += r.value;
        xml += r.quote;
        xml += "/>";
    }
    xml += "</root>";
    LeptrisIndex* ix = parse_ok(xml);
    ASSERT_NE(ix, nullptr);
    ASSERT_EQ(leptris_index_tag_count(ix), recs.size() + 1);
    for (size_t i = 0; i < recs.size(); i++) {
        size_t na = 0;
        const LeptrisIndexAttr* a =
            leptris_index_element_attrs(ix, (uint32_t)(i + 1), &na);
        ASSERT_EQ(na, 2u) << i;
        EXPECT_EQ(view(ix, a[0].name_off, a[0].name_len), "id") << i;
        EXPECT_EQ(view(ix, a[0].value_off, a[0].value_len), "0") << i;
        EXPECT_EQ(view(ix, a[1].name_off, a[1].name_len), recs[i].name)
            << i;
        EXPECT_EQ(view(ix, a[1].value_off, a[1].value_len), recs[i].value)
            << i;
        EXPECT_EQ(a[1].flags, expected_attr_flags(recs[i].value)) << i;
    }
    leptris_index_free(ix);
}

/* Phase 9: idx_memeq compared only the first and last 8 bytes for spans
 * >= 8, so names > 16 bytes that differed only in the middle compared
 * equal — a mismatched close tag was accepted and two distinct element
 * names were interned as one. Every middle byte of lengths 17..32 must
 * distinguish names; parallel stays deterministic. */
TEST(StructuralIndex, LongNameMiddleMismatchRejected) {
    auto mk = [](int n, char mid) {
        std::string s((size_t)n, 'b');
        s[0] = 'n';                           /* NameStartChar */
        for (int i = 8; i + 8 < n; i++) s[(size_t)i] = mid;
        return s;
    };
    LeptrisIndexValue v;
    for (int n = 17; n <= 32; n++) {
        const std::string a = mk(n, 'X');
        const std::string b = mk(n, 'Y');
        const std::string bad = "<r><" + a + "></" + b + "></r>";
        expect_parse_error(bad);
        std::memset(&v, 0, sizeof v);
        EXPECT_EQ(leptris_index_stream_eval(bad.data(), bad.size(),
                                            ("count(//" + a + ")").c_str(),
                                            &v),
                  LEPTRIS_ERROR_PARSE)
            << "len=" << n;
        const std::string ok = "<r><" + a + "></" + a + "></r>";
        LeptrisIndex* ix = parse_ok(ok);
        ASSERT_NE(ix, nullptr) << "len=" << n;
        ASSERT_EQ(leptris_index_tag_count(ix), 2u);
        EXPECT_EQ(tag_name(ix, 1), a) << "len=" << n;
        EXPECT_EQ(leptris_index_tags(ix)[0].end_off,
                  (uint32_t)ok.size()) << "len=" << n;
        leptris_index_free(ix);
    }

    /* Distinct names sharing the first and last 8 bytes stay distinct
     * in the name table, and identical long names still deduplicate. */
    std::string body;
    for (int n = 17; n <= 32; n++) {
        const std::string a = mk(n, 'X');
        const std::string b = mk(n, 'Y');
        body += "<" + a + "/><" + b + "/><" + a + "/>";
    }
    const std::string xml = "<r>" + body + "</r>";
    LeptrisIndex* ix = parse_ok(xml);
    ASSERT_NE(ix, nullptr);
    size_t nn = 0;
    leptris_index_names(ix, &nn);
    EXPECT_EQ(nn, 1u + 2u * 16u);
    const LeptrisIndexTag* t = leptris_index_tags(ix);
    size_t ti = 1;
    for (int n = 17; n <= 32; n++) {
        const std::string a = mk(n, 'X');
        const std::string b = mk(n, 'Y');
        EXPECT_EQ(tag_name(ix, (uint32_t)ti), a);
        EXPECT_EQ(tag_name(ix, (uint32_t)(ti + 1)), b);
        EXPECT_EQ(tag_name(ix, (uint32_t)(ti + 2)), a);
        EXPECT_NE(t[ti].name_id, t[ti + 1].name_id);
        EXPECT_EQ(t[ti].name_id, t[ti + 2].name_id);
        ti += 3;
    }
    leptris_index_free(ix);

    /* Parallel determinism on a > 64 KiB document of long middle-bearing
     * names, including the same long names spread across chunks. */
    std::string big = "<r>";
    for (int rep = 0; rep < 100; rep++) {
        for (int n = 17; n <= 32; n++) {
            big += "<" + mk(n, 'X') + " a=\"1\"/><" + mk(n, 'Y') + "/>";
        }
        big += "<" + mk(24, 'Z') + ">t</" + mk(24, 'Z') + ">";
    }
    big += "</r>";
    ASSERT_GT(big.size(), 64u * 1024u);
    LeptrisIndex* single = parse_ok(big);
    ASSERT_NE(single, nullptr);
    size_t bn = 0;
    leptris_index_names(single, &bn);
    EXPECT_EQ(bn, 1u + 2u * 16u + 1u);
    const unsigned threads[] = {2, 4, 8};
    for (unsigned nt : threads) {
        LeptrisIndex* par = nullptr;
        ASSERT_EQ(leptris_index_parse_parallel(big.data(), big.size(), 0, nt,
                                               &par),
                  LEPTRIS_OK)
            << "threads=" << nt;
        ASSERT_NE(par, nullptr);
        EXPECT_NO_FATAL_FAILURE(expect_same_index(single, par))
            << "threads=" << nt;
        leptris_index_free(par);
    }
    leptris_index_free(single);
}

/* ------------------------------------------------------------------ */
/* Phase 10: fragment parallel parse (arbitrary token-boundary chunks, */
/* inherited-stack reconciliation, single-thread fallback)             */
/* ------------------------------------------------------------------ */

/* Compare single-thread and parallel (2/3/4/8 threads, copy + borrow)
 * on a document that exercises non-root-depth chunk boundaries. */
static void expect_parallel_tables_same(const std::string& xml,
                                        const char* what) {
    LeptrisIndex* base = parse_ok(xml);
    ASSERT_NE(base, nullptr) << what;
    const unsigned threads[] = {2, 3, 4, 8};
    for (unsigned nt : threads) {
        LeptrisIndex* par = nullptr;
        ASSERT_EQ(leptris_index_parse_parallel(xml.data(), xml.size(), 0, nt,
                                               &par),
                  LEPTRIS_OK)
            << what << " threads=" << nt;
        ASSERT_NE(par, nullptr) << what;
        EXPECT_NO_FATAL_FAILURE(expect_same_index(base, par))
            << what << " threads=" << nt;
        leptris_index_free(par);
    }
    LeptrisIndex* bor = nullptr;
    ASSERT_EQ(leptris_index_parse_parallel(xml.data(), xml.size(),
                                           LEPTRIS_INDEX_BORROW_INPUT, 4,
                                           &bor),
              LEPTRIS_OK)
        << what;
    ASSERT_NE(bor, nullptr) << what;
    EXPECT_EQ(leptris_index_buffer(bor), xml.data()) << what;
    EXPECT_NO_FATAL_FAILURE(expect_same_index(base, bor)) << what;
    leptris_index_free(bor);
    leptris_index_free(base);
}

TEST(StructuralIndex, ParallelFragmentArbitraryBoundaries) {
    /* (a) Deep chain + a long text run full of raw '>' near every split
     * target: the boundary search must reject the text '>' bytes (not a
     * markup-token end), snap to close tags at depth > 1, and the next
     * chunk must pop many inherited elements (multi-pop / cross-chunk
     * close matching) before the epilog. */
    {
        std::string d = "<r>";
        const int depth = 40;
        for (int i = 0; i < depth; i++)
            d += "<n" + std::to_string(i) + ">";
        d += "text > > > ";
        while (d.size() < 140u * 1024u) d += "a > b > c > ";
        for (int i = depth - 1; i >= 0; i--)
            d += "</n" + std::to_string(i) + ">";
        d += "</r>\n<!-- epilog > -->\n";
        ASSERT_GT(d.size(), 64u * 1024u);
        expect_parallel_tables_same(d, "deep + text-gt");
    }

    /* (b) '>' inside quoted attribute values, comments, PIs and CDATA
     * with look-alike markup; UTF-8 names and values. */
    {
        std::string d =
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
            "<!-- prolog <fake> > -->\n<root>\n";
        for (int i = 0; i < 480; i++) {
            const std::string n = "n" + std::to_string(i % 5);
            d += "  <item id=\"" + std::to_string(i) +
                 "\" a=\"1>2\" b='3>4'>alpha > beta &amp; "
                 "\xC3\xA9l\xC3\xA9ment";
            d += "<![CDATA[not > a tag]]><!-- c > d --><?pi a > b?>";
            d += "<" + n + " k=\"v>w\">\xE2\x82\xAC</" + n + ">";
            d += "<\xC3\xA9l\xC3\xA9ment/>";
            d += "</item>\n";
        }
        d += "</root>\n<!-- epilog > -->\n";
        ASSERT_GT(d.size(), 64u * 1024u);
        expect_parallel_tables_same(d, "quotes/comments/cdata/utf8");
    }

    /* (c) Large prolog comment + DOCTYPE, big root, large epilog comment
     * run: splits land in the prolog and the epilog (H == 0 chunks whose
     * document-level text must be dropped and whose misc owners must be
     * NONE). */
    {
        std::string prolog = "<!-- " + std::string(30u * 1024u, 'p') + " -->\n";
        std::string epilog;
        for (int i = 0; i < 40; i++)
            epilog += "<!-- " + std::string(900, 'e') + " " +
                      std::to_string(i) + " -->\n";
        std::string d = "<?xml version=\"1.0\"?>\n" + prolog;
        d += "<!DOCTYPE root [<!ENTITY e \"v\">]>\n<root>\n";
        for (int i = 0; i < 300; i++)
            d += "  <item k=\"v\"><![CDATA[raw " + std::to_string(i) +
                 "]]>t</item>\n";
        d += "</root>\n" + epilog;
        ASSERT_GT(d.size(), 64u * 1024u);
        expect_parallel_tables_same(d, "prolog/doctype/epilog");
    }

    /* (d) Self-closed root with a huge epilog (only comments/whitespace):
     * every chunk after the root has H == 0. */
    {
        std::string d = "<r/>\n";
        for (int i = 0; i < 1200; i++)
            d += "<!-- e" + std::to_string(i) + " " +
                 std::string(48, ' ') + " -->\n";
        ASSERT_GT(d.size(), 64u * 1024u);
        expect_parallel_tables_same(d, "self-closed root + epilog");
    }

    /* (e) BOM + UTF-8 declaration + long attribute-heavy body. */
    {
        std::string d = "\xEF\xBB\xBF<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
        d += "<\xD0\xB4\xD0\xB0>";
        for (int i = 0; i < 900; i++) {
            d += "<\xD1\x8D\xD0\xBB k=\"\xD0\xB7\xD0\xBD\xE2\x84\x96" +
                 std::to_string(i) + "\" m=\"a>b\">" +
                 std::string(48, 'x') + "</\xD1\x8D\xD0\xBB>";
        }
        d += "</\xD0\xB4\xD0\xB0>";
        ASSERT_GT(d.size(), 64u * 1024u);
        expect_parallel_tables_same(d, "bom+utf8");
    }
}

TEST(StructuralIndex, ParallelFragmentMalformedRejected) {
    struct Case {
        const char* what;
        std::string xml;
    };
    Case cases[] = {
        /* boundary after the comment leaves <a> open for the next chunk,
         * whose first token is the mismatched </b> (cross-chunk pop). */
        {"cross-chunk close mismatch",
         "<r><a>" + std::string(70u * 1024u, 'x') + "<!--c--></b></r>"},
        /* unclosed chain at EOF (pending opens never popped). */
        {"unclosed element",
         "<r><a>" + std::string(70u * 1024u, 'x') + "<!--c-->"},
        /* extra close tag with an empty global stack. */
        {"extra close tag",
         "<r/>" + std::string(70u * 1024u, ' ') + "</r>"},
        /* second document element after a self-closed root. */
        {"second root",
         "<r/>" + std::string(70u * 1024u, ' ') + "<s/>"},
        /* non-whitespace character data at document level after root. */
        {"doc-level text",
         "<r/>" + std::string(70u * 1024u, ' ') + "x><!--c-->"},
        /* CDATA at document level after root. */
        {"doc-level cdata",
         "<r/>" + std::string(70u * 1024u, ' ') + "<![CDATA[x]]>"},
        /* DOCTYPE nested inside an element. */
        {"nested doctype",
         "<r><a/>" + std::string(70u * 1024u, ' ') +
             "<!DOCTYPE x></r>"},
    };
    for (const Case& c : cases) {
        ASSERT_GT(c.xml.size(), 64u * 1024u) << c.what;
        LeptrisIndex* single = nullptr;
        EXPECT_EQ(leptris_index_parse(c.xml.data(), c.xml.size(), 0, &single),
                  LEPTRIS_ERROR_PARSE)
            << c.what;
        EXPECT_EQ(single, nullptr) << c.what;
        for (unsigned nt : {2u, 4u, 8u}) {
            LeptrisIndex* par = reinterpret_cast<LeptrisIndex*>(1);
            EXPECT_EQ(leptris_index_parse_parallel(c.xml.data(), c.xml.size(),
                                                   0, nt, &par),
                      LEPTRIS_ERROR_PARSE)
                << c.what << " threads=" << nt;
            EXPECT_EQ(par, nullptr) << c.what << " threads=" << nt;
        }
    }
}

/* A valid CDATA section whose content contains a look-alike tag can make
 * the boundary search accept a split inside the CDATA; that chunk scan
 * fails and the parallel entry point must fall back to the exact
 * single-thread parse (identical tables, no error). */
/* Phase 11: > 4 GiB segmented index. Inputs above the old 32-bit offset
 * ceiling (0xFFFFFF00) are now parsed into canonical segments; the
 * tests build huge sparse files (holes read as zero bytes inside a
 * comment, so a multi-GB document costs almost no disk) and verify the
 * boundary, absolute 64-bit offsets, query/string/eval behavior,
 * single-vs-parallel table identity and cross-segment error handling. */
#ifndef _WIN32
struct SparseFile {
    int fd = -1;
    char* data = nullptr;
    size_t len = 0;
    ~SparseFile() {
        if (data) munmap(data, len);
        if (fd >= 0) close(fd);
    }
    bool build(const std::vector<std::pair<size_t, std::string>>& puts,
               size_t total) {
        const char* tmp = getenv("TMPDIR");
        if (!tmp || !*tmp) tmp = "/tmp";
        std::string path = std::string(tmp) + "/leptris-index-sparse-XXXXXX";
        std::vector<char> tmpl(path.begin(), path.end());
        tmpl.push_back('\0');
        fd = mkstemp(tmpl.data());
        if (fd < 0) return false;
        unlink(tmpl.data());
        if (ftruncate(fd, (off_t)total) != 0) return false;
        for (const auto& w : puts) {
            ssize_t n = pwrite(fd, w.second.data(), w.second.size(),
                               (off_t)w.first);
            if (n != (ssize_t)w.second.size()) return false;
        }
        void* m = mmap(nullptr, total, PROT_READ | PROT_WRITE, MAP_PRIVATE,
                       fd, 0);
        if (m == MAP_FAILED) return false;
        data = (char*)m;
        len = total;
        return true;
    }
};

static std::string off_view(const LeptrisIndex* ix, uint64_t off,
                            uint64_t len) {
    return std::string(leptris_index_buffer(ix) + off, (size_t)len);
}

/* Compare every absolute-offset accessor between two segmented indexes. */
static void expect_same_segmented(const LeptrisIndex* a,
                                  const LeptrisIndex* b) {
    ASSERT_EQ(leptris_index_segment_count(a), leptris_index_segment_count(b));
    const size_t ns = leptris_index_segment_count(a);
    for (size_t s = 0; s < ns; s++) {
        ASSERT_EQ(leptris_index_segment_base(a, s),
                  leptris_index_segment_base(b, s))
            << "segment " << s;
    }
    const size_t nt = leptris_index_tag_count(a);
    for (size_t i = 0; i < nt; i++) {
        ASSERT_EQ(leptris_index_tag_open_offset(a, (uint32_t)i),
                  leptris_index_tag_open_offset(b, (uint32_t)i))
            << "tag " << i;
        ASSERT_EQ(leptris_index_tag_end_offset(a, (uint32_t)i),
                  leptris_index_tag_end_offset(b, (uint32_t)i))
            << "tag " << i;
    }
    size_t na = 0, nb = 0;
    leptris_index_attrs(a, &na);
    leptris_index_attrs(b, &nb);
    ASSERT_EQ(na, nb);
    for (size_t i = 0; i < na; i++) {
        ASSERT_EQ(leptris_index_attr_name_offset(a, i),
                  leptris_index_attr_name_offset(b, i))
            << "attr " << i;
        ASSERT_EQ(leptris_index_attr_value_offset(a, i),
                  leptris_index_attr_value_offset(b, i))
            << "attr " << i;
    }
    leptris_index_texts(a, &na);
    leptris_index_texts(b, &nb);
    ASSERT_EQ(na, nb);
    for (size_t i = 0; i < na; i++) {
        ASSERT_EQ(leptris_index_text_offset(a, i),
                  leptris_index_text_offset(b, i))
            << "text " << i;
    }
    leptris_index_miscs(a, &na);
    leptris_index_miscs(b, &nb);
    ASSERT_EQ(na, nb);
    for (size_t i = 0; i < na; i++) {
        ASSERT_EQ(leptris_index_misc_offset(a, i),
                  leptris_index_misc_offset(b, i))
            << "misc " << i;
    }
    leptris_index_names(a, &na);
    leptris_index_names(b, &nb);
    ASSERT_EQ(na, nb);
    for (size_t i = 0; i < na; i++) {
        ASSERT_EQ(leptris_index_name_offset(a, (uint32_t)i),
                  leptris_index_name_offset(b, (uint32_t)i))
            << "name " << i;
    }
}
#endif /* !_WIN32 */

TEST(StructuralIndex, SizeCeilingBeyondMaxRejected) {
    /* Inputs above the segmented maximum (255 segments) are still
     * rejected up front without reading the buffer; sizes at/above the
     * old 4 GiB - 256 ceiling are now supported by the segmented layout
     * (covered by the sparse-file tests below). */
    if (sizeof(size_t) < 8) GTEST_SKIP() << "needs 64-bit size_t";
    const size_t over = (size_t)0xFFFFFF00u * 255u + 1u;
    const char dummy = '\0';
    LeptrisIndex* ix = reinterpret_cast<LeptrisIndex*>(1);
    EXPECT_EQ(leptris_index_parse(&dummy, over, 0, &ix),
              LEPTRIS_ERROR_NOT_SUPPORTED);
    EXPECT_EQ(ix, nullptr);
    ix = reinterpret_cast<LeptrisIndex*>(1);
    EXPECT_EQ(leptris_index_parse_parallel(&dummy, over, 0, 4, &ix),
              LEPTRIS_ERROR_NOT_SUPPORTED);
    EXPECT_EQ(ix, nullptr);
    ix = reinterpret_cast<LeptrisIndex*>(1);
    EXPECT_EQ(leptris_index_parse_parallel(&dummy, over,
                                           LEPTRIS_INDEX_BORROW_INPUT, 4, &ix),
              LEPTRIS_ERROR_NOT_SUPPORTED);
    EXPECT_EQ(ix, nullptr);
}

#if !defined(_WIN32)
TEST(StructuralIndex, SegmentedSparseBoundary) {
    if (sizeof(size_t) < 8) GTEST_SKIP() << "needs 64-bit size_t";
    /* Exactly one byte above the historical 4 GiB - 256 ceiling:
     * 4,294,967,041 bytes. The hole is zero bytes inside two comments
     * (each span fits a uint32 length); elements sit before, between and
     * after the segment boundaries. */
    const size_t LIMIT = (size_t)0xFFFFFF01u;   /* 4,294,967,041 */
    const std::string prolog = "<?xml version=\"1.0\"?>\n<!DOCTYPE r>\n";
    const std::string head = prolog + "<r><a0 id=\"0\">pre</a0><!--";
    const std::string mid = "--><b0 k=\"1\">mid</b0><!--";
    const std::string tail = "--><a1 k=\"v\">post</a1><!--z--></r>";
    const size_t posA = 2000000000u;
    const size_t posB = LIMIT - tail.size();
    ASSERT_GT(posB, posA + mid.size());
    SparseFile sf;
    ASSERT_TRUE(sf.build({{0, head}, {posA, mid}, {posB, tail}}, LIMIT))
        << "cannot create sparse file";
    const char* buf = sf.data;
    const size_t root_open = prolog.size();

    LeptrisIndex* ix = nullptr;
    ASSERT_EQ(leptris_index_parse(buf, LIMIT, LEPTRIS_INDEX_BORROW_INPUT, &ix),
              LEPTRIS_OK);
    ASSERT_NE(ix, nullptr);
    EXPECT_TRUE(leptris_index_is_segmented(ix));
    EXPECT_EQ(leptris_index_tag_open_offset(ix, 0), (uint64_t)root_open);
    EXPECT_EQ(leptris_index_tag_end_offset(ix, 0), (uint64_t)LIMIT);
    const size_t nsegs = leptris_index_segment_count(ix);
    ASSERT_GE(nsegs, 2u);
    ASSERT_LE(nsegs, 255u);
    EXPECT_EQ(leptris_index_segment_base(ix, 0), 0u);
    EXPECT_EQ(leptris_index_segment_base(ix, nsegs), 0u); /* invalid */
    EXPECT_EQ(leptris_index_segment_base(ix, nsegs - 1),
              (uint64_t)(posB + 3));

    /* Table counts and absolute offsets. */
    EXPECT_EQ(leptris_index_tag_count(ix), 4u);
    size_t na = 0, nt = 0, nm = 0, nn = 0;
    leptris_index_attrs(ix, &na);
    leptris_index_texts(ix, &nt);
    leptris_index_miscs(ix, &nm);
    leptris_index_names(ix, &nn);
    EXPECT_EQ(na, 3u);
    EXPECT_EQ(nt, 3u);
    EXPECT_EQ(nm, 5u);   /* XML decl, DOCTYPE, comments A, B, z */
    EXPECT_EQ(nn, 4u);

    const uint64_t b0_open = (uint64_t)posA + 3;
    const uint64_t a1_open = (uint64_t)posB + 3;
    const uint64_t z_off = (uint64_t)(posB + tail.find('z'));
    EXPECT_EQ(leptris_index_tag_open_offset(ix, 1),
              (uint64_t)(root_open + 3));
    EXPECT_EQ(leptris_index_tag_open_offset(ix, 2), b0_open);
    /* Every segment-relative raw open_off resolves through its segment
     * base to the same bytes the accessor reports. */
    const LeptrisIndexTag* tags = leptris_index_tags(ix);
    for (uint32_t i = 0; i < 4; i++) {
        uint64_t o = leptris_index_tag_open_offset(ix, i);
        uint64_t e = leptris_index_tag_end_offset(ix, i);
        EXPECT_EQ(buf[o], '<') << "tag " << i;
        EXPECT_GT(e, o);
    }
    /* b0 opens exactly at segment 1's base: its raw local offset is 0,
     * while the accessor returns the absolute offset. */
    EXPECT_EQ(tags[2].open_off, 0u);
    EXPECT_EQ((uint64_t)tags[3].open_off +
                  leptris_index_segment_base(ix, nsegs - 1),
              leptris_index_tag_open_offset(ix, 3));
    EXPECT_EQ(off_view(ix, leptris_index_tag_open_offset(ix, 1), 3), "<a0");
    EXPECT_EQ(off_view(ix, leptris_index_tag_open_offset(ix, 2), 3), "<b0");
    EXPECT_EQ(off_view(ix, leptris_index_tag_open_offset(ix, 3), 3), "<a1");
    EXPECT_EQ(off_view(ix, leptris_index_tag_end_offset(ix, 1) - 5, 5),
              "</a0>");
    EXPECT_EQ(off_view(ix, a1_open, 10), "<a1 k=\"v\">");
    EXPECT_EQ(b0_open, (uint64_t)posA + 3);

    const LeptrisIndexAttr* as = leptris_index_attrs(ix, nullptr);
    for (size_t i = 0; i < na; i++) {
        EXPECT_EQ(off_view(ix, leptris_index_attr_name_offset(ix, i),
                           as[i].name_len),
                  i == 0 ? "id" : "k")
            << "attr " << i;
        EXPECT_EQ(off_view(ix, leptris_index_attr_value_offset(ix, i),
                           as[i].value_len),
                  i == 0 ? "0" : (i == 1 ? "1" : "v"))
            << "attr " << i;
    }
    const LeptrisIndexText* ts = leptris_index_texts(ix, nullptr);
    for (size_t i = 0; i < nt; i++) {
        EXPECT_EQ(off_view(ix, leptris_index_text_offset(ix, i), ts[i].len),
                  i == 0 ? "pre" : (i == 1 ? "mid" : "post"))
            << "text " << i;
    }
    {
        const LeptrisIndexMisc* ms = leptris_index_miscs(ix, nullptr);
        EXPECT_EQ(ms[0].kind, LEPTRIS_INDEX_MISC_XML_DECL);
        EXPECT_EQ(ms[1].kind, LEPTRIS_INDEX_MISC_DOCTYPE);
        EXPECT_EQ(leptris_index_misc_offset(ix, 0), 2u);
        EXPECT_EQ(leptris_index_misc_offset(ix, 1),
                  (uint64_t)prolog.find("<!DOCTYPE"));
        EXPECT_EQ(ms[1].len, std::string("<!DOCTYPE r>").size());
        EXPECT_EQ(ms[2].kind, LEPTRIS_INDEX_MISC_COMMENT);
        EXPECT_EQ(leptris_index_misc_offset(ix, 2), (uint64_t)head.size());
        EXPECT_EQ(ms[2].len, posA - head.size());
        EXPECT_EQ(leptris_index_misc_offset(ix, 3),
                  (uint64_t)(posA + mid.size()));
        EXPECT_EQ(leptris_index_misc_offset(ix, 4), z_off);
    }
    for (size_t i = 0; i < nn; i++) {
        size_t nl = 0;
        const char* np = leptris_index_name_str(ix, (uint32_t)i, &nl);
        EXPECT_EQ((const char*)(buf + leptris_index_name_offset(ix,
                                                                (uint32_t)i)),
                  np)
            << "name " << i;
    }

    /* Derived relations and query paths over the segmented tables. */
    EXPECT_EQ(leptris_index_root(ix), 0u);
    EXPECT_EQ(leptris_index_depth(ix, 3), 1u);
    EXPECT_EQ(leptris_index_next_sibling(ix, 1), 2u);
    EXPECT_EQ(leptris_index_next_sibling(ix, 2), 3u);
    EXPECT_EQ(leptris_index_next_sibling(ix, 3), LEPTRIS_INDEX_NONE);
    size_t sl = 0;
    char* sv = leptris_index_string_value(ix, 0, &sl);
    ASSERT_NE(sv, nullptr);
    EXPECT_EQ(strv(sv), "premidpost");
    leptris_free_string(sv);
    sv = leptris_index_string_value(ix, 3, &sl);
    ASSERT_NE(sv, nullptr);
    EXPECT_EQ(strv(sv), "post");
    leptris_free_string(sv);
    LeptrisIndexValue v;
    std::memset(&v, 0, sizeof v);
    ASSERT_EQ(leptris_index_eval(ix, "count(//a1)", nullptr, 0, &v),
              LEPTRIS_OK);
    EXPECT_DOUBLE_EQ(v.number, 1.0);
    std::memset(&v, 0, sizeof v);
    ASSERT_EQ(leptris_index_eval(ix, "string(//a1)", nullptr, 0, &v),
              LEPTRIS_OK);
    ASSERT_NE(v.string, nullptr);
    EXPECT_EQ(strv(v.string), "post");
    leptris_free_string(v.string);
    uint32_t found[4] = {0, 0, 0, 0};
    std::memset(&v, 0, sizeof v);
    ASSERT_EQ(leptris_index_eval(ix, "//a1", found, 4, &v), LEPTRIS_OK);
    EXPECT_EQ(v.count, 1u);
    EXPECT_EQ(found[0], 3u);
    EXPECT_EQ(leptris_index_name_id(ix, "b0"), 2u);

    /* Parallel parses produce byte-identical tables and offsets. */
    const unsigned threads[] = {2, 4};
    for (unsigned nth : threads) {
        LeptrisIndex* par = nullptr;
        ASSERT_EQ(leptris_index_parse_parallel(buf, LIMIT,
                                               LEPTRIS_INDEX_BORROW_INPUT,
                                               nth, &par),
                  LEPTRIS_OK)
            << "threads=" << nth;
        ASSERT_NE(par, nullptr);
        EXPECT_NO_FATAL_FAILURE(expect_same_index(ix, par))
            << "threads=" << nth;
        EXPECT_NO_FATAL_FAILURE(expect_same_segmented(ix, par))
            << "threads=" << nth;
        LeptrisIndexValue pv;
        std::memset(&pv, 0, sizeof pv);
        ASSERT_EQ(leptris_index_eval(par, "count(//a1)", nullptr, 0, &pv),
                  LEPTRIS_OK);
        EXPECT_DOUBLE_EQ(pv.number, 1.0);
        leptris_index_free(par);
    }

    /* Streaming scalar pushdown accepts the length too. */
    LeptrisIndexValue svv;
    std::memset(&svv, 0, sizeof svv);
    ASSERT_EQ(leptris_index_stream_eval(buf, LIMIT, "count(//a1)", &svv),
              LEPTRIS_OK);
    EXPECT_EQ(svv.type, LEPTRIS_INDEX_VALUE_NUMBER);
    EXPECT_DOUBLE_EQ(svv.number, 1.0);

    leptris_index_free(ix);
}

TEST(StructuralIndex, SegmentedSparseFiveGBWideOffsets) {
    if (sizeof(size_t) < 8) GTEST_SKIP() << "needs 64-bit size_t";
    /* 5.1 GB sparse document: tags, attributes, texts, miscs and an
     * interned name first occur above the 4 GiB (2^32) boundary; the
     * root spans all segments. Verifies 64-bit absolute offsets through
     * the *offset accessors, derived relations, query/string paths,
     * parallel identity and stream_eval over > 4 GiB. */
    const size_t TOTAL = 5100000000u;   /* 5.1 GB decimal */
    const std::string head = "<r><a0 id=\"0\">pre</a0><!--";
    const std::string mid = "--><b0 k=\"1\">mid</b0><!--";
    const std::string tail =
        "--><a1 k=\"v\">post<![CDATA[cd]]></a1><?pi d?><!--z--></r>";
    const size_t posA = 2500000000u;
    const size_t posB = TOTAL - tail.size();
    ASSERT_GT(posB, (size_t)0x100000000ULL);
    SparseFile sf;
    ASSERT_TRUE(sf.build({{0, head}, {posA, mid}, {posB, tail}}, TOTAL))
        << "cannot create sparse file";
    const char* buf = sf.data;

    LeptrisIndex* ix = nullptr;
    ASSERT_EQ(leptris_index_parse(buf, TOTAL, LEPTRIS_INDEX_BORROW_INPUT, &ix),
              LEPTRIS_OK);
    ASSERT_NE(ix, nullptr);
    EXPECT_TRUE(leptris_index_is_segmented(ix));
    EXPECT_GE(leptris_index_segment_count(ix), 2u);
    const uint64_t over4g = (uint64_t)0x100000000ULL;

    const uint64_t a1_open = (uint64_t)posB + 3;
    const uint64_t a1_text_off = a1_open + 10;     /* post */
    const uint64_t a1_cdata_off = a1_open + 10 + 4 + 9;  /* cd */
    const uint64_t a1_end = a1_open + 10 + 4 + 14 + 5;
    const uint64_t pi_off = posB + tail.find("<?pi") + 2;
    ASSERT_GT(a1_open, over4g);
    EXPECT_EQ(leptris_index_tag_open_offset(ix, 3), a1_open);
    EXPECT_EQ(leptris_index_tag_end_offset(ix, 3), a1_end);
    EXPECT_EQ(leptris_index_tag_open_offset(ix, 0), 0u);
    EXPECT_EQ(leptris_index_tag_end_offset(ix, 0), (uint64_t)TOTAL);
    EXPECT_EQ(off_view(ix, a1_open, 10), "<a1 k=\"v\">");
    EXPECT_EQ(leptris_index_depth(ix, 3), 1u);
    EXPECT_EQ(leptris_index_next_sibling(ix, 2), 3u);

    size_t na = 0;
    const LeptrisIndexAttr* as = leptris_index_attrs(ix, &na);
    ASSERT_EQ(na, 3u);
    EXPECT_GT(leptris_index_attr_name_offset(ix, 2), over4g);
    EXPECT_GT(leptris_index_attr_value_offset(ix, 2), over4g);
    EXPECT_EQ(off_view(ix, leptris_index_attr_name_offset(ix, 2),
                       as[2].name_len), "k");
    EXPECT_EQ(off_view(ix, leptris_index_attr_value_offset(ix, 2),
                       as[2].value_len), "v");

    size_t nt = 0;
    const LeptrisIndexText* ts = leptris_index_texts(ix, &nt);
    ASSERT_EQ(nt, 4u);
    EXPECT_EQ(leptris_index_text_offset(ix, 2), a1_text_off);
    EXPECT_EQ(leptris_index_text_offset(ix, 3), a1_cdata_off);
    EXPECT_GT(leptris_index_text_offset(ix, 2), over4g);
    EXPECT_EQ(ts[2].kind, LEPTRIS_INDEX_TEXT_CHARACTER);
    EXPECT_EQ(ts[3].kind, LEPTRIS_INDEX_TEXT_CDATA);
    EXPECT_EQ(off_view(ix, leptris_index_text_offset(ix, 2), ts[2].len),
              "post");
    EXPECT_EQ(off_view(ix, leptris_index_text_offset(ix, 3), ts[3].len),
              "cd");

    size_t nm = 0;
    const LeptrisIndexMisc* ms = leptris_index_miscs(ix, &nm);
    ASSERT_EQ(nm, 4u);
    EXPECT_EQ(ms[2].kind, LEPTRIS_INDEX_MISC_PI);
    EXPECT_GT(leptris_index_misc_offset(ix, 2), over4g);
    EXPECT_EQ(leptris_index_misc_offset(ix, 2), pi_off);
    EXPECT_EQ(off_view(ix, pi_off, ms[2].len), "pi d");
    EXPECT_EQ(leptris_index_misc_offset(ix, 3),
              (uint64_t)(posB + tail.find('z')));
    EXPECT_EQ(ms[3].len, 1u);

    /* Name a1 is first interned above 4 GiB. */
    uint32_t a1_id = leptris_index_name_id(ix, "a1");
    ASSERT_NE(a1_id, LEPTRIS_INDEX_NONE);
    EXPECT_GT(leptris_index_name_offset(ix, a1_id), over4g);
    size_t nl = 0;
    const char* np = leptris_index_name_str(ix, a1_id, &nl);
    ASSERT_NE(np, nullptr);
    EXPECT_EQ(std::string(np, nl), "a1");
    EXPECT_EQ(np, buf + leptris_index_name_offset(ix, a1_id));

    size_t sl = 0;
    char* sv = leptris_index_string_value(ix, 0, &sl);
    ASSERT_NE(sv, nullptr);
    EXPECT_EQ(strv(sv), "premidpostcd");
    leptris_free_string(sv);
    sv = leptris_index_string_value(ix, 3, &sl);
    ASSERT_NE(sv, nullptr);
    EXPECT_EQ(strv(sv), "postcd");
    leptris_free_string(sv);
    LeptrisIndexValue v;
    std::memset(&v, 0, sizeof v);
    ASSERT_EQ(leptris_index_eval(ix, "count(//a1)", nullptr, 0, &v),
              LEPTRIS_OK);
    EXPECT_DOUBLE_EQ(v.number, 1.0);
    std::memset(&v, 0, sizeof v);
    ASSERT_EQ(leptris_index_eval(ix, "count(//*)", nullptr, 0, &v),
              LEPTRIS_OK);
    EXPECT_DOUBLE_EQ(v.number, 4.0);
    std::memset(&v, 0, sizeof v);
    ASSERT_EQ(leptris_index_eval(ix, "contains(string(//a1), 'ost')",
                                 nullptr, 0, &v),
              LEPTRIS_OK);
    EXPECT_NE(v.boolean, 0);

    /* Single vs 4-thread parallel: identical tables, segments, offsets. */
    LeptrisIndex* par = nullptr;
    ASSERT_EQ(leptris_index_parse_parallel(buf, TOTAL,
                                           LEPTRIS_INDEX_BORROW_INPUT, 4,
                                           &par),
              LEPTRIS_OK);
    ASSERT_NE(par, nullptr);
    EXPECT_NO_FATAL_FAILURE(expect_same_index(ix, par));
    EXPECT_NO_FATAL_FAILURE(expect_same_segmented(ix, par));
    leptris_index_free(par);
    par = nullptr;

    /* Streaming count and string collection over > 4 GiB. */
    LeptrisIndexValue svv;
    std::memset(&svv, 0, sizeof svv);
    ASSERT_EQ(leptris_index_stream_eval(buf, TOTAL, "count(//a1)", &svv),
              LEPTRIS_OK);
    EXPECT_DOUBLE_EQ(svv.number, 1.0);
    std::memset(&svv, 0, sizeof svv);
    ASSERT_EQ(leptris_index_stream_eval(buf, TOTAL, "string(//a1)", &svv),
              LEPTRIS_OK);
    ASSERT_NE(svv.string, nullptr);
    EXPECT_EQ(strv(svv.string), "postcd");
    leptris_free_string(svv.string);

    /* A private COW patch of the closing root tag name makes the
     * cross-segment inherited close mismatch a parse error (no fallback
     * to a 32-bit scanner is possible at this size). */
    sf.data[TOTAL - 2] = 'q';   /* </r> -> </q> */
    LeptrisStatus bad = leptris_index_parse(buf, TOTAL,
                                            LEPTRIS_INDEX_BORROW_INPUT, &par);
    EXPECT_EQ(bad, LEPTRIS_ERROR_PARSE);
    EXPECT_EQ(par, nullptr);

    leptris_index_free(ix);
}
TEST(StructuralIndex, SegmentedSparseAmbiguousBoundaryFallsBack) {
    if (sizeof(size_t) < 8) GTEST_SKIP() << "needs 64-bit size_t";
    /* A look-alike <x> placed inside the comment right at the segment
     * target: the fast backward-heuristic boundary search accepts the
     * end of <x> as a segment cut, which leaves the comment unterminated
     * in segment 0. The segmented path must detect the scan failure and
     * retry with the verified token walk (which skips the whole comment)
     * so the valid document still parses identically, single- and
     * multi-threaded. */
    const size_t LIMIT = (size_t)0xFFFFFF01u;
    const std::string head = "<r><a0 id=\"0\">pre</a0><!--";
    const std::string mid = "--><b0 k=\"1\">mid</b0><!--";
    const std::string tail = "--><a1 k=\"v\">post</a1><!--z--></r>";
    const size_t target = 256u * 1024u * 1024u;   /* first segment target */
    const size_t posA = 2000000000u;
    const size_t posB = LIMIT - tail.size();
    SparseFile sf;
    ASSERT_TRUE(sf.build({{0, head},
                          {target - 1, "<x>"},
                          {posA, mid},
                          {posB, tail}},
                         LIMIT))
        << "cannot create sparse file";
    const char* buf = sf.data;

    LeptrisIndex* ix = nullptr;
    ASSERT_EQ(leptris_index_parse(buf, LIMIT, LEPTRIS_INDEX_BORROW_INPUT, &ix),
              LEPTRIS_OK);
    ASSERT_NE(ix, nullptr);
    EXPECT_TRUE(leptris_index_is_segmented(ix));
    EXPECT_EQ(leptris_index_tag_count(ix), 4u);
    EXPECT_EQ(off_view(ix, leptris_index_tag_open_offset(ix, 3), 3), "<a1");
    size_t sl = 0;
    char* sv = leptris_index_string_value(ix, 0, &sl);
    ASSERT_NE(sv, nullptr);
    EXPECT_EQ(strv(sv), "premidpost");
    leptris_free_string(sv);
    LeptrisIndexValue v;
    std::memset(&v, 0, sizeof v);
    ASSERT_EQ(leptris_index_eval(ix, "count(//b0)", nullptr, 0, &v),
              LEPTRIS_OK);
    EXPECT_DOUBLE_EQ(v.number, 1.0);

    LeptrisIndex* par = nullptr;
    ASSERT_EQ(leptris_index_parse_parallel(buf, LIMIT,
                                           LEPTRIS_INDEX_BORROW_INPUT, 2,
                                           &par),
              LEPTRIS_OK);
    ASSERT_NE(par, nullptr);
    EXPECT_NO_FATAL_FAILURE(expect_same_index(ix, par));
    EXPECT_NO_FATAL_FAILURE(expect_same_segmented(ix, par));
    EXPECT_EQ(leptris_index_misc_offset(par, 0),
              (uint64_t)head.size());
    leptris_index_free(par);
    leptris_index_free(ix);
}

/* Phase 12: a > 1 GiB input whose part tables exceed the big-allocation
 * threshold and the 4 MiB source-release batch (mmap-backed part
 * tables, chunked prefix release during the parallel merge, per-table
 * frees). The sparse file holds 300k tags/attrs/text runs in segment 0
 * (tables 4.8-7.2 MB, above 4 MB) followed by a multi-GB comment hole;
 * single-thread and parallel tables must be byte-identical. */
TEST(StructuralIndex, SegmentedSparseBigPartTablesParallel) {
    if (sizeof(size_t) < 8) GTEST_SKIP() << "needs 64-bit size_t";
    const size_t LIMIT = (size_t)0xFFFFFF01u;
    const int nrec = 300000;
    std::string head;
    head.reserve(4u * 1024u * 1024u);
    head += "<?xml version=\"1.0\"?>\n<r>";
    for (int i = 0; i < nrec; i++) head += "<a k=\"v\"/>\n";
    head += "<!--";
    const std::string tail = "--></r>";
    const size_t posB = LIMIT - tail.size();
    ASSERT_GT(posB, head.size() + 16);
    SparseFile sf;
    ASSERT_TRUE(sf.build({{0, head}, {posB, tail}}, LIMIT))
        << "cannot create sparse file";
    const char* buf = sf.data;

    LeptrisIndex* ix = nullptr;
    ASSERT_EQ(leptris_index_parse(buf, LIMIT, LEPTRIS_INDEX_BORROW_INPUT, &ix),
              LEPTRIS_OK);
    ASSERT_NE(ix, nullptr);
    EXPECT_TRUE(leptris_index_is_segmented(ix));
    EXPECT_EQ(leptris_index_tag_count(ix), (size_t)nrec + 1u);
    size_t na = 0, nt = 0;
    leptris_index_attrs(ix, &na);
    leptris_index_texts(ix, &nt);
    EXPECT_EQ(na, (size_t)nrec);
    EXPECT_EQ(nt, (size_t)nrec);
    EXPECT_EQ(off_view(ix, leptris_index_tag_open_offset(ix, 0), 2), "<r");
    EXPECT_EQ(off_view(ix, leptris_index_tag_open_offset(ix,
                                                         (uint32_t)nrec), 2),
              "<a");

    for (unsigned threads : {2u, 4u}) {
        LeptrisIndex* par = nullptr;
        ASSERT_EQ(leptris_index_parse_parallel(buf, LIMIT,
                                               LEPTRIS_INDEX_BORROW_INPUT,
                                               threads, &par),
                  LEPTRIS_OK)
            << "threads=" << threads;
        ASSERT_NE(par, nullptr);
        EXPECT_NO_FATAL_FAILURE(expect_same_index(ix, par))
            << "threads=" << threads;
        EXPECT_NO_FATAL_FAILURE(expect_same_segmented(ix, par))
            << "threads=" << threads;
        leptris_index_free(par);
    }
    leptris_index_free(ix);
}
#else
TEST(StructuralIndex, SegmentedSparseBoundary) {
    GTEST_SKIP() << "sparse-file mmap tests are POSIX-only";
}
TEST(StructuralIndex, SegmentedSparseFiveGBWideOffsets) {
    GTEST_SKIP() << "sparse-file mmap tests are POSIX-only";
}
TEST(StructuralIndex, SegmentedSparseAmbiguousBoundaryFallsBack) {
    GTEST_SKIP() << "sparse-file mmap tests are POSIX-only";
}
TEST(StructuralIndex, SegmentedSparseBigPartTablesParallel) {
    GTEST_SKIP() << "sparse-file mmap tests are POSIX-only";
}
#endif

TEST(StructuralIndex, ParallelFragmentAmbiguousBoundaryFallsBack) {
    /* Position the first split target (len/4) exactly inside the
     * look-alike tag text of a CDATA section: the token-end search sees
     * "<x>" and accepts a boundary right after it, which leaves the
     * CDATA section unterminated in chunk 0. The chunk scan must fail
     * and the parallel entry point must fall back to the exact
     * single-thread parse (identical tables, LEPTRIS_OK). */
    const std::string head = "<r><![CDATA[";
    const size_t a_len = 24987;          /* '<' of "<x>" at offset 24999 */
    const size_t c_len = 74995;          /* pads total length to 100004 */
    std::string d = head + std::string(a_len, 'a') + "<x>" +
                    std::string(c_len, 'b') + "]]></r>";
    ASSERT_EQ(d.size(), 100004u);
    ASSERT_EQ(d.find("<x>"), 24999u);
    expect_parallel_tables_same(d, "cdata look-alike");
}

}  // namespace
