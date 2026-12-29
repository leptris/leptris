// test/common/test_port.cpp — common/port.h strndup shim specs.
//
// leptris-rs#164: the Linux→mingw cross toolchain defines _WIN32 /
// __MINGW32__ but not _MSC_VER, and its runtime exports no strndup,
// so the shim must apply on every Windows toolchain, not only MSVC.
// The portable helper (leptris_strndup) is compiled on every platform
// so its truncation semantics stay pinned here; the strndup call
// routes through the shim on Windows and through libc on POSIX, and
// the two must agree.

#include <gtest/gtest.h>

#include <cstdlib>
#include <cstring>
#include <string>

#include "port.h"

namespace {

static std::string via_shim(const char* s, size_t n) {
    char* p = leptris_strndup(s, n);
    EXPECT_NE(p, nullptr);
    if (!p) return std::string();
    std::string out(p);
    std::free(p);
    return out;
}

static std::string via_strndup_call(const char* s, size_t n) {
    char* p = strndup(s, n);
    EXPECT_NE(p, nullptr);
    if (!p) return std::string();
    std::string out(p);
    std::free(p);
    return out;
}

}  // namespace

TEST(PortStrndup, CopiesUpToNDroppingTheTail) {
    EXPECT_EQ(via_shim("abcdef", 3), "abc");
}

TEST(PortStrndup, StopsAtNulBeforeN) {
    EXPECT_EQ(via_shim("ab\0cd", 5), "ab");
}

TEST(PortStrndup, ZeroLengthYieldsEmptyString) {
    char* p = leptris_strndup("abc", 0);
    ASSERT_NE(p, nullptr);
    EXPECT_EQ(p[0], '\0');
    std::free(p);
}

TEST(PortStrndup, NLargerThanLengthCopiesWholeString) {
    EXPECT_EQ(via_shim("abc", 100), "abc");
}

TEST(PortStrndup, EmptySourceIsEmptyString) {
    EXPECT_EQ(via_shim("", 4), "");
}

TEST(PortStrndup, StrndupCallMatchesOnEveryPlatform) {
    struct Case { const char* s; size_t n; };
    static const Case cases[] = {
        {"abcdef", 3}, {"abcdef", 0}, {"abcdef", 6}, {"abcdef", 64},
        {"ab\0cd", 5}, {"", 3},
    };
    for (const Case& c : cases) {
        EXPECT_EQ(via_strndup_call(c.s, c.n), via_shim(c.s, c.n));
    }
}
