/* leptris#2422: the compact overflow table must be process-wide.
 *
 * The table maps a compact field's address to the pointer its
 * INT32_MIN sentinel stands for. It used to be thread-local: an
 * element created on one thread (Ruby Ractor worker / worker pool /
 * GC finalizer) carried a sentinel whose entry lived only in the
 * creating thread's table. A decode on any other thread missed the
 * (empty) foreign table, returned NULL, and the serializer
 * dereferenced it.
 *
 * Pointer-value probes with hand-made base/target pairs: no >2GB
 * allocations needed. */
#include <gtest/gtest.h>
extern "C" {
#include "leptris.h"
}
extern "C" {
#include "compact.h"
}
#include <atomic>
#include <cstdint>
#include <thread>

namespace {

void* const kBase = (void*)(uintptr_t)0x100000000ULL;
void* const kTarget = (void*)(uintptr_t)0x400000000ULL; /* > 2GB away */

TEST(CompactOverflowCrossThread, SentinelWrittenOnCreatorDecodesOnReader) {
    int32_t field = 0;
    int32_t enc = leptris_compact_int32_encode(kBase, kTarget, &field);
    ASSERT_EQ(enc, INT32_MIN) << "test premise: the delta must overflow";

    std::atomic<void*> got{nullptr};
    std::thread reader([&] {
        got.store(leptris_compact_int32_decode(kBase, enc, &field),
                  std::memory_order_release);
    });
    reader.join();
    EXPECT_EQ(got.load(std::memory_order_acquire), kTarget);
    leptris_explicit_cleanup();
}

TEST(CompactOverflowCrossThread, SentinelWrittenOnWorkerDecodesOnMain) {
    int32_t field = 0;
    int32_t enc = 0;
    std::thread writer([&] {
        enc = leptris_compact_int32_encode(kBase, kTarget, &field);
    });
    writer.join();
    ASSERT_EQ(enc, INT32_MIN) << "test premise: the delta must overflow";
    EXPECT_EQ(leptris_compact_int32_decode(kBase, enc, &field), kTarget);
    leptris_explicit_cleanup();
}

TEST(CompactOverflowCrossThread, DocTaggedEncodeAlsoDecodesOnReader) {
    int32_t field = 0;
    int32_t enc = leptris_compact_int32_encode_doc(kBase, kTarget, &field,
                                                   nullptr);
    ASSERT_EQ(enc, INT32_MIN);
    std::atomic<void*> got{nullptr};
    std::thread reader([&] {
        got.store(leptris_compact_int32_decode(kBase, enc, &field),
                  std::memory_order_release);
    });
    reader.join();
    EXPECT_EQ(got.load(std::memory_order_acquire), kTarget);
    leptris_explicit_cleanup();
}

/* A delta of exactly INT32_MIN is the sentinel value itself. The
 * encoders used to return it raw without a table entry; the decode
 * then looked up nothing and returned NULL. */
TEST(CompactOverflowBoundary, MinDeltaSpillsAndDecodes) {
    int32_t field = 0;
    void* target = (void*)((uintptr_t)kBase - (uintptr_t)0x80000000ULL);
    int32_t enc = leptris_compact_int32_encode(kBase, target, &field);
    ASSERT_EQ(enc, INT32_MIN);
    EXPECT_EQ(leptris_compact_int32_decode(kBase, enc, &field), target);
    leptris_explicit_cleanup();
}

TEST(CompactOverflowBoundary, MinDeltaInlineSpillsAndDecodes) {
    int32_t field = 0;
    void* target = (void*)((uintptr_t)kBase - (uintptr_t)0x80000000ULL);
    int32_t enc = leptris_compact_int32_encode_inline(kBase, target, &field);
    ASSERT_EQ(enc, INT32_MIN);
    EXPECT_EQ(leptris_compact_int32_decode(kBase, enc, &field), target);
    leptris_explicit_cleanup();
}

TEST(CompactOverflowBoundary, MinDeltaDocEncodersSpillAndDecode) {
    int32_t field = 0;
    void* target = (void*)((uintptr_t)kBase - (uintptr_t)0x80000000ULL);
    int32_t enc = leptris_compact_int32_encode_doc(kBase, target, &field,
                                                   nullptr);
    ASSERT_EQ(enc, INT32_MIN);
    EXPECT_EQ(leptris_compact_int32_decode(kBase, enc, &field), target);

    field = 0;
    enc = leptris_compact_int32_encode_doc_inline(kBase, target, &field,
                                                  nullptr);
    ASSERT_EQ(enc, INT32_MIN);
    EXPECT_EQ(leptris_compact_int32_decode(kBase, enc, &field), target);
    leptris_explicit_cleanup();
}

}  // namespace
