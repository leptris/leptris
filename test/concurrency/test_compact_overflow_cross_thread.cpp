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
 * allocations needed. A 32-bit address space cannot hold a >2GB
 * delta, so the cross-thread cases are 64-bit only; the INT32_MIN
 * boundary cases fit both widths. */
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

#if UINTPTR_MAX > 0xFFFFFFFFu
void* const kFarBase = (void*)(uintptr_t)0x100000000ULL;
void* const kFarTarget = (void*)(uintptr_t)0x400000000ULL; /* > 2GB away */
void* const kMinBase = kFarBase;
#else
void* const kMinBase = (void*)(uintptr_t)0x90000000u;
#endif
/* Exactly INT32_MIN below kMinBase — the sentinel value itself. */
void* const kMinTarget =
    (void*)((uintptr_t)kMinBase - (uintptr_t)0x80000000u);

#if UINTPTR_MAX > 0xFFFFFFFFu
TEST(CompactOverflowCrossThread, SentinelWrittenOnCreatorDecodesOnReader) {
    int32_t field = 0;
    int32_t enc = leptris_compact_int32_encode(kFarBase, kFarTarget, &field);
    ASSERT_EQ(enc, INT32_MIN) << "test premise: the delta must overflow";

    std::atomic<void*> got{nullptr};
    std::thread reader([&] {
        got.store(leptris_compact_int32_decode(kFarBase, enc, &field),
                  std::memory_order_release);
    });
    reader.join();
    EXPECT_EQ(got.load(std::memory_order_acquire), kFarTarget);
    leptris_explicit_cleanup();
}

TEST(CompactOverflowCrossThread, SentinelWrittenOnWorkerDecodesOnMain) {
    int32_t field = 0;
    int32_t enc = 0;
    std::thread writer([&] {
        enc = leptris_compact_int32_encode(kFarBase, kFarTarget, &field);
    });
    writer.join();
    ASSERT_EQ(enc, INT32_MIN) << "test premise: the delta must overflow";
    EXPECT_EQ(leptris_compact_int32_decode(kFarBase, enc, &field), kFarTarget);
    leptris_explicit_cleanup();
}

TEST(CompactOverflowCrossThread, DocTaggedEncodeAlsoDecodesOnReader) {
    int32_t field = 0;
    int32_t enc = leptris_compact_int32_encode_doc(kFarBase, kFarTarget,
                                                   &field, nullptr);
    ASSERT_EQ(enc, INT32_MIN);
    std::atomic<void*> got{nullptr};
    std::thread reader([&] {
        got.store(leptris_compact_int32_decode(kFarBase, enc, &field),
                  std::memory_order_release);
    });
    reader.join();
    EXPECT_EQ(got.load(std::memory_order_acquire), kFarTarget);
    leptris_explicit_cleanup();
}
#endif /* UINTPTR_MAX > 0xFFFFFFFFu */

/* A delta of exactly INT32_MIN is the sentinel value itself. The
 * encoders used to return it raw without a table entry; the decode
 * then looked up nothing and returned NULL. */
TEST(CompactOverflowBoundary, MinDeltaSpillsAndDecodes) {
    int32_t field = 0;
    int32_t enc = leptris_compact_int32_encode(kMinBase, kMinTarget, &field);
    ASSERT_EQ(enc, INT32_MIN);
    EXPECT_EQ(leptris_compact_int32_decode(kMinBase, enc, &field), kMinTarget);
    leptris_explicit_cleanup();
}

TEST(CompactOverflowBoundary, MinDeltaInlineSpillsAndDecodes) {
    int32_t field = 0;
    int32_t enc =
        leptris_compact_int32_encode_inline(kMinBase, kMinTarget, &field);
    ASSERT_EQ(enc, INT32_MIN);
    EXPECT_EQ(leptris_compact_int32_decode(kMinBase, enc, &field), kMinTarget);
    leptris_explicit_cleanup();
}

TEST(CompactOverflowBoundary, MinDeltaDocEncodersSpillAndDecode) {
    int32_t field = 0;
    int32_t enc = leptris_compact_int32_encode_doc(kMinBase, kMinTarget,
                                                   &field, nullptr);
    ASSERT_EQ(enc, INT32_MIN);
    EXPECT_EQ(leptris_compact_int32_decode(kMinBase, enc, &field), kMinTarget);

    field = 0;
    enc = leptris_compact_int32_encode_doc_inline(kMinBase, kMinTarget,
                                                  &field, nullptr);
    ASSERT_EQ(enc, INT32_MIN);
    EXPECT_EQ(leptris_compact_int32_decode(kMinBase, enc, &field), kMinTarget);
    leptris_explicit_cleanup();
}

}  // namespace
