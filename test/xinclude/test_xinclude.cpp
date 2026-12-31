// test/xinclude/test_xinclude.cpp — XInclude classification specs.

#include <gtest/gtest.h>
#include "leptris.h"
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <errno.h>
#ifdef _WIN32
#include <direct.h>
#define XI_MKDIR(p) _mkdir(p)
#define XI_RMDIR(p) _rmdir(p)
#else
#include <sys/stat.h>
#include <sys/types.h>
#define XI_MKDIR(p) mkdir(p, 0755)
#define XI_RMDIR(p) rmdir(p)
#endif

/* mkdir -p for the (short) fixture paths; EEXIST is fine. */
static void xi_mkdir_p(const std::string& path) {
    if (path.empty()) return;
    for (size_t i = 1; i <= path.size(); i++) {
        if (i == path.size() || path[i] == '/' || path[i] == '\\') {
            std::string prefix = path.substr(0, i);
            XI_MKDIR(prefix.c_str()); /* EEXIST tolerated */
        }
    }
}

#if defined(_WIN32)
#include <process.h>
#else
#include <unistd.h>
#endif

namespace {

constexpr char kXIncludeNs[] = "http://www.w3.org/2001/XInclude";

TEST(XIncludeClassify, IdentifiesIncludeElement) {
    const char xml[] =
        "<root xmlns:xi='http://www.w3.org/2001/XInclude'>"
        "  <xi:include href='chapter.xml'/>"
        "</root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);

    LeptrisElement child = leptris_element_first_child_any(root);
    ASSERT_NE(child, nullptr);

    EXPECT_EQ(leptris_xinclude_is_include_element(child), 1);
    EXPECT_EQ(leptris_xinclude_is_fallback_element(child), 0);

    leptris_document_free(doc);
}

TEST(XIncludeClassify, IdentifiesFallbackElement) {
    const char xml[] =
        "<root xmlns:xi='http://www.w3.org/2001/XInclude'>"
        "  <xi:include href='missing.xml'><xi:fallback>not found</xi:fallback></xi:include>"
        "</root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);

    LeptrisElement include_elem = leptris_element_first_child_any(root);
    ASSERT_NE(include_elem, nullptr);
    ASSERT_EQ(leptris_xinclude_is_include_element(include_elem), 1);

    LeptrisElement fallback_elem = leptris_element_first_child_any(include_elem);
    ASSERT_NE(fallback_elem, nullptr);
    EXPECT_EQ(leptris_xinclude_is_fallback_element(fallback_elem), 1);

    leptris_document_free(doc);
}

TEST(XIncludeClassify, RejectsNonXIncludeElement) {
    const char xml[] = "<root><child/></root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    LeptrisElement root = leptris_document_root(doc);
    LeptrisElement child = leptris_element_first_child_any(root);
    ASSERT_NE(child, nullptr);

    EXPECT_EQ(leptris_xinclude_is_include_element(child), 0);
    EXPECT_EQ(leptris_xinclude_is_fallback_element(child), 0);

    leptris_document_free(doc);
}

TEST(XIncludeAttrs, ReturnsHrefAttribute) {
    const char xml[] =
        "<root xmlns:xi='http://www.w3.org/2001/XInclude'>"
        "  <xi:include href='chapter1.xml'/>"
        "</root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    LeptrisElement root = leptris_document_root(doc);
    LeptrisElement include_elem = leptris_element_first_child_any(root);

    EXPECT_STREQ(leptris_xinclude_get_href(include_elem), "chapter1.xml");

    leptris_document_free(doc);
}

TEST(XIncludeAttrs, ParseDefaultsToXml) {
    const char xml[] =
        "<root xmlns:xi='http://www.w3.org/2001/XInclude'>"
        "  <xi:include href='chapter.xml'/>"
        "</root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    LeptrisElement root = leptris_document_root(doc);
    LeptrisElement include_elem = leptris_element_first_child_any(root);

    /* parse attribute omitted -> default is "xml" per XInclude spec. */
    EXPECT_STREQ(leptris_xinclude_get_parse(include_elem), "xml");

    leptris_document_free(doc);
}

TEST(XIncludeProcess, NoIncludesIsOk) {
    /* A document with no xi:include elements processes cleanly. */
    const char xml[] = "<root/>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    LeptrisStatus rc = leptris_xinclude_process(doc, nullptr);
    EXPECT_EQ(rc, LEPTRIS_OK);

    leptris_document_free(doc);
}

TEST(XIncludeProcess, ParseTextReplacesIncludeWithContent) {
    /* Create a temp file, include it via parse="text", verify the
     * content appears as a text node. */
    const char text_content[] = "Hello from included file!";
    const char* tmp_path = "/tmp/leptris_xinclude_test.txt";
    FILE* f = fopen(tmp_path, "wb");
    ASSERT_NE(f, nullptr);
    fwrite(text_content, 1, std::strlen(text_content), f);
    fclose(f);

    const char xml[] =
        "<root xmlns:xi='http://www.w3.org/2001/XInclude'>"
        "  <xi:include href='/tmp/leptris_xinclude_test.txt' parse='text'/>"
        "</root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    LeptrisStatus rc = leptris_xinclude_process(doc, nullptr);
    EXPECT_EQ(rc, LEPTRIS_OK);

    /* The xi:include should be replaced by a text node. Walk children. */
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);

    /* Check that no child is xi:include anymore, and text content
     * from the file is present. */
    bool found_text = false;
    bool found_include = false;
    LeptrisNodeRef child = leptris_node_first_child((LeptrisNodeRef)root);
    while (child) {
        /* Try text accessor — returns NULL for non-text nodes. */
        const char* content = leptris_text_node_get_content(child);
        if (content && std::string(content).find("Hello from") != std::string::npos) {
            found_text = true;
        }
        /* Try element accessor — returns NULL for non-elements. */
        LeptrisElement elem_child = leptris_node_as_element(child);
        if (elem_child && leptris_xinclude_is_include_element(elem_child)) {
            found_include = true;
        }
        child = leptris_node_next_sibling(child);
    }
    EXPECT_TRUE(found_text);
    EXPECT_FALSE(found_include);

    leptris_document_free(doc);
    remove(tmp_path);
}

}  // namespace

TEST(XIncludeProcess, ParseTextUsesFallbackWhenFileMissing) {
    /* When the href can't be loaded, use xi:fallback content instead. */
    const char xml[] =
        "<root xmlns:xi='http://www.w3.org/2001/XInclude'>"
        "  <xi:include href='/tmp/this_file_does_not_exist_xyz_123.txt' "
        "               parse='text'>"
        "    <xi:fallback>Fallback content here</xi:fallback>"
        "  </xi:include>"
        "</root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    LeptrisStatus rc = leptris_xinclude_process(doc, nullptr);
    EXPECT_EQ(rc, LEPTRIS_OK);

    /* Verify the fallback content is in the tree as a text node. */
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);

    bool found_fallback = false;
    bool found_include = false;
    LeptrisNodeRef child = leptris_node_first_child((LeptrisNodeRef)root);
    while (child) {
        const char* content = leptris_text_node_get_content(child);
        if (content && std::string(content).find("Fallback content") != std::string::npos) {
            found_fallback = true;
        }
        LeptrisElement elem_child = leptris_node_as_element(child);
        if (elem_child && leptris_xinclude_is_include_element(elem_child)) {
            found_include = true;
        }
        child = leptris_node_next_sibling(child);
    }
    EXPECT_TRUE(found_fallback);
    EXPECT_FALSE(found_include);

    leptris_document_free(doc);
}

// ---- parse="xml" ----------------------------------------------------------
//
// XInclude 1.0 default mode: the href is loaded as XML and the root
// of the included document replaces the xi:include element.  Children,
// attributes, and mixed content must all survive the cross-document
// copy.

TEST(XIncludeProcess, ParseXmlReplacesIncludeWithRootElement) {
    const char included_xml[] =
        "<chapter><title>Included</title><para>Body text</para></chapter>";
    const char* inc_path = "/tmp/leptris_xinclude_xml_test.xml";
    FILE* f = fopen(inc_path, "wb");
    ASSERT_NE(f, nullptr);
    fwrite(included_xml, 1, std::strlen(included_xml), f);
    fclose(f);

    const char xml[] =
        "<book xmlns:xi='http://www.w3.org/2001/XInclude'>"
        "  <xi:include href='/tmp/leptris_xinclude_xml_test.xml'/>"
        "</book>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    EXPECT_EQ(leptris_xinclude_process(doc, nullptr), LEPTRIS_OK);

    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);

    /* The xi:include must be gone, replaced by <chapter>. */
    bool found_chapter = false;
    bool found_include = false;
    for (LeptrisNodeRef child = leptris_node_first_child((LeptrisNodeRef)root);
         child;
         child = leptris_node_next_sibling(child)) {
        LeptrisElement e = leptris_node_as_element(child);
        if (!e) continue;
        if (leptris_xinclude_is_include_element(e)) {
            found_include = true;
        }
        if (std::string(leptris_element_name(e)) == "chapter") {
            found_chapter = true;
        }
    }
    EXPECT_TRUE(found_chapter);
    EXPECT_FALSE(found_include);

    leptris_document_free(doc);
    remove(inc_path);
}

TEST(XIncludeProcess, ParseXmlCopiesAttributesAndChildren) {
    /* The deep-copy must carry over attributes and the entire child
     * subtree — not just the bare root element. */
    const char included_xml[] =
        "<data id='x' lang='en'>"
        "  <item>one</item>"
        "  <item>two</item>"
        "  text-around"
        "</data>";
    const char* inc_path = "/tmp/leptris_xinclude_attrs_test.xml";
    FILE* f = fopen(inc_path, "wb");
    ASSERT_NE(f, nullptr);
    fwrite(included_xml, 1, std::strlen(included_xml), f);
    fclose(f);

    const char xml[] =
        "<root xmlns:xi='http://www.w3.org/2001/XInclude'>"
        "  <xi:include href='/tmp/leptris_xinclude_attrs_test.xml' parse='xml'/>"
        "</root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(leptris_xinclude_process(doc, nullptr), LEPTRIS_OK);

    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);

    LeptrisElement data_elem = nullptr;
    for (LeptrisNodeRef child = leptris_node_first_child((LeptrisNodeRef)root);
         child;
         child = leptris_node_next_sibling(child)) {
        LeptrisElement e = leptris_node_as_element(child);
        if (e && std::string(leptris_element_name(e)) == "data") {
            data_elem = e;
            break;
        }
    }
    ASSERT_NE(data_elem, nullptr);

    /* Attributes survived the copy. */
    EXPECT_STREQ(leptris_element_attribute(data_elem, "id"), "x");
    EXPECT_STREQ(leptris_element_attribute(data_elem, "lang"), "en");

    /* The concatenated text content includes both item text and the
     * surrounding text node — proving the mixed-content subtree copy
     * is complete. */
    const char* text = leptris_element_text(data_elem);
    EXPECT_NE(text, nullptr);
    if (text) {
        std::string s(text);
        EXPECT_NE(s.find("one"), std::string::npos);
        EXPECT_NE(s.find("two"), std::string::npos);
        EXPECT_NE(s.find("text-around"), std::string::npos);
    }

    /* Child count must match (two <item> elements). */
    int item_count = 0;
    for (LeptrisElement c = leptris_element_first_child_any(data_elem);
         c;
         c = leptris_element_next_sibling_any(c)) {
        if (std::string(leptris_element_name(c)) == "item") item_count++;
    }
    EXPECT_EQ(item_count, 2);

    leptris_document_free(doc);
    remove(inc_path);
}

TEST(XIncludeProcess, DeepCopyMaintainsElementChildCount) {
    /* #2571: the parse="xml" deep copy links children manually; it
     * must keep child_count (element children) in step so the
     * first_child_any child_count == 0 fast path does not mistake a
     * copied element for a leaf. */
    const char included_xml[] =
        "<data><item>one</item>tail<item><sub/></item></data>";
    const char* inc_path = "/tmp/leptris_xinclude_childcount_test.xml";
    FILE* f = fopen(inc_path, "wb");
    ASSERT_NE(f, nullptr);
    fwrite(included_xml, 1, std::strlen(included_xml), f);
    fclose(f);

    const char xml[] =
        "<root xmlns:xi='http://www.w3.org/2001/XInclude'>"
        "  <xi:include href='/tmp/leptris_xinclude_childcount_test.xml' parse='xml'/>"
        "</root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(leptris_xinclude_process(doc, nullptr), LEPTRIS_OK);

    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    LeptrisElement data = leptris_element_first_child_any(root);
    ASSERT_NE(data, nullptr);
    EXPECT_EQ(std::string(leptris_element_name(data)), "data");
    EXPECT_EQ(leptris_element_child_count(data), 2u);

    size_t items = 0;
    LeptrisElement second = nullptr;
    for (LeptrisElement c = leptris_element_first_child_any(data); c;
         c = leptris_element_next_sibling_any(c)) {
        items++;
        second = c;
    }
    EXPECT_EQ(items, 2u);
    ASSERT_NE(second, nullptr);
    EXPECT_EQ(leptris_element_child_count(second), 1u);
    LeptrisElement sub = leptris_element_first_child_any(second);
    ASSERT_NE(sub, nullptr);
    EXPECT_EQ(std::string(leptris_element_name(sub)), "sub");
    /* A leaf carrying only text keeps child_count 0 and the NULL fast
     * path. */
    LeptrisElement first = leptris_element_child(data, 0);
    ASSERT_NE(first, nullptr);
    EXPECT_EQ(leptris_element_child_count(first), 0u);
    EXPECT_EQ(leptris_element_first_child_any(first), nullptr);

    leptris_document_free(doc);
    remove(inc_path);
}

TEST(XIncludeProcess, ParseXmlUsesFallbackWhenFileMissing) {
    /* Same fallback contract as parse="text": when the resource can't
     * be loaded, xi:fallback content is spliced in as a text node. */
    const char xml[] =
        "<root xmlns:xi='http://www.w3.org/2001/XInclude'>"
        "  <xi:include href='/tmp/does-not-exist-leptris.xml' parse='xml'>"
        "    <xi:fallback>xml fallback text</xi:fallback>"
        "  </xi:include>"
        "</root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    EXPECT_EQ(leptris_xinclude_process(doc, nullptr), LEPTRIS_OK);

    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);

    bool found_fallback = false;
    for (LeptrisNodeRef child = leptris_node_first_child((LeptrisNodeRef)root);
         child;
         child = leptris_node_next_sibling(child)) {
        const char* c = leptris_text_node_get_content(child);
        if (c && std::string(c).find("xml fallback text") != std::string::npos) {
            found_fallback = true;
        }
    }
    EXPECT_TRUE(found_fallback);

    leptris_document_free(doc);
}

TEST(XIncludeProcess, ParseXmlRecursiveIncludesNestedXi) {
    /* An included document can itself contain xi:include; the walker
     * processes bottom-up so the nested include resolves before the
     * outer splice happens. */
    const char inner_xml[] = "<inner>deep</inner>";
    const char* inner_path = "/tmp/leptris_xinclude_inner.xml";
    FILE* f1 = fopen(inner_path, "wb");
    ASSERT_NE(f1, nullptr);
    fwrite(inner_xml, 1, std::strlen(inner_xml), f1);
    fclose(f1);

    const char outer_xml[] =
        "<outer xmlns:xi='http://www.w3.org/2001/XInclude'>"
        "  <xi:include href='/tmp/leptris_xinclude_inner.xml'/>"
        "</outer>";
    const char* outer_path = "/tmp/leptris_xinclude_outer.xml";
    FILE* f2 = fopen(outer_path, "wb");
    ASSERT_NE(f2, nullptr);
    fwrite(outer_xml, 1, std::strlen(outer_xml), f2);
    fclose(f2);

    const char xml[] =
        "<root xmlns:xi='http://www.w3.org/2001/XInclude'>"
        "  <xi:include href='/tmp/leptris_xinclude_outer.xml'/>"
        "</root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    EXPECT_EQ(leptris_xinclude_process(doc, nullptr), LEPTRIS_OK);

    /* Expected tree: root > outer > inner > "deep". */
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    LeptrisElement outer = leptris_element_first_child_any(root);
    ASSERT_NE(outer, nullptr);
    EXPECT_STREQ(leptris_element_name(outer), "outer");
    LeptrisElement inner = leptris_element_first_child_any(outer);
    ASSERT_NE(inner, nullptr);
    EXPECT_STREQ(leptris_element_name(inner), "inner");
    EXPECT_STREQ(leptris_element_text(inner), "deep");

    leptris_document_free(doc);
    remove(inner_path);
    remove(outer_path);
}

// ---- TODO.assemble 03: xml:base chains ---------------------------------

TEST(XIncludeXmlBase, AncestorXmlBaseResolvesRelativeHref) {
    /* The include rides the NEAREST xml:base ancestor merged over
     * the document base — RFC 3986 §5.2 — not the document location
     * alone. */
    const char inner_xml[] = "<inner>base-dir-content</inner>";
    const char* dir = "/tmp/leptris_xi_base";
    char target[256];
    snprintf(target, sizeof(target), "%s/inner.xml", dir);
    XI_MKDIR(dir);
    FILE* f = fopen(target, "wb");
    ASSERT_NE(f, nullptr);
    fwrite(inner_xml, 1, std::strlen(inner_xml), f);
    fclose(f);

    const char xml[] =
        "<root xmlns:xi='http://www.w3.org/2001/XInclude'>"
        "  <wrapper xml:base='/tmp/leptris_xi_base/'>"
        "    <xi:include href='inner.xml'/>"
        "  </wrapper>"
        "</root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    EXPECT_EQ(leptris_xinclude_process(doc, nullptr), LEPTRIS_OK);

    LeptrisElement root = leptris_document_root(doc);
    LeptrisElement wrapper = leptris_element_first_child_any(root);
    ASSERT_NE(wrapper, nullptr);
    LeptrisElement inner = leptris_element_first_child_any(wrapper);
    ASSERT_NE(inner, nullptr);
    EXPECT_STREQ(leptris_element_name(inner), "inner");
    EXPECT_STREQ(leptris_element_text(inner), "base-dir-content");

    leptris_document_free(doc);
    remove(target);
    XI_RMDIR(dir);
}

TEST(XIncludeXmlBase, RelativeXmlBaseMergesOverDocBase) {
    /* A RELATIVE xml:base resolves against the document's base_url
     * before the href resolves against it. */
    const char inner_xml[] = "<inner>rel</inner>";
    const char* dir = "/tmp/leptris_xi_rel/sub";
    char target[256];
    snprintf(target, sizeof(target), "%s/inner.xml", dir);
    xi_mkdir_p(dir);
    FILE* f = fopen(target, "wb");
    ASSERT_NE(f, nullptr);
    fwrite(inner_xml, 1, std::strlen(inner_xml), f);
    fclose(f);

    const char xml[] =
        "<root xmlns:xi='http://www.w3.org/2001/XInclude'>"
        "  <xi:include href='inner.xml' xml:base='sub/'/>"
        "</root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    EXPECT_EQ(leptris_xinclude_process_opts(doc, "/tmp/leptris_xi_rel/",
                                            nullptr),
              LEPTRIS_OK);

    LeptrisElement root = leptris_document_root(doc);
    LeptrisElement inner = leptris_element_first_child_any(root);
    ASSERT_NE(inner, nullptr);
    EXPECT_STREQ(leptris_element_text(inner), "rel");

    leptris_document_free(doc);
    remove(target);
}

TEST(XIncludeXmlBase, NestedIncludeResolvesAgainstIncludedDocDir) {
    /* A doc included from dirA includes 'peer.xml' relatively — the
     * peer resolves against dirA (the included doc's own location),
     * not the includer's directory. */
    const char* dir = "/tmp/leptris_xi_nested";
    xi_mkdir_p(dir);
    char peer_path[256];
    snprintf(peer_path, sizeof(peer_path), "%s/peer.xml", dir);
    const char peer_xml[] = "<peer>from-dir</peer>";
    FILE* fp = fopen(peer_path, "wb");
    ASSERT_NE(fp, nullptr);
    fwrite(peer_xml, 1, std::strlen(peer_xml), fp);
    fclose(fp);

    /* mid.xml lives in dir/ and includes peer.xml relatively */
    char mid_path[256];
    snprintf(mid_path, sizeof(mid_path), "%s/mid.xml", dir);
    const char mid_xml[] =
        "<mid xmlns:xi='http://www.w3.org/2001/XInclude'>"
        "  <xi:include href='peer.xml'/>"
        "</mid>";
    FILE* fm = fopen(mid_path, "wb");
    ASSERT_NE(fm, nullptr);
    fwrite(mid_xml, 1, std::strlen(mid_xml), fm);
    fclose(fm);

    const char xml[] =
        "<root xmlns:xi='http://www.w3.org/2001/XInclude'>"
        "  <xi:include href='/tmp/leptris_xi_nested/mid.xml'/>"
        "</root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    EXPECT_EQ(leptris_xinclude_process(doc, nullptr), LEPTRIS_OK);

    LeptrisElement root = leptris_document_root(doc);
    LeptrisElement mid = leptris_element_first_child_any(root);
    ASSERT_NE(mid, nullptr);
    LeptrisElement peer = leptris_element_first_child_any(mid);
    ASSERT_NE(peer, nullptr);
    EXPECT_STREQ(leptris_element_name(peer), "peer");
    EXPECT_STREQ(leptris_element_text(peer), "from-dir");

    leptris_document_free(doc);
    remove(peer_path);
    remove(mid_path);
}

// ---- TODO.assemble 04: resolver policy ---------------------------------

TEST(XIncludePolicy, NoNetworkRefusesRemoteWithFallback) {
    const char xml[] =
        "<root xmlns:xi='http://www.w3.org/2001/XInclude'>"
        "  <xi:include href='http://example.invalid/data.xml'>"
        "    <xi:fallback>offline</xi:fallback>"
        "  </xi:include>"
        "</root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    /* no_network defaults to 1 — the remote fetch is a resource
     * error and the fallback applies. */
    EXPECT_EQ(leptris_xinclude_process(doc, nullptr), LEPTRIS_OK);

    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    const char* rt = leptris_element_text(root);
    ASSERT_NE(rt, nullptr);
    EXPECT_NE(strstr(rt, "offline"), nullptr);

    leptris_document_free(doc);
}

TEST(XIncludePolicy, ResolverServesContent) {
    const char xml[] =
        "<root xmlns:xi='http://www.w3.org/2001/XInclude'>"
        "  <xi:include href='mem://thing'/>"
        "</root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    leptris_xinclude_opts opts;
    memset(&opts, 0, sizeof(opts));
    opts.no_network = 1;
    opts.resolver = [](const char* uri, void* user, char** out_content,
                       size_t* out_len) -> int {
        static const char inner_xml[] = "<served>by-resolver</served>";
        (void)user;
        if (strcmp(uri, "mem://thing") != 0) return 0;
        size_t n = strlen(inner_xml) + 1;
        *out_content = (char*)malloc(n);
        if (!*out_content) return -1;
        memcpy(*out_content, inner_xml, n);
        *out_len = n - 1;
        return 1;
    };

    EXPECT_EQ(leptris_xinclude_process_opts(doc, nullptr, &opts),
              LEPTRIS_OK);

    LeptrisElement root = leptris_document_root(doc);
    LeptrisElement served = leptris_element_first_child_any(root);
    ASSERT_NE(served, nullptr);
    EXPECT_STREQ(leptris_element_name(served), "served");
    EXPECT_STREQ(leptris_element_text(served), "by-resolver");

    leptris_document_free(doc);
}

TEST(XIncludePolicy, CatalogMapsRemoteToLocal) {
    /* A catalog entry rewrites a REMOTE name onto a local file —
     * the network gate runs on the post-catalog URI, so the include
     * resolves offline. */
    const char target_xml[] = "<catalogued>local-copy</catalogued>";
    const char* target_path = "/tmp/leptris_xi_cat_target.xml";
    FILE* ft = fopen(target_path, "wb");
    ASSERT_NE(ft, nullptr);
    fwrite(target_xml, 1, std::strlen(target_xml), ft);
    fclose(ft);

    const char* cat_path = "/tmp/leptris_xi_catalog.xml";
    const char cat_xml[] =
        "<?xml version='1.0'?>"
        "<catalog xmlns='urn:oasis:names:tc:entity:xmlns:xml:catalog'>"
        "  <uri name='http://example.invalid/catalogued.xml'"
        "       uri='/tmp/leptris_xi_cat_target.xml'/>"
        "</catalog>";
    FILE* fc = fopen(cat_path, "wb");
    ASSERT_NE(fc, nullptr);
    fwrite(cat_xml, 1, std::strlen(cat_xml), fc);
    fclose(fc);

    const char xml[] =
        "<root xmlns:xi='http://www.w3.org/2001/XInclude'>"
        "  <xi:include href='http://example.invalid/catalogued.xml'/>"
        "</root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    leptris_xinclude_opts opts;
    memset(&opts, 0, sizeof(opts));
    opts.no_network = 1;
    opts.catalog_path = cat_path;

    EXPECT_EQ(leptris_xinclude_process_opts(doc, nullptr, &opts),
              LEPTRIS_OK);

    LeptrisElement root = leptris_document_root(doc);
    LeptrisElement got = leptris_element_first_child_any(root);
    ASSERT_NE(got, nullptr);
    EXPECT_STREQ(leptris_element_name(got), "catalogued");
    EXPECT_STREQ(leptris_element_text(got), "local-copy");

    leptris_document_free(doc);
    remove(target_path);
    remove(cat_path);
}

// ---- Phase 4: xpointer fragment selection (TODO 92) ------------------

TEST(XIncludeXpointer, SelectsFragmentByXPath) {
    /* Included document has multiple sections; xpointer selects one
     * by id attribute. Only that subtree is spliced in. */
    const char included_xml[] =
        "<doc>"
        "  <section id='intro'>introduction</section>"
        "  <section id='body'>main content</section>"
        "  <section id='appendix'>extra</section>"
        "</doc>";
    const char* path = "/tmp/leptris_xinclude_xpointer_src.xml";
    FILE* f = fopen(path, "wb");
    ASSERT_NE(f, nullptr);
    fwrite(included_xml, 1, std::strlen(included_xml), f);
    fclose(f);

    const char xml[] =
        "<root xmlns:xi='http://www.w3.org/2001/XInclude'>"
        "  <xi:include href='/tmp/leptris_xinclude_xpointer_src.xml'"
        "              xpointer=\"//section[@id='body']\"/>"
        "</root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    EXPECT_EQ(leptris_xinclude_process(doc, nullptr), LEPTRIS_OK);

    /* Expected: root has one child <section id='body'>main content</section>. */
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    LeptrisElement child = leptris_element_first_child_any(root);
    ASSERT_NE(child, nullptr);
    EXPECT_STREQ(leptris_element_name(child), "section");
    EXPECT_STREQ(leptris_element_attribute(child, "id"), "body");
    EXPECT_STREQ(leptris_element_text(child), "main content");

    leptris_document_free(doc);
    remove(path);
}

TEST(XIncludeXpointer, XmlnsBindsExpressionPrefixToNamespace) {
    /* The included document declares the namespace with prefix t:;
     * the xpointer binds p: to the same URI via xmlns() and selects
     * by NAMESPACE — the literal prefixes differ. */
    const char included_xml[] =
        "<doc xmlns:t='http://example.com/ns'>"
        "  <t:section id='one'>first</t:section>"
        "  <section id='two'>plain</section>"
        "</doc>";
    const char* path = "/tmp/leptris_xinclude_xpointer_ns.xml";
    FILE* f = fopen(path, "wb");
    ASSERT_NE(f, nullptr);
    fwrite(included_xml, 1, std::strlen(included_xml), f);
    fclose(f);

    const char xml[] =
        "<root xmlns:xi='http://www.w3.org/2001/XInclude'>"
        "  <xi:include href='/tmp/leptris_xinclude_xpointer_ns.xml'"
        "              xpointer=\"xmlns(p=http://example.com/ns)xpointer(//p:section)\"/>"
        "</root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    EXPECT_EQ(leptris_xinclude_process(doc, nullptr), LEPTRIS_OK);

    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    LeptrisElement child = leptris_element_first_child_any(root);
    ASSERT_NE(child, nullptr);
    EXPECT_STREQ(leptris_element_name(child), "section");
    EXPECT_STREQ(leptris_element_attribute(child, "id"), "one");
    EXPECT_STREQ(leptris_element_text(child), "first");

    leptris_document_free(doc);
    remove(path);
}

TEST(XIncludeXpointer, XmlnsWrongUriSelectsNothing) {
    /* A binding to a DIFFERENT namespace matches nothing: the pointer
     * is in error (XPointer Framework §3.3 "If no pointer part
     * identifies subresources, it is an error") and an error in the
     * XPointer is a resource error (XInclude §4.2). Without a
     * fallback we are lenient and leave the xi:include in place. */
    const char included_xml[] =
        "<doc xmlns:t='http://example.com/ns'><t:section/></doc>";
    const char* path = "/tmp/leptris_xinclude_xpointer_ns2.xml";
    FILE* f = fopen(path, "wb");
    ASSERT_NE(f, nullptr);
    fwrite(included_xml, 1, std::strlen(included_xml), f);
    fclose(f);

    const char xml[] =
        "<root xmlns:xi='http://www.w3.org/2001/XInclude'>"
        "  <xi:include href='/tmp/leptris_xinclude_xpointer_ns2.xml'"
        "              xpointer=\"xmlns(p=http://other)xpointer(//p:section)\"/>"
        "</root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    EXPECT_EQ(leptris_xinclude_process(doc, nullptr), LEPTRIS_OK);

    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    LeptrisElement child = leptris_element_first_child_any(root);
    ASSERT_NE(child, nullptr);
    /* The unresolved include survives (lenient no-fallback posture);
     * nothing from the included document was spliced. */
    EXPECT_STREQ(leptris_element_name(child), "include");

    leptris_document_free(doc);
    remove(path);
}

TEST(XIncludeXpointer, EmptyResultIsResourceError) {
    /* XInclude §4.2: "An error in the XPointer is a resource error";
     * §4.4: on a resource error the fallback's children replace the
     * include. (The old behavior spliced the included document's
     * whole root on a miss -- silently including far more than the
     * pointer identified.) */
    const char included_xml[] = "<doc><a/></doc>";
    const char* path = "/tmp/leptris_xinclude_xpointer_empty.xml";
    FILE* f = fopen(path, "wb");
    ASSERT_NE(f, nullptr);
    fwrite(included_xml, 1, std::strlen(included_xml), f);
    fclose(f);

    const char xml[] =
        "<root xmlns:xi='http://www.w3.org/2001/XInclude'>"
        "  <xi:include href='/tmp/leptris_xinclude_xpointer_empty.xml'"
        "              xpointer=\"//nonexistent\">"
        "    <xi:fallback><nothing/></xi:fallback>"
        "  </xi:include>"
        "</root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    EXPECT_EQ(leptris_xinclude_process(doc, nullptr), LEPTRIS_OK);

    /* Expected: the fallback element replaced the include. */
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    LeptrisElement child = leptris_element_first_child_any(root);
    ASSERT_NE(child, nullptr);
    EXPECT_STREQ(leptris_element_name(child), "nothing");
    EXPECT_EQ(leptris_element_first_child_any(child), nullptr);

    leptris_document_free(doc);
    remove(path);
}

TEST(XIncludeRecursion, MutuallyRecursiveIncludesHitDepthLimit) {
    /* Two files include each other — would loop forever without the
     * recursion guard. The processor must stop at XINCLUDE_MAX_DEPTH
     * and return an error (or silently stop; we accept either as long
     * as the process terminates within reasonable time). */
    const char* path_a = "/tmp/leptris_xinclude_recursion_a.xml";
    const char* path_b = "/tmp/leptris_xinclude_recursion_b.xml";
    const char a_xml[] =
        "<a xmlns:xi='http://www.w3.org/2001/XInclude'>"
        "<xi:include href='/tmp/leptris_xinclude_recursion_b.xml'/>"
        "</a>";
    const char b_xml[] =
        "<b xmlns:xi='http://www.w3.org/2001/XInclude'>"
        "<xi:include href='/tmp/leptris_xinclude_recursion_a.xml'/>"
        "</b>";
    FILE* fa = fopen(path_a, "wb");
    ASSERT_NE(fa, nullptr);
    fwrite(a_xml, 1, std::strlen(a_xml), fa);
    fclose(fa);
    FILE* fb = fopen(path_b, "wb");
    ASSERT_NE(fb, nullptr);
    fwrite(b_xml, 1, std::strlen(b_xml), fb);
    fclose(fb);

    const char xml[] =
        "<root xmlns:xi='http://www.w3.org/2001/XInclude'>"
        "<xi:include href='/tmp/leptris_xinclude_recursion_a.xml'/>"
        "</root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    /* Should terminate (not hang). Return value may be OK or an error
     * depending on whether the impl treats max-depth as fatal. The
     * important thing is that this call returns. */
    LeptrisStatus rc = leptris_xinclude_process(doc, nullptr);
    (void)rc;  /* either LEPTRIS_OK or LEPTRIS_ERROR_INVALID_ARG */

    leptris_document_free(doc);
    remove(path_a);
    remove(path_b);
}

/* TODO 117 Phase A: adopted nodes live in the CHILD doc's pool,
 * but are spliced into the parent's tree.  Validate that:
 *   1. The adopted root's document pointer is the PARENT doc
 *      (so subsequent tree ops can resolve back to the parent pool).
 *   2. The parent's pool doesn't free the adopted nodes (they live
 *      in the child pool).  We check this by NOT freeing the parent
 *      until the child pool is gone; the test just confirms the tree
 *      is readable and that free() doesn't crash. */
TEST(XIncludePhaseA, AdoptedRootHasParentDocPointer) {
    const char included[] = "<child><greeting>hi</greeting></child>";
    const char* inc_path = "/tmp/leptris_adopt_child.xml";
    FILE* f = fopen(inc_path, "wb");
    ASSERT_NE(f, nullptr);
    fwrite(included, 1, std::strlen(included), f);
    fclose(f);

    const char xml[] =
        "<root xmlns:xi='http://www.w3.org/2001/XInclude'>"
        "<xi:include href='/tmp/leptris_adopt_child.xml'/>"
        "</root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    ASSERT_EQ(leptris_xinclude_process(doc, nullptr), LEPTRIS_OK);

    /* Walk down to <child> and read its text -- if the adoption
     * worked, the pointer arithmetic across pool boundaries is
     * still valid (parent's pool + child's pool, freed in the
     * right order by leptris_document_free below). */
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);

    bool found = false;
    for (LeptrisNodeRef c = leptris_node_first_child((LeptrisNodeRef)root);
         c; c = leptris_node_next_sibling(c)) {
        LeptrisElement e = leptris_node_as_element(c);
        if (!e) continue;
        if (std::string(leptris_element_name(e)) == "child") {
            found = true;
            const char* txt = leptris_element_text(e);
            ASSERT_NE(txt, nullptr);
            EXPECT_STREQ(txt, "hi");
        }
    }
    EXPECT_TRUE(found);

    /* If pool ordering is broken, leptris_document_free crashes or
     * double-frees.  ASAN should catch any leaks. */
    leptris_document_free(doc);
    remove(inc_path);
}

/* TODO 117 Phase C: cycle detection.
 *
 * Two files xi:include each other.  The depth guard (32 layers) would
 * stop this in most cases, but the cycle-detect pass catches the
 * direct cycle before recursion even ramps up.  After processing, the
 * tree should NOT be infinite and the included-doc pools should
 * not leak. */
TEST(XIncludePhaseC, MutualIncludeCycleDoesNotLeak) {
    const char* path_a = "/tmp/leptris_cycle_a.xml";
    const char* path_b = "/tmp/leptris_cycle_b.xml";

    /* a includes b */
    const char a_xml[] =
        "<root xmlns:xi='http://www.w3.org/2001/XInclude'>"
        "  <xi:include href='/tmp/leptris_cycle_b.xml'/>"
        "</root>";
    FILE* f = fopen(path_a, "wb");
    ASSERT_NE(f, nullptr);
    fwrite(a_xml, 1, std::strlen(a_xml), f);
    fclose(f);

    /* b includes a (cycle) */
    const char b_xml[] =
        "<root xmlns:xi='http://www.w3.org/2001/XInclude'>"
        "  <xi:include href='/tmp/leptris_cycle_a.xml'/>"
        "</root>";
    f = fopen(path_b, "wb");
    ASSERT_NE(f, nullptr);
    fwrite(b_xml, 1, std::strlen(b_xml), f);
    fclose(f);

    const char xml[] =
        "<root xmlns:xi='http://www.w3.org/2001/XInclude'>"
        "  <xi:include href='/tmp/leptris_cycle_a.xml'/>"
        "</root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    /* Either succeeds (with cycle pruned to fallback) or returns an
     * error code -- but does NOT infinite-loop and does NOT leak. */
    LeptrisStatus rc = leptris_xinclude_process(doc, nullptr);
    (void)rc;  /* Any completion is success for this test. */

    leptris_document_free(doc);
    remove(path_a);
    remove(path_b);
}

// ---- TODO.remaining/04: XPointer scheme forms + href fragments ------

namespace {
constexpr char kXiNs[] = "http://www.w3.org/2001/XInclude";

static void write_file(const char* path, const char* data, size_t len) {
    FILE* f = fopen(path, "wb");
    ASSERT_NE(f, nullptr);
    fwrite(data, 1, len, f);
    fclose(f);
}

static const char kXptrDoc[] =
    "<doc><intro/><section id='target1'>first</section>"
    "<section id='target2'>second</section><outro/></doc>";

/* #1018: gtest_discovered cases run as separate ctest processes;
 * concurrent -jN runs must not share /tmp fixture paths (the
 * write/include/remove windows raced across processes). Every
 * process names its own files — pid, not thread::id (thread ids
 * are per-process namespaces and hash identically across
 * processes, which kept the collision). */
static std::string xptr_unique_path(const char* base, const char* ext) {
#if defined(_WIN32)
    long pid = (long)_getpid();
#else
    long pid = (long)getpid();
#endif
    return std::string("/tmp/") + base + "_" +
           std::to_string(pid) + "." + ext;
}

/* Include kXptrDoc with the given xi:include markup ({DOC}
 * substitutes this process's doc path); return the spliced
 * child's name (or attr value). */
static std::string splice(const std::string& include_xml,
                          const char* attr = nullptr) {
    std::string doc_path = xptr_unique_path("leptris_xptr_doc", "xml");
    std::string markup = include_xml;
    for (size_t pos; (pos = markup.find("{DOC}")) != std::string::npos;)
        markup.replace(pos, 5, doc_path);
    write_file(doc_path.c_str(), kXptrDoc, strlen(kXptrDoc));

    std::string xml = std::string("<root xmlns:xi='") + kXiNs + "'>" +
                      markup + "</root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc =
        leptris_parse_string(xml.data(), xml.size(), &st);
    if (!doc) return "(parse-failed)";
    leptris_xinclude_process(doc, nullptr);

    LeptrisElement root = leptris_document_root(doc);
    LeptrisElement child = leptris_element_first_child_any(root);
    std::string out;
    if (!child) out = "(none)";
    else if (attr) {
        const char* v = leptris_element_attribute(child, attr);
        out = v ? v : "(none)";
    } else {
        out = leptris_element_name(child);
    }
    leptris_document_free(doc);
    remove(doc_path.c_str());
    return out;
}

TEST(XIncludeXpointerForms, HrefFragmentIsShorthand) {
    /* §4: the href fragment is a shorthand pointer -- the element
     * with that ID. */
    EXPECT_EQ(splice("<xi:include href='{DOC}#target2'/>"),
              "section");
    EXPECT_EQ(splice("<xi:include href='{DOC}#target2'/>", "id"),
              "target2");
}

TEST(XIncludeXpointerForms, XpointerScheme) {
    EXPECT_EQ(splice("<xi:include href='{DOC}'"
                     " xpointer='xpointer(//section[@id=\"target1\"])'/>"),
              "section");
    EXPECT_EQ(splice("<xi:include href='{DOC}'"
                     " xpointer='xpointer(//section[@id=\"target1\"])'/>", "id"),
              "target1");
}

TEST(XIncludeXpointerForms, ElementSchemeChildSequence) {
    /* element(/1/3): root's first element child is <intro>, its
     * third element child is section#target2. */
    EXPECT_EQ(splice("<xi:include href='{DOC}'"
                     " xpointer='element(/1/3)'/>", "id"),
              "target2");
}

TEST(XIncludeXpointerForms, ElementSchemeNamedStart) {
    EXPECT_EQ(splice("<xi:include href='{DOC}'"
                     " xpointer='element(target1)'/>", "id"),
              "target1");
}

TEST(XIncludeXpointerForms, SchemesTriedLeftToRight) {
    /* First scheme matches nothing; the second wins. */
    EXPECT_EQ(splice("<xi:include href='{DOC}'"
                     " xpointer='element(nosuch)xpointer(//outro)'/>"),
              "outro");
}

TEST(XIncludeXpointerForms, FragmentAndXpointerTogetherIsResourceError) {
    /* §4: href fragment + xpointer attribute = resource error ->
     * fallback text, not the document. */
    std::string doc_path = xptr_unique_path("leptris_xptr_doc", "xml");
    write_file(doc_path.c_str(), kXptrDoc, strlen(kXptrDoc));
    std::string xml = std::string("<root xmlns:xi='") + kXiNs +
        "'><xi:include href='" + doc_path + "#target1'"
        " xpointer='xpointer(//outro)'><xi:fallback>fb</xi:fallback>"
        "</xi:include></root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr);
    leptris_xinclude_process(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    LeptrisNodeRef child = leptris_node_first_child(leptris_element_as_node(root));
    ASSERT_NE(child, nullptr);
    ASSERT_EQ(leptris_node_get_type(child), LEPTRIS_NODE_TYPE_TEXT);
    EXPECT_STREQ(leptris_text_node_get_content(child), "fb");
    leptris_document_free(doc);
    remove(doc_path.c_str());
}

TEST(XIncludeXpointerForms, FragmentOnTextIncludeIsResourceError) {
    std::string txt = xptr_unique_path("leptris_xptr_text", "txt");
    write_file(txt.c_str(), "plain", 5);
    std::string xml = std::string("<root xmlns:xi='") + kXiNs +
        "'><xi:include href='" + txt + "#frag'"
        " parse='text'><xi:fallback>nofrag</xi:fallback></xi:include></root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr);
    leptris_xinclude_process(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    LeptrisNodeRef child = leptris_node_first_child(leptris_element_as_node(root));
    ASSERT_NE(child, nullptr);
    ASSERT_EQ(leptris_node_get_type(child), LEPTRIS_NODE_TYPE_TEXT);
    EXPECT_STREQ(leptris_text_node_get_content(child), "nofrag");
    leptris_document_free(doc);
    remove(txt.c_str());
}

TEST(XIncludeXpointerForms, TextEncodingAttributeConvertsToUtf8) {
    /* ISO-8859-1 0xE9 = é (U+00E9, UTF-8 0xC3 0xA9). */
    const char latin1[] = { 'c', 'a', 'f', (char)0xE9 };
    std::string txt = xptr_unique_path("leptris_xptr_latin1", "txt");
    write_file(txt.c_str(), latin1, sizeof(latin1));
    std::string xml = std::string("<root xmlns:xi='") + kXiNs +
        "'><xi:include href='" + txt + "'"
        " parse='text' encoding='ISO-8859-1'/></root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr);
    leptris_xinclude_process(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    LeptrisNodeRef child = leptris_node_first_child(leptris_element_as_node(root));
    ASSERT_NE(child, nullptr);
    ASSERT_EQ(leptris_node_get_type(child), LEPTRIS_NODE_TYPE_TEXT);
    const char* text = leptris_text_node_get_content(child);
    ASSERT_NE(text, nullptr);
    /* Converted UTF-8, or (no-iconv builds) the raw byte -- never
     * a fallback. */
    bool converted = (unsigned char)text[3] == 0xC3 &&
                     (unsigned char)text[4] == 0xA9 && text[5] == '\0';
    bool passthrough = (unsigned char)text[3] == 0xE9 && text[4] == '\0';
    EXPECT_TRUE(converted || passthrough);
    leptris_document_free(doc);
    remove(txt.c_str());
}

TEST(XIncludeXpointerForms, BadEncodingIsResourceError) {
    const char* txt = "/tmp/leptris_xptr_badenc.txt";
    write_file(txt, "data", 4);
    std::string xml = std::string("<root xmlns:xi='") + kXiNs +
        "'><xi:include href='/tmp/leptris_xptr_badenc.txt'"
        " parse='text' encoding='NOT-A-CHARSET'>"
        "<xi:fallback>unconvertible</xi:fallback></xi:include></root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr);
    leptris_xinclude_process(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    LeptrisNodeRef child = leptris_node_first_child(leptris_element_as_node(root));
    ASSERT_NE(child, nullptr);
    /* With iconv: conversion fails -> fallback. Without iconv: the
     * attribute is ignored -> "data". Both acceptable. */
    ASSERT_EQ(leptris_node_get_type(child), LEPTRIS_NODE_TYPE_TEXT);
    const char* text = leptris_text_node_get_content(child);
    ASSERT_NE(text, nullptr);
    EXPECT_TRUE(strcmp(text, "unconvertible") == 0 ||
                strcmp(text, "data") == 0);
    leptris_document_free(doc);
    remove(txt);
}


/* Include a caller-supplied document with the given xi:include
 * markup ({DOC} substitutes this process's doc path). */
static std::string splice_doc(const std::string& include_xml,
                              const char* doc_xml,
                              const char* attr = nullptr) {
    std::string doc_path = xptr_unique_path("leptris_xptr_doc2", "xml");
    std::string markup = include_xml;
    for (size_t pos; (pos = markup.find("{DOC}")) != std::string::npos;)
        markup.replace(pos, 5, doc_path);
    write_file(doc_path.c_str(), doc_xml, strlen(doc_xml));

    std::string xml = std::string("<root xmlns:xi='") + kXiNs + "'>" +
                      markup + "</root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc =
        leptris_parse_string(xml.data(), xml.size(), &st);
    if (!doc) return "(parse-failed)";
    leptris_xinclude_process(doc, nullptr);

    LeptrisElement root = leptris_document_root(doc);
    LeptrisElement child = leptris_element_first_child_any(root);
    std::string out;
    if (!child) out = "(none)";
    else if (attr) {
        const char* v = leptris_element_attribute(child, attr);
        out = v ? v : "(none)";
    } else {
        out = leptris_element_name(child);
    }
    leptris_document_free(doc);
    remove(doc_path.c_str());
    return out;
}

/* XPointer Framework §3.2: "A shorthand pointer, formerly known as a
 * barename, consists of an NCName alone. It identifies at most one
 * element ... that has a matching NCName as an identifier."  XInclude
 * example C.4 uses exactly this form in the xpointer attribute
 * (xpointer="w002-description").  Our id() resolves the conventional
 * unprefixed "id" attribute (xml:id-style) without a DTD, so the
 * fixture's id='target1' answers the shorthand. */
TEST(XIncludeXpointerForms, BareNameXpointerAttributeIsShorthand) {
    EXPECT_EQ(splice("<xi:include href='{DOC}' xpointer='target1'/>"),
              "section");
    EXPECT_EQ(splice("<xi:include href='{DOC}' xpointer='target1'/>",
                     "id"),
              "target1");
}

TEST(XIncludeXpointerForms, ShorthandResolvesXmlId) {
    /* xml:id is the canonical externally-determined ID (XPointer
     * Framework §3.2 item 4); both the href fragment shorthand and
     * the bare-name xpointer attribute resolve through it. */
    static const char kXmlIdDoc[] =
        "<doc><p>lead</p><section xml:id='sec9'>nine</section>"
        "<p>tail</p></doc>";
    EXPECT_EQ(splice_doc("<xi:include href='{DOC}#sec9'/>", kXmlIdDoc),
              "section");
    EXPECT_EQ(splice_doc("<xi:include href='{DOC}' xpointer='sec9'/>",
                         kXmlIdDoc, "xml:id"),
              "sec9");
}

/* XInclude §4.2: "An error in the XPointer is a resource error";
 * §4.4: on a resource error the fallback's children replace the
 * include.  A pointer that identifies nothing is such an error
 * (XPointer Framework §3.3). */
TEST(XIncludeXpointerForms, UnresolvedXpointerSplicesFallback) {
    /* Bare-name miss. */
    EXPECT_EQ(splice("<xi:include href='{DOC}' xpointer='nosuchid'>"
                     "<xi:fallback><missing/></xi:fallback>"
                     "</xi:include>"),
              "missing");
    /* href fragment shorthand miss (element fallback; the text-only
     * fallback shape is covered by FragmentAndXpointerTogether...). */
    EXPECT_EQ(splice("<xi:include href='{DOC}#nosuchid'>"
                     "<xi:fallback><gone/></xi:fallback>"
                     "</xi:include>"),
              "gone");
}

TEST(XIncludeXpointerForms, XpointerOnTextParseIsResourceError) {
    /* XInclude §3.1: "The xpointer attribute must not be present when
     * parse='text'."  We treat the violation as a resource error
     * (lenient posture, matching the href-fragment rule) -> fallback. */
    std::string txt = xptr_unique_path("leptris_xptr_txtxptr", "txt");
    write_file(txt.c_str(), "plain", 5);
    std::string xml = std::string("<root xmlns:xi='") + kXiNs +
        "'><xi:include href='" + txt + "' parse='text'"
        " xpointer='xpointer(//x)'>"
        "<xi:fallback>notext</xi:fallback></xi:include></root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr);
    leptris_xinclude_process(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    LeptrisNodeRef child = leptris_node_first_child(leptris_element_as_node(root));
    ASSERT_NE(child, nullptr);
    ASSERT_EQ(leptris_node_get_type(child), LEPTRIS_NODE_TYPE_TEXT);
    EXPECT_STREQ(leptris_text_node_get_content(child), "notext");
    leptris_document_free(doc);
    remove(txt.c_str());
}

// ---- parse="xml" splice wiring (TODO 92) -------------------------------

/* (a) The included root replaces the xi:include at its exact position
 * and the spliced subtree's parent edge must point at the including
 * element — the ownership transfer moves nodes across pools, and a
 * missed parent stamp breaks every parent-relative walk (doc
 * resolution, removal, parent:: axis) for the adopted root. */
TEST(XIncludeParseXml, SplicePreservesPositionAndParentWiring) {
    std::string inc_path = xptr_unique_path("leptris_xinc_wire_doc", "xml");
    const char inc_xml[] = "<chapter><title>Included</title></chapter>";
    write_file(inc_path.c_str(), inc_xml, sizeof(inc_xml) - 1);

    std::string xml = std::string("<root xmlns:xi='") + kXiNs + "'>"
        "<a/><xi:include href='" + inc_path + "' parse='xml'/><b/></root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc =
        leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(leptris_xinclude_process(doc, nullptr), LEPTRIS_OK);

    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);

    /* Position: element children must read a, chapter, b. */
    LeptrisElement e = leptris_element_first_child_any(root);
    ASSERT_NE(e, nullptr);
    EXPECT_STREQ(leptris_element_name(e), "a");
    e = leptris_element_next_sibling_any(e);
    ASSERT_NE(e, nullptr);
    EXPECT_STREQ(leptris_element_name(e), "chapter");
    LeptrisElement chapter = e;
    e = leptris_element_next_sibling_any(e);
    ASSERT_NE(e, nullptr);
    EXPECT_STREQ(leptris_element_name(e), "b");
    EXPECT_EQ(leptris_element_next_sibling_any(e), nullptr);

    /* Parent wiring: the spliced root's parent edge is the including
     * element, same as its new siblings. */
    EXPECT_EQ(leptris_element_parent(chapter), root);
    EXPECT_EQ(leptris_node_child_count(leptris_element_as_node(root)),
              (size_t)3);

    leptris_document_free(doc);
    remove(inc_path.c_str());
}

/* (b) A target that EXISTS but is not well-formed XML is a resource
 * error: xi:fallback applies, same contract as a missing file. */
TEST(XIncludeParseXml, MalformedTargetSplicesFallback) {
    std::string inc_path = xptr_unique_path("leptris_xinc_broken", "xml");
    write_file(inc_path.c_str(), "<broken><unclosed>", 17);

    std::string xml = std::string("<root xmlns:xi='") + kXiNs + "'>"
        "<xi:include href='" + inc_path + "' parse='xml'>"
        "<xi:fallback><notavailable/></xi:fallback>"
        "</xi:include></root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc =
        leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(leptris_xinclude_process(doc, nullptr), LEPTRIS_OK);

    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    LeptrisElement child = leptris_element_first_child_any(root);
    ASSERT_NE(child, nullptr);
    EXPECT_STREQ(leptris_element_name(child), "notavailable");
    EXPECT_EQ(leptris_element_first_child_any(child), nullptr);
    EXPECT_EQ(leptris_element_next_sibling_any(child), nullptr);

    leptris_document_free(doc);
    remove(inc_path.c_str());
}

/* (c) The recursion guard bounds include DEPTH (distinct files, so
 * cycle detection never fires). An include whose nested processing
 * exceeds the cap is a resource error: its xi:fallback splices and
 * no unresolved xi:include survives into the result tree. */
TEST(XIncludeParseXml, DepthGuardBoundsRecursiveChain) {
    /* chain_1 is a leaf; chain_k includes chain_{k-1} with a
     * fallback. 40 levels > XINCLUDE_MAX_DEPTH (32), so the deepest
     * include resolves to its fallback. chain_k is processed at
     * nested depth 41-k; the guard trips at depth 33 -> chain_8,
     * leaving chain_9's fallback as the terminal element. */
    const int kChain = 40;
    std::string paths[kChain + 1];
    for (int k = 1; k <= kChain; k++) {
        paths[k] = xptr_unique_path("leptris_xinc_depth", "xml") + "_" +
                   std::to_string(k);
    }
    for (int k = 1; k <= kChain; k++) {
        std::string body;
        if (k == 1) {
            body = "<c1>leaf</c1>";
        } else {
            body = std::string("<c") + std::to_string(k) + " xmlns:xi='" +
                   kXiNs + "'><xi:include href='" + paths[k - 1] + "'>"
                   "<xi:fallback><fb" + std::to_string(k - 1) + "/></xi:fallback>"
                   "</xi:include></c" + std::to_string(k) + ">";
        }
        write_file(paths[k].c_str(), body.data(), body.size());
    }

    std::string xml = std::string("<root xmlns:xi='") + kXiNs + "'>"
        "<xi:include href='" + paths[kChain] + "' parse='xml'/></root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc =
        leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr);
    /* Must terminate (the guard bounds recursion) and succeed (the
     * over-deep include degrades to its fallback, not an error). */
    EXPECT_EQ(leptris_xinclude_process(doc, nullptr), LEPTRIS_OK);

    /* Descent root > c40 > c39 > ... > c9 > fb9, then nothing. */
    LeptrisElement e = leptris_document_root(doc);
    ASSERT_NE(e, nullptr);
    for (int k = kChain; k >= 9; k--) {
        e = leptris_element_first_child_any(e);
        ASSERT_NE(e, nullptr) << "chain broke at c" << k;
        EXPECT_STREQ(leptris_element_name(e), ("c" + std::to_string(k)).c_str());
    }
    /* chain_9's include exceeded the cap (chain_8's document would
     * be nested at depth 33): chain_9's own fallback splices. */
    e = leptris_element_first_child_any(e);
    ASSERT_NE(e, nullptr);
    EXPECT_STREQ(leptris_element_name(e), "fb8");
    EXPECT_EQ(leptris_element_first_child_any(e), nullptr);

    /* No unresolved xi:include anywhere in the result. */
    int leftover = 0;
    /* Iterative descent (bounded, but keep it off the C stack). */
    LeptrisElement stack[128];
    int sp = 0;
    stack[sp++] = leptris_document_root(doc);
    while (sp > 0) {
        LeptrisElement cur = stack[--sp];
        for (; cur; cur = leptris_element_next_sibling_any(cur)) {
            if (leptris_xinclude_is_include_element(cur)) leftover++;
            LeptrisElement kid = leptris_element_first_child_any(cur);
            if (kid && sp < 128) stack[sp++] = kid;
        }
    }
    EXPECT_EQ(leftover, 0);

    leptris_document_free(doc);
    for (int k = 1; k <= kChain; k++) remove(paths[k].c_str());
}

// ---- XInclude 1.0 §4.5.5: base URI fixup, catalog + file policy -----
//
// Every include result carries the base URI it had in the included
// document: the retrieval URI merged through the source element's
// xml:base chain (including ancestor xml:base for an xpointer()
// fragment). Relative references inside the included content keep
// resolving to the same URIs after the splice.
//
// The policy specs complete TODO.assemble 04: <system systemId>
// catalog mappings, catalog-relative targets, local file:// loads,
// remote file:// refusal, and the resolver-only network face.

static std::string xi_attr(LeptrisElement e, const char* name) {
    const char* v = leptris_element_attribute(e, name);
    return v ? std::string(v) : std::string();
}

static std::string xi_eval_str(LeptrisDocument doc, const char* expr) {
    LeptrisXPathResult r = leptris_xpath_eval(doc, nullptr, expr);
    if (!r) return std::string("<null>");
    char* s = leptris_xpath_result_string(r);
    std::string out = s ? s : "";
    leptris_free_string(s);
    leptris_xpath_result_free(r);
    return out;
}

struct XiResolverSink {
    int calls;
    std::string seen;
    const char* body;   /* NULL = decline (return 0) */
};

static int xi_mem_resolver(const char* uri, void* user, char** out_content,
                           size_t* out_len) {
    XiResolverSink* sink = static_cast<XiResolverSink*>(user);
    sink->calls++;
    sink->seen = uri ? uri : "";
    if (!sink->body) return 0;
    size_t n = strlen(sink->body);
    char* buf = (char*)malloc(n + 1);
    if (!buf) return -1;
    memcpy(buf, sink->body, n + 1);
    *out_content = buf;
    *out_len = n;
    return 1;
}

TEST(XIncludeBaseFixup, IncludedRootGetsXmlBase) {
    std::string dir = xptr_unique_path("leptris_xi_fix_root", "d");
    xi_mkdir_p(dir);
    std::string inner = dir + "/inner.xml";
    const char kInner[] = "<inner>content</inner>";
    write_file(inner.c_str(), kInner, sizeof(kInner) - 1);

    std::string xml = std::string("<root xmlns:xi='") + kXiNs + "'>"
        "<xi:include href='inner.xml'/></root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr);
    std::string base = dir + "/";
    EXPECT_EQ(leptris_xinclude_process(doc, base.c_str()), LEPTRIS_OK);

    LeptrisElement root = leptris_document_root(doc);
    LeptrisElement inner_e = leptris_element_first_child_any(root);
    ASSERT_NE(inner_e, nullptr);
    EXPECT_STREQ(leptris_element_name(inner_e), "inner");
    /* The base URI of the included element is the retrieval URI. */
    EXPECT_EQ(xi_attr(inner_e, "xml:base"), inner);
    EXPECT_EQ(xi_eval_str(doc, "base-uri(//inner)"), inner);

    /* The added attribute serializes as a plain xml:base attribute
     * (the xml prefix is predeclared). */
    char* ser = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(ser, nullptr);
    std::string ser_s(ser);
    leptris_free_string(ser);
    EXPECT_NE(ser_s.find("xml:base=\"" + inner + "\""), std::string::npos);

    leptris_document_free(doc);
    remove(inner.c_str());
    XI_RMDIR(dir.c_str());
}

TEST(XIncludeBaseFixup, IncludedRelativeXmlBaseIsRebasedWhenItDrifts) {
    std::string dir = xptr_unique_path("leptris_xi_fix_rel", "d");
    xi_mkdir_p(dir);
    std::string inner = dir + "/inner.xml";
    const char kInner[] = "<inner xml:base='sub/'><kid/></inner>";
    write_file(inner.c_str(), kInner, sizeof(kInner) - 1);

    /* The include parent's base is <dir>/other/ — keeping the included
     * root's relative xml:base="sub/" would resolve to <dir>/other/sub/
     * instead of its source base <dir>/sub/, so §4.5.5 replaces it
     * with the absolute base URI. */
    std::string xml = std::string("<root xmlns:xi='") + kXiNs + "'>"
        "<wrap xml:base='other/'>"
        "<xi:include href='../inner.xml'/></wrap></root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr);
    std::string outer_uri = dir + "/outer.xml";
    LeptrisStatus urc = leptris_document_set_uri(doc, outer_uri.c_str());
    ASSERT_EQ(urc, LEPTRIS_OK);
    std::string base = dir + "/";
    EXPECT_EQ(leptris_xinclude_process(doc, base.c_str()), LEPTRIS_OK);

    LeptrisElement root = leptris_document_root(doc);
    LeptrisElement wrap = leptris_element_first_child_any(root);
    ASSERT_NE(wrap, nullptr);
    LeptrisElement inner_e = leptris_element_first_child_any(wrap);
    ASSERT_NE(inner_e, nullptr);
    EXPECT_STREQ(leptris_element_name(inner_e), "inner");
    EXPECT_EQ(xi_attr(inner_e, "xml:base"), dir + "/sub/");
    EXPECT_EQ(xi_eval_str(doc, "base-uri(//kid)"), dir + "/sub/");

    leptris_document_free(doc);
    remove(inner.c_str());
    XI_RMDIR(dir.c_str());
}

TEST(XIncludeBaseFixup, EquivalentRelativeXmlBaseIsKept) {
    /* The included root's relative xml:base="sub/" resolves against
     * the include parent's base to the same base URI it had in the
     * included document: no rewrite is needed. */
    std::string dir = xptr_unique_path("leptris_xi_fix_kept", "d");
    xi_mkdir_p(dir);
    std::string inner = dir + "/inner.xml";
    const char kInner[] = "<inner xml:base='sub/'><kid/></inner>";
    write_file(inner.c_str(), kInner, sizeof(kInner) - 1);

    std::string xml = std::string("<root xmlns:xi='") + kXiNs + "'>"
        "<xi:include href='inner.xml'/></root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr);
    std::string outer_uri = dir + "/outer.xml";
    ASSERT_EQ(leptris_document_set_uri(doc, outer_uri.c_str()), LEPTRIS_OK);
    std::string base = dir + "/";
    EXPECT_EQ(leptris_xinclude_process(doc, base.c_str()), LEPTRIS_OK);

    LeptrisElement root = leptris_document_root(doc);
    LeptrisElement inner_e = leptris_element_first_child_any(root);
    ASSERT_NE(inner_e, nullptr);
    EXPECT_EQ(xi_attr(inner_e, "xml:base"), "sub/");
    /* The base URI is the source base: <dir>/sub/. */
    EXPECT_EQ(xi_eval_str(doc, "base-uri(//kid)"), dir + "/sub/");

    leptris_document_free(doc);
    remove(inner.c_str());
    XI_RMDIR(dir.c_str());
}

TEST(XIncludeBaseFixup, XPointerFragmentInheritsAncestorXmlBase) {
    std::string dir = xptr_unique_path("leptris_xi_fix_xptr", "d");
    xi_mkdir_p(dir);
    std::string src = dir + "/doc.xml";
    const char kDoc[] =
        "<doc xml:base='a/'><wrap xml:base='b/'>"
        "<section id='frag'>text</section></wrap></doc>";
    write_file(src.c_str(), kDoc, sizeof(kDoc) - 1);

    std::string xml = std::string("<root xmlns:xi='") + kXiNs + "'>"
        "<xi:include href='doc.xml' xpointer='frag'/></root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr);
    std::string base = dir + "/";
    EXPECT_EQ(leptris_xinclude_process(doc, base.c_str()), LEPTRIS_OK);

    LeptrisElement root = leptris_document_root(doc);
    LeptrisElement frag = leptris_element_first_child_any(root);
    ASSERT_NE(frag, nullptr);
    EXPECT_STREQ(leptris_element_name(frag), "section");
    EXPECT_STREQ(leptris_element_text(frag), "text");
    /* a/ then b/ over <dir>/doc.xml: the fragment's base URI travels
     * with it even though both xml:base ancestors stayed behind. */
    EXPECT_EQ(xi_attr(frag, "xml:base"), dir + "/a/b/");
    EXPECT_EQ(xi_eval_str(doc, "base-uri(//section)"), dir + "/a/b/");

    leptris_document_free(doc);
    remove(src.c_str());
    XI_RMDIR(dir.c_str());
}

TEST(XIncludeBaseFixup, XPointerFragmentWithoutXmlBaseGetsResourceUri) {
    std::string dir = xptr_unique_path("leptris_xi_fix_xptr2", "d");
    xi_mkdir_p(dir);
    std::string src = dir + "/doc.xml";
    const char kDoc[] =
        "<doc><section id='frag'>x</section></doc>";
    write_file(src.c_str(), kDoc, sizeof(kDoc) - 1);

    std::string xml = std::string("<root xmlns:xi='") + kXiNs + "'>"
        "<xi:include href='doc.xml' xpointer='frag'/></root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr);
    std::string base = dir + "/";
    EXPECT_EQ(leptris_xinclude_process(doc, base.c_str()), LEPTRIS_OK);

    LeptrisElement root = leptris_document_root(doc);
    LeptrisElement frag = leptris_element_first_child_any(root);
    ASSERT_NE(frag, nullptr);
    EXPECT_EQ(xi_attr(frag, "xml:base"), src);

    leptris_document_free(doc);
    remove(src.c_str());
    XI_RMDIR(dir.c_str());
}

TEST(XIncludeBaseFixup, ExistingRelativeXmlBaseIsReplacedSoBaseSurvives) {
    /* The included root's base URI (/dir/sub/) EQUALS the include
     * parent's base URI, but keeping its relative xml:base="sub/"
     * under that parent would resolve to /dir/sub/sub/. §4.5.5's
     * invariant is the base URI, so the attribute is rewritten. */
    std::string dir = xptr_unique_path("leptris_xi_fix_drift", "d");
    xi_mkdir_p(dir);
    std::string inner = dir + "/inner.xml";
    const char kInner[] = "<inner xml:base='sub/'>t</inner>";
    write_file(inner.c_str(), kInner, sizeof(kInner) - 1);

    std::string xml = std::string("<root xmlns:xi='") + kXiNs + "'>"
        "<wrap xml:base='sub/'>"
        "<xi:include href='../inner.xml'/></wrap></root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr);
    std::string base = dir + "/";
    EXPECT_EQ(leptris_xinclude_process(doc, base.c_str()), LEPTRIS_OK);

    LeptrisElement root = leptris_document_root(doc);
    LeptrisElement wrap = leptris_element_first_child_any(root);
    ASSERT_NE(wrap, nullptr);
    LeptrisElement inner_e = leptris_element_first_child_any(wrap);
    ASSERT_NE(inner_e, nullptr);
    EXPECT_STREQ(leptris_element_name(inner_e), "inner");
    EXPECT_EQ(xi_attr(inner_e, "xml:base"), dir + "/sub/");
    EXPECT_EQ(xi_eval_str(doc, "base-uri(//inner)"), dir + "/sub/");

    leptris_document_free(doc);
    remove(inner.c_str());
    XI_RMDIR(dir.c_str());
}

TEST(XIncludeBaseFixup, NestedIncludeGetsItsOwnResourceBase) {
    std::string dir = xptr_unique_path("leptris_xi_fix_nested", "d");
    xi_mkdir_p(dir);
    std::string mid = dir + "/mid.xml";
    std::string peer = dir + "/peer.xml";
    std::string mid_xml = std::string("<mid xmlns:xi='") + kXiNs + "'>"
        "<xi:include href='peer.xml'/></mid>";
    const char kPeer[] = "<peer>p</peer>";
    write_file(mid.c_str(), mid_xml.data(), mid_xml.size());
    write_file(peer.c_str(), kPeer, sizeof(kPeer) - 1);

    std::string xml = std::string("<root xmlns:xi='") + kXiNs + "'>"
        "<xi:include href='mid.xml'/></root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr);
    std::string base = dir + "/";
    EXPECT_EQ(leptris_xinclude_process(doc, base.c_str()), LEPTRIS_OK);

    LeptrisElement root = leptris_document_root(doc);
    LeptrisElement mid_e = leptris_element_first_child_any(root);
    ASSERT_NE(mid_e, nullptr);
    EXPECT_EQ(xi_attr(mid_e, "xml:base"), mid);
    LeptrisElement peer_e = leptris_element_first_child_any(mid_e);
    ASSERT_NE(peer_e, nullptr);
    EXPECT_STREQ(leptris_element_name(peer_e), "peer");
    EXPECT_EQ(xi_attr(peer_e, "xml:base"), peer);

    leptris_document_free(doc);
    remove(mid.c_str());
    remove(peer.c_str());
    XI_RMDIR(dir.c_str());
}

TEST(XIncludeBaseFixup, IncludedDocXmlBaseInformsNestedInclude) {
    std::string dir = xptr_unique_path("leptris_xi_fix_midbase", "d");
    std::string sub = dir + "/sub";
    xi_mkdir_p(sub);
    std::string mid = dir + "/mid.xml";
    std::string peer = sub + "/peer.xml";
    std::string mid_xml = std::string("<mid xmlns:xi='") + kXiNs +
        "' xml:base='sub/'><xi:include href='peer.xml'/></mid>";
    const char kPeer[] = "<peer>q</peer>";
    write_file(mid.c_str(), mid_xml.data(), mid_xml.size());
    write_file(peer.c_str(), kPeer, sizeof(kPeer) - 1);

    std::string xml = std::string("<root xmlns:xi='") + kXiNs + "'>"
        "<xi:include href='mid.xml'/></root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr);
    std::string outer_uri = dir + "/outer.xml";
    ASSERT_EQ(leptris_document_set_uri(doc, outer_uri.c_str()), LEPTRIS_OK);
    std::string base = dir + "/";
    EXPECT_EQ(leptris_xinclude_process(doc, base.c_str()), LEPTRIS_OK);

    LeptrisElement root = leptris_document_root(doc);
    LeptrisElement mid_e = leptris_element_first_child_any(root);
    ASSERT_NE(mid_e, nullptr);
    /* mid's xml:base="sub/" resolves to the same base URI under the
     * include parent as it did in mid.xml, so it is kept; the nested
     * peer resolves through it to <dir>/sub/peer.xml. */
    EXPECT_EQ(xi_attr(mid_e, "xml:base"), "sub/");
    EXPECT_EQ(xi_eval_str(doc, "base-uri(//mid)"), sub + "/");
    LeptrisElement peer_e = leptris_element_first_child_any(mid_e);
    ASSERT_NE(peer_e, nullptr);
    EXPECT_STREQ(leptris_element_name(peer_e), "peer");
    EXPECT_EQ(xi_attr(peer_e, "xml:base"), peer);

    leptris_document_free(doc);
    remove(mid.c_str());
    remove(peer.c_str());
    XI_RMDIR(sub.c_str());
    XI_RMDIR(dir.c_str());
}

TEST(XIncludeBaseFixup, NullBaseUrlFallsBackToDocumentUri) {
    std::string outer = xptr_unique_path("leptris_xi_fix_docuri", "xml");
    std::string inner = xptr_unique_path("leptris_xi_fix_docuri_in", "xml");
    std::string outer_dir = outer.substr(0, outer.rfind('/'));
    std::string inner_name = inner.substr(inner.rfind('/') + 1);
    std::string outer_xml = std::string("<root xmlns:xi='") + kXiNs +
        "'><xi:include href='" + inner_name + "'/></root>";
    const char kInner[] = "<inner>from-doc-uri</inner>";
    write_file(outer.c_str(), outer_xml.data(), outer_xml.size());
    write_file(inner.c_str(), kInner, sizeof(kInner) - 1);

    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_file(outer.c_str(), &st);
    ASSERT_NE(doc, nullptr);
    /* base_url NULL: the document URI recorded by parse_file is the
     * base (XML Base). */
    EXPECT_EQ(leptris_xinclude_process(doc, nullptr), LEPTRIS_OK);

    LeptrisElement root = leptris_document_root(doc);
    LeptrisElement inner_e = leptris_element_first_child_any(root);
    ASSERT_NE(inner_e, nullptr);
    EXPECT_STREQ(leptris_element_name(inner_e), "inner");
    EXPECT_STREQ(leptris_element_text(inner_e), "from-doc-uri");
    EXPECT_EQ(xi_attr(inner_e, "xml:base"), outer_dir + "/" + inner_name);

    leptris_document_free(doc);
    remove(outer.c_str());
    remove(inner.c_str());
}

TEST(XIncludePolicy, CatalogSystemIdMapsToLocal) {
    std::string dir = xptr_unique_path("leptris_xi_cat_sys", "d");
    xi_mkdir_p(dir);
    std::string target = dir + "/target.xml";
    std::string cat = dir + "/catalog.xml";
    const char kTarget[] = "<sys>mapped</sys>";
    write_file(target.c_str(), kTarget, sizeof(kTarget) - 1);
    std::string cat_xml =
        "<?xml version='1.0'?>"
        "<catalog xmlns='urn:oasis:names:tc:entity:xmlns:xml:catalog'>"
        "<system systemId='http://example.invalid/sys.xml' uri='target.xml'/>"
        "</catalog>";
    write_file(cat.c_str(), cat_xml.data(), cat_xml.size());

    std::string xml = std::string("<root xmlns:xi='") + kXiNs + "'>"
        "<xi:include href='http://example.invalid/sys.xml'/></root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr);
    leptris_xinclude_opts opts;
    memset(&opts, 0, sizeof(opts));
    opts.no_network = 1;
    opts.catalog_path = cat.c_str();
    EXPECT_EQ(leptris_xinclude_process_opts(doc, nullptr, &opts), LEPTRIS_OK);

    LeptrisElement root = leptris_document_root(doc);
    LeptrisElement got = leptris_element_first_child_any(root);
    ASSERT_NE(got, nullptr);
    EXPECT_STREQ(leptris_element_name(got), "sys");
    EXPECT_STREQ(leptris_element_text(got), "mapped");
    /* The post-catalog target is both loaded and the base URI. */
    EXPECT_EQ(xi_attr(got, "xml:base"), target);

    leptris_document_free(doc);
    remove(target.c_str());
    remove(cat.c_str());
    XI_RMDIR(dir.c_str());
}

TEST(XIncludePolicy, CatalogRelativeTargetResolvesAgainstCatalogDir) {
    std::string dir = xptr_unique_path("leptris_xi_cat_rel", "d");
    xi_mkdir_p(dir);
    std::string target = dir + "/target.xml";
    std::string cat = dir + "/catalog.xml";
    const char kTarget[] = "<relcat>ok</relcat>";
    write_file(target.c_str(), kTarget, sizeof(kTarget) - 1);
    std::string cat_xml =
        "<?xml version='1.0'?>"
        "<catalog xmlns='urn:oasis:names:tc:entity:xmlns:xml:catalog'>"
        "<uri name='urn:example:doc' uri='target.xml'/>"
        "</catalog>";
    write_file(cat.c_str(), cat_xml.data(), cat_xml.size());

    std::string xml = std::string("<root xmlns:xi='") + kXiNs + "'>"
        "<xi:include href='urn:example:doc'/></root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr);
    leptris_xinclude_opts opts;
    memset(&opts, 0, sizeof(opts));
    opts.no_network = 1;
    opts.catalog_path = cat.c_str();
    EXPECT_EQ(leptris_xinclude_process_opts(doc, nullptr, &opts), LEPTRIS_OK);

    LeptrisElement root = leptris_document_root(doc);
    LeptrisElement got = leptris_element_first_child_any(root);
    ASSERT_NE(got, nullptr);
    EXPECT_STREQ(leptris_element_name(got), "relcat");
    EXPECT_EQ(xi_attr(got, "xml:base"), target);
    EXPECT_EQ(xi_eval_str(doc, "base-uri(//relcat)"), target);

    leptris_document_free(doc);
    remove(target.c_str());
    remove(cat.c_str());
    XI_RMDIR(dir.c_str());
}

TEST(XIncludePolicy, CatalogDecodesEntitiesInName) {
    /* A URI carrying '&' is written &amp; in the XML catalog; the
     * catalog lookup decodes the predefined entities before comparing. */
    std::string dir = xptr_unique_path("leptris_xi_cat_ent", "d");
    xi_mkdir_p(dir);
    std::string target = dir + "/target.xml";
    std::string cat = dir + "/catalog.xml";
    const char kTarget[] = "<entcat>ok</entcat>";
    write_file(target.c_str(), kTarget, sizeof(kTarget) - 1);
    std::string cat_xml =
        "<?xml version='1.0'?>"
        "<catalog xmlns='urn:oasis:names:tc:entity:xmlns:xml:catalog'>"
        "<uri name='http://example.invalid/q?a=1&amp;b=2'"
        " uri='target.xml'/>"
        "</catalog>";
    write_file(cat.c_str(), cat_xml.data(), cat_xml.size());

    std::string xml = std::string("<root xmlns:xi='") + kXiNs + "'>"
        "<xi:include href='http://example.invalid/q?a=1&amp;b=2'/>"
        "</root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr);
    leptris_xinclude_opts opts;
    memset(&opts, 0, sizeof(opts));
    opts.no_network = 1;
    opts.catalog_path = cat.c_str();
    EXPECT_EQ(leptris_xinclude_process_opts(doc, nullptr, &opts), LEPTRIS_OK);

    LeptrisElement root = leptris_document_root(doc);
    LeptrisElement got = leptris_element_first_child_any(root);
    ASSERT_NE(got, nullptr);
    EXPECT_STREQ(leptris_element_name(got), "entcat");

    leptris_document_free(doc);
    remove(target.c_str());
    remove(cat.c_str());
    XI_RMDIR(dir.c_str());
}

TEST(XIncludePolicy, CatalogRewrittenBaseDrivesNestedInclude) {
    std::string dir = xptr_unique_path("leptris_xi_cat_nest", "d");
    xi_mkdir_p(dir);
    std::string mid = dir + "/mid.xml";
    std::string peer = dir + "/peer.xml";
    std::string cat = dir + "/catalog.xml";
    std::string mid_xml = std::string("<mid xmlns:xi='") + kXiNs + "'>"
        "<xi:include href='peer.xml'/></mid>";
    const char kPeer[] = "<peer>near-local</peer>";
    write_file(mid.c_str(), mid_xml.data(), mid_xml.size());
    write_file(peer.c_str(), kPeer, sizeof(kPeer) - 1);
    std::string cat_xml =
        "<?xml version='1.0'?>"
        "<catalog xmlns='urn:oasis:names:tc:entity:xmlns:xml:catalog'>"
        "<uri name='http://example.invalid/pkg/mid.xml' uri='mid.xml'/>"
        "</catalog>";
    write_file(cat.c_str(), cat_xml.data(), cat_xml.size());

    std::string xml = std::string("<root xmlns:xi='") + kXiNs + "'>"
        "<xi:include href='http://example.invalid/pkg/mid.xml'/></root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr);
    leptris_xinclude_opts opts;
    memset(&opts, 0, sizeof(opts));
    opts.no_network = 1;
    opts.catalog_path = cat.c_str();
    EXPECT_EQ(leptris_xinclude_process_opts(doc, nullptr, &opts), LEPTRIS_OK);

    LeptrisElement root = leptris_document_root(doc);
    LeptrisElement mid_e = leptris_element_first_child_any(root);
    ASSERT_NE(mid_e, nullptr);
    EXPECT_STREQ(leptris_element_name(mid_e), "mid");
    LeptrisElement peer_e = leptris_element_first_child_any(mid_e);
    ASSERT_NE(peer_e, nullptr);
    EXPECT_STREQ(leptris_element_name(peer_e), "peer");
    EXPECT_STREQ(leptris_element_text(peer_e), "near-local");

    leptris_document_free(doc);
    remove(mid.c_str());
    remove(peer.c_str());
    remove(cat.c_str());
    XI_RMDIR(dir.c_str());
}

TEST(XIncludePolicy, FileUriLoadsLocalFile) {
    std::string dir = xptr_unique_path("leptris_xi_fileuri", "d");
    xi_mkdir_p(dir);
    std::string target = dir + "/f.xml";
    const char kTarget[] = "<fromfile>ok</fromfile>";
    write_file(target.c_str(), kTarget, sizeof(kTarget) - 1);

    std::string href = "file://" + target;
    std::string xml = std::string("<root xmlns:xi='") + kXiNs + "'>"
        "<xi:include href='" + href + "'/></root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr);
    /* no_network=1 (the default) still loads a LOCAL file:// URL. */
    EXPECT_EQ(leptris_xinclude_process(doc, nullptr), LEPTRIS_OK);

    LeptrisElement root = leptris_document_root(doc);
    LeptrisElement got = leptris_element_first_child_any(root);
    ASSERT_NE(got, nullptr);
    EXPECT_STREQ(leptris_element_name(got), "fromfile");
    EXPECT_EQ(xi_attr(got, "xml:base"), href);

    leptris_document_free(doc);
    remove(target.c_str());
    XI_RMDIR(dir.c_str());
}

TEST(XIncludePolicy, RemoteFileUriRefusedWithFallback) {
    std::string xml = std::string("<root xmlns:xi='") + kXiNs + "'>"
        "<xi:include href='file://remotehost/share/x.xml'>"
        "<xi:fallback><offline/></xi:fallback></xi:include></root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(leptris_xinclude_process(doc, nullptr), LEPTRIS_OK);

    LeptrisElement root = leptris_document_root(doc);
    LeptrisElement got = leptris_element_first_child_any(root);
    ASSERT_NE(got, nullptr);
    EXPECT_STREQ(leptris_element_name(got), "offline");

    leptris_document_free(doc);
}

TEST(XIncludePolicy, ResolverReceivesRemoteUriOnlyWhenNetworkEnabled) {
    std::string xml = std::string("<root xmlns:xi='") + kXiNs + "'>"
        "<xi:include href='http://example.invalid/doc.xml'/></root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr);
    XiResolverSink sink = {0, "", "<remote>yes</remote>"};
    leptris_xinclude_opts opts;
    memset(&opts, 0, sizeof(opts));
    opts.no_network = 0;    /* explicit opt-in */
    opts.resolver = xi_mem_resolver;
    opts.resolver_user = &sink;
    EXPECT_EQ(leptris_xinclude_process_opts(doc, nullptr, &opts), LEPTRIS_OK);

    EXPECT_EQ(sink.calls, 1);
    EXPECT_EQ(sink.seen, "http://example.invalid/doc.xml");
    LeptrisElement root = leptris_document_root(doc);
    LeptrisElement got = leptris_element_first_child_any(root);
    ASSERT_NE(got, nullptr);
    EXPECT_STREQ(leptris_element_name(got), "remote");
    EXPECT_STREQ(leptris_element_text(got), "yes");

    leptris_document_free(doc);
}

TEST(XIncludePolicy, NoNetworkGateRunsBeforeResolver) {
    std::string xml = std::string("<root xmlns:xi='") + kXiNs + "'>"
        "<xi:include href='http://example.invalid/doc.xml'>"
        "<xi:fallback><offline/></xi:fallback></xi:include></root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr);
    XiResolverSink sink = {0, "", "<shouldnot/>"};
    leptris_xinclude_opts opts;
    memset(&opts, 0, sizeof(opts));
    opts.no_network = 1;
    opts.resolver = xi_mem_resolver;
    opts.resolver_user = &sink;
    EXPECT_EQ(leptris_xinclude_process_opts(doc, nullptr, &opts), LEPTRIS_OK);

    /* The policy gate refuses the remote URI before the resolver. */
    EXPECT_EQ(sink.calls, 0);
    LeptrisElement root = leptris_document_root(doc);
    LeptrisElement got = leptris_element_first_child_any(root);
    ASSERT_NE(got, nullptr);
    EXPECT_STREQ(leptris_element_name(got), "offline");

    leptris_document_free(doc);
}

TEST(XIncludePolicy, ResolverDecliningFallsThroughToFileLoader) {
    std::string dir = xptr_unique_path("leptris_xi_res_exit", "d");
    xi_mkdir_p(dir);
    std::string target = dir + "/t.xml";
    const char kTarget[] = "<fromfallthrough/>";
    write_file(target.c_str(), kTarget, sizeof(kTarget) - 1);

    std::string xml = std::string("<root xmlns:xi='") + kXiNs + "'>"
        "<xi:include href='" + target + "'/></root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr);
    XiResolverSink sink = {0, "", nullptr};   /* return 0 = decline */
    leptris_xinclude_opts opts;
    memset(&opts, 0, sizeof(opts));
    opts.no_network = 1;
    opts.resolver = xi_mem_resolver;
    opts.resolver_user = &sink;
    EXPECT_EQ(leptris_xinclude_process_opts(doc, nullptr, &opts), LEPTRIS_OK);

    EXPECT_EQ(sink.calls, 1);
    LeptrisElement root = leptris_document_root(doc);
    LeptrisElement got = leptris_element_first_child_any(root);
    ASSERT_NE(got, nullptr);
    EXPECT_STREQ(leptris_element_name(got), "fromfallthrough");

    leptris_document_free(doc);
    remove(target.c_str());
    XI_RMDIR(dir.c_str());
}

TEST(XIncludePolicy, AuthorityOnlyHttpBaseMergesUnderSlash) {
    /* RFC 3986 §5.3: base "http://host" (empty path) + "doc.xml" is
     * "http://host/doc.xml", not "http://hostdoc.xml". */
    std::string xml = std::string("<root xmlns:xi='") + kXiNs + "'>"
        "<xi:include href='doc.xml'/></root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr);
    XiResolverSink sink = {0, "", "<ok/>"};
    leptris_xinclude_opts opts;
    memset(&opts, 0, sizeof(opts));
    opts.no_network = 0;
    opts.resolver = xi_mem_resolver;
    opts.resolver_user = &sink;
    EXPECT_EQ(leptris_xinclude_process_opts(doc, "http://example.invalid",
                                            &opts),
              LEPTRIS_OK);

    EXPECT_EQ(sink.calls, 1);
    EXPECT_EQ(sink.seen, "http://example.invalid/doc.xml");
    LeptrisElement root = leptris_document_root(doc);
    LeptrisElement got = leptris_element_first_child_any(root);
    ASSERT_NE(got, nullptr);
    EXPECT_STREQ(leptris_element_name(got), "ok");

    leptris_document_free(doc);
}

/* ---- XInclude 1.1 (REC-xinclude 2nd edition; issue #2617) --------------- */

static std::string xi_serialized(LeptrisDocument doc) {
    char* ser = leptris_document_serialize(doc, nullptr);
    std::string out = ser ? ser : "";
    if (ser) leptris_free_string(ser);
    return out;
}

/* Write doc_xml to a unique temp file, splice `markup` (with {DOC}
 * substituted) into a wrapper root, run XInclude, return the
 * serialized result document. */
static std::string xi11_run(const char* doc_name, const char* doc_xml,
                            const std::string& markup) {
    std::string doc_path = xptr_unique_path(doc_name, "xml");
    write_file(doc_path.c_str(), doc_xml, std::strlen(doc_xml));
    std::string m = markup;
    for (size_t pos; (pos = m.find("{DOC}")) != std::string::npos;)
        m.replace(pos, 5, doc_path);
    std::string xml = std::string("<root xmlns:xi='") + kXiNs + "'>" +
                      m + "</root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
    std::string out = "(parse-failed)";
    if (doc) {
        leptris_xinclude_process(doc, nullptr);
        out = xi_serialized(doc);
        leptris_document_free(doc);
    }
    remove(doc_path.c_str());
    return out;
}

static bool xi11_contains(const std::string& haystack, const char* needle) {
    return haystack.find(needle) != std::string::npos;
}

/* XInclude 1.1 §3.1: fragid is a generalization of xpointer; for XML
 * processing its value is interpreted as an XPointer. */
TEST(XInclude11Fragid, XmlFragidSelectsLikeXpointer) {
    EXPECT_EQ(splice("<xi:include href='{DOC}' fragid='target1'/>"),
              "section");
    EXPECT_EQ(splice("<xi:include href='{DOC}' fragid='target1'/>", "id"),
              "target1");
    EXPECT_EQ(splice("<xi:include href='{DOC}' fragid='element(target2)'/>",
                     "id"),
              "target2");
    EXPECT_EQ(splice("<xi:include href='{DOC}'"
                     " fragid='xpointer(//outro)'/>"),
              "outro");
}

TEST(XInclude11Fragid, XmlRecoverableMismatchUsesXpointer) {
    /* §3.1.1: both present and not the same is a recoverable error;
     * for XML processing the xpointer attribute is used. */
    EXPECT_EQ(splice("<xi:include href='{DOC}' xpointer='target1'"
                     " fragid='target2'/>", "id"),
              "target1");
    /* Equal values agree either way. */
    EXPECT_EQ(splice("<xi:include href='{DOC}' xpointer='target2'"
                     " fragid='target2'/>", "id"),
              "target2");
}

TEST(XInclude11Fragid, TextLineRange) {
    /* RFC 5147 line= range: zero-based line positions, end exclusive,
     * line endings included in the fragment. */
    std::string txt = xptr_unique_path("leptris_xi11_lines", "txt");
    const char content[] = "alpha\nbeta\ngamma\ndelta\n";
    write_file(txt.c_str(), content, std::strlen(content));
    std::string xml = std::string("<root xmlns:xi='") + kXiNs + "'>"
        "<xi:include href='" + txt + "' parse='text'"
        " fragid='line=1,3'/></root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr);
    ASSERT_EQ(leptris_xinclude_process(doc, nullptr), LEPTRIS_OK);
    LeptrisElement root = leptris_document_root(doc);
    LeptrisNodeRef child = leptris_node_first_child(leptris_element_as_node(root));
    ASSERT_NE(child, nullptr);
    ASSERT_EQ(leptris_node_get_type(child), LEPTRIS_NODE_TYPE_TEXT);
    EXPECT_STREQ(leptris_text_node_get_content(child), "beta\ngamma\n");
    leptris_document_free(doc);
    remove(txt.c_str());
}

TEST(XInclude11Fragid, TextCharRangeWithLengthIntegrity) {
    /* RFC 5147 char= range and ;length=N,UTF-8 integrity check.  The
     * text(...) wrapper form is the spelling the W3C XInclude 1.1
     * test suite uses (rfc5147-2.xml). */
    std::string txt = xptr_unique_path("leptris_xi11_chars", "txt");
    const char content[] = "0123456789";
    write_file(txt.c_str(), content, std::strlen(content));
    const struct {
        const char* fragid;
        const char* expect_text;
    } cases[] = {
        {"char=2,5", "234"},
        {"char=2,5;length=10,UTF-8", "234"},
        {"text(char=2,5;length=10,UTF-8)", "234"},
        /* Integrity check fails (length 9 != 10): resource error ->
         * xi:fallback answers. */
        {"text(char=2,5;length=9,UTF-8)", "int-fb"},
        /* A different charset names an encoding this content was not
         * measured in; RFC 5147 says the check is not used. */
        {"char=2,5;length=9,ISO-8859-1", "234"},
    };
    for (const auto& c : cases) {
        std::string xml = std::string("<root xmlns:xi='") + kXiNs + "'>"
            "<xi:include href='" + txt + "' parse='text' fragid='" +
            c.fragid + "'><xi:fallback>int-fb</xi:fallback>"
            "</xi:include></root>";
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
        ASSERT_NE(doc, nullptr) << c.fragid;
        ASSERT_EQ(leptris_xinclude_process(doc, nullptr), LEPTRIS_OK);
        LeptrisElement root = leptris_document_root(doc);
        LeptrisNodeRef child =
            leptris_node_first_child(leptris_element_as_node(root));
        ASSERT_NE(child, nullptr) << c.fragid;
        ASSERT_EQ(leptris_node_get_type(child), LEPTRIS_NODE_TYPE_TEXT)
            << c.fragid;
        EXPECT_STREQ(leptris_text_node_get_content(child), c.expect_text)
            << c.fragid;
        leptris_document_free(doc);
    }
    remove(txt.c_str());
}

TEST(XInclude11Fragid, TextIntegrityFailureSplicesFallback) {
    /* W3C suite more/fallback.xml: fragid "line=2,6;length=0" fails
     * the integrity constraint -> resource error -> fallback. */
    std::string txt = xptr_unique_path("leptris_xi11_fallback", "txt");
    const char content[] = "one\ntwo\nthree\nfour\n";
    write_file(txt.c_str(), content, std::strlen(content));
    std::string xml = std::string("<root xmlns:xi='") + kXiNs + "'>"
        "<xi:include href='" + txt + "' parse='text'"
        " fragid='line=1,3;length=0'>"
        "<xi:fallback>integrity failed</xi:fallback>"
        "</xi:include></root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr);
    ASSERT_EQ(leptris_xinclude_process(doc, nullptr), LEPTRIS_OK);
    LeptrisElement root = leptris_document_root(doc);
    LeptrisNodeRef child = leptris_node_first_child(leptris_element_as_node(root));
    ASSERT_NE(child, nullptr);
    ASSERT_EQ(leptris_node_get_type(child), LEPTRIS_NODE_TYPE_TEXT);
    EXPECT_STREQ(leptris_text_node_get_content(child), "integrity failed");
    leptris_document_free(doc);
    remove(txt.c_str());
}

TEST(XInclude11SetXmlId, SetsReplacesAndRemovesXmlId) {
    const char doc_xml[] =
        "<doc><note xml:id=\"note\">body</note></doc>";
    /* Non-empty: sets xml:id on the included top-level element,
     * replacing an existing value. */
    std::string out = xi11_run(
        "leptris_xi11_setxmlid", doc_xml,
        "<xi:include href='{DOC}' set-xml-id='inc1'"
        " xpointer='element(note)'/>");
    EXPECT_TRUE(xi11_contains(out, "xml:id=\"inc1\"")) << out;
    EXPECT_FALSE(xi11_contains(out, "xml:id=\"note\"")) << out;
    /* Descendants keep their own xml:id (here none). */
    /* Empty string: removes xml:id if present. */
    out = xi11_run(
        "leptris_xi11_setxmlid", doc_xml,
        "<xi:include href='{DOC}' set-xml-id=''"
        " xpointer='element(note)'/>");
    EXPECT_FALSE(xi11_contains(out, "xml:id=")) << out;
    /* No set-xml-id: the included element's own xml:id survives. */
    out = xi11_run(
        "leptris_xi11_setxmlid", doc_xml,
        "<xi:include href='{DOC}' xpointer='element(note)'/>");
    EXPECT_TRUE(xi11_contains(out, "xml:id=\"note\"")) << out;
}

TEST(XInclude11SetXmlId, OnlyTopLevelElementIsTouched) {
    const char doc_xml[] =
        "<doc><note xml:id=\"note\"><p><phrase xml:id=\"wombat\">W</phrase>"
        "</p></note></doc>";
    std::string out = xi11_run(
        "leptris_xi11_setxmlid2", doc_xml,
        "<xi:include href='{DOC}' set-xml-id='inc1'"
        " xpointer='element(note)'/>");
    EXPECT_TRUE(xi11_contains(out, "xml:id=\"inc1\"")) << out;
    EXPECT_TRUE(xi11_contains(out, "xml:id=\"wombat\"")) << out;
    EXPECT_FALSE(xi11_contains(out, "xml:id=\"note\"")) << out;
}

TEST(XInclude11SetXmlId, TextProcessingWithSetXmlIdIsResourceError) {
    /* §3.1: it is a fatal error to specify set-xml-id with text
     * processing; lenient posture -> resource error -> fallback. */
    std::string txt = xptr_unique_path("leptris_xi11_setxmlid_txt", "txt");
    write_file(txt.c_str(), "body", 4);
    std::string xml = std::string("<root xmlns:xi='") + kXiNs + "'>"
        "<xi:include href='" + txt + "' parse='text' set-xml-id='x'>"
        "<xi:fallback>text-fb</xi:fallback></xi:include></root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr);
    ASSERT_EQ(leptris_xinclude_process(doc, nullptr), LEPTRIS_OK);
    LeptrisElement root = leptris_document_root(doc);
    LeptrisNodeRef child = leptris_node_first_child(leptris_element_as_node(root));
    ASSERT_NE(child, nullptr);
    ASSERT_EQ(leptris_node_get_type(child), LEPTRIS_NODE_TYPE_TEXT);
    EXPECT_STREQ(leptris_text_node_get_content(child), "text-fb");
    leptris_document_free(doc);
    remove(txt.c_str());
}

TEST(XInclude11AttrCopy, NamespacedAttributeCopiesWithNamespace) {
    /* §4.3: a non-xml namespaced attribute on xi:include copies onto
     * the top-level included element with its namespace. */
    const char doc_xml[] =
        "<doc><para xml:id=\"def\">Some definition.</para></doc>";
    std::string out = xi11_run(
        "leptris_xi11_attcopy", doc_xml,
        "<xi:include xmlns:eg='http://example.org/namespace/example'"
        " eg:root='one' href='{DOC}' xpointer='element(def)'/>");
    EXPECT_TRUE(xi11_contains(out, "eg:root=\"one\"")) << out;
    EXPECT_TRUE(xi11_contains(out,
        "xmlns:eg=\"http://example.org/namespace/example\"")) << out;
    EXPECT_TRUE(xi11_contains(out, "xml:id=\"def\"")) << out;
}

TEST(XInclude11AttrCopy, ExistingSameNameAttributeIsOverwritten) {
    const char doc_xml[] =
        "<doc xmlns:eg=\"http://example.org/ns\"><para id=\"p1\""
        " eg:root=\"old\">body</para></doc>";
    std::string out = xi11_run(
        "leptris_xi11_attcopy2", doc_xml,
        "<xi:include xmlns:eg='http://example.org/ns' eg:root='new'"
        " href='{DOC}' xpointer='p1'/>");
    EXPECT_TRUE(xi11_contains(out, "eg:root=\"new\"")) << out;
    EXPECT_FALSE(xi11_contains(out, "eg:root=\"old\"")) << out;
}

TEST(XInclude11AttrCopy, XilaAttributeCopiesWithoutNamespace) {
    /* §4.3: attributes in the .../local-attributes namespace copy
     * WITHOUT their namespace (local name only). */
    const char doc_xml[] = "<doc>body</doc>";
    std::string out = xi11_run(
        "leptris_xi11_attcopy3", doc_xml,
        "<xi:include xmlns:xila='http://www.w3.org/2001/XInclude/local-attributes'"
        " xila:label='L' href='{DOC}'/>");
    EXPECT_TRUE(xi11_contains(out, "label=\"L\"")) << out;
    EXPECT_FALSE(xi11_contains(out, "xila:label")) << out;
}

TEST(XInclude11AttrCopy, XmlNamespaceAttributesAreNotCopied) {
    /* §4.3: attributes in the xml: namespace are ignored by attribute
     * copying (set-xml-id is the way to change xml:id). */
    const char doc_xml[] = "<doc>body</doc>";
    std::string out = xi11_run(
        "leptris_xi11_attcopy4", doc_xml,
        "<xi:include xmlns:xila='http://www.w3.org/2001/XInclude/local-attributes'"
        " xml:lang='fr' xila:label='L' href='{DOC}'/>");
    EXPECT_TRUE(xi11_contains(out, "label=\"L\"")) << out;
    EXPECT_FALSE(xi11_contains(out, "xml:lang")) << out;
}

TEST(XInclude11Accept, ValidHeaderValuesAreIgnoredHints) {
    std::string txt = xptr_unique_path("leptris_xi11_accept", "txt");
    write_file(txt.c_str(), "accepted", 8);
    std::string xml = std::string("<root xmlns:xi='") + kXiNs + "'>"
        "<xi:include href='" + txt + "' parse='text'"
        " accept='text/plain'"
        " accept-language='en-US, en;q=0.5'>"
        "<xi:fallback>bad-fb</xi:fallback></xi:include></root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr);
    ASSERT_EQ(leptris_xinclude_process(doc, nullptr), LEPTRIS_OK);
    LeptrisElement root = leptris_document_root(doc);
    LeptrisNodeRef child = leptris_node_first_child(leptris_element_as_node(root));
    ASSERT_NE(child, nullptr);
    ASSERT_EQ(leptris_node_get_type(child), LEPTRIS_NODE_TYPE_TEXT);
    EXPECT_STREQ(leptris_text_node_get_content(child), "accepted");
    leptris_document_free(doc);
    remove(txt.c_str());
}

TEST(XInclude11Accept, InvalidHeaderValuesAreResourceErrors) {
    /* §3.1: accept / accept-language values containing characters
     * outside #x20..#x7E are disallowed (fatal; resource error under
     * the lenient posture -> xi:fallback). */
    std::string txt = xptr_unique_path("leptris_xi11_accept2", "txt");
    write_file(txt.c_str(), "ok", 2);
    const char* bad_attrs[] = {
        "accept='text/plain&#x9;x'",          /* TAB (0x09) */
        "accept-language='en&#x0A;US'",        /* LF (0x0A) */
        "accept='text/pl&#xE4;in'",            /* non-ASCII (0xC3 0xA4) */
        "accept-language='&#x7F;'",            /* DEL (0x7F) */
    };
    for (const char* attrs : bad_attrs) {
        std::string xml = std::string("<root xmlns:xi='") + kXiNs + "'>"
            "<xi:include href='" + txt + "' parse='text' " + attrs + ">"
            "<xi:fallback>hdr-fb</xi:fallback></xi:include></root>";
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
        ASSERT_NE(doc, nullptr) << attrs;
        ASSERT_EQ(leptris_xinclude_process(doc, nullptr), LEPTRIS_OK);
        LeptrisElement root = leptris_document_root(doc);
        LeptrisNodeRef child =
            leptris_node_first_child(leptris_element_as_node(root));
        ASSERT_NE(child, nullptr) << attrs;
        ASSERT_EQ(leptris_node_get_type(child), LEPTRIS_NODE_TYPE_TEXT)
            << attrs;
        EXPECT_STREQ(leptris_text_node_get_content(child), "hdr-fb")
            << attrs;
        leptris_document_free(doc);
    }
    remove(txt.c_str());
}

TEST(XInclude11Href, AbsentOrEmptyHrefIsResourceError) {
    /* XInclude 1.1 makes href optional (same-document reference). This
     * engine takes the §4.1 permitted resource-error treatment for
     * href absent/empty, so xi:fallback answers. */
    const char doc_xml[] = "<doc><para>p</para></doc>";
    std::string out = xi11_run(
        "leptris_xi11_href", doc_xml,
        "<xi:include fragid='element(para)'>"
        "<xi:fallback><nohref/></xi:fallback></xi:include>");
    EXPECT_TRUE(xi11_contains(out, "nohref")) << out;
    EXPECT_FALSE(xi11_contains(out, "<para")) << out;
    out = xi11_run(
        "leptris_xi11_href", doc_xml,
        "<xi:include href='' xpointer='element(para)'>"
        "<xi:fallback><emptyhref/></xi:fallback></xi:include>");
    EXPECT_TRUE(xi11_contains(out, "emptyhref")) << out;
    /* Neither href nor a pointer: fatal per §3.1.1 -> fallback. */
    out = xi11_run(
        "leptris_xi11_href", doc_xml,
        "<xi:include><xi:fallback><bare/></xi:fallback></xi:include>");
    EXPECT_TRUE(xi11_contains(out, "bare")) << out;
}


}  // namespace\n