/* common/port.h — Portability shims for non-GCC/Clang compilers (MSVC).
 *
 * Centralizes the small set of compiler intrinsics and GCC-isms the
 * codebase uses so the rest of the source stays portable:
 *
 *   - LEPTRIS_CTZ(mask) — count trailing zeros (GCC: __builtin_ctz,
 *     MSVC: _BitScanForward).
 *   - LEPTRIS_CTZ64(mask) — the 64-bit form (GCC: __builtin_ctzll,
 *     MSVC: two _BitScanForward halves).
 *   - strdup/strndup shims for CRTs that lack them: MSVC's CRT (which
 *     only ships _strdup and lacks strndup entirely), and the older
 *     mingw-w64 runtimes reached through Linux→mingw cross toolchains.
 *
 * Add to this file rather than scattering #ifdef _MSC_VER across the
 * codebase. */
#ifndef LEPTRIS_COMMON_PORT_H
#define LEPTRIS_COMMON_PORT_H

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdlib.h>

#if defined(_MSC_VER)
#  include <intrin.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Count trailing zeros --------------------------------------------- */

#if defined(__GNUC__) || defined(__clang__)
#  define LEPTRIS_CTZ(mask) __builtin_ctz(mask)
#elif defined(_MSC_VER)
static __inline int leptris_msvc_ctz(uint32_t mask) {
    unsigned long pos;
    if (_BitScanForward(&pos, mask)) return (int)pos;
    return 32;
}
#  define LEPTRIS_CTZ(mask) leptris_msvc_ctz((uint32_t)(mask))
#else
/* Fallback: O(n) loop. */
static __inline int leptris_port_ctz(uint32_t mask) {
    if (mask == 0) return 32;
    int n = 0;
    while ((mask & 1u) == 0) { mask >>= 1; n++; }
    return n;
}
#  define LEPTRIS_CTZ(mask) leptris_port_ctz((uint32_t)(mask))
#endif

/* ---- Count trailing zeros, 64-bit -------------------------------------- */

#if defined(__GNUC__) || defined(__clang__)
#  define LEPTRIS_CTZ64(mask) __builtin_ctzll(mask)
#elif defined(_MSC_VER)
static __inline int leptris_msvc_ctz64(uint64_t mask) {
    unsigned long pos;
    if (_BitScanForward(&pos, (uint32_t)mask)) return (int)pos;
    if (_BitScanForward(&pos, (uint32_t)(mask >> 32))) return (int)pos + 32;
    return 64;
}
#  define LEPTRIS_CTZ64(mask) leptris_msvc_ctz64(mask)
#else
/* Fallback: O(n) loop. */
static __inline int leptris_port_ctz64(uint64_t mask) {
    if (mask == 0) return 64;
    int n = 0;
    while ((mask & 1u) == 0) { mask >>= 1; n++; }
    return n;
}
#  define LEPTRIS_CTZ64(mask) leptris_port_ctz64(mask)
#endif

/* ---- Byte swap, 64-bit -------------------------------------------------- */
/* LEPTRIS_BSWAP64 reverses the byte order of a 64-bit word. The word <->
 * string conversions (dom/element.h: leptris_word8_*) carry a LOGICAL
 * layout — string byte i occupies bits [8i, 8i+8) — whose MEMORY image
 * is the host's own, so every copy between the two converts at the
 * boundary. The conversion is selected at compile time (see
 * LEPTRIS_HOST_BIG_ENDIAN below): on little-endian hosts it folds away
 * and no swap is emitted. */
#if defined(__GNUC__) || defined(__clang__)
#  define LEPTRIS_BSWAP64(w) __builtin_bswap64((uint64_t)(w))
#elif defined(_MSC_VER)
#  define LEPTRIS_BSWAP64(w) _byteswap_uint64((uint64_t)(w))
#else
static __inline uint64_t leptris_port_bswap64(uint64_t w) {
    return ((w & UINT64_C(0x00000000000000FF)) << 56) |
           ((w & UINT64_C(0x000000000000FF00)) << 40) |
           ((w & UINT64_C(0x0000000000FF0000)) << 24) |
           ((w & UINT64_C(0x00000000FF000000)) << 8)  |
           ((w & UINT64_C(0x000000FF00000000)) >> 8)  |
           ((w & UINT64_C(0x0000FF0000000000)) >> 24) |
           ((w & UINT64_C(0x00FF000000000000)) >> 40) |
           ((w & UINT64_C(0xFF00000000000000)) >> 56);
}
#  define LEPTRIS_BSWAP64(w) leptris_port_bswap64((uint64_t)(w))
#endif

/* ---- Byte swap, 32-bit -------------------------------------------------- */
/* The 32-bit form of the same boundary conversion, for the parser's
 * SWAR word probes (flat/dp_swar.h): a memcpy-loaded word is in the
 * host's loading order and the lane math is derived once for the
 * little-endian order, so a big-endian host reverses the word where
 * the string becomes a word (leptris#2279, leptris#2298). */
#if defined(__GNUC__) || defined(__clang__)
#  define LEPTRIS_BSWAP32(w) __builtin_bswap32((uint32_t)(w))
#elif defined(_MSC_VER)
#  define LEPTRIS_BSWAP32(w) _byteswap_ulong((unsigned long)(uint32_t)(w))
#else
static __inline uint32_t leptris_port_bswap32(uint32_t w) {
    return ((w & UINT32_C(0x000000FF)) << 24) |
           ((w & UINT32_C(0x0000FF00)) << 8) |
           ((w >> 8) & UINT32_C(0x0000FF00)) |
           (w >> 24);
}
#  define LEPTRIS_BSWAP32(w) leptris_port_bswap32((uint32_t)(w))
#endif

/* Host byte order as a 0/1 compile-time constant: 1 on big-endian.
 * The explicit defined() guards matter — a bare `__BYTE_ORDER__ ==
 * __ORDER_BIG_ENDIAN__` evaluates 0 == 0 on a compiler that defines
 * neither and silently selects the big-endian path. */
#if defined(__BYTE_ORDER__) && defined(__ORDER_BIG_ENDIAN__) && \
    (__BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)
#  define LEPTRIS_HOST_BIG_ENDIAN 1
#else
#  define LEPTRIS_HOST_BIG_ENDIAN 0
#endif

/* ---- Inline / noinline hints ------------------------------------------ */
/* LEPTRIS_NOINLINE keeps cold paths (DOCTYPE, entity expansion, error
 * recovery) out of the hot path's i-cache working set. The hot parse
 * loop shares a translation unit with code that runs 0–1 times per
 * document; without noinline the compiler may inline rarely-used
 * branches into the loop body, polluting the instruction cache.
 *
 * LEPTRIS_ALWAYS_INLINE is the inverse — use sparingly, only on helpers
 * that are proven hot and too small for the call overhead. */
#if defined(__GNUC__) || defined(__clang__)
#  define LEPTRIS_NOINLINE __attribute__((noinline))
#  define LEPTRIS_ALWAYS_INLINE __attribute__((always_inline)) inline
#elif defined(_MSC_VER)
#  define LEPTRIS_NOINLINE __declspec(noinline)
#  define LEPTRIS_ALWAYS_INLINE __forceinline
#else
#  define LEPTRIS_NOINLINE
#  define LEPTRIS_ALWAYS_INLINE inline
#endif

/* ---- Code placement ------------------------------------------------------ */
/* LEPTRIS_CODE_ALIGNED(N) pins a function's start address onto an N-byte
 * boundary of the final image. These toolchains give a function 4 bytes
 * of alignment by default, so its address — and the address of every loop
 * in it — is decided by how much code the link happened to place in front
 * of it: an edit in an unrelated translation unit re-rolls it. On an
 * attr-heavy parse that lottery was worth ~10% (#2306: two binaries with
 * instruction-identical parse loops, 417 µs vs 377 µs). MSVC aligns
 * functions itself and ignores the attribute. */
#if defined(__GNUC__) || defined(__clang__)
#  define LEPTRIS_CODE_ALIGNED(N) __attribute__((aligned(N)))
#else
#  define LEPTRIS_CODE_ALIGNED(N)
#endif

/* LEPTRIS_HOT marks a function on the parse hot path and pins its start
 * to LEPTRIS_HOT_ALIGN bytes (a build may override the value; 0 = off).
 * LEPTRIS_HOT_PINNED is 1 when the attribute is effective, so a spec can
 * assert the pin where it exists and skip where the toolchain cannot
 * place functions. 4096 is NOT a safe value: the run-time slide randomizes
 * address bits from 14 up, and page-level pins measured erratic (#2306). */
#ifndef LEPTRIS_HOT_ALIGN
#  define LEPTRIS_HOT_ALIGN 64
#endif
#if LEPTRIS_HOT_ALIGN > 0 && (defined(__GNUC__) || defined(__clang__))
#  define LEPTRIS_HOT LEPTRIS_CODE_ALIGNED(LEPTRIS_HOT_ALIGN)
#  define LEPTRIS_HOT_PINNED 1
#else
#  define LEPTRIS_HOT
#  define LEPTRIS_HOT_PINNED 0
#endif

/* ---- restrict-qualified pointer locals --------------------------------- */
/* LEPTRIS_RESTRICT qualifies a POINTER DECLARATION (`T* LEPTRIS_RESTRICT
 * p`): every access to the object it designates in its scope goes
 * through pointers based on it, so stores through it cannot touch any
 * other live object — the compiler may keep unrelated locals and
 * struct fields in registers across those stores. Every C99 compiler
 * spells it __restrict (MSVC too); elsewhere it degrades to nothing. */
#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 199901L
#  define LEPTRIS_RESTRICT __restrict
#elif defined(__GNUC__) || defined(__clang__) || defined(_MSC_VER)
#  define LEPTRIS_RESTRICT __restrict
#else
#  define LEPTRIS_RESTRICT
#endif

/* ---- Unaligned-load safety -------------------------------------------- */
/* LEPTRIS_UNALIGNED_OK is set on platforms where unaligned loads of
 * 32-bit values are safe and cheap (x86, ARM64, most 64-bit targets).
 * Used to guard 4-byte ASCII fast paths in parse loops. On strict
 * alignment architectures (older ARMs, some MIPS) the guard falls
 * back to the byte-at-a-time loop. */
#if defined(__x86_64__) || defined(__i386__) || defined(_M_X64) || defined(_M_IX86) \
    || defined(__aarch64__) || defined(_M_ARM64) || defined(__powerpc64__) \
    || defined(__riscv_xlen) && (__riscv_xlen >= 64)
#  define LEPTRIS_UNALIGNED_OK 1
#else
#  define LEPTRIS_UNALIGNED_OK 0
#endif

/* ---- Library-load constructor ----------------------------------------- */
/* Runs a function once at DLL/EXE load. GCC/Clang use the constructor
 * attribute; MSVC uses the .CRT$XCU section with a function pointer.
 *
 * Usage at file scope:
 *
 *   static void my_init(void) { ... }
 *   LEPTRIS_CONSTRUCTOR(my_init)
 *
 * The macro emits either an __attribute__((constructor)) declaration
 * (GCC/Clang) or an MSVC CRT-initializer slot that points to my_init.
 */
#if defined(__GNUC__) || defined(__clang__)
#  define LEPTRIS_CONSTRUCTOR(fn) \
       __attribute__((constructor)) static void fn##_ctor(void) { fn(); }
#elif defined(_MSC_VER)
#  define LEPTRIS_CONSTRUCTOR(fn) \
       __pragma(section(".CRT$XCU", read)) \
       __declspec(allocate(".CRT$XCU")) \
       static void (*fn##_crt_init)(void) = (fn);
#else
/* Fallback: no-op. Caller must invoke init explicitly. */
#  define LEPTRIS_CONSTRUCTOR(fn) \
       static void fn##_unused(void) { (void)fn; }
#endif

/* ---- Thread-local storage --------------------------------------------- */
/* GCC/Clang accept __thread directly; MSVC's C compiler doesn't
 * recognize __thread (use __declspec(thread) instead). */
#if defined(_MSC_VER)
#  define LEPTRIS_THREAD_LOCAL __declspec(thread)
#else
#  define LEPTRIS_THREAD_LOCAL __thread
#endif

/* ---- Internal linkage marker ------------------------------------------ */
/* Internal entry points must not leak into the shared-library ABI.
 * Windows already hides them (no __declspec(dllexport)) and macOS
 * build flags hide non-exported globals, but plain ELF keeps default
 * visibility — leptris_set_error escaped into the Linux dynamic table
 * while being absent from the PE exports, which no cross-platform FFI
 * mirror can attach against (#1197 release cascade). */
#if defined(_WIN32) || !(defined(__GNUC__) || defined(__clang__))
#  define LEPTRIS_LOCAL
#else
#  define LEPTRIS_LOCAL __attribute__((visibility("hidden")))
#endif

/* ---- Mutex (TODO.concurrency/08) -------------------------------------- */
/* SRWLock (MSVC) and pthread_mutex both have static initializers, so
 * a process-global guarded by these needs no runtime init.
 *
 * mingw/gnullvm cross toolchains (the aarch64 Windows gem builds) carry
 * neither a pthread runtime nor winpthreads: a cross build defines
 * _WIN32 but not _MSC_VER, so the pthread branch failed to link
 * ("undefined symbol: pthread_mutex_lock"). The guarded sections are
 * short, so a CAS spinlock on the same __sync builtins arena.c uses
 * off MSVC stands in. */
#if defined(_MSC_VER)
#  include <windows.h>
typedef SRWLOCK leptris_mutex_t;
#  define LEPTRIS_MUTEX_INIT SRWLOCK_INIT
#  define LEPTRIS_MUTEX_LOCK(m) AcquireSRWLockExclusive(m)
#  define LEPTRIS_MUTEX_UNLOCK(m) ReleaseSRWLockExclusive(m)
#elif defined(_WIN32)
typedef int leptris_mutex_t;
#  define LEPTRIS_MUTEX_INIT 0
#  define LEPTRIS_MUTEX_LOCK(m) do { \
       while (!__sync_bool_compare_and_swap((volatile int*)(m), 0, 1)) {} \
   } while (0)
#  define LEPTRIS_MUTEX_UNLOCK(m) __sync_lock_release((volatile int*)(m))
#else
#  include <pthread.h>
typedef pthread_mutex_t leptris_mutex_t;
#  define LEPTRIS_MUTEX_INIT PTHREAD_MUTEX_INITIALIZER
#  define LEPTRIS_MUTEX_LOCK(m) pthread_mutex_lock(m)
#  define LEPTRIS_MUTEX_UNLOCK(m) pthread_mutex_unlock(m)
#endif

/* ---- POSIX string functions ------------------------------------------- */

#if defined(_MSC_VER)
/* MSVC's CRT ships _strdup (no strdup). Map strdup to _strdup. */
#  define strdup(s) _strdup(s)

/* MSVC lacks POSIX strcasecmp/strncasecmp. Map to _stricmp/_strnicmp. */
#  define strcasecmp(s1, s2) _stricmp((s1), (s2))
#  define strncasecmp(s1, s2, n) _strnicmp((s1), (s2), (n))

/* MSVC's strtok_s has the same three-arg signature as POSIX strtok_r. */
#  define strtok_r(s, delim, ctx) strtok_s((s), (delim), (ctx))
#else
/* POSIX: strcasecmp/strncasecmp live in <strings.h>. */
#  include <strings.h>
#endif

/* strndup: MSVC's CRT lacks it entirely, and the older mingw-w64
 * runtimes (the xpack gcc 12.4.0 cross toolchain used by
 * rake-compiler-dock) do not export it either. A Linux→mingw cross
 * build defines _WIN32/__MINGW32__ but NOT _MSC_VER, so a shim gated
 * on _MSC_VER alone left the call bound to a libc symbol that the
 * target runtime does not provide (leptris-rs#164). Keep the portable
 * helper available everywhere and map strndup onto it on every
 * Windows toolchain; POSIX libc supplies strndup. */
static __inline char* leptris_strndup(const char* s, size_t n) {
    size_t len = 0;
    while (len < n && s[len] != '\0') len++;
    char* p = (char*)malloc(len + 1);
    if (!p) return NULL;
    memcpy(p, s, len);
    p[len] = '\0';
    return p;
}

#if defined(_WIN32) || defined(__MINGW32__)
#  define strndup(s, n) leptris_strndup((s), (n))
#endif

#ifdef __cplusplus
}
#endif

#endif /* LEPTRIS_COMMON_PORT_H */
