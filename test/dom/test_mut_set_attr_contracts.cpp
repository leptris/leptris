// test/dom/test_mut_set_attr_contracts.cpp — #2255 mutation-family
// contracts that the set-attr fast path must preserve.
//
// The bench row mutation_set_attr_2k (2000 DISTINCT names set on one
// element) is served by the doc-level attr index (lane 18). The levers
// on that row — reusing the entry resolution in the new-attr branch,
// memoizing the per-element registration probe, and maintaining the
// index occupancy count during rehash — are allowed to make the row
// cheaper only if nothing observable moves. These specs pin the
// observable surface:
//
//   MutationSetAttr.* — leptris_element_set_attribute semantics:
//                       replace keeps the attribute's position and the
//                       element's attr_count; new names append at the
//                       chain tail in insertion order; a name removed
//                       then re-set appends a fresh attr (no tombstone
//                       resurrection); the large-distinct shape reads
//                       back exactly.
//   MutationResolver.* — the builder-shape document resolution (parse
//                       root + two-call append loop) answers the
//                       owning document for every child, across
//                       successive documents (the #1242 generation
//                       law) — the memo layers under the resolver may
//                       change, the answers may not.

#include <gtest/gtest.h>

#include <string.h>

#include <string>
#include <vector>

#include "leptris.h"

extern "C" {
#include "element.h" /* leptris_element_get_document — the resolve under test */
}

namespace {

// ---------------------------------------------------------------------------
// set_attribute contracts
// ---------------------------------------------------------------------------

// Replace-in-place: updating an existing name must not move the
// attribute in the chain (XML attribute order is observable in
// serialization) and must not change the count.
TEST(MutationSetAttr, ReplaceKeepsPositionAndCount) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r/>";
    LeptrisDocument doc = leptris_parse_string(xml, strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);

    ASSERT_EQ(leptris_element_set_attribute(root, "a", "1"), LEPTRIS_OK);
    ASSERT_EQ(leptris_element_set_attribute(root, "b", "2"), LEPTRIS_OK);
    ASSERT_EQ(leptris_element_set_attribute(root, "c", "3"), LEPTRIS_OK);

    /* Replace the middle one. */
    ASSERT_EQ(leptris_element_set_attribute(root, "b", "B"), LEPTRIS_OK);

    EXPECT_EQ(leptris_element_attribute_count(root), 3u);
    const char* expect_name[3] = {"a", "b", "c"};
    const char* expect_val[3] = {"1", "B", "3"};
    size_t n = 0;
    for (LeptrisAttribute a = leptris_element_first_attribute(root); a;
         a = leptris_attribute_next(a), n++) {
        ASSERT_LT(n, 3u);
        EXPECT_STREQ(leptris_attribute_get_name(a), expect_name[n]);
        EXPECT_STREQ(leptris_attribute_get_value(root, a), expect_val[n]);
    }
    EXPECT_EQ(n, 3u);

    char* out = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out, "<r a=\"1\" b=\"B\" c=\"3\"/>");
    leptris_free_string(out);

    leptris_document_free(doc);
}

// The bench shape: 2000 DISTINCT names set on one element. Every set
// is a new name (append at tail); the chain must read back in exactly
// insertion order with the insertion values, and lookups must reach
// every name. NOTE (#2255 finding, pinned as-is): the element's
// attr_count FIELD is uint8_t and wraps at 255, so the
// leptris_element_attribute_count accessor returns 2000 % 256 for
// this shape — the chain, the values, and the lookups stay exact.
// Widening the field is a struct-layout decision (the ~96-byte
// compact element law) and is NOT pinned here.
TEST(MutationSetAttr, LargeDistinctNamesAppendInInsertionOrder) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r/>";
    LeptrisDocument doc = leptris_parse_string(xml, strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);

    const int kN = 2000;
    char name[16], value[16];
    for (int i = 0; i < kN; i++) {
        snprintf(name, sizeof(name), "a%d", i);
        snprintf(value, sizeof(value), "v%d", i);
        ASSERT_EQ(leptris_element_set_attribute(root, name, value),
                  LEPTRIS_OK);
    }

    /* Full-order readback: name i must sit at chain position i. */
    int i = 0;
    for (LeptrisAttribute a = leptris_element_first_attribute(root); a;
         a = leptris_attribute_next(a), i++) {
        snprintf(name, sizeof(name), "a%d", i);
        snprintf(value, sizeof(value), "v%d", i);
        ASSERT_LT(i, kN);
        EXPECT_STREQ(leptris_attribute_get_name(a), name);
        EXPECT_STREQ(leptris_attribute_get_value(root, a), value);
    }
    EXPECT_EQ(i, kN);

    /* Lookups reach both ends of the chain. */
    EXPECT_STREQ(leptris_element_attribute(root, "a0"), "v0");
    EXPECT_STREQ(leptris_element_attribute(root, "a1999"), "v1999");

    leptris_document_free(doc);
}

// After the index has latched (large distinct shape), a replace must
// still keep position, and neighbors must stay untouched.
TEST(MutationSetAttr, ReplaceAfterIndexLatchKeepsPosition) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r/>";
    LeptrisDocument doc = leptris_parse_string(xml, strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);

    const int kN = 2000;
    char name[16], value[16];
    for (int i = 0; i < kN; i++) {
        snprintf(name, sizeof(name), "a%d", i);
        snprintf(value, sizeof(value), "v%d", i);
        ASSERT_EQ(leptris_element_set_attribute(root, name, value),
                  LEPTRIS_OK);
    }

    /* Replace a mid-chain name through the now-latched index. */
    ASSERT_EQ(leptris_element_set_attribute(root, "a1000", "X"), LEPTRIS_OK);

    int i = 0;
    for (LeptrisAttribute a = leptris_element_first_attribute(root); a;
         a = leptris_attribute_next(a), i++) {
        snprintf(name, sizeof(name), "a%d", i);
        ASSERT_STREQ(leptris_attribute_get_name(a), name);
        if (i == 1000) {
            EXPECT_STREQ(leptris_attribute_get_value(root, a), "X");
        } else {
            snprintf(value, sizeof(value), "v%d", i);
            EXPECT_STREQ(leptris_attribute_get_value(root, a), value);
        }
    }
    EXPECT_EQ(i, kN);

    leptris_document_free(doc);
}

// Remove-then-re-set: the removed attr's index entry is a tombstone;
// re-setting the same name must append a FRESH attribute at the tail
// (no resurrection of the detached storage), with the count net even.
TEST(MutationSetAttr, RemoveThenResetAppendsFreshAtTail) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r/>";
    LeptrisDocument doc = leptris_parse_string(xml, strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);

    const int kN = 40; /* past the walk threshold: index-served */
    char name[16], value[16];
    for (int i = 0; i < kN; i++) {
        snprintf(name, sizeof(name), "a%d", i);
        snprintf(value, sizeof(value), "v%d", i);
        ASSERT_EQ(leptris_element_set_attribute(root, name, value),
                  LEPTRIS_OK);
    }
    ASSERT_EQ(leptris_element_remove_attribute(root, "a7"), LEPTRIS_OK);
    EXPECT_EQ(leptris_element_attribute_count(root), (unsigned)(kN - 1));

    /* Re-set: fresh attr at the TAIL, in position 39 (after a39). */
    ASSERT_EQ(leptris_element_set_attribute(root, "a7", "R"), LEPTRIS_OK);
    EXPECT_EQ(leptris_element_attribute_count(root), (unsigned)kN);

    int seen_a7 = 0;
    int pos = 0;
    int a7_pos = -1;
    for (LeptrisAttribute a = leptris_element_first_attribute(root); a;
         a = leptris_attribute_next(a), pos++) {
        if (strcmp(leptris_attribute_get_name(a), "a7") == 0) {
            seen_a7++;
            a7_pos = pos;
            EXPECT_STREQ(leptris_attribute_get_value(root, a), "R");
        }
    }
    EXPECT_EQ(seen_a7, 1);
    EXPECT_EQ(a7_pos, kN - 1);

    leptris_document_free(doc);
}

// Parse-built chains cross the walk→index threshold on the element's
// FIRST set_attribute: that call bulk-registers every parse-created
// attr into the doc-level index (possibly pre-sizing the table from
// the chain length). The registration must answer exactly like the
// walk it replaces: a new name appends at the tail, a parse-created
// name replaces in place, and the chain order is untouched.
TEST(MutationSetAttr, ParseBuiltLargeChainRegistersAndAnswersExactly) {
    std::string xml = "<r";
    char buf[32];
    for (int i = 0; i < 100; i++) {
        snprintf(buf, sizeof(buf), " k%d='v%d'", i, i);
        xml += buf;
    }
    xml += "/>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc =
        leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);

    /* Replace a parse-created mid-chain name (first set_attribute on
     * the element — this is the call that bulk-registers). */
    ASSERT_EQ(leptris_element_set_attribute(root, "k50", "X"), LEPTRIS_OK);
    /* Then append a fresh name at the tail. */
    ASSERT_EQ(leptris_element_set_attribute(root, "zz", "Z"), LEPTRIS_OK);

    EXPECT_EQ(leptris_element_attribute_count(root), 101u);
    EXPECT_STREQ(leptris_element_attribute(root, "k50"), "X");
    EXPECT_STREQ(leptris_element_attribute(root, "zz"), "Z");
    EXPECT_STREQ(leptris_element_attribute(root, "k0"), "v0");
    EXPECT_STREQ(leptris_element_attribute(root, "k99"), "v99");

    /* Order: k50 stays at position 50; zz sits at position 100. */
    int pos = 0;
    int k50_pos = -1, zz_pos = -1;
    for (LeptrisAttribute a = leptris_element_first_attribute(root); a;
         a = leptris_attribute_next(a), pos++) {
        const char* nm = leptris_attribute_get_name(a);
        if (strcmp(nm, "k50") == 0) k50_pos = pos;
        if (strcmp(nm, "zz") == 0) zz_pos = pos;
    }
    EXPECT_EQ(k50_pos, 50);
    EXPECT_EQ(zz_pos, 100);
    EXPECT_EQ(pos, 101);

    leptris_document_free(doc);
}

// ---------------------------------------------------------------------------
// Builder-shape document resolution (the memo layers under get_document)
// ---------------------------------------------------------------------------

// The append-10k bench shape: parse-built root, two-call create+append
// loop. Every appended child must resolve the owning document — the
// resolver's memo fast tiers are allowed to answer only with the truth.
TEST(MutationResolver, BuilderLoopChildrenResolveOwningDocument) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r/>";
    LeptrisDocument doc = leptris_parse_string(xml, strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);

    const int kN = 500;
    for (int i = 0; i < kN; i++) {
        LeptrisElement c = leptris_element_create(doc, "c");
        ASSERT_NE(c, nullptr);
        ASSERT_EQ(leptris_element_append_child(root, c), LEPTRIS_OK);
        EXPECT_EQ(leptris_element_get_document(c), doc);
    }
    EXPECT_EQ(leptris_element_child_count(root), (size_t)kN);

    /* And after the loop (memo hot): a fresh attribute set still
     * resolves — the set-attr row shares this resolution. */
    EXPECT_EQ(leptris_element_set_attribute(root, "k", "v"), LEPTRIS_OK);
    EXPECT_STREQ(leptris_element_attribute(root, "k"), "v");

    leptris_document_free(doc);
}

// The #1242 law at the builder shape: a freed document's memo pair
// must never answer for the next document's tree, even when the
// allocator recycles addresses. Free doc1 after a builder loop, parse
// doc2, build again — every child of doc2 resolves doc2.
TEST(MutationResolver, FreedDocumentMemoNeverAnswersForNextDocument) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r/>";
    for (int round = 0; round < 8; round++) {
        LeptrisDocument doc = leptris_parse_string(xml, strlen(xml), &st);
        ASSERT_NE(doc, nullptr);
        LeptrisElement root = leptris_document_root(doc);
        for (int i = 0; i < 50; i++) {
            LeptrisElement c = leptris_element_create(doc, "c");
            ASSERT_NE(c, nullptr);
            ASSERT_EQ(leptris_element_append_child(root, c), LEPTRIS_OK);
            ASSERT_EQ(leptris_element_get_document(c), doc);
        }
        char name[16], value[16];
        for (int i = 0; i < 50; i++) {
            snprintf(name, sizeof(name), "a%d", i);
            snprintf(value, sizeof(value), "v%d", i);
            ASSERT_EQ(leptris_element_set_attribute(root, name, value),
                      LEPTRIS_OK);
            ASSERT_STREQ(leptris_element_attribute(root, name), value);
        }
        leptris_document_free(doc);
    }
    SUCCEED();
}

}  // namespace
