// test/dom/test_document_children.cpp — issue #580: document-level
// PIs/comments are tree children of the document node (libxml2
// model). Navigation from leptris_document_node, XPath §5 visibility
// at the document level, #526 flat accessors over the same store.

#include <gtest/gtest.h>

#include "leptris.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

extern "C" {
#include "../leptris/leptris_internal.h"
#include "element.h"
}

namespace {

/* <!-- pro --!><?pp d?><r><!-- in --><?ip?></r><!-- epi --> */
constexpr char kDocLevel[] =
    "<!-- pro --><?pp d?><r><!-- in --><?ip?></r><!-- epi --><?ep?>";

TEST(DocumentChildren, ChainIsPrologRootEpilog) {
    LeptrisDocument doc =
        leptris_parse_string(kDocLevel, std::strlen(kDocLevel), nullptr);
    ASSERT_NE(doc, nullptr);

    LeptrisNodeRef n = leptris_document_node(doc);
    ASSERT_NE(n, nullptr);
    EXPECT_EQ(leptris_node_get_type(n), LEPTRIS_NODE_TYPE_DOCUMENT);

    LeptrisNodeRef c = leptris_node_first_child(n);
    ASSERT_NE(c, nullptr);
    EXPECT_EQ(leptris_node_get_type(c), LEPTRIS_NODE_TYPE_COMMENT);
    c = leptris_node_next_sibling(c);
    ASSERT_NE(c, nullptr);
    EXPECT_EQ(leptris_node_get_type(c), LEPTRIS_NODE_TYPE_PI);
    c = leptris_node_next_sibling(c);
    ASSERT_NE(c, nullptr);
    EXPECT_EQ(leptris_node_get_type(c), LEPTRIS_NODE_TYPE_ELEMENT);
    c = leptris_node_next_sibling(c);
    ASSERT_NE(c, nullptr);
    EXPECT_EQ(leptris_node_get_type(c), LEPTRIS_NODE_TYPE_COMMENT);
    c = leptris_node_next_sibling(c);
    ASSERT_NE(c, nullptr);
    EXPECT_EQ(leptris_node_get_type(c), LEPTRIS_NODE_TYPE_PI);
    EXPECT_EQ(leptris_node_next_sibling(c), nullptr);

    leptris_document_free(doc);
}

TEST(DocumentChildren, FlatAccessorsReadTheSameStore) {
    LeptrisDocument doc =
        leptris_parse_string(kDocLevel, std::strlen(kDocLevel), nullptr);
    ASSERT_NE(doc, nullptr);

    EXPECT_EQ(leptris_document_pi_count(doc), 2u);
    EXPECT_STREQ(leptris_document_pi_target(doc, 0), "pp");
    EXPECT_STREQ(leptris_document_pi_target(doc, 1), "ep");
    EXPECT_EQ(leptris_document_comment_count(doc), 2u);
    EXPECT_STREQ(leptris_document_comment_content(doc, 0), " pro ");
    EXPECT_STREQ(leptris_document_comment_content(doc, 1), " epi ");

    leptris_document_free(doc);
}

TEST(DocumentChildren, XpathSeesDocumentLevelNodes) {
    LeptrisDocument doc =
        leptris_parse_string(kDocLevel, std::strlen(kDocLevel), nullptr);
    ASSERT_NE(doc, nullptr);

    LeptrisXPathResult r =
        leptris_xpath_eval(doc, nullptr, "count(/processing-instruction())");
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(leptris_xpath_result_number(r), 2.0);
    leptris_xpath_result_free(r);

    r = leptris_xpath_eval(doc, nullptr, "count(/comment())");
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(leptris_xpath_result_number(r), 2.0);
    leptris_xpath_result_free(r);

    /* Target-filtered document-level PI. */
    r = leptris_xpath_eval(doc, nullptr, "count(/processing-instruction('ep'))");
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(leptris_xpath_result_number(r), 1.0);
    leptris_xpath_result_free(r);

    /* descendant-or-self from the document covers document-level AND
     * tree-internal nodes. */
    r = leptris_xpath_eval(doc, nullptr, "count(//comment())");
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(leptris_xpath_result_number(r), 3.0);
    leptris_xpath_result_free(r);

    r = leptris_xpath_eval(doc, nullptr, "count(//processing-instruction())");
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(leptris_xpath_result_number(r), 3.0);
    leptris_xpath_result_free(r);

    leptris_document_free(doc);
}

TEST(DocumentChildren, SerializeKeepsOrderAfterQuery) {
    LeptrisDocument doc =
        leptris_parse_string(kDocLevel, std::strlen(kDocLevel), nullptr);
    ASSERT_NE(doc, nullptr);

    /* Force any lazy structure, then round-trip. */
    LeptrisXPathResult r =
        leptris_xpath_eval(doc, nullptr, "count(//comment())");
    ASSERT_NE(r, nullptr);
    leptris_xpath_result_free(r);

    char* s = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(s, nullptr);
    std::string out(s);
    EXPECT_NE(out.find("<!-- pro --><?pp d?><r>"), std::string::npos)
        << "prolog order must be preserved: " << out;
    EXPECT_NE(out.find("</r><!-- epi --><?ep?>"), std::string::npos)
        << "epilog order must be preserved: " << out;
    leptris_free_string(s);
    leptris_document_free(doc);
}

TEST(DocumentChildren, AddPiIsVisibleInChainAndXpath) {
    LeptrisDocument doc =
        leptris_parse_string("<r/>", 4, nullptr);
    ASSERT_NE(doc, nullptr);
    LeptrisNodeRef added = leptris_document_add_pi(doc, "extra", "x");
    ASSERT_NE(added, nullptr);

    LeptrisXPathResult r =
        leptris_xpath_eval(doc, nullptr, "count(/processing-instruction())");
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(leptris_xpath_result_number(r), 1.0);
    leptris_xpath_result_free(r);

    EXPECT_EQ(leptris_document_pi_count(doc), 1u);
    EXPECT_STREQ(leptris_document_pi_target(doc, 0), "extra");
    leptris_document_free(doc);
}

}  // namespace

/* Issue #612: parse-created doc-level PIs carry document linkage
 * (setters work); leptris_document_remove_pi unlinks by target or
 * index; set_root splices the new root into the chain. */
TEST(DocumentChildren, ParseCreatedPiHasDocumentLinkage) {
    const char xml[] = "<?pi x?><root/>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), nullptr);
    ASSERT_NE(doc, nullptr);
    LeptrisNodeRef n = leptris_node_first_child(leptris_document_node(doc));
    ASSERT_NE(n, nullptr);
    EXPECT_EQ(leptris_node_get_type(n), LEPTRIS_NODE_TYPE_PI);
    EXPECT_EQ(leptris_pi_node_set_target(n, "t"), LEPTRIS_OK);
    EXPECT_EQ(leptris_pi_node_set_data(n, "d"), LEPTRIS_OK);
    EXPECT_STREQ(leptris_pi_node_get_target(n), "t");
    leptris_document_free(doc);
}

TEST(DocumentChildren, RemovePiByTargetAndIndex) {
    const char xml[] = "<?a x?><?b y?><r/><?c z?><?a w?>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(leptris_document_pi_count(doc), 4u);

    LeptrisNodeRef gone = leptris_document_remove_pi(doc, "b", 0);
    ASSERT_NE(gone, nullptr);
    EXPECT_EQ(leptris_document_pi_count(doc), 3u);
    /* Chain order preserved: a (head), root, c, a. */
    LeptrisNodeRef c = leptris_node_first_child(leptris_document_node(doc));
    EXPECT_EQ(leptris_node_get_type(c), LEPTRIS_NODE_TYPE_PI);

    /* index path targets the SECOND PI now ("c" after b removed? no —
     * remaining PIs: a, c, a → index 1 = c). */
    gone = leptris_document_remove_pi(doc, nullptr, 1);
    ASSERT_NE(gone, nullptr);
    EXPECT_STREQ(leptris_pi_node_get_target(gone), "c");
    EXPECT_EQ(leptris_document_pi_count(doc), 2u);
    leptris_document_free(doc);
}

TEST(DocumentChildren, SetRootSplicesChain) {
    LeptrisDocument doc = leptris_document_create();
    ASSERT_NE(doc, nullptr);
    LeptrisElement built = leptris_element_create(doc, "built");
    ASSERT_NE(built, nullptr);
    ASSERT_EQ(leptris_document_set_root(doc, built), LEPTRIS_OK);
    LeptrisNodeRef n = leptris_node_first_child(leptris_document_node(doc));
    ASSERT_NE(n, nullptr);
    EXPECT_EQ(leptris_node_get_type(n), LEPTRIS_NODE_TYPE_ELEMENT);
    EXPECT_EQ((LeptrisElement)n, built);

    /* Replace: new root takes the old slot between prolog/epilog. */
    leptris_document_add_pi(doc, "pre", "v");
    LeptrisElement second = leptris_element_create(doc, "second");
    ASSERT_EQ(leptris_document_set_root(doc, second), LEPTRIS_OK);
    n = leptris_node_first_child(leptris_document_node(doc));
    EXPECT_EQ(leptris_node_get_type(n), LEPTRIS_NODE_TYPE_PI);  /* prolog */
    n = leptris_node_next_sibling(n);
    ASSERT_EQ((LeptrisElement)n, second);   /* new root at old slot */
    leptris_document_free(doc);
}

/* #1032: document-level comments parse and serialize (#578) but had
 * no writer — the add_pi twin appends at the epilog. */
TEST(DocumentChildren, AddCommentAppendsEpilogAndRoundTrips) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<root/>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    ASSERT_EQ(leptris_document_comment_count(doc), 0u);

    LeptrisNodeRef n = leptris_document_add_comment(doc, " tail ");
    ASSERT_NE(n, nullptr);
    EXPECT_EQ(leptris_node_get_type(n), LEPTRIS_NODE_TYPE_COMMENT);
    EXPECT_EQ(leptris_document_comment_count(doc), 1u);
    EXPECT_STREQ(leptris_document_comment_content(doc, 0), " tail ");

    char* out = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out, "<root/><!-- tail -->") << out;
    leptris_free_string(out);
    leptris_document_free(doc);
}

TEST(DocumentChildren, AddCommentOnRootlessDocument) {
    LeptrisDocument doc = leptris_document_create();
    ASSERT_NE(doc, nullptr);
    LeptrisNodeRef n = leptris_document_add_comment(doc, "note");
    ASSERT_NE(n, nullptr);
    LeptrisNodeRef first = leptris_node_first_child(
        leptris_document_node(doc));
    ASSERT_NE(first, nullptr);
    EXPECT_EQ(first, n);
    EXPECT_EQ(leptris_document_comment_count(doc), 1u);

    LeptrisElement root = leptris_element_create(doc, "root");
    ASSERT_EQ(leptris_document_set_root(doc, root), LEPTRIS_OK);
    /* The comment was first in the chain — it stays in the PROLOG
     * slot ahead of the root after the splice. */
    char* out = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out, "<!--note--><root/>") << out;
    leptris_free_string(out);
    leptris_document_free(doc);
}


TEST(DocumentChildren, PublicFirstChildWalksTheChain) {
    /* #580 follow-up: the public read path for the document
     * children chain (leptris_document_first_child), needed by
     * hosts to see prolog/epilog nodes without internals. */
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<!--note--><root/><!--after-->";
    LeptrisDocument doc =
        leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    LeptrisNodeRef c = leptris_document_first_child(doc);
    ASSERT_NE(c, nullptr);
    EXPECT_EQ(leptris_node_get_type(c), LEPTRIS_NODE_TYPE_COMMENT);
    c = leptris_node_next_sibling(c);
    ASSERT_NE(c, nullptr);
    EXPECT_EQ(leptris_node_get_type(c), LEPTRIS_NODE_TYPE_ELEMENT);
    EXPECT_STREQ(leptris_element_name((LeptrisElement)c), "root");
    c = leptris_node_next_sibling(c);
    ASSERT_NE(c, nullptr);
    EXPECT_EQ(leptris_node_get_type(c), LEPTRIS_NODE_TYPE_COMMENT);
    EXPECT_EQ(leptris_node_next_sibling(c), nullptr);
    EXPECT_EQ(leptris_document_first_child(nullptr), nullptr);
    leptris_document_free(doc);
}

/* leptris#1866: a cross-doc adopt whose subtree carries MIXED plain
 * and namespaced attributes lost every attribute wired after the
 * first namespaced one. copy_subtree_detached wired direct-placed
 * attrs onto a LOCAL tail while namespaced attrs appended via the
 * element's cached tail (add_attribute) — the two wirings never
 * synced, so a `<use xlink:href id>` copy orphaned the id: invisible
 * to the @-axis XPath, dropped at serialize, and attr_count=2 over a
 * 1-entry chain fed the O(1) attribute index an empty name (the
 * `<use ="">` serialization). Both wirings now resync at each
 * switch. */
TEST(DocumentChildren, AdoptKeepsMixedPlainAndNamespacedAttrs) {
    LeptrisStatus st = LEPTRIS_OK;
    const char host_xml[] = "<host><anchor/>t</host>";
    LeptrisDocument doc =
        leptris_parse_string(host_xml, std::strlen(host_xml), &st);
    ASSERT_NE(doc, nullptr);
    const char new_xml[] =
        "<svg xmlns:xlink='urn:x' id='s' class='c'>"
        "<use xlink:href='#g' id='u0'/>"
        "<use xlink:href='#g' id='u1'/>"
        "<g id='g'/>"
        "</svg>";
    LeptrisDocument other =
        leptris_parse_string(new_xml, std::strlen(new_xml), &st);
    ASSERT_NE(other, nullptr);
    LeptrisElement foreign = leptris_document_root(other);
    ASSERT_NE(foreign, nullptr);

    /* the cross-doc adopt: insert_after's foreign gate deep-copies
     * the foreign subtree into doc's pool (#1528) */
    LeptrisElement anchor =
        leptris_element_first_child_any(leptris_document_root(doc));
    ASSERT_NE(anchor, nullptr);
    ASSERT_EQ(leptris_element_insert_after(anchor, foreign), LEPTRIS_OK);

    /* every attribute of the adopted subtree survives the copy —
     * both wirings, both orders */
    char* ser = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(ser, nullptr);
    EXPECT_NE(strstr(ser, "id=\"u0\""), nullptr) << ser;
    EXPECT_NE(strstr(ser, "id=\"u1\""), nullptr) << ser;
    EXPECT_NE(strstr(ser, "xlink:href=\"#g\""), nullptr) << ser;
    EXPECT_NE(strstr(ser, "id=\"g\""), nullptr) << ser;
    EXPECT_NE(strstr(ser, "id=\"s\""), nullptr) << ser;
    /* no empty attribute names (the O(1)-index misread) */
    EXPECT_EQ(strstr(ser, "=\"\""), nullptr) << ser;
    leptris_free_string(ser);

    /* the attribute-axis union query from the adopted root: the
     * descendant @id carriers (use, use, g) plus the parent-of-own-@id
     * arm (svg itself) — the face standoc runs after the swap */
    LeptrisElement installed =
        leptris_element_next_sibling_any(anchor);
    ASSERT_NE(installed, nullptr);
    EXPECT_STREQ(leptris_element_name(installed), "svg");
    LeptrisXPathResult r = leptris_xpath_eval(
        doc, installed, ".//*[@id] | ./@id/..");
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(leptris_xpath_result_count(r), 4u);
    leptris_xpath_result_free(r);

    /* the attribute getter reads the copied chain directly */
    LeptrisElement use0 =
        leptris_element_find_child(installed, "use");
    ASSERT_NE(use0, nullptr);
    EXPECT_STREQ(leptris_element_attribute(use0, "id"), "u0");
    EXPECT_STREQ(leptris_element_attribute(use0, "xlink:href"), "#g");

    leptris_document_free(other);
    leptris_document_free(doc);
}

/* leptris-ruby #371: set_root on a foreign element adopts it. Pool
 * ownership makes a MOVE impossible (the subtree's memory belongs to
 * the source document's arena and would dangle after its free), so
 * adoption is a deep copy into this document's pool — with the
 * Nokogiri-steal observable: the source document loses its root. */
TEST(DocumentChildren, SetRootAdoptsForeignRootByCopy) {
    LeptrisStatus st = LEPTRIS_OK;
    const char old_xml[] = "<old><a/></old>";
    LeptrisDocument doc =
        leptris_parse_string(old_xml, std::strlen(old_xml), &st);
    ASSERT_NE(doc, nullptr);
    const char new_xml[] =
        "<new xmlns:n='urn:n'><b n:k='v'><c/>t</b></new>";
    LeptrisDocument other =
        leptris_parse_string(new_xml, std::strlen(new_xml), &st);
    ASSERT_NE(other, nullptr);
    LeptrisElement foreign = leptris_document_root(other);
    ASSERT_NE(foreign, nullptr);

    /* The engine hands back the INSTALLED element — a fresh handle
     * in doc's pool, not the borrowed source pointer. */
    LeptrisElement installed = nullptr;
    ASSERT_EQ(leptris_document_set_root_ex(doc, foreign, &installed),
              LEPTRIS_OK);
    ASSERT_NE(installed, nullptr);
    EXPECT_NE(installed, foreign);
    EXPECT_STREQ(leptris_element_name(installed), "new");

    /* Content survives the adoption: attribute, child, text. */
    LeptrisElement b = leptris_element_child(installed, 0);
    ASSERT_NE(b, nullptr);
    EXPECT_STREQ(leptris_element_name(b), "b");
    EXPECT_STREQ(leptris_element_attribute(b, "n:k"), "v");
    char* ser = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(ser, nullptr);
    EXPECT_STRNE(ser, "");
    EXPECT_NE(strstr(ser, "<b n:k=\"v\">"), nullptr) << ser;
    leptris_free_string(ser);

    /* The source document lost its root (steal observability); a
     * rootless parsed document serializes to NULL by contract. */
    EXPECT_EQ(leptris_document_root(other), nullptr);
    EXPECT_EQ(leptris_document_serialize(other, nullptr), nullptr);

    /* The adopted tree outlives the source document — the copy is
     * pool-owned by doc, not other. */
    leptris_document_free(other);
    EXPECT_STREQ(leptris_element_name(installed), "new");
    ser = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(ser, nullptr);
    EXPECT_NE(strstr(ser, "<b n:k=\"v\">"), nullptr) << ser;
    leptris_free_string(ser);
    leptris_document_free(doc);
}

TEST(DocumentChildren, SetRootForeignRootLegacyEntryAdopts) {
    /* The original entry keeps its signature; foreign roots adopt
     * instead of EINVAL (leptris-ruby #371's exact repro). */
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc =
        leptris_parse_string("<old/>", 6, &st);
    LeptrisDocument other =
        leptris_parse_string("<new><b/></new>", 15, &st);
    ASSERT_EQ(leptris_document_set_root(doc, leptris_document_root(other)),
              LEPTRIS_OK);
    EXPECT_EQ(leptris_document_root(doc) != nullptr, true);
    EXPECT_EQ(leptris_document_root(other), nullptr);
    leptris_document_free(other);
    EXPECT_STREQ(leptris_element_name(leptris_document_root(doc)), "new");
    leptris_document_free(doc);
}

TEST(DocumentChildren, SetRootAdoptsDetachedForeignElement) {
    /* An element created in another document but never attached:
     * adoption copies it; nothing to steal from the source. */
    LeptrisDocument doc = leptris_document_create();
    ASSERT_NE(doc, nullptr);
    LeptrisDocument other = leptris_document_create();
    ASSERT_NE(other, nullptr);
    LeptrisElement e = leptris_element_create(other, "detached");
    ASSERT_NE(e, nullptr);

    ASSERT_EQ(leptris_document_set_root(doc, e), LEPTRIS_OK);
    EXPECT_STREQ(leptris_element_name(leptris_document_root(doc)),
                 "detached");
    EXPECT_EQ(leptris_document_root(other), nullptr);
    leptris_document_free(other);
    EXPECT_STREQ(leptris_element_name(leptris_document_root(doc)),
                 "detached");
    leptris_document_free(doc);
}

namespace {

/* The host shape metanorma's SVG rewrite runs on: every inline <svg>
 * carries the gradient/clip/filter targets its <use> references. */
constexpr char kSvgSwapHost[] =
    "<root xmlns:xlink=\"http://www.w3.org/1999/xlink\">\n"
    "  <p id=\"g\">host text</p>\n"
    "  <svg xmlns=\"http://www.w3.org/2000/svg\" "
    "xmlns:xlink=\"http://www.w3.org/1999/xlink\" id=\"s1\">"
    "<style>.k { fill: url(#g) } .m { stroke: red }</style>"
    "<defs><linearGradient id=\"g\"/><clipPath id=\"cp\"><rect/></clipPath>"
    "<filter id=\"uniq1\"/></defs>"
    "<circle class=\"k m\" fill=\"url(#g)\" clip-path=\"url(#cp)\" "
    "filter=\"url(#uniq1)\"/>"
    "<use xlink:href=\"#g\"/><use href=\"#cp\"/><use xlink:href=\"#uniq1\"/>"
    "<a href=\"http://example.com/#g\"/></svg>\n"
    "  <svg xmlns=\"http://www.w3.org/2000/svg\" "
    "xmlns:xlink=\"http://www.w3.org/1999/xlink\" id=\"mid\">"
    "<defs><rect id=\"solo\"/></defs><use href=\"#solo\"/></svg>\n"
    "  <svg xmlns=\"http://www.w3.org/2000/svg\" "
    "xmlns:xlink=\"http://www.w3.org/1999/xlink\" id=\"s3\">"
    "<style>.k { fill: url(#g) } .m { stroke: red }</style>"
    "<defs><linearGradient id=\"g\"/><clipPath id=\"cp\"><rect/></clipPath>"
    "<filter id=\"uniq3\"/></defs>"
    "<circle class=\"k m\" fill=\"url(#g)\" clip-path=\"url(#cp)\" "
    "filter=\"url(#uniq3)\"/>"
    "<use xlink:href=\"#g\"/><use href=\"#cp\"/><use xlink:href=\"#uniq3\"/>"
    "<a href=\"http://example.com/#g\"/></svg>\n"
    "  <p id=\"tail\">tail text</p>\n"
    "</root>";

std::string SvgRewriteScratch(int idx) {
    char buf[2048];
    std::snprintf(
        buf, sizeof buf,
        "<svg xmlns=\"http://www.w3.org/2000/svg\" "
        "xmlns:xlink=\"http://www.w3.org/1999/xlink\" id=\"s%d_inject_%d\">"
        "<style>.k_inject_%d { fill: url(#g_inject_%d) } "
        ".m_inject_%d { stroke: red }</style>"
        "<defs><linearGradient id=\"g_inject_%d\"/>"
        "<clipPath id=\"cp_inject_%d\"><rect/></clipPath>"
        "<filter id=\"uniq%d_inject_%d\"/></defs>"
        "<circle class=\"k_inject_%d m_inject_%d\" "
        "fill=\"url(#g_inject_%d)\" clip-path=\"url(#cp_inject_%d)\" "
        "filter=\"url(#uniq%d_inject_%d)\"/>"
        "<use xlink:href=\"#g_inject_%d\"/><use href=\"#cp_inject_%d\"/>"
        "<use xlink:href=\"#uniq%d_inject_%d\"/>"
        "<a href=\"http://example.com/#g_inject_%d\"/></svg>",
        idx + 1, idx, idx, idx, idx, idx, idx, idx + 1, idx, idx, idx, idx,
        idx, idx + 1, idx, idx, idx, idx + 1, idx, idx);
    return std::string(buf);
}

/* Walk the subtree reading only what the compact encoding hands back.
 * A truncated first-attribute delta decodes to a wild pointer, so the
 * pool-owned checks run before any attribute field outside the pool is
 * touched — a regression then fails the test instead of SEGV-ing the
 * runner. */
bool AttrsArePoolOwned(LeptrisElement elem, LeptrisMemoryPool* pool,
                       std::string* why) {
    struct leptris_attribute* attr = leptris_element_get_first_attribute(elem);
    for (size_t n = 0; attr; ++n) {
        if (n > 512 || !leptris_pool_contains(pool, attr)) {
            *why = std::string("attribute chain of <") +
                   leptris_element_name(elem) + "> leaves the pool";
            return false;
        }
        if (attr->name_view.length == 0 || !attr->name_view.data ||
            !leptris_pool_contains(pool, attr->name_view.data)) {
            *why = std::string("attribute name of <") +
                   leptris_element_name(elem) + "> is not pool-owned";
            return false;
        }
        attr = leptris_attr_next(attr);
    }
    for (LeptrisElement c = leptris_element_first_child_any(elem); c;
         c = leptris_element_next_sibling_any(c)) {
        if (!AttrsArePoolOwned(c, pool, why)) return false;
    }
    return true;
}

}  // namespace

/* leptris#1866: the standoc SVG-rewrite loop replaces inline <svg>
 * elements one at a time. Each replace parses a scratch document and
 * adopts its root into the host by deep copy (#1528). Once the host
 * pool's sized arena is full, copy allocations spill into tracked
 * malloc extension blocks — on 64-bit hosts often farther from the
 * arena span than int32 can express, so the compact first-attribute
 * delta cannot be stored inline. A raw truncating cast wrote garbage
 * there; decoding produced a wild pointer (blank attribute names in
 * the output, serializer SEGV). The copy must store the edge through
 * the overflow-aware setter so cross-region deltas survive.
 *
 * The sweep parks the bump pointer at every offset on the 8-byte
 * allocation grid so the boundary is guaranteed to fall inside the
 * copy sequence — including between an element struct in the span and
 * its first attribute struct in an extension block. */
TEST(DocumentChildren, AdoptedAttrsStayPoolOwnedAtEveryArenaBoundary) {
    const std::string scratch_xml = SvgRewriteScratch(0);
    size_t crossed = 0;

    for (size_t headroom = 0; headroom <= 4096; headroom += 8) {
        SCOPED_TRACE(::testing::Message() << "arena headroom " << headroom);

        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument host =
            leptris_parse_string(kSvgSwapHost, std::strlen(kSvgSwapHost), &st);
        ASSERT_NE(host, nullptr);

        LeptrisMemoryPool* pool =
            reinterpret_cast<struct leptris_document*>(host)->pool;
        ASSERT_NE(pool, nullptr);
        ASSERT_TRUE(leptris_pool_is_arena_backed(pool));
        ASSERT_NE(pool->arena, nullptr);

        LeptrisElement root = leptris_document_root(host);
        ASSERT_NE(root, nullptr);
        LeptrisElement svg = nullptr;
        for (LeptrisElement c = leptris_element_first_child_any(root); c;
             c = leptris_element_next_sibling_any(c)) {
            if (std::strcmp(leptris_element_name(c), "svg") == 0) {
                svg = c;
                break;
            }
        }
        ASSERT_NE(svg, nullptr);

        const size_t remaining = pool->arena->size - pool->arena->used;
        if (remaining > headroom) {
            ASSERT_NE(leptris_pool_alloc(pool, remaining - headroom),
                      nullptr);
        }

        LeptrisDocument scratch =
            leptris_parse_string(scratch_xml.data(), scratch_xml.size(), &st);
        ASSERT_NE(scratch, nullptr);
        LeptrisElement sroot = leptris_document_root(scratch);
        ASSERT_NE(sroot, nullptr);

        ASSERT_EQ(leptris_element_insert_after(svg, sroot), LEPTRIS_OK);
        /* the rewritten-document query standoc runs on the scratch root */
        LeptrisXPathResult r =
            leptris_xpath_eval(scratch, sroot, ".//*[@id] | ./@id/..");
        ASSERT_NE(r, nullptr);
        leptris_xpath_result_free(r);

        ASSERT_EQ(leptris_element_remove_child(root, svg), LEPTRIS_OK);
        leptris_document_free(scratch);

        /* Either overflow lane counts as having left the sized span:
         * the tracked extension block (allocation-failure fallback) or
         * the arena growth chain (the normal overflow path). */
        if (pool->first_big_alloc || pool->arena_grow_head) ++crossed;

        std::string why;
        const bool owned = AttrsArePoolOwned(root, pool, &why);
        EXPECT_TRUE(owned) << why;
        if (owned) {
            char* ser = leptris_element_serialize(root, nullptr);
            ASSERT_NE(ser, nullptr);
            EXPECT_EQ(std::strstr(ser, "=\"\""), nullptr) << ser;
            EXPECT_EQ(std::strstr(ser, "<use >"), nullptr) << ser;
            EXPECT_NE(std::strstr(ser, "id=\"s1_inject_0\""), nullptr)
                << ser;
            EXPECT_NE(std::strstr(ser, "xlink:href=\"#g_inject_0\""),
                      nullptr)
                << ser;
            leptris_free_string(ser);
        }

        leptris_document_free(host);
    }

    /* The sweep must actually reach extension blocks, or it proves
     * nothing about cross-region deltas. */
    EXPECT_GT(crossed, 0u);
}

/* #2388: a programmatic document (document_create + set_root) has no
 * document-children chain yet. The document-level writers must seed
 * it with the root before splicing, so an epilog comment lands AFTER
 * the root instead of clobbering the head. */
TEST(DocumentChildren, CreateSetRootAddCommentLandsInEpilog) {
    LeptrisDocument doc = leptris_document_create();
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_element_create(doc, "r");
    ASSERT_NE(root, nullptr);
    ASSERT_EQ(leptris_document_set_root(doc, root), LEPTRIS_OK);

    LeptrisNodeRef c = leptris_document_add_comment(doc, "tail");
    ASSERT_NE(c, nullptr);

    char* out = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out, "<r/><!--tail-->") << out;
    leptris_free_string(out);

    /* Chain lists the root first, then the epilog comment. */
    LeptrisNodeRef first = leptris_document_first_child(doc);
    ASSERT_NE(first, nullptr);
    EXPECT_EQ(first, leptris_element_as_node(root));
    EXPECT_EQ(leptris_node_next_sibling(first), c);
    EXPECT_EQ(leptris_node_next_sibling(c), nullptr);
    leptris_document_free(doc);
}

TEST(DocumentChildren, CreateSetRootAddPiLandsInProlog) {
    LeptrisDocument doc = leptris_document_create();
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_element_create(doc, "r");
    ASSERT_NE(root, nullptr);
    ASSERT_EQ(leptris_document_set_root(doc, root), LEPTRIS_OK);

    LeptrisNodeRef p = leptris_document_add_pi(doc, "pre", "x");
    ASSERT_NE(p, nullptr);
    char* out = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out, "<?pre x?><r/>") << out;
    leptris_free_string(out);

    LeptrisNodeRef first = leptris_document_first_child(doc);
    EXPECT_EQ(first, p);
    EXPECT_EQ(leptris_node_next_sibling(p), leptris_element_as_node(root));
    /* A following epilog writer still lands after the root. */
    ASSERT_NE(leptris_document_append_pi(doc, "ep", "y"), nullptr);
    out = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out, "<?pre x?><r/><?ep y?>") << out;
    leptris_free_string(out);
    leptris_document_free(doc);
}

/* #2387: the prolog comment writer — inserts at the end of the PROLOG,
 * exactly like leptris_document_add_pi. */
TEST(DocumentChildren, AddCommentBeforeRootInsertsAtEndOfProlog) {
    const char xml[] = "<!--first--><root/><!--tail-->";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), nullptr);
    ASSERT_NE(doc, nullptr);

    LeptrisNodeRef c = leptris_document_add_comment_before_root(doc, "pre");
    ASSERT_NE(c, nullptr);
    EXPECT_EQ(leptris_node_get_type(c), LEPTRIS_NODE_TYPE_COMMENT);
    EXPECT_EQ(leptris_document_comment_count(doc), 3u);
    EXPECT_STREQ(leptris_document_comment_content(doc, 0), "first");
    EXPECT_STREQ(leptris_document_comment_content(doc, 1), "pre");
    EXPECT_STREQ(leptris_document_comment_content(doc, 2), "tail");

    char* out = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out, "<!--first--><!--pre--><root/><!--tail-->") << out;
    leptris_free_string(out);
    leptris_document_free(doc);
}

TEST(DocumentChildren, CreateSetRootPrologAndEpilogWritersOrder) {
    LeptrisDocument doc = leptris_document_create();
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_element_create(doc, "r");
    ASSERT_NE(root, nullptr);
    ASSERT_EQ(leptris_document_set_root(doc, root), LEPTRIS_OK);

    ASSERT_NE(leptris_document_add_comment_before_root(doc, " pre "),
              nullptr);
    ASSERT_NE(leptris_document_add_pi(doc, "pp", "d"), nullptr);
    ASSERT_NE(leptris_document_add_comment(doc, " tail "), nullptr);
    ASSERT_NE(leptris_document_append_pi(doc, "ep", "e"), nullptr);

    char* out = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out, "<!-- pre --><?pp d?><r/><!-- tail --><?ep e?>")
        << out;
    leptris_free_string(out);
    leptris_document_free(doc);
}

/* #2388: set_root's splice must leave doc_children_tail at the real
 * tail when epilog nodes follow the replaced root — a following
 * epilog writer then appends after them instead of clobbering them. */
TEST(DocumentChildren, SetRootSpliceKeepsEpilogTail) {
    const char xml[] = "<!--pre--><old/><!--epi-->";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), nullptr);
    ASSERT_NE(doc, nullptr);

    LeptrisElement fresh = leptris_element_create(doc, "fresh");
    ASSERT_NE(fresh, nullptr);
    ASSERT_EQ(leptris_document_set_root(doc, fresh), LEPTRIS_OK);

    char* out = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out, "<!--pre--><fresh/><!--epi-->") << out;
    leptris_free_string(out);

    ASSERT_NE(leptris_document_add_comment(doc, "tail"), nullptr);
    out = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out, "<!--pre--><fresh/><!--epi--><!--tail-->") << out;
    leptris_free_string(out);
    leptris_document_free(doc);
}

TEST(DocumentChildren, AddCommentBeforeRootOnRootlessDocument) {
    LeptrisDocument doc = leptris_document_create();
    ASSERT_NE(doc, nullptr);
    ASSERT_NE(leptris_document_add_comment_before_root(doc, "note"),
              nullptr);
    EXPECT_EQ(leptris_document_comment_count(doc), 1u);

    char* out = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out, "<!--note-->") << out;
    leptris_free_string(out);
    leptris_document_free(doc);
}
