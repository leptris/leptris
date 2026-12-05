// test/memory/test_layout_pin.cpp — the #2306 code-placement gate.
//
// An attr-heavy parse's number is decided by the ADDRESSES of the code
// that runs, not only by its instructions: two binaries with
// instruction-identical parse loops differed by ~10% (417 µs vs 377 µs,
// paired interleaved) purely because whole-program LTO had placed the
// loops at different offsets. The default function alignment on these
// toolchains is 4 bytes, so every unrelated edit re-rolls every start
// address. LEPTRIS_HOT (src/leptris/common/port.h) pins the parse hot
// path to LEPTRIS_HOT_ALIGN bytes; this spec fails if the pin is lost.
//
// Only the exported half of the hot set is addressable from a spec --
// the parse loops and the attribute scan are static. They ride the same
// macro; this gate covers the two pool entry points that every parsed
// node allocates through.

#include <gtest/gtest.h>

#include <cstdint>

#include "leptris.h"
#include "pool.h"
#include "port.h"

namespace {

template <typename Fn>
uintptr_t addr_of(Fn fn) {
    return reinterpret_cast<uintptr_t>(fn);
}

}  // namespace

TEST(LayoutPin, HotEntryPointsStartOnTheirBoundary) {
#if LEPTRIS_HOT_PINNED
    EXPECT_EQ(0u, addr_of(&leptris_pool_alloc) % LEPTRIS_HOT_ALIGN);
    EXPECT_EQ(0u,
              addr_of(&leptris_pool_alloc_node_with_content) % LEPTRIS_HOT_ALIGN);
#else
    GTEST_SKIP() << "this toolchain cannot place functions; the pin is a no-op";
#endif
}
