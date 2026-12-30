// test/dom/test_mutation_2570.cpp — #2570 mutation-row fast paths:
// the last-name memo fast create (mut_elem_create_memo_fast), the
// shared call-free fresh splice (mut_append_fresh_fast) used by both
// leptris_element_append_child and leptris_element_create_child, the
// inline element carve, and the lazy element name hash on the
// mutation carve path (elem_name_hash computes on first probe).
//
// Each spec pins the observable contract those levers must preserve
// against the public API: sibling/parent/child-count shape, XPath
// visibility, name lookups (hash pre-filter), tail-cache fallbacks
// after remove/prepend/index-build, QName splitting, and recycled
// mut-block re-initialization across document cycles.
#include <gtest/gtest.h>

#include <string.h>

#include <string>
#include <vector>

#include "leptris.h"

namespace {

std::vector<std::string> ChildNames(LeptrisElement root) {
    std::vector<std::string> out;
    for (LeptrisElement c = leptris_element_first_child(root, NULL); c;
         c = leptris_element_next_sibling(c, NULL)) {
        const char* n = leptris_element_name(c);
        out.push_back(n ? n : "");
    }
    return out;
}

LeptrisElement MakeRoot(LeptrisDocument d, const char* name) {
    LeptrisElement root = leptris_element_create(d, name);
    if (root) leptris_document_set_root(d, root);
    return root;
}

size_t XPathCount(LeptrisDocument d, LeptrisElement ctx, const char* expr) {
    LeptrisXPathResult r = leptris_xpath_eval(d, ctx, expr);
    if (!r) return 0;
    size_t n = leptris_xpath_result_count(r);
    leptris_xpath_result_free(r);
    return n;
}

}  // namespace

TEST(MutFast2570, CreateChildSequentialShapeAndCounts) {
    LeptrisDocument d = leptris_document_create();
    ASSERT_NE(d, nullptr);
    LeptrisElement root = MakeRoot(d, "root");
    ASSERT_NE(root, nullptr);
    for (int i = 0; i < 64; i++) {
        LeptrisElement c = leptris_element_create_child(root, "item");
        ASSERT_NE(c, nullptr);
        ASSERT_EQ(leptris_element_parent(c), root);
    }
    EXPECT_EQ(leptris_element_child_count(root), (size_t)64);
    std::vector<std::string> names = ChildNames(root);
    ASSERT_EQ(names.size(), (size_t)64);
    for (const std::string& n : names) EXPECT_EQ(n, "item");
    LeptrisElement first = leptris_element_first_child(root, "item");
    LeptrisElement last = leptris_element_last_child(root, "item");
    ASSERT_NE(first, nullptr);
    ASSERT_NE(last, nullptr);
    EXPECT_NE(first, last);
    EXPECT_EQ(leptris_element_next_sibling(last, NULL), nullptr);
    leptris_document_free(d);
}

TEST(MutFast2570, CreateChildMixedWithAppendAndAttributeShape) {
    LeptrisDocument d = leptris_document_create();
    ASSERT_NE(d, nullptr);
    LeptrisElement root = MakeRoot(d, "root");
    ASSERT_NE(root, nullptr);
    LeptrisElement a = leptris_element_create_child(root, "a");
    LeptrisElement b = leptris_element_create(d, "b");
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);
    ASSERT_EQ(leptris_element_append_child(root, b), LEPTRIS_OK);
    LeptrisElement c = leptris_element_create_child(root, "c");
    ASSERT_NE(c, nullptr);
    std::vector<std::string> names = ChildNames(root);
    std::vector<std::string> want = {"a", "b", "c"};
    EXPECT_EQ(names, want);
    EXPECT_EQ(leptris_element_parent(b), root);
    EXPECT_EQ(leptris_element_parent(c), root);
    EXPECT_EQ(leptris_element_child_count(root), (size_t)3);
    leptris_document_free(d);
}

TEST(MutFast2570, CreateChildAfterRemoveTailAndMiddle) {
    LeptrisDocument d = leptris_document_create();
    ASSERT_NE(d, nullptr);
    LeptrisElement root = MakeRoot(d, "root");
    ASSERT_NE(root, nullptr);
    LeptrisElement a = leptris_element_create_child(root, "a");
    LeptrisElement b = leptris_element_create_child(root, "b");
    LeptrisElement c = leptris_element_create_child(root, "c");
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);
    ASSERT_NE(c, nullptr);
    /* Remove the cached tail: the next create_child must not splice
     * through the detached tail. */
    ASSERT_EQ(leptris_element_remove_child(root, c), LEPTRIS_OK);
    LeptrisElement e = leptris_element_create_child(root, "e");
    ASSERT_NE(e, nullptr);
    EXPECT_EQ(ChildNames(root), (std::vector<std::string>{"a", "b", "e"}));
    /* Remove the middle child: the tail cache slot still names e. */
    ASSERT_EQ(leptris_element_remove_child(root, b), LEPTRIS_OK);
    LeptrisElement f = leptris_element_create_child(root, "f");
    ASSERT_NE(f, nullptr);
    EXPECT_EQ(ChildNames(root), (std::vector<std::string>{"a", "e", "f"}));
    EXPECT_EQ(leptris_element_parent(f), root);
    EXPECT_EQ(leptris_element_child_count(root), (size_t)3);
    leptris_document_free(d);
}

TEST(MutFast2570, CreateChildAfterPrependKeepsOrder) {
    LeptrisDocument d = leptris_document_create();
    ASSERT_NE(d, nullptr);
    LeptrisElement root = MakeRoot(d, "root");
    ASSERT_NE(root, nullptr);
    LeptrisElement a = leptris_element_create_child(root, "a");
    ASSERT_NE(a, nullptr);
    LeptrisElement z = leptris_element_create(d, "z");
    ASSERT_NE(z, nullptr);
    ASSERT_EQ(leptris_element_prepend_child(root, z), LEPTRIS_OK);
    LeptrisElement b = leptris_element_create_child(root, "b");
    ASSERT_NE(b, nullptr);
    EXPECT_EQ(ChildNames(root), (std::vector<std::string>{"z", "a", "b"}));
    leptris_document_free(d);
}

TEST(MutFast2570, CreateChildAfterElementIndexBuilt) {
    LeptrisDocument d = leptris_document_create();
    ASSERT_NE(d, nullptr);
    LeptrisElement root = MakeRoot(d, "root");
    ASSERT_NE(root, nullptr);
    ASSERT_NE(leptris_element_create_child(root, "c"), nullptr);
    /* A descendant-axis query builds the document's element index. */
    EXPECT_EQ(XPathCount(d, root, "//c"), (size_t)1);
    ASSERT_NE(leptris_element_create_child(root, "c"), nullptr);
    ASSERT_NE(leptris_element_create_child(root, "c"), nullptr);
    EXPECT_EQ(XPathCount(d, root, "//c"), (size_t)3);
    EXPECT_EQ(leptris_element_child_count(root), (size_t)3);
    EXPECT_EQ(ChildNames(root),
              (std::vector<std::string>{"c", "c", "c"}));
    leptris_document_free(d);
}

TEST(MutFast2570, UniqueNamesAcrossInternCapStayResolvable) {
    LeptrisDocument d = leptris_document_create();
    ASSERT_NE(d, nullptr);
    LeptrisElement root = MakeRoot(d, "root");
    ASSERT_NE(root, nullptr);
    const int kN = 9000;  /* past the 8192-name intern cap: carve path */
    for (int i = 0; i < kN; i++) {
        std::string nm = "n" + std::to_string(i);
        ASSERT_NE(leptris_element_create_child(root, nm.c_str()), nullptr);
    }
    EXPECT_EQ(leptris_element_child_count(root), (size_t)kN);
    /* Name lookups after the cap (lazy name hash computed on probe). */
    for (int i : {0, 1, 8191, 8192, 8999}) {
        std::string nm = "n" + std::to_string(i);
        LeptrisElement f = leptris_element_first_child(root, nm.c_str());
        ASSERT_NE(f, nullptr) << nm;
        EXPECT_STREQ(leptris_element_name(f), nm.c_str());
        EXPECT_EQ(f, leptris_element_last_child(root, nm.c_str()));
    }
    EXPECT_EQ(XPathCount(d, root, "//n8500"), (size_t)1);
    EXPECT_EQ(XPathCount(d, root, "//n8999"), (size_t)1);
    EXPECT_EQ(XPathCount(d, root, "//missing"), (size_t)0);
    /* Child chain length is exact end to end. */
    size_t n = 0;
    for (LeptrisElement c = leptris_element_first_child(root, NULL); c;
         c = leptris_element_next_sibling(c, NULL))
        n++;
    EXPECT_EQ(n, (size_t)kN);
    leptris_document_free(d);
}

TEST(MutFast2570, LazyHashOnCarvePathMatchesFirstProbe) {
    LeptrisDocument d = leptris_document_create();
    ASSERT_NE(d, nullptr);
    LeptrisElement root = MakeRoot(d, "root");
    ASSERT_NE(root, nullptr);
    const int kN = 8192 + 108;  /* past cap: every name takes carve path */
    for (int i = 0; i < kN; i++) {
        std::string nm = "u" + std::to_string(i);
        LeptrisElement e = leptris_element_create(d, nm.c_str());
        ASSERT_NE(e, nullptr);
        ASSERT_EQ(leptris_element_append_child(root, e), LEPTRIS_OK);
    }
    /* First probe computes the lazy hash; the cached second probe must
     * answer identically for a hit and a miss. */
    for (int rep = 0; rep < 2; rep++) {
        LeptrisElement f = leptris_element_first_child(root, "u8250");
        ASSERT_NE(f, nullptr);
        EXPECT_STREQ(leptris_element_name(f), "u8250");
        EXPECT_EQ(XPathCount(d, root, "//u8250"), (size_t)1);
        EXPECT_EQ(leptris_element_first_child(root, "u8251") != nullptr,
                  true);
        EXPECT_EQ(XPathCount(d, root, "//u99999"), (size_t)0);
    }
    leptris_document_free(d);
}

TEST(MutFast2570, ColonQNameStillSplitsOnCreate) {
    LeptrisDocument d = leptris_document_create();
    ASSERT_NE(d, nullptr);
    LeptrisElement root = MakeRoot(d, "root");
    ASSERT_NE(root, nullptr);
    LeptrisElement e = leptris_element_create_child(root, "p:local");
    ASSERT_NE(e, nullptr);
    const char* nm = leptris_element_name(e);
    ASSERT_NE(nm, nullptr);
    EXPECT_STREQ(nm, "local");
    EXPECT_EQ(leptris_element_first_child(root, "local"), e);
    EXPECT_EQ(leptris_element_first_child(root, "p:local"), nullptr);
    leptris_document_free(d);
}

TEST(MutFast2570, TwoDocumentsInterleavedBuild) {
    LeptrisDocument d1 = leptris_document_create();
    LeptrisDocument d2 = leptris_document_create();
    ASSERT_NE(d1, nullptr);
    ASSERT_NE(d2, nullptr);
    LeptrisElement r1 = MakeRoot(d1, "one");
    LeptrisElement r2 = MakeRoot(d2, "two");
    ASSERT_NE(r1, nullptr);
    ASSERT_NE(r2, nullptr);
    for (int i = 0; i < 32; i++) {
        ASSERT_NE(leptris_element_create_child(r1, "a"), nullptr);
        ASSERT_NE(leptris_element_create_child(r2, "b"), nullptr);
    }
    EXPECT_EQ(leptris_element_child_count(r1), (size_t)32);
    EXPECT_EQ(leptris_element_child_count(r2), (size_t)32);
    EXPECT_EQ(ChildNames(r1).front(), "a");
    EXPECT_EQ(ChildNames(r2).front(), "b");
    leptris_document_free(d1);
    /* r2 stays valid after d1 (and its recycled blocks) are gone. */
    EXPECT_EQ(leptris_element_child_count(r2), (size_t)32);
    ASSERT_NE(leptris_element_create_child(r2, "b"), nullptr);
    EXPECT_EQ(leptris_element_child_count(r2), (size_t)33);
    leptris_document_free(d2);
}

TEST(MutFast2570, RecycledBlocksFullyInitializedAcrossDocs) {
    for (int cycle = 0; cycle < 4; cycle++) {
        LeptrisDocument d = leptris_document_create();
        ASSERT_NE(d, nullptr);
        LeptrisElement root = MakeRoot(d, "root");
        ASSERT_NE(root, nullptr);
        const int kN = 1500;  /* one full 1024-element block + remainder */
        for (int i = 0; i < kN; i++) {
            LeptrisElement c = leptris_element_create_child(root, "c");
            ASSERT_NE(c, nullptr);
            ASSERT_EQ(leptris_element_parent(c), root);
            ASSERT_EQ(leptris_element_child_count(c), (size_t)0);
            ASSERT_EQ(leptris_element_first_child(c, NULL), nullptr);
        }
        ASSERT_EQ(leptris_element_child_count(root), (size_t)kN);
        char* xml = leptris_document_serialize(d, NULL);
        ASSERT_NE(xml, nullptr);
        std::string s(xml);
        leptris_free_string(xml);
        EXPECT_EQ(s.rfind("<root><c/><c/>", 0), (size_t)0);
        EXPECT_NE(s.find("</root>"), std::string::npos);
        leptris_document_free(d);
    }
}

TEST(MutFast2570, CreateAndCreateChildProduceSameTree) {
    std::string s1, s2;
    for (int mode = 0; mode < 2; mode++) {
        LeptrisDocument d = leptris_document_create();
        ASSERT_NE(d, nullptr);
        LeptrisElement root = MakeRoot(d, "root");
        ASSERT_NE(root, nullptr);
        for (int i = 0; i < 16; i++) {
            LeptrisElement e;
            if (mode == 0) {
                e = leptris_element_create(d, i % 2 ? "x" : "y");
                ASSERT_NE(e, nullptr);
                ASSERT_EQ(leptris_element_append_child(root, e), LEPTRIS_OK);
            } else {
                e = leptris_element_create_child(root, i % 2 ? "x" : "y");
                ASSERT_NE(e, nullptr);
            }
            if (i % 3 == 0)
                ASSERT_EQ(leptris_element_set_attribute(e, "i",
                                                        std::to_string(i).c_str()),
                          LEPTRIS_OK);
        }
        char* xml = leptris_document_serialize(d, NULL);
        ASSERT_NE(xml, nullptr);
        (mode == 0 ? s1 : s2) = xml;
        leptris_free_string(xml);
        leptris_document_free(d);
    }
    EXPECT_EQ(s1, s2);
}
