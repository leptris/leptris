/* test/xpath/test_nodeset_cow.cpp — #2475: XPathNodeSet copy-on-write
 * item arrays.
 *
 * An XSLT 3.0 xsl:iterate that threads a growing sequence param used
 * to deep-copy the whole item array on every copy (the pushed binding,
 * the scratch varset materialization, the variable lookup). The #1548
 * resource law says a sequence binding is immutable, so a copy SHARES
 * the item array and materializes a private array on the first
 * mutating add.
 *
 * These specs pin the contract directly on the internal nodeset API:
 *   - deep_copy on a heap-backed set shares the array (pointer
 *     identity — the O(1) property; the pre-fix clone allocated a new
 *     array per copy);
 *   - the first mutating xpath_nodeset_add unshares: the source's
 *     count/array are untouched and the copy owns a different array;
 *   - shared synthetic text members stay live while any holder lives
 *     and are disposed (parked) exactly when the last holder goes;
 *   - freeing holders in either order is balanced. */

#include <gtest/gtest.h>

#include <cstdio>
#include <cstring>
#include <string>

#include "leptris.h"

extern "C" {
#include "../leptris/xpath/evaluator.h"
#include "../leptris/xpath/evaluator_internal.h"
}

namespace {

/* A heap-backed synthetic-text sequence (capacity > inline, so the
 * item array lives on the heap and can be shared). */
XPathNodeSet* make_seq(size_t n) {
    XPathNodeSet* ns = xpath_nodeset_new_with_capacity(n + 1);
    if (!ns) return nullptr;
    for (size_t i = 0; i < n; i++) {
        char buf[32];
        std::snprintf(buf, sizeof buf, "label %zu", i);
        XPathTextNode* tn = xpath_synth_text(buf, std::strlen(buf));
        if (!tn) break;
        xpath_nodeset_add(ns, tn);
    }
    ns->owns_synthetic_text = 1;
    ns->is_sequence = 1;
    return ns;
}

}  // namespace

TEST(NodeSetCow, DeepCopySharesTheItemArray) {
    XPathNodeSet* src = make_seq(40);
    ASSERT_NE(src, nullptr);
    ASSERT_GT(src->capacity, (size_t)XPATH_NODESET_INLINE_CAPACITY);
    ASSERT_NE(src->nodes, src->inline_data);

    XPathNodeSet* dst = xpath_nodeset_deep_copy(src);
    ASSERT_NE(dst, nullptr);
    /* O(1): the copy points at the same item array, not a fresh one. */
    EXPECT_EQ(dst->nodes, src->nodes);
    EXPECT_EQ(dst->count, src->count);
    EXPECT_EQ(dst->capacity, src->capacity);
    EXPECT_EQ(dst->owns_synthetic_text, 1);

    xpath_nodeset_free(dst);
    xpath_nodeset_free(src);
}

TEST(NodeSetCow, FirstMutatingAddMaterializesAPrivateArray) {
    XPathNodeSet* src = make_seq(40);
    ASSERT_NE(src, nullptr);
    XPathNodeSet* dst = xpath_nodeset_deep_copy(src);
    ASSERT_NE(dst, nullptr);
    ASSERT_EQ(dst->nodes, src->nodes);

    XPathTextNode* extra = xpath_synth_text("extra", 5);
    ASSERT_NE(extra, nullptr);
    xpath_nodeset_add(dst, extra);

    /* The source is untouched; the copy owns its new array. */
    EXPECT_EQ(src->count, (size_t)40);
    EXPECT_EQ(dst->count, (size_t)41);
    EXPECT_NE(dst->nodes, src->nodes);
    for (size_t i = 0; i < 40; i++)
        EXPECT_EQ(dst->nodes[i], src->nodes[i]);
    EXPECT_EQ(dst->nodes[40], extra);

    xpath_nodeset_free(dst);
    xpath_nodeset_free(src);
}

TEST(NodeSetCow, BothHoldersMutateIndependently) {
    XPathNodeSet* src = make_seq(32);
    ASSERT_NE(src, nullptr);
    XPathNodeSet* dst = xpath_nodeset_deep_copy(src);
    ASSERT_NE(dst, nullptr);

    XPathTextNode* a = xpath_synth_text("dst-only", 8);
    XPathTextNode* b = xpath_synth_text("src-only", 8);
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);
    xpath_nodeset_add(dst, a);
    xpath_nodeset_add(src, b);

    EXPECT_EQ(dst->count, (size_t)33);
    EXPECT_EQ(src->count, (size_t)33);
    EXPECT_NE(dst->nodes, src->nodes);
    EXPECT_EQ(dst->nodes[32], a);
    EXPECT_EQ(src->nodes[32], b);
    for (size_t i = 0; i < 32; i++)
        EXPECT_EQ(dst->nodes[i], src->nodes[i]);

    xpath_nodeset_free(dst);
    xpath_nodeset_free(src);
}

TEST(NodeSetCow, SharedSyntheticMembersOutliveTheFreedSource) {
    XPathNodeSet* src = make_seq(40);
    ASSERT_NE(src, nullptr);
    XPathTextNode* m0 = (XPathTextNode*)src->nodes[0];
    XPathNodeSet* dst = xpath_nodeset_deep_copy(src);
    ASSERT_NE(dst, nullptr);

    xpath_nodeset_free(src);
    /* The copy still holds a live reference to every member. */
    EXPECT_EQ((int)XPATH_NODE_TYPE(m0), (int)LEPTRIS_NODE_TEXT);
    EXPECT_STREQ(m0->content, "label 0");

    /* Materializing the private array keeps the members live. */
    xpath_nodeset_add(dst, xpath_synth_text("x", 1));
    EXPECT_EQ((int)XPATH_NODE_TYPE(m0), (int)LEPTRIS_NODE_TEXT);
    EXPECT_STREQ(m0->content, "label 0");

    /* Last holder goes: the member parks (refcount reached zero). */
    xpath_nodeset_free(dst);
    EXPECT_EQ((int)XPATH_NODE_TYPE(m0),
              (int)LEPTRIS_NODE_XPATH_PARKED);
}

TEST(NodeSetCow, SharedSyntheticMembersOutliveTheFreedCopy) {
    XPathNodeSet* src = make_seq(40);
    ASSERT_NE(src, nullptr);
    XPathTextNode* m0 = (XPathTextNode*)src->nodes[0];
    XPathNodeSet* dst = xpath_nodeset_deep_copy(src);
    ASSERT_NE(dst, nullptr);

    xpath_nodeset_free(dst);
    EXPECT_EQ((int)XPATH_NODE_TYPE(m0), (int)LEPTRIS_NODE_TEXT);
    EXPECT_STREQ(m0->content, "label 0");

    xpath_nodeset_free(src);
    EXPECT_EQ((int)XPATH_NODE_TYPE(m0),
              (int)LEPTRIS_NODE_XPATH_PARKED);
}

TEST(NodeSetCow, TailAppendClaimsTheSharedBlockInPlace) {
    XPathNodeSet* src = make_seq(40);
    ASSERT_NE(src, nullptr);
    /* capacity 41 > count 40: one unclaimed tail slot. */
    ASSERT_GT(src->capacity, src->count);
    XPathNodeSet* dst = xpath_nodeset_deep_copy(src);
    ASSERT_NE(dst, nullptr);
    ASSERT_EQ(dst->nodes, src->nodes);

    XPathTextNode* extra = xpath_synth_text("tail", 4);
    ASSERT_NE(extra, nullptr);
    xpath_nodeset_append_tail(dst, extra);

    /* In place: the shared array is reused, only dst's count moves. */
    EXPECT_EQ(dst->nodes, src->nodes);
    EXPECT_EQ(dst->count, (size_t)41);
    EXPECT_EQ(src->count, (size_t)40);
    EXPECT_EQ(dst->nodes[40], extra);

    /* A second holder appending at its own (older) count conflicts
     * with the claimed tail — it materializes a private array. */
    XPathNodeSet* other = xpath_nodeset_deep_copy(src);
    ASSERT_NE(other, nullptr);
    ASSERT_EQ(other->count, (size_t)40);
    XPathTextNode* extra2 = xpath_synth_text("tail2", 5);
    ASSERT_NE(extra2, nullptr);
    xpath_nodeset_append_tail(other, extra2);
    EXPECT_NE(other->nodes, src->nodes);
    EXPECT_EQ(other->count, (size_t)41);
    EXPECT_EQ(other->nodes[40], extra2);
    EXPECT_EQ(dst->nodes[40], extra);

    xpath_nodeset_free(other);
    xpath_nodeset_free(dst);
    xpath_nodeset_free(src);
}

TEST(NodeSetCow, TailAppendGrowsTheBlockOncePerDoubling) {
    /* capacity == count: the tail append must grow into a fresh
     * block, copying the prefix once. */
    XPathNodeSet* src = make_seq(32);
    ASSERT_NE(src, nullptr);
    src->capacity = src->count;
    XPathNodeSet* dst = xpath_nodeset_deep_copy(src);
    ASSERT_NE(dst, nullptr);

    XPathTextNode* extra = xpath_synth_text("tail", 4);
    ASSERT_NE(extra, nullptr);
    xpath_nodeset_append_tail(dst, extra);
    EXPECT_NE(dst->nodes, src->nodes);
    EXPECT_EQ(dst->count, (size_t)33);
    EXPECT_EQ(dst->nodes[32], extra);
    EXPECT_EQ(src->count, (size_t)32);
    for (size_t i = 0; i < 32; i++)
        EXPECT_EQ(dst->nodes[i], src->nodes[i]);

    xpath_nodeset_free(dst);
    xpath_nodeset_free(src);
}

TEST(NodeSetCow, TailAppendRefcountsBalanceAcrossFreeOrder) {
    XPathNodeSet* src = make_seq(40);
    ASSERT_NE(src, nullptr);
    XPathTextNode* m0 = (XPathTextNode*)src->nodes[0];
    XPathNodeSet* dst = xpath_nodeset_deep_copy(src);
    ASSERT_NE(dst, nullptr);
    XPathTextNode* extra = xpath_synth_text("tail", 4);
    ASSERT_NE(extra, nullptr);
    xpath_nodeset_append_tail(dst, extra);

    /* Freeing the source leaves the copy (and the tail member) live. */
    xpath_nodeset_free(src);
    EXPECT_EQ((int)XPATH_NODE_TYPE(m0), (int)LEPTRIS_NODE_TEXT);
    EXPECT_EQ((int)XPATH_NODE_TYPE(extra), (int)LEPTRIS_NODE_TEXT);

    /* The last holder parks every block member exactly once. */
    xpath_nodeset_free(dst);
    EXPECT_EQ((int)XPATH_NODE_TYPE(m0),
              (int)LEPTRIS_NODE_XPATH_PARKED);
    EXPECT_EQ((int)XPATH_NODE_TYPE(extra),
              (int)LEPTRIS_NODE_XPATH_PARKED);
}

TEST(NodeSetCow, InlineSmallSetStillCopies) {
    XPathNodeSet* src = xpath_nodeset_new();
    ASSERT_NE(src, nullptr);
    for (int i = 0; i < 4; i++) {
        char buf[16];
        std::snprintf(buf, sizeof buf, "s%d", i);
        xpath_nodeset_add(src, xpath_synth_text(buf, std::strlen(buf)));
    }
    src->owns_synthetic_text = 1;
    ASSERT_EQ(src->nodes, src->inline_data);

    XPathNodeSet* dst = xpath_nodeset_deep_copy(src);
    ASSERT_NE(dst, nullptr);
    EXPECT_EQ(dst->count, (size_t)4);
    EXPECT_NE(dst->nodes, src->nodes);
    for (size_t i = 0; i < 4; i++)
        EXPECT_EQ(dst->nodes[i], src->nodes[i]);

    /* Mutating one does not touch the other. */
    xpath_nodeset_add(dst, xpath_synth_text("z", 1));
    EXPECT_EQ(src->count, (size_t)4);
    EXPECT_EQ(dst->count, (size_t)5);

    xpath_nodeset_free(dst);
    xpath_nodeset_free(src);
}
