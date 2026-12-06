#include <gtest/gtest.h>
#include <cstring>

#include "leptris.h"
extern "C" {
#include "element.h"
#include "pool.h"
#include "arena.h"
}

namespace {

class NamespaceCacheInitialization : public ::testing::Test {
protected:
    LeptrisDocument doc = nullptr;
    LeptrisElement element = nullptr;

    void SetUp() override {
        /* #2279: the ns side cache lives in the document-owned map
         * (keyed by element behind the LEPTRIS_EFLAG_NSCACHE bit), so
         * the fixture owns a real document — the map's pool and the
         * element's document resolution (root-map registration on
         * create) both come from it. */
        doc = leptris_document_create();
        ASSERT_NE(doc, nullptr);
        element = leptris_element_create(doc, "e");
        ASSERT_NE(element, nullptr);
    }

    void TearDown() override {
        leptris_document_free(doc);
    }

    void ExpectEmptyAuxiliaryState(const leptris_ns_cache* cache) {
        ASSERT_NE(cache, nullptr);
        EXPECT_EQ(cache->declarations, nullptr);
        EXPECT_EQ(cache->raw_attrs, nullptr);
        EXPECT_EQ(cache->doc_next, nullptr);
        EXPECT_EQ(cache->prefix_heap, 0);
        EXPECT_EQ(cache->uri_heap, 0);
        EXPECT_EQ(cache->child_gen, 0u);
        EXPECT_EQ(cache->child_cached_gen, 0u);
        EXPECT_EQ(cache->child_idx, 0u);
        EXPECT_EQ(cache->child_node, nullptr);
        // The public raw-attribute read must see no phantom journal entries.
        // Avoid following the poisoned pointer if the assertion above failed.
        if (!cache->raw_attrs) {
            EXPECT_EQ(leptris_element_attributes_raw(element, nullptr, nullptr, 0), 0u);
        }
    }
};

TEST_F(NamespaceCacheInitialization, PrefixSetterStartsWithEmptyAuxiliaryState) {
    char prefix[] = "p";
    leptris_elem_set_prefix(element, prefix,
                             leptris_element_get_pool(element));
    const auto* cache = elem_get_ns_cache(element);
    ASSERT_NE(cache, nullptr);
    EXPECT_EQ(cache->prefix, prefix);
    EXPECT_EQ(cache->namespace_uri, nullptr);
    ExpectEmptyAuxiliaryState(cache);
}

TEST_F(NamespaceCacheInitialization, NamespaceSetterStartsWithEmptyAuxiliaryState) {
    char uri[] = "urn:example";
    leptris_elem_set_ns_uri(element, uri,
                             leptris_element_get_pool(element));
    const auto* cache = elem_get_ns_cache(element);
    ASSERT_NE(cache, nullptr);
    EXPECT_EQ(cache->prefix, nullptr);
    EXPECT_EQ(cache->namespace_uri, uri);
    ExpectEmptyAuxiliaryState(cache);
}

TEST_F(NamespaceCacheInitialization, EnsureStartsEmptyAndPreservesExistingCache) {
    auto* cache = leptris_elem_cache_ensure(element,
                                      leptris_element_get_pool(element));
    ASSERT_NE(cache, nullptr);
    EXPECT_EQ(cache->prefix, nullptr);
    EXPECT_EQ(cache->namespace_uri, nullptr);
    ExpectEmptyAuxiliaryState(cache);

    // Reusing a cache must preserve the state its consumers already stored.
    cache->child_gen = 7;
    EXPECT_EQ(leptris_elem_cache_ensure(element,
                                      leptris_element_get_pool(element)), cache);
    EXPECT_EQ(cache->child_gen, 7u);
}

} // namespace
