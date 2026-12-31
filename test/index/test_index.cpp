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
}
#include <cstring>
#include <string>
#include <vector>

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

}  // namespace
