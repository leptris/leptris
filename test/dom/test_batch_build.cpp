// test/dom/test_batch_build.cpp — leptris#2609 batch subtree/tree
// construction (dom/build.h): the flat preorder row table, the
// packed-blob twin and the whole-document builders.
//
// Oracle: the per-node public API (element_create / set_attribute /
// append_child / text_node_create / ...). Every batch build must
// serialize byte-identically to the equivalent per-node tree; the
// flat and packed faces must agree; invalid tables must be rejected
// atomically (parent untouched); the packed decoder must bounds-check
// every field.
#include <gtest/gtest.h>

#include <stdint.h>
#include <string.h>

#include <string>
#include <utility>
#include <vector>

#include "leptris.h"

namespace {

struct RowSpec {
    uint32_t kind = LEPTRIS_BUILD_ROW_ELEMENT;
    uint32_t depth = 0;
    bool has_name = false;
    std::string name;
    bool has_text = false;
    std::string text;
    std::vector<std::pair<std::string, std::string>> attrs;
};

RowSpec Elem(uint32_t depth, std::string name,
             std::vector<std::pair<std::string, std::string>> attrs = {}) {
    RowSpec r;
    r.kind = LEPTRIS_BUILD_ROW_ELEMENT;
    r.depth = depth;
    r.has_name = true;
    r.name = std::move(name);
    r.attrs = std::move(attrs);
    return r;
}

RowSpec Leaf(uint32_t kind, uint32_t depth, std::string text) {
    RowSpec r;
    r.kind = kind;
    r.depth = depth;
    r.has_text = true;
    r.text = std::move(text);
    return r;
}

RowSpec Text(uint32_t depth, std::string text) {
    return Leaf(LEPTRIS_BUILD_ROW_TEXT, depth, std::move(text));
}
RowSpec Cdata(uint32_t depth, std::string text) {
    return Leaf(LEPTRIS_BUILD_ROW_CDATA, depth, std::move(text));
}
RowSpec Comment(uint32_t depth, std::string text) {
    return Leaf(LEPTRIS_BUILD_ROW_COMMENT, depth, std::move(text));
}
RowSpec Pi(uint32_t depth, std::string target, std::string data) {
    RowSpec r;
    r.kind = LEPTRIS_BUILD_ROW_PI;
    r.depth = depth;
    r.has_name = true;
    r.name = std::move(target);
    r.has_text = true;
    r.text = std::move(data);
    return r;
}

struct BuiltRows {
    std::vector<LeptrisBuildRow> rows;
    std::vector<std::vector<LeptrisBuildAttr>> attrs;
};

BuiltRows ToRows(const std::vector<RowSpec>& specs) {
    BuiltRows out;
    out.rows.resize(specs.size());
    out.attrs.resize(specs.size());
    for (size_t i = 0; i < specs.size(); i++) {
        const RowSpec& s = specs[i];
        for (const auto& a : s.attrs)
            out.attrs[i].push_back(LeptrisBuildAttr{
                a.first.data(), a.first.size(), a.second.data(),
                a.second.size()});
        LeptrisBuildRow& r = out.rows[i];
        memset(&r, 0, sizeof r);
        r.kind = s.kind;
        r.depth = s.depth;
        if (s.has_name) {
            r.name = s.name.data();
            r.name_len = s.name.size();
        }
        if (s.has_text) {
            r.text = s.text.data();
            r.text_len = s.text.size();
        }
        if (!out.attrs[i].empty()) {
            r.attrs = out.attrs[i].data();
            r.attr_count = static_cast<uint32_t>(out.attrs[i].size());
        }
    }
    return out;
}

void PutU32(std::string& b, uint32_t v) {
    b.append(reinterpret_cast<const char*>(&v), sizeof v);
}

// Independent encoder of the build.h packed layout.
std::string Pack(const std::vector<RowSpec>& specs) {
    std::string b;
    for (const auto& s : specs) {
        uint32_t name_len = s.has_name ? (uint32_t)s.name.size() : 0;
        uint32_t text_len = s.has_text ? (uint32_t)s.text.size() : 0;
        PutU32(b, s.kind);
        PutU32(b, s.depth);
        PutU32(b, (uint32_t)s.attrs.size());
        PutU32(b, name_len);
        PutU32(b, text_len);
        PutU32(b, 0);
        if (name_len) {
            b.append(s.name);
            b.push_back('\0');
        }
        if (text_len) b.append(s.text);
        for (const auto& a : s.attrs) {
            PutU32(b, (uint32_t)a.first.size());
            PutU32(b, (uint32_t)a.second.size());
            if (!a.first.empty()) {
                b.append(a.first);
                b.push_back('\0');
            }
            if (!a.second.empty()) b.append(a.second);
        }
    }
    return b;
}

std::string SerDoc(LeptrisDocument d) {
    char* s = leptris_document_serialize(d, nullptr);
    std::string out = s ? s : "";
    leptris_free_string(s);
    return out;
}

std::string SerElem(LeptrisElement e) {
    char* s = leptris_element_serialize(e, nullptr);
    std::string out = s ? s : "";
    leptris_free_string(s);
    return out;
}

// The same rows built through the per-node public API (the oracle).
LeptrisDocument BuildPerNode(const std::vector<RowSpec>& specs) {
    LeptrisDocument doc = leptris_document_create();
    if (!doc) return nullptr;
    std::vector<LeptrisElement> stack;
    LeptrisElement root = nullptr;
    for (const auto& s : specs) {
        if (s.kind == LEPTRIS_BUILD_ROW_ELEMENT) {
            LeptrisElement e = leptris_element_create(doc, s.name.c_str());
            for (const auto& a : s.attrs)
                leptris_element_set_attribute(e, a.first.c_str(),
                                              a.second.c_str());
            if (s.depth == 0) {
                if (root == nullptr) {
                    leptris_document_set_root(doc, e);
                    root = e;
                } else {
                    leptris_element_append_child(root, e);
                }
            } else {
                leptris_element_append_child(stack[s.depth - 1], e);
            }
            if (stack.size() <= s.depth) stack.resize(s.depth + 1);
            stack[s.depth] = e;
        } else {
            LeptrisNodeRef n = nullptr;
            const char* t = s.has_text ? s.text.c_str() : "";
            switch (s.kind) {
            case LEPTRIS_BUILD_ROW_TEXT:
                n = leptris_text_node_create(doc, t);
                break;
            case LEPTRIS_BUILD_ROW_CDATA:
                n = leptris_cdata_node_create(doc, t);
                break;
            case LEPTRIS_BUILD_ROW_COMMENT:
                n = leptris_comment_node_create(doc, t);
                break;
            case LEPTRIS_BUILD_ROW_PI:
                n = leptris_pi_node_create(doc, s.name.c_str(), t);
                break;
            default:
                break;
            }
            if (!n) return nullptr;
            LeptrisElement parent = s.depth == 0 ? root : stack[s.depth - 1];
            leptris_element_append_child(parent, (LeptrisElement)n);
        }
    }
    return doc;
}

// A per-node root skeleton `<root/>` for subtree-build oracle tests.
LeptrisDocument NewRootDoc() {
    LeptrisDocument doc = leptris_document_create();
    LeptrisElement root = leptris_element_create(doc, "root");
    leptris_document_set_root(doc, root);
    return doc;
}

TEST(BatchBuild, FlatSubtreeMatchesPerNodeBuild) {
    std::vector<RowSpec> rows = {
        Elem(0, "catalog", {{"version", "2"}, {"lang", "en"}}),
        Elem(1, "item", {{"id", "1"}, {"kind", "book"}}),
        Text(2, "Title"),
        Elem(2, "price", {{"cur", "EUR"}}),
        Text(3, "9.99"),
        Elem(1, "item", {{"id", "2"}}),
        Text(2, "Another"),
        Comment(2, " note "),
        Cdata(2, "raw < & >"),
        Pi(1, "render", "fast"),
        Elem(1, "empty"),
    };
    // Oracle: full doc = per-node root with the same rows appended.
    std::vector<RowSpec> oracle_rows;
    oracle_rows.push_back(Elem(0, "root"));
    for (const auto& r : rows)
        oracle_rows.push_back(r.depth == 0
                                  ? [&] {
                                        RowSpec c = r;
                                        c.depth = 1;
                                        return c;
                                    }()
                                  : [&] {
                                        RowSpec c = r;
                                        c.depth += 1;
                                        return c;
                                    }());
    // Note: rows are the subtree under `root`, so every depth shifts +1.
    LeptrisDocument want = BuildPerNode(oracle_rows);
    ASSERT_NE(want, nullptr);

    LeptrisDocument got_doc = NewRootDoc();
    BuiltRows br = ToRows(rows);
    LeptrisStatus st = LEPTRIS_ERROR_INVALID_ARG;
    LeptrisElement got = leptris_build_subtree(
        leptris_document_root(got_doc), br.rows.data(), br.rows.size(),
        nullptr, &st);
    ASSERT_EQ(st, LEPTRIS_OK);
    ASSERT_NE(got, nullptr);
    EXPECT_STREQ(leptris_element_name(got), "catalog");
    EXPECT_EQ(SerDoc(got_doc), SerDoc(want));

    // Returned element is the first row; deeper rows hang under the
    // open element (`empty` is a child of catalog, not a root sibling).
    EXPECT_EQ(leptris_element_child_count(leptris_document_root(got_doc)),
              1u); /* catalog */
    leptris_document_free(got_doc);
    leptris_document_free(want);
}

TEST(BatchBuild, PackedSubtreeMatchesFlat) {
    std::vector<RowSpec> rows = {
        Elem(0, "order", {{"id", "42"}, {"n", "7"}}),
        Elem(1, "item", {{"qty", "2"}}),
        Text(2, "Book"),
        Comment(2, " note "),
        Cdata(2, "raw <>&"),
        Pi(2, "render", "fast"),
        Elem(1, "extra"),
        Text(2, "body"),
    };
    std::string blob = Pack(rows);

    LeptrisDocument d1 = NewRootDoc();
    LeptrisDocument d2 = NewRootDoc();
    BuiltRows br = ToRows(rows);
    LeptrisStatus st1 = LEPTRIS_ERROR_INVALID_ARG;
    LeptrisElement e1 = leptris_build_subtree(
        leptris_document_root(d1), br.rows.data(), br.rows.size(), nullptr,
        &st1);
    ASSERT_EQ(st1, LEPTRIS_OK);
    ASSERT_NE(e1, nullptr);

    LeptrisStatus st2 = LEPTRIS_ERROR_INVALID_ARG;
    LeptrisElement e2 = leptris_build_subtree_packed(
        leptris_document_root(d2), blob.data(), blob.size(), nullptr, &st2);
    ASSERT_EQ(st2, LEPTRIS_OK);
    ASSERT_NE(e2, nullptr);

    EXPECT_EQ(SerDoc(d1), SerDoc(d2));
    EXPECT_EQ(std::string("<root><order id=\"42\" n=\"7\"><item qty=\"2\">"
                          "Book<!-- note --><![CDATA[raw <>&]]>"
                          "<?render fast?></item><extra>body</extra>"
                          "</order></root>"),
              SerDoc(d2));
    leptris_document_free(d1);
    leptris_document_free(d2);
}

TEST(BatchBuild, WholeDocumentWithPrologEpilog) {
    std::vector<RowSpec> rows = {
        Comment(0, " prolog "),
        Pi(0, "xml-stylesheet", "href=\"x.xsl\""),
        Elem(0, "doc", {{"v", "1"}}),
        Elem(1, "a"),
        Text(2, "one"),
        Elem(1, "b"),
        Text(2, "two"),
        Comment(0, " epilog "),
        Pi(0, "end", "ok"),
    };
    BuiltRows br = ToRows(rows);
    LeptrisStatus st = LEPTRIS_ERROR_INVALID_ARG;
    LeptrisDocument doc = leptris_document_build(br.rows.data(), br.rows.size(),
                                                 nullptr, &st);
    ASSERT_EQ(st, LEPTRIS_OK);
    ASSERT_NE(doc, nullptr);

    std::string xml = SerDoc(doc);
    EXPECT_EQ(std::string("<!-- prolog -->"
                          "<?xml-stylesheet href=\"x.xsl\"?>"
                          "<doc v=\"1\"><a>one</a><b>two</b></doc>"
                          "<!-- epilog -->"
                          "<?end ok?>"),
              xml);
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    EXPECT_STREQ(leptris_element_name(root), "doc");
    EXPECT_STREQ(leptris_element_attribute(root, "v"), "1");
    EXPECT_EQ(leptris_element_child_count(root), 2u);
    EXPECT_EQ(leptris_document_comment_count(doc), 2u);
    EXPECT_STREQ(leptris_document_comment_content(doc, 0), " prolog ");
    EXPECT_STREQ(leptris_document_comment_content(doc, 1), " epilog ");
    EXPECT_EQ(leptris_document_pi_count(doc), 2u);
    EXPECT_STREQ(leptris_document_pi_target(doc, 0), "xml-stylesheet");
    EXPECT_STREQ(leptris_document_pi_target(doc, 1), "end");

    // The packed twin builds the identical tree.
    std::string blob = Pack(rows);
    LeptrisStatus st2 = LEPTRIS_ERROR_INVALID_ARG;
    LeptrisDocument doc2 = leptris_document_build_packed(
        blob.data(), blob.size(), nullptr, &st2);
    ASSERT_EQ(st2, LEPTRIS_OK);
    ASSERT_NE(doc2, nullptr);
    EXPECT_EQ(SerDoc(doc2), xml);
    leptris_document_free(doc2);
    leptris_document_free(doc);
}

TEST(BatchBuild, AttributeOrderAndAccess) {
    std::vector<RowSpec> rows = {
        Elem(0, "r",
             {{"zeta", "1"}, {"alpha", "2"}, {"mid", "3"}}),
    };
    BuiltRows br = ToRows(rows);
    LeptrisDocument doc = NewRootDoc();
    LeptrisStatus st = LEPTRIS_ERROR_INVALID_ARG;
    LeptrisElement e = leptris_build_subtree(leptris_document_root(doc),
                                             br.rows.data(), br.rows.size(),
                                             nullptr, &st);
    ASSERT_EQ(st, LEPTRIS_OK);
    ASSERT_NE(e, nullptr);
    EXPECT_EQ(SerElem(e), "<r zeta=\"1\" alpha=\"2\" mid=\"3\"/>");
    EXPECT_STREQ(leptris_element_attribute(e, "alpha"), "2");
    EXPECT_STREQ(leptris_element_attribute(e, "zeta"), "1");
    EXPECT_STREQ(leptris_element_attribute(e, "mid"), "3");
    EXPECT_EQ(leptris_element_attribute_count(e), 3u);
    leptris_document_free(doc);
}

TEST(BatchBuild, LeafKindsContentAndAccess) {
    std::vector<RowSpec> rows = {
        Elem(0, "r"),
        Text(1, "hello"),
        Cdata(1, "<raw>"),
        Comment(1, "note"),
        Pi(1, "target", "data"),
        Elem(1, "t"),
        Text(2, "inner"),
    };
    BuiltRows br = ToRows(rows);
    LeptrisDocument doc = NewRootDoc();
    LeptrisStatus st = LEPTRIS_ERROR_INVALID_ARG;
    leptris_build_subtree(leptris_document_root(doc), br.rows.data(),
                          br.rows.size(), nullptr, &st);
    ASSERT_EQ(st, LEPTRIS_OK);

    std::string xml = SerDoc(doc);
    EXPECT_NE(xml.find("<r>hello<![CDATA[<raw>]]><!--note--><?target data?>"
                       "<t>inner</t></r>"),
              std::string::npos)
        << xml;
    // Walk the raw child chain: 5 children of r (text, cdata, comment,
    // pi, element) and 1 child of t. doc root is `root` -> `r`.
    LeptrisElement r = (LeptrisElement)leptris_node_first_child(
        (LeptrisNodeRef)leptris_document_root(doc));
    ASSERT_NE(r, nullptr);
    EXPECT_STREQ(leptris_element_name(r), "r");
    LeptrisNodeRef c = leptris_node_first_child((LeptrisNodeRef)r);
    ASSERT_NE(c, nullptr);
    EXPECT_EQ(leptris_node_get_type(c), 1); /* TEXT */
    EXPECT_STREQ(leptris_text_node_get_content(c), "hello");
    c = leptris_node_next_sibling(c);
    ASSERT_NE(c, nullptr);
    EXPECT_EQ(leptris_node_get_type(c), 3); /* CDATA */
    EXPECT_STREQ(leptris_cdata_node_get_content(c), "<raw>");
    c = leptris_node_next_sibling(c);
    ASSERT_NE(c, nullptr);
    EXPECT_EQ(leptris_node_get_type(c), 2); /* COMMENT */
    EXPECT_STREQ(leptris_comment_node_get_content(c), "note");
    c = leptris_node_next_sibling(c);
    ASSERT_NE(c, nullptr);
    EXPECT_EQ(leptris_node_get_type(c), 4); /* PI */
    EXPECT_STREQ(leptris_pi_node_get_target(c), "target");
    EXPECT_STREQ(leptris_pi_node_get_data(c), "data");
    c = leptris_node_next_sibling(c);
    ASSERT_NE(c, nullptr);
    EXPECT_EQ(leptris_node_get_type(c), 0); /* ELEMENT t */
    EXPECT_STREQ(leptris_element_text((LeptrisElement)c), "inner");
    leptris_document_free(doc);
}

TEST(BatchBuild, PrefixedNamesAndUnicode) {
    std::vector<RowSpec> rows = {
        Elem(0, "ns:root", {{"xml:lang", "en"}, {"xlink:href", "u"}}),
        Elem(1, "caf\xC3\xA9"),
        Text(2, "\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E caf\xC3\xA9"),
        Elem(1, "p:x"),
    };
    std::string blob = Pack(rows);
    LeptrisStatus st = LEPTRIS_ERROR_INVALID_ARG;
    LeptrisDocument doc =
        leptris_document_build_packed(blob.data(), blob.size(), nullptr, &st);
    ASSERT_EQ(st, LEPTRIS_OK);
    ASSERT_NE(doc, nullptr);
    std::string xml = SerDoc(doc);
    EXPECT_EQ(std::string("<ns:root xml:lang=\"en\" xlink:href=\"u\">"
                          "<caf\xC3\xA9>\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E "
                          "caf\xC3\xA9</caf\xC3\xA9><p:x/></ns:root>"),
              xml);
    LeptrisElement root = leptris_document_root(doc);
    EXPECT_STREQ(leptris_element_prefix(root), "ns");
    EXPECT_STREQ(leptris_element_name(root), "root");
    leptris_document_free(doc);
}

TEST(BatchBuild, DeepNesting) {
    const uint32_t kDepth = 300;
    std::vector<RowSpec> rows;
    rows.push_back(Elem(0, "d0"));
    for (uint32_t i = 1; i < kDepth; i++) rows.push_back(Elem(i, "d" + std::to_string(i)));
    rows.push_back(Text(kDepth, "leaf"));
    std::string blob = Pack(rows);
    LeptrisStatus st = LEPTRIS_ERROR_INVALID_ARG;
    LeptrisDocument doc =
        leptris_document_build_packed(blob.data(), blob.size(), nullptr, &st);
    ASSERT_EQ(st, LEPTRIS_OK);
    ASSERT_NE(doc, nullptr);
    // Walk down the single-child chain to the leaf text.
    LeptrisElement e = leptris_document_root(doc);
    ASSERT_STREQ(leptris_element_name(e), "d0");
    for (uint32_t i = 1; i < kDepth; i++) {
        e = leptris_element_first_child_any(e);
        ASSERT_NE(e, nullptr) << "depth " << i;
        EXPECT_EQ(std::string(leptris_element_name(e)),
                  "d" + std::to_string(i));
    }
    EXPECT_STREQ(leptris_element_text(e), "leaf");
    leptris_document_free(doc);
}

TEST(BatchBuild, WideSiblingRun) {
    const int kCount = 1500;
    std::vector<RowSpec> rows;
    rows.push_back(Elem(0, "rows"));
    for (int i = 0; i < kCount; i++)
        rows.push_back(Elem(1, "row", {{"i", std::to_string(i)}}));
    BuiltRows br = ToRows(rows);
    LeptrisDocument doc = NewRootDoc();
    LeptrisStatus st = LEPTRIS_ERROR_INVALID_ARG;
    LeptrisElement root = leptris_build_subtree(leptris_document_root(doc),
                                                br.rows.data(), br.rows.size(),
                                                nullptr, &st);
    ASSERT_EQ(st, LEPTRIS_OK);
    ASSERT_NE(root, nullptr);
    EXPECT_EQ(leptris_element_child_count(root), (size_t)kCount);
    LeptrisElement last = leptris_element_last_child_any(root);
    ASSERT_NE(last, nullptr);
    EXPECT_STREQ(leptris_element_attribute(last, "i"), "1499");
    LeptrisElement first = leptris_element_first_child_any(root);
    ASSERT_NE(first, nullptr);
    EXPECT_STREQ(leptris_element_attribute(first, "i"), "0");
    leptris_document_free(doc);
}

TEST(BatchBuild, SubtreeTopSiblingRowsAndLeafTop) {
    // Depth-0 rows all become direct children of the parent: an element
    // root returned, followed by a sibling element and leaf nodes.
    std::vector<RowSpec> rows = {
        Elem(0, "a"),
        Elem(1, "a1"),
        Elem(0, "b"),
        Text(0, "tail"),
        Comment(0, "c"),
    };
    BuiltRows br = ToRows(rows);
    LeptrisDocument doc = NewRootDoc();
    LeptrisStatus st = LEPTRIS_ERROR_INVALID_ARG;
    LeptrisElement a = leptris_build_subtree(leptris_document_root(doc),
                                             br.rows.data(), br.rows.size(),
                                             nullptr, &st);
    ASSERT_EQ(st, LEPTRIS_OK);
    ASSERT_NE(a, nullptr);
    EXPECT_STREQ(leptris_element_name(a), "a");
    EXPECT_EQ(SerDoc(doc),
              std::string("<root><a><a1/></a><b/>tail<!--c--></root>"));
    EXPECT_EQ(leptris_element_child_count(leptris_document_root(doc)), 2u);
    leptris_document_free(doc);
}

TEST(BatchBuild, BuildIntoParsedDocumentParent) {
    const char* xml = "<root><a/></root>";
    LeptrisStatus pst = LEPTRIS_ERROR_INVALID_ARG;
    LeptrisDocument doc = leptris_parse_string(xml, strlen(xml), &pst);
    ASSERT_EQ(pst, LEPTRIS_OK);
    ASSERT_NE(doc, nullptr);
    std::vector<RowSpec> rows = {
        Elem(0, "b", {{"k", "v"}}),
        Text(1, "x"),
        Elem(0, "c"),
    };
    BuiltRows br = ToRows(rows);
    LeptrisStatus st = LEPTRIS_ERROR_INVALID_ARG;
    LeptrisElement b = leptris_build_subtree(leptris_document_root(doc),
                                             br.rows.data(), br.rows.size(),
                                             nullptr, &st);
    ASSERT_EQ(st, LEPTRIS_OK);
    ASSERT_NE(b, nullptr);
    EXPECT_EQ(SerDoc(doc), std::string("<root><a/><b k=\"v\">x</b><c/></root>"));
    leptris_document_free(doc);
}

TEST(BatchBuild, EmptyContentLeaves) {
    std::vector<RowSpec> rows = {
        Elem(0, "r"),
        Text(1, ""),
        Comment(1, ""),
        Pi(1, "t", ""),
        Cdata(1, ""),
    };
    std::string blob = Pack(rows);
    LeptrisStatus st = LEPTRIS_ERROR_INVALID_ARG;
    LeptrisDocument doc =
        leptris_document_build_packed(blob.data(), blob.size(), nullptr, &st);
    ASSERT_EQ(st, LEPTRIS_OK);
    ASSERT_NE(doc, nullptr);
    std::string xml = SerDoc(doc);
    // Empty text emits nothing; empty comment/pi/cdata keep their pads.
    EXPECT_NE(xml.find("<r>"), std::string::npos) << xml;
    EXPECT_NE(xml.find("<!---->"), std::string::npos) << xml;
    EXPECT_NE(xml.find("<?t?>"), std::string::npos) << xml;
    EXPECT_NE(xml.find("<![CDATA[]]>"), std::string::npos) << xml;
    EXPECT_EQ(leptris_element_child_count(leptris_document_root(doc)), 0u);
    EXPECT_EQ(leptris_node_get_type(leptris_node_first_child(
                  (LeptrisNodeRef)leptris_document_root(doc))),
              1); /* first child is the empty TEXT node */

    // A NULL + length 0 span is the same empty content on the flat face.
    std::vector<LeptrisBuildRow> flat(2);
    memset(flat.data(), 0, flat.size() * sizeof(LeptrisBuildRow));
    flat[0].kind = LEPTRIS_BUILD_ROW_ELEMENT;
    flat[0].depth = 0;
    flat[0].name = "r";
    flat[0].name_len = 1;
    flat[1].kind = LEPTRIS_BUILD_ROW_COMMENT;
    flat[1].depth = 1;
    flat[1].text = nullptr;
    flat[1].text_len = 0;
    LeptrisDocument d2 = NewRootDoc();
    LeptrisStatus st2 = LEPTRIS_ERROR_INVALID_ARG;
    LeptrisElement r = leptris_build_subtree(leptris_document_root(d2),
                                             flat.data(), flat.size(),
                                             nullptr, &st2);
    ASSERT_EQ(st2, LEPTRIS_OK);
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(SerDoc(d2), std::string("<root><r><!----></r></root>"));
    leptris_document_free(d2);
    leptris_document_free(doc);
}

TEST(BatchBuild, ValidationRejectsInvalidTablesAtomically) {
    // Valid baseline table and a parent whose content must survive any
    // rejected batch untouched.
    LeptrisDocument doc = leptris_parse_string("<root><keep/></root>", 20,
                                               nullptr);
    ASSERT_NE(doc, nullptr);
    const std::string before = SerDoc(doc);
    LeptrisElement root = leptris_document_root(doc);
    const size_t children_before = leptris_element_child_count(root);

    auto expect_invalid = [&](const std::vector<RowSpec>& specs,
                              LeptrisStatus want = LEPTRIS_ERROR_INVALID_ARG) {
        BuiltRows br = ToRows(specs);
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisElement r = leptris_build_subtree(
            root, br.rows.empty() ? nullptr : br.rows.data(), br.rows.size(),
            nullptr, &st);
        EXPECT_EQ(r, nullptr);
        EXPECT_EQ(st, want);
        EXPECT_EQ(SerDoc(doc), before);
        EXPECT_EQ(leptris_element_child_count(root), children_before);
        // The packed twin must reject the same table the same way.
        if (!specs.empty() && want == LEPTRIS_ERROR_INVALID_ARG) {
            std::string blob = Pack(specs);
            LeptrisStatus pst = LEPTRIS_OK;
            LeptrisElement pr = leptris_build_subtree_packed(
                root, blob.data(), blob.size(), nullptr, &pst);
            EXPECT_EQ(pr, nullptr);
            EXPECT_EQ(pst, LEPTRIS_ERROR_INVALID_ARG);
            EXPECT_EQ(SerDoc(doc), before);
        }
    };

    // Depth jump: 0 -> 2.
    expect_invalid({Elem(0, "a"), Elem(2, "b")});
    // First row not depth 0.
    expect_invalid({Elem(1, "a")});
    // First row is a leaf (subtree API returns an element).
    expect_invalid({Text(0, "x"), Elem(0, "a")});
    // A leaf cannot own children.
    expect_invalid({Elem(0, "a"), Text(1, "t"), Elem(2, "b")});
    // Invalid QNames / names.
    expect_invalid({Elem(0, "")});
    expect_invalid({Elem(0, "1a")});
    expect_invalid({Elem(0, ":a")});
    expect_invalid({Elem(0, "a:")});
    expect_invalid({Elem(0, "a:b:c")});
    expect_invalid({Elem(0, "a b")});
    expect_invalid({Elem(0, "ok", {{"", "v"}})});
    expect_invalid({Elem(0, "ok", {{"1bad", "v"}})});
    expect_invalid({Elem(0, "ok", {{"a:b:c", "v"}})});
    // Duplicate attribute names.
    expect_invalid({Elem(0, "ok", {{"a", "1"}, {"a", "2"}})});
    expect_invalid(
        {Elem(0, "ok", {{"x", "1"}, {"y", "2"}, {"x", "3"}})});
    // Element row with text payload.
    {
        RowSpec r = Elem(0, "a");
        r.has_text = true;
        r.text = "nope";
        expect_invalid({r});
    }
    // Leaf row with a name / PI without a target.
    {
        RowSpec r = Text(0, "x");
        r.has_name = true;
        r.name = "nope";
        expect_invalid({Elem(0, "a"), r});
    }
    {
        RowSpec r = Pi(0, "", "d");
        expect_invalid({r});
    }
    // PI target "xml" in any case.
    expect_invalid({Elem(0, "a"), Pi(1, "xml", "d")});
    expect_invalid({Elem(0, "a"), Pi(1, "XmL", "d")});
    // Unknown kind / reserved bits.
    {
        RowSpec r = Elem(0, "a");
        r.kind = 99;
        expect_invalid({r});
    }
    // Empty table -> INVALID_ARG, NULL rows -> NULL_ARG.
    {
        LeptrisStatus st = LEPTRIS_OK;
        EXPECT_EQ(leptris_build_subtree(root, nullptr, 0, nullptr, &st), nullptr);
        EXPECT_EQ(st, LEPTRIS_ERROR_INVALID_ARG);
        st = LEPTRIS_OK;
        EXPECT_EQ(leptris_build_subtree(root, nullptr, 3, nullptr, &st), nullptr);
        EXPECT_EQ(st, LEPTRIS_ERROR_NULL_ARG);
        st = LEPTRIS_OK;
        EXPECT_EQ(leptris_build_subtree(nullptr, nullptr, 0, nullptr, &st),
                  nullptr);
        EXPECT_EQ(st, LEPTRIS_ERROR_NULL_ARG);
    }
    // Embedded NUL in a value / text -> INVALID_ARG (the C-string core
    // cannot represent it; reject before mutating).
    {
        std::string val("a\0b", 3);
        std::vector<RowSpec> specs = {Elem(0, "a", {{"k", val}})};
        BuiltRows br = ToRows(specs);
        LeptrisStatus st = LEPTRIS_OK;
        EXPECT_EQ(leptris_build_subtree(root, br.rows.data(), br.rows.size(),
                                        nullptr, &st),
                  nullptr);
        EXPECT_EQ(st, LEPTRIS_ERROR_INVALID_ARG);
        EXPECT_EQ(SerDoc(doc), before);
    }
    // reserved != 0 on the row.
    {
        std::vector<RowSpec> specs = {Elem(0, "a")};
        BuiltRows br = ToRows(specs);
        br.rows[0].reserved = 1;
        LeptrisStatus st = LEPTRIS_OK;
        EXPECT_EQ(leptris_build_subtree(root, br.rows.data(), br.rows.size(),
                                        nullptr, &st),
                  nullptr);
        EXPECT_EQ(st, LEPTRIS_ERROR_INVALID_ARG);
    }
    // attrs non-NULL with attr_count == 0.
    {
        LeptrisBuildAttr dummy{"k", 1, "v", 1};
        LeptrisBuildRow row;
        memset(&row, 0, sizeof row);
        row.kind = LEPTRIS_BUILD_ROW_ELEMENT;
        row.name = "a";
        row.name_len = 1;
        row.attrs = &dummy;
        row.attr_count = 0;
        LeptrisStatus st = LEPTRIS_OK;
        EXPECT_EQ(leptris_build_subtree(root, &row, 1, nullptr, &st), nullptr);
        EXPECT_EQ(st, LEPTRIS_ERROR_INVALID_ARG);
    }
    // The untouched baseline still builds when valid.
    {
        std::vector<RowSpec> specs = {Elem(0, "ok")};
        BuiltRows br = ToRows(specs);
        LeptrisStatus st = LEPTRIS_ERROR_INVALID_ARG;
        EXPECT_NE(leptris_build_subtree(root, br.rows.data(), br.rows.size(),
                                        nullptr, &st),
                  nullptr);
        EXPECT_EQ(st, LEPTRIS_OK);
        EXPECT_EQ(SerDoc(doc), "<root><keep/><ok/></root>");
    }
    leptris_document_free(doc);
}

TEST(BatchBuild, DocumentValidationRejectsInvalidTables) {
    auto expect_doc_invalid = [](const std::vector<RowSpec>& specs) {
        BuiltRows br = ToRows(specs);
        LeptrisStatus st = LEPTRIS_OK;
        EXPECT_EQ(leptris_document_build(br.rows.data(), br.rows.size(),
                                         nullptr, &st),
                  nullptr);
        EXPECT_EQ(st, LEPTRIS_ERROR_INVALID_ARG);
        std::string blob = Pack(specs);
        st = LEPTRIS_OK;
        EXPECT_EQ(leptris_document_build_packed(blob.data(), blob.size(),
                                                nullptr, &st),
                  nullptr);
        EXPECT_EQ(st, LEPTRIS_ERROR_INVALID_ARG);
    };
    // No root element.
    expect_doc_invalid({Comment(0, "only")});
    // Two root elements.
    expect_doc_invalid({Elem(0, "a"), Elem(0, "b")});
    // Character data at the document level.
    expect_doc_invalid({Text(0, "x"), Elem(0, "a")});
    expect_doc_invalid({Elem(0, "a"), Cdata(0, "x")});
    // Empty table / NULL.
    {
        LeptrisStatus st = LEPTRIS_OK;
        EXPECT_EQ(leptris_document_build(nullptr, 0, nullptr, &st), nullptr);
        EXPECT_EQ(st, LEPTRIS_ERROR_INVALID_ARG);
        st = LEPTRIS_OK;
        EXPECT_EQ(leptris_document_build(nullptr, 1, nullptr, &st), nullptr);
        EXPECT_EQ(st, LEPTRIS_ERROR_NULL_ARG);
        st = LEPTRIS_OK;
        EXPECT_EQ(leptris_document_build_packed(nullptr, 0, nullptr, &st),
                  nullptr);
        EXPECT_EQ(st, LEPTRIS_ERROR_INVALID_ARG);
        st = LEPTRIS_OK;
        EXPECT_EQ(leptris_document_build_packed(nullptr, 10, nullptr, &st),
                  nullptr);
        EXPECT_EQ(st, LEPTRIS_ERROR_NULL_ARG);
    }
    // Depth jump inside the document subtree.
    expect_doc_invalid({Elem(0, "a"), Elem(3, "b")});
}

TEST(BatchBuild, PackedBlobBoundsRejected) {
    std::vector<RowSpec> good = {Elem(0, "a", {{"k", "v"}}),
                                 Text(1, "hi")};
    std::string blob = Pack(good);
    LeptrisDocument doc = NewRootDoc();
    auto expect_pack_invalid = [&](const std::string& b) {
        LeptrisStatus st = LEPTRIS_OK;
        EXPECT_EQ(leptris_build_subtree_packed(leptris_document_root(doc),
                                               b.data(), b.size(), nullptr,
                                               &st),
                  nullptr);
        EXPECT_EQ(st, LEPTRIS_ERROR_INVALID_ARG);
    };
    // Truncations at every prefix length that cuts a record: a prefix
    // ending mid-string, mid-attribute or mid-header is invalid. The
    // one prefix that ends exactly on the first row's boundary (37
    // bytes: 24 header + "a\0" + attr record 8+2+1) is a valid 1-row
    // table and is covered by the final sanity build instead.
    ASSERT_EQ(blob.size(), 63u);
    for (size_t n = 1; n < blob.size(); n++) {
        if (n == 37) continue;
        expect_pack_invalid(blob.substr(0, n));
    }
    // Trailing bytes after the last row.
    expect_pack_invalid(blob + std::string("\0", 1));
    expect_pack_invalid(blob + "extra");
    // Missing NUL terminator after a name (flip the byte).
    {
        std::string b = blob;
        // name "a" sits after the 24-byte row header; its NUL is at [25].
        ASSERT_EQ(b[24], 'a');
        ASSERT_EQ(b[25], '\0');
        b[25] = 'X';
        expect_pack_invalid(b);
    }
    // Reserved header field non-zero.
    {
        std::string b = blob;
        b[20] = 1; /* reserved */
        expect_pack_invalid(b);
    }
    // Sanity: the untruncated blob still builds (and bump version once).
    LeptrisStatus st = LEPTRIS_ERROR_INVALID_ARG;
    LeptrisElement e = leptris_build_subtree_packed(leptris_document_root(doc),
                                                    blob.data(), blob.size(),
                                                    nullptr, &st);
    ASSERT_EQ(st, LEPTRIS_OK);
    ASSERT_NE(e, nullptr);
    EXPECT_EQ(SerDoc(doc), std::string("<root><a k=\"v\">hi</a></root>"));
    leptris_document_free(doc);
}

TEST(BatchBuild, OptionsBlockValidation) {
    std::vector<RowSpec> specs = {Elem(0, "a")};
    BuiltRows br = ToRows(specs);
    LeptrisDocument doc = NewRootDoc();
    LeptrisBuildOptions opts;
    memset(&opts, 0, sizeof opts);
    opts.struct_size = sizeof opts;
    LeptrisStatus st = LEPTRIS_ERROR_INVALID_ARG;
    EXPECT_NE(leptris_build_subtree(leptris_document_root(doc),
                                    br.rows.data(), br.rows.size(), &opts,
                                    &st),
              nullptr);
    EXPECT_EQ(st, LEPTRIS_OK);

    opts.flags = 1;
    st = LEPTRIS_ERROR_INVALID_ARG;
    EXPECT_EQ(leptris_build_subtree(leptris_document_root(doc),
                                    br.rows.data(), br.rows.size(), &opts,
                                    &st),
              nullptr);
    EXPECT_EQ(st, LEPTRIS_ERROR_INVALID_ARG);

    memset(&opts, 0, sizeof opts);
    opts.struct_size = sizeof opts - 1; /* too small */
    st = LEPTRIS_OK;
    EXPECT_EQ(leptris_build_subtree(leptris_document_root(doc),
                                    br.rows.data(), br.rows.size(), &opts,
                                    &st),
              nullptr);
    EXPECT_EQ(st, LEPTRIS_ERROR_INVALID_ARG);
    leptris_document_free(doc);
}

TEST(BatchBuild, AbiAccessors) {
    EXPECT_EQ(leptris_build_abi_version(), 1u);
    EXPECT_EQ(leptris_build_row_struct_size(), sizeof(LeptrisBuildRow));
    EXPECT_EQ(leptris_build_attr_struct_size(), sizeof(LeptrisBuildAttr));
    EXPECT_EQ(leptris_build_options_struct_size(),
              sizeof(LeptrisBuildOptions));
    LeptrisCapabilities caps = leptris_capabilities();
    EXPECT_NE(caps.caps & LEPTRIS_CAP_BATCH_BUILD, 0ULL);
}

}  // namespace
