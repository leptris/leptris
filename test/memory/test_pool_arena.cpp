// test/memory/test_pool_arena.cpp — arena-backed pool mode specs
// (TODO 183 Phase 2).
//
// The pool API must behave identically whether backed by pages or by
// one contiguous arena — overflow extends through the growth chain
// (or a tracked block when no chunk can be allocated), never inside
// the sized span, and node+content is always contiguous.

#include <gtest/gtest.h>

extern "C" {
#include "pool.h"
#include "arena.h"
}

#include <cstring>
#include <string>
#include <vector>
#include <algorithm>
#include <cstdint>

namespace {

TEST(PoolArenaMode, CreateIsArenaBacked) {
    LeptrisArena* arena = leptris_arena_create(4096);
    ASSERT_NE(arena, nullptr);
    LeptrisMemoryPool* pool = leptris_pool_create_arena_backed(arena, 1);
    ASSERT_NE(pool, nullptr);
    EXPECT_EQ(leptris_pool_is_arena_backed(pool), 1);
    /* Base for compact-pointer decoding is the arena span. */
    EXPECT_EQ(leptris_pool_get_base(pool), leptris_arena_base(arena));
    leptris_pool_destroy(pool);  /* owns_arena=1 → arena freed too */
}

TEST(PoolArenaMode, PageModePoolIsNotArenaBacked) {
    LeptrisMemoryPool* pool = leptris_pool_create();
    ASSERT_NE(pool, nullptr);
    EXPECT_EQ(leptris_pool_is_arena_backed(pool), 0);
    leptris_pool_destroy(pool);
}

TEST(PoolArenaMode, AllocsLieWithinArenaSpan) {
    LeptrisArena* arena = leptris_arena_create(8192);
    ASSERT_NE(arena, nullptr);
    LeptrisMemoryPool* pool = leptris_pool_create_arena_backed(arena, 1);
    ASSERT_NE(pool, nullptr);
    char* base = (char*)leptris_arena_base(arena);
    for (int i = 0; i < 200; i++) {
        void* p = leptris_pool_alloc(pool, 1 + (size_t)(i % 31));
        ASSERT_NE(p, nullptr) << "i=" << i;
        EXPECT_GE((char*)p, base);
        EXPECT_LT((char*)p, base + 8192);
        EXPECT_EQ((uintptr_t)p % 8, 0u);
    }
    leptris_pool_destroy(pool);
}

TEST(PoolArenaMode, ExhaustionExtendsBeyondSpan) {
    /* Post-Phase-3 contract: the POOL never hard-fails (mutation APIs
     * like element_create can't start returning NULL). Overflow beyond
     * the sized span is satisfied by a tracked extension block — which
     * must lie OUTSIDE [base, base+size): the span stays contiguous
     * and exclusively holds parse-time allocations.
     *
     * Lane-18 round 10: the owning pool's struct carves the arena
     * head first (arena_head_reserved in the stats), so the in-span
     * budget is the arena size minus that carve; a 512-byte arena
     * leaves room for the 120-byte in-span probe below. */
    LeptrisArena* arena = leptris_arena_create(512);
    ASSERT_NE(arena, nullptr);
    LeptrisMemoryPool* pool = leptris_pool_create_arena_backed(arena, 1);
    ASSERT_NE(pool, nullptr);
    char* base = (char*)leptris_arena_base(arena);
    /* In-span allocations stay in-span. */
    char* in_span = (char*)leptris_pool_alloc(pool, 120);
    ASSERT_NE(in_span, nullptr);
    EXPECT_GE(in_span, base);
    EXPECT_LT(in_span, base + 512);
    /* Overflow succeeds but comes from an extension block. */
    char* ext = (char*)leptris_pool_alloc(pool, 4096);
    ASSERT_NE(ext, nullptr);
    EXPECT_TRUE(ext < base || ext >= base + 512)
        << "overflow allocation must not land inside the arena span";
    /* Span accounting unchanged by the extension. */
    EXPECT_LE(leptris_pool_used_size(pool), 512u);
    leptris_pool_destroy(pool);  /* extension freed with the pool */
}

TEST(PoolArenaMode, MutationGrowthNeverFails) {
    /* The motivating case: parse a tiny doc, then build a large tree
     * through the mutation API — the page pool always allowed this,
     * so the arena-backed pool must too. */
    LeptrisArena* arena = leptris_arena_create(64);
    ASSERT_NE(arena, nullptr);
    LeptrisMemoryPool* pool = leptris_pool_create_arena_backed(arena, 1);
    ASSERT_NE(pool, nullptr);
    for (int i = 0; i < 1000; i++) {
        void* p = leptris_pool_alloc(pool, 72);
        ASSERT_NE(p, nullptr) << "i=" << i;
    }
    leptris_pool_destroy(pool);
}

TEST(PoolArenaMode, StrdupRoutesThroughArena) {
    LeptrisArena* arena = leptris_arena_create(1024);
    ASSERT_NE(arena, nullptr);
    LeptrisMemoryPool* pool = leptris_pool_create_arena_backed(arena, 1);
    ASSERT_NE(pool, nullptr);
    char* base = (char*)leptris_arena_base(arena);
    char* s = leptris_pool_strdup(pool, "hello world");
    ASSERT_NE(s, nullptr);
    EXPECT_STREQ(s, "hello world");
    EXPECT_GE(s, base);
    EXPECT_LT(s, base + 1024);
    leptris_pool_destroy(pool);
}

TEST(PoolArenaMode, NodeWithContentAlwaysContiguous) {
    /* Oversized content must stay inside the span in arena mode —
     * the page-mode pool splits it into a separate oversized malloc,
     * which is exactly what broke cross-pointer tree edges. */
    LeptrisArena* arena = leptris_arena_create(64 * 1024);
    ASSERT_NE(arena, nullptr);
    LeptrisMemoryPool* pool = leptris_pool_create_arena_backed(arena, 1);
    ASSERT_NE(pool, nullptr);
    char* base = (char*)leptris_arena_base(arena);

    char* content = nullptr;
    void* node = leptris_pool_alloc_node_with_content(
        pool, 40, 40 * 1024, &content);  /* 40 KB content >> any page */
    ASSERT_NE(node, nullptr);
    ASSERT_NE(content, nullptr);
    EXPECT_GE(content, base);
    EXPECT_LT(content, base + 64 * 1024);
    EXPECT_GE(content, (char*)node + 40);
    /* The whole content must be writable in-span. */
    memset(content, 'z', 40 * 1024);
    content[40 * 1024 - 1] = '\0';
    leptris_pool_destroy(pool);
}

TEST(PoolArenaMode, StringInterningWorksOnArena) {
    LeptrisArena* arena = leptris_arena_create(64 * 1024);
    ASSERT_NE(arena, nullptr);
    LeptrisMemoryPool* pool = leptris_pool_create_arena_backed(arena, 1);
    ASSERT_NE(pool, nullptr);
    StringHashTable* table = leptris_hash_table_create(pool, 16);
    ASSERT_NE(table, nullptr);
    pool->string_cache = table;  /* intern dedup keys off this field */
    LeptrisStringView sv = leptris_sv_from_ptr("chapter", 7);
    char* a = leptris_pool_intern_string(pool, &sv);
    ASSERT_NE(a, nullptr);
    EXPECT_STREQ(a, "chapter");
    /* Second intern of the same view dedups to the same pointer. */
    char* b = leptris_pool_intern_string(pool, &sv);
    EXPECT_EQ(a, b);
    leptris_pool_destroy(pool);
}

TEST(PoolArenaMode, StatsReflectArena) {
    LeptrisArena* arena = leptris_arena_create(2048);
    ASSERT_NE(arena, nullptr);
    LeptrisMemoryPool* pool = leptris_pool_create_arena_backed(arena, 1);
    ASSERT_NE(pool, nullptr);
    EXPECT_EQ(leptris_pool_total_size(pool), 2048u);
    EXPECT_EQ(leptris_pool_used_size(pool), 0u);
    EXPECT_EQ(leptris_pool_page_count(pool), 1u);
    ASSERT_NE(leptris_pool_alloc(pool, 100), nullptr);
    EXPECT_EQ(leptris_pool_used_size(pool), 104u);  /* aligned to 8 */
    leptris_pool_destroy(pool);
}

/* leptris/yeptris-py#249: overflow beyond the sized span is served from a geometric
 * growth chain of pool-owned arena chunks (bump-carved), not one
 * malloc per request — the locality matters to compact-pointer tree
 * edges, which spill to the global overflow table when allocations
 * land >2GB apart. Every grown pointer must be pool-owned so
 * pool_contains and destroy see the whole document. */
TEST(PoolArenaMode, GrowthChainServesOverflowAndIsPoolOwned) {
    LeptrisArena* arena = leptris_arena_create(1024);
    ASSERT_NE(arena, nullptr);
    LeptrisMemoryPool* pool = leptris_pool_create_arena_backed(arena, 1);
    ASSERT_NE(pool, nullptr);
    const char* base = (const char*)leptris_arena_base(arena);
    std::vector<void*> ptrs;
    for (int i = 0; i < 2000; i++) {
        void* p = leptris_pool_alloc(pool, 72);
        ASSERT_NE(p, nullptr) << "i=" << i;
        EXPECT_EQ((uintptr_t)p % 8, 0u);
        EXPECT_TRUE(leptris_pool_contains(pool, p));
        ptrs.push_back(p);
    }
    std::sort(ptrs.begin(), ptrs.end());
    EXPECT_EQ(std::unique(ptrs.begin(), ptrs.end()), ptrs.end());
    bool outside = false;
    for (void* p : ptrs) {
        if ((const char*)p < base || (const char*)p >= base + 1024) {
            outside = true;
            break;
        }
    }
    EXPECT_TRUE(outside) << "growth chain must serve overflow outside the span";
    /* span accounting unchanged by growth, as with extension blocks */
    EXPECT_LE(leptris_pool_used_size(pool), 1024u);
    leptris_pool_destroy(pool);
}

TEST(PoolArenaMode, GrowthChainNodeWithContentStaysContiguous) {
    LeptrisArena* arena = leptris_arena_create(2048);
    ASSERT_NE(arena, nullptr);
    LeptrisMemoryPool* pool = leptris_pool_create_arena_backed(arena, 1);
    ASSERT_NE(pool, nullptr);
    for (int i = 0; i < 200; i++) {
        char* content = nullptr;
        void* node = leptris_pool_alloc_node_with_content(
            pool, 64, 300, &content);
        ASSERT_NE(node, nullptr) << "i=" << i;
        ASSERT_NE(content, nullptr);
        EXPECT_EQ(content, (char*)node + 64);
        EXPECT_TRUE(leptris_pool_contains(pool, node));
        EXPECT_TRUE(leptris_pool_contains(pool, content));
        memset(content, 'a' + (i % 26), 300);
        content[299] = '\0';
    }
    leptris_pool_destroy(pool);
}

TEST(PoolArenaMode, BorrowedArenaOutlivesPool) {
    /* owns_arena=0: pool destroy must not free the caller's arena. */
    LeptrisArena* arena = leptris_arena_create(512);
    ASSERT_NE(arena, nullptr);
    {
        LeptrisMemoryPool* pool = leptris_pool_create_arena_backed(arena, 0);
        ASSERT_NE(pool, nullptr);
        ASSERT_NE(leptris_pool_alloc(pool, 64), nullptr);
        leptris_pool_destroy(pool);
    }
    /* Arena still alive and usable. */
    EXPECT_NE(leptris_arena_alloc(arena, 64), nullptr);
    leptris_arena_destroy(arena);
}

}  // namespace
