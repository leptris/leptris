/* common/simd_text.h — SIMD-accelerated text scan primitives (TODO 175).
 *
 * First consumers of the AOT SIMD framework. Each function has a
 * scalar implementation (always compiled) plus ISA-specialized
 * implementations compiled in separate TUs with the appropriate
 * -m flags (see src/CMakeLists.txt). Dispatch picks the best at
 * runtime via leptris_cpu_detect().
 *
 * Contract: all functions may read at most len bytes. Implementations
 * must not fault on reads beyond len (use length-guarded chunking,
 * not full-width loads past the end).
 */
#ifndef LEPTRIS_COMMON_SIMD_TEXT_H
#define LEPTRIS_COMMON_SIMD_TEXT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Returns nonzero if [s, s+len) contains the byte c, else 0.
 * len == 0 returns 0. */
int leptris_text_contains(const char* s, size_t len, char c);

/* Returns the offset of the first occurrence of c in [s, s+len),
 * or -1 if not found. */
ptrdiff_t leptris_text_find(const char* s, size_t len, char c);

/* Returns the offset of the first occurrence of the 3-byte sequence
 * c0c1c2 in [s, s+len), or -1 if not found. len < 3 returns -1. */
ptrdiff_t leptris_text_find3(const char* s, size_t len,
                             char c0, char c1, char c2);

/* Count occurrences of c in [s, s+len). SIMD-accelerated where
 * available (32/16 bytes per chunk via movemask popcount / vaddvq);
 * scalar memchr-hop fallback. Used for content-derived arena sizing
 * (TODO 183 Phase 3) where occurrence counts can reach ~10^5 —
 * memchr-hopping per hit costs ~10ns each there. */
size_t leptris_text_count_char(const char* s, size_t len, char c);

/* Count occurrences of c0, c1, and c2 in [s, s+len) — one memory
 * pass where a SIMD path is compiled (falls back to three
 * count_char calls otherwise). The parser's sizing pre-scan walks
 * the document once instead of three times. */
void leptris_text_count3(const char* s, size_t len,
                        char c0, char c1, char c2,
                        size_t* n0, size_t* n1, size_t* n2);

/* count3 + "any byte >= 0x80" in one pass (#1842): the parser's
 * sizing pre-scan doubles as the UTF-8 fast gate — pure-ASCII input
 * is valid UTF-8 by construction. Falls back to the scalar loop
 * where no SIMD path is compiled.
 *
 * *amp / *valws (#1842 Track D): counts of '&' and of literal
 * tab/LF/CR — the two sources of content COPIES during parse
 * (entity expansion, §3.3.3 attribute-value normalization). When
 * both are zero the parser can drop the len-sized copy reservation
 * from the arena estimate: a single-line entity-free document
 * copies nothing. */
void leptris_text_count3_high(const char* s, size_t len,
                              char c0, char c1, char c2,
                              size_t* n0, size_t* n1, size_t* n2,
                              int* saw_high, size_t* amp,
                              size_t* valws);

/* Returns 1 when [s, s+len) is valid UTF-8, 0 otherwise. SIMD
 * boundary-vector validation (the Lemire/Steagall construction) with
 * the scalar DFA as the fallback; identical verdicts on every input
 * (pinned by the encoding suite's adversarial matrix + a randomized
 * cross-check). #1842 A5: the parser's UTF-8 gate ran a per-byte DFA
 * over the whole document — the hottest line on UTF-8-dense
 * fixtures (line-level profile, 2026-10-30). */
int leptris_utf8_valid(const char* s, size_t len);

/* The scalar DFA fallback (and the SIMD verdicts' oracle) — also
 * the shared tail anchor for the ISA cores. */
int leptris_utf8_valid_scalar(const char* s, size_t len);

/* leptris#2293: byte offset of the lead byte of the first malformed
 * UTF-8 sequence in [s, s+len), or (size_t)-1 when the run is valid.
 * The scalar oracle's answer, for the diagnostic of a reject any core
 * issued (the validators themselves are accept/reject only). Cold by
 * construction: call it only AFTER a validator rejected the input. */
size_t leptris_utf8_invalid_offset(const char* s, size_t len);

/* Copy [src, src+len) to dst while reporting the parse census flags
 * (#2132): any byte >= 0x80, any '&', and any control byte (< 0x20 —
 * a deliberate superset of tab/LF/CR; valid XML carries no other
 * controls, so the conservatism is unobservable on parseable input).
 * One fused memory pass: the bounded lane's scratch copy IS the
 * census — the standalone whole-document count3_high pre-scan
 * disappears for this class. The flags are ANY-detections (1/0), not
 * counts; callers only branch on them. */
void leptris_copy_census(char* dst, const char* src, size_t len,
                         int* saw_high, int* amp_any, int* ctlws_any);

/* The scalar fallback (and the ISA cores' shared oracle + tail
 * anchor) — exported for the cross-arch equivalence specs. */
void leptris_copy_census_scalar(char* dst, const char* src, size_t len,
                                int* saw_high, int* amp_any,
                                int* ctlws_any);

/* #2352: copy + census with separate CR detection so pretty-printed
 * LF-only documents prove CR-free without disabling the pristine carve. */
void leptris_copy_census_cr(char* dst, const char* src, size_t len,
                            int* saw_high, int* amp_any, int* ctlws_any,
                            int* cr_any);
void leptris_copy_census_cr_scalar(char* dst, const char* src, size_t len,
                                   int* saw_high, int* amp_any, int* ctlws_any,
                                   int* cr_any);

/* #2569: fused clean-text copy for the serializer: copies
 * [src, src+len) to dst and returns 1 when the span contains none of
 * the text-mode escape bytes '&' '<' '>' '\r'. Returns 0 when any is
 * present — dst contents are then unspecified (the scan may stop at
 * the first special) and the caller re-emits the span with escapes.
 * One memory pass: the serializer's clean long-text path previously
 * ran scan_run + memchr('\r') + memcpy — three passes over the span. */
int leptris_copy_text_clean(char* dst, const char* src, size_t len);
int leptris_copy_text_clean_scalar(char* dst, const char* src, size_t len);

/* Copy [src, src+len) to dst while counting c0/c1/c2 occurrences —
 * one fused memory pass (falls back to memcpy + count3 where no
 * SIMD path is compiled). The parser's owns-copy path gets its
 * buffer copy and its arena-sizing counters from a single
 * traversal of the input instead of two. TODO 188. */
void leptris_copy_count3(char* dst, const char* src, size_t len,
                        char c0, char c1, char c2,
                        size_t* n0, size_t* n1, size_t* n2);

/* One-pass text-run scan (#1842): find the first `term` byte in
 * [s, s+len) and report whether f1/f2 occur strictly before it.
 * Returns the term offset, or -1 when absent (flags then cover the
 * whole span). saw_f1/saw_f2 are always written (0 or 1). saw_rb
 * (#2545), when non-NULL, receives whether a literal ']' occurs
 * strictly before the term — the presence gate for the ']]>' WFC
 * probe: the caller only walks the run for the sequence when set,
 * so the common run pays one branch-free compare per vector, never
 * a per-run memchr. Replaces the direct parser's 48-byte inline
 * loop plus up to three per-run memchr calls with a single memory
 * pass. term/f1/f2 must be distinct. */
ptrdiff_t leptris_text_scan_run(const char* s, size_t len, char term,
                                char f1, char f2,
                                int* saw_f1, int* saw_f2, int* saw_rb);

/* The census-gated variant (leptris#2033 round 2): identical
 * contract, for documents whose pre-scan census proved ZERO '&' and
 * zero tab/LF/CR bytes anywhere — the flags are constant 0 and the
 * accumulator chains drop out of the loop. saw_f1/saw_f2 are
 * WRITTEN as 0 (callers read them unconditionally). saw_rb (#2545)
 * is reported exactly as in leptris_text_scan_run. */
ptrdiff_t leptris_text_scan_run_pristine(const char* s, size_t len,
                                         char term,
                                         int* saw_f1, int* saw_f2,
                                         int* saw_rb);

ptrdiff_t leptris_text_scan_run_pristine_neon(const char* s, size_t len,
                                              char term,
                                              int* saw_f1, int* saw_f2,
                                              int* saw_rb);
ptrdiff_t leptris_text_scan_run_pristine_avx2(const char* s, size_t len,
                                              char term,
                                              int* saw_f1, int* saw_f2,
                                              int* saw_rb);

/* ---- Structural span scan (TODO 193 Phase 1: parser v3) ----
 *
 * Records every byte of the XML structural set in [buf, buf+len)
 * as an event. Pass 2 of the two-pass parser walks ONLY these
 * events (typically ~1 per 8-15 bytes in real XML), replacing the
 * byte-at-a-time char+table classification that dominates the
 * single-pass parser (89% of K=50 parse time) with one vector
 * traversal plus a per-hit class lookup. */

#define DPSCAN_WS       1u  /* c <= ' ' (whitespace/controls) */
#define DPSCAN_LT       2u  /* '<' */
#define DPSCAN_GT       3u  /* '>' */
#define DPSCAN_SLASH    4u  /* '/' */
#define DPSCAN_EQ       5u  /* '=' */
#define DPSCAN_QUOTE_S  6u  /* '\'' */
#define DPSCAN_QUOTE_D  7u  /* '"' */
#define DPSCAN_AMP      8u  /* '&' */

typedef struct {
    uint32_t offset;   /* byte offset from buf */
    uint8_t  cls;      /* DPSCAN_* — never 0 */
} LeptrisScanEvent;

/* Shared classification table: leptris_dp_class_table[byte] is 0 for
 * ordinary bytes, else the DPSCAN_* class. The <= ' ' class means
 * control bytes are reported as WS; pass 2 treats non-XML controls
 * as ordinary scan bytes, matching the single-pass parser. */
extern unsigned char leptris_dp_class_table[256];

/* Idempotent one-time fill of the table (call before first use or
 * rely on leptris_text_scan_events to call it). */
void leptris_dp_class_table_init(void);

/* Per-arch kernels (simd_text_avx2.c / simd_text_neon.c): declared
 * unconditionally, defined only under their platform gates. */
int leptris_text_contains_avx2(const char* s, size_t len, char c);
ptrdiff_t leptris_text_find3_avx2(const char* s, size_t len,
                                  char a, char b, char c);
size_t leptris_text_count_char_avx2(const char* s, size_t len, char c);
int leptris_text_contains_neon(const char* s, size_t len, char c);
ptrdiff_t leptris_text_find3_neon(const char* s, size_t len,
                                  char a, char b, char c);
size_t leptris_text_count_char_neon(const char* s, size_t len, char c);
void leptris_text_count3_neon(const char* s, size_t len,
                              char a, char b, char c,
                              size_t* ca, size_t* cb, size_t* cc);
void leptris_text_count3_high_neon(const char* s, size_t len,
                                   char a, char b, char c,
                                   size_t* ca, size_t* cb, size_t* cc,
                                   int* saw_high, size_t* amp,
                                   size_t* valws);
void leptris_text_count3_high_avx2(const char* s, size_t len,
                                   char a, char b, char c,
                                   size_t* ca, size_t* cb, size_t* cc,
                                   int* saw_high, size_t* amp,
                                   size_t* valws);
void leptris_copy_count3_neon(char* dst, const char* src, size_t len,
                              char a, char b, char c,
                              size_t* ca, size_t* cb, size_t* cc);
void leptris_copy_census_neon(char* dst, const char* src, size_t len,
                              int* saw_high, int* amp_any, int* ctlws_any);
void leptris_copy_census_avx2(char* dst, const char* src, size_t len,
                              int* saw_high, int* amp_any, int* ctlws_any);
void leptris_copy_census_cr_neon(char* dst, const char* src, size_t len,
                                 int* saw_high, int* amp_any, int* ctlws_any,
                                 int* cr_any);
void leptris_copy_census_cr_avx2(char* dst, const char* src, size_t len,
                                 int* saw_high, int* amp_any, int* ctlws_any,
                                 int* cr_any);
int leptris_copy_text_clean_neon(char* dst, const char* src, size_t len);
int leptris_copy_text_clean_avx2(char* dst, const char* src, size_t len);
size_t leptris_text_scan_events_neon(const char* buf, size_t len,
                                     LeptrisScanEvent* events, size_t max);
ptrdiff_t leptris_text_scan_run_avx2(const char* s, size_t len, char term,
                                     char f1, char f2,
                                     int* saw_f1, int* saw_f2, int* saw_rb);
ptrdiff_t leptris_text_scan_run_neon(const char* s, size_t len, char term,
                                     char f1, char f2,
                                     int* saw_f1, int* saw_f2, int* saw_rb);

/* Append events for every structural byte to out (capacity max).
 * Returns the number of events written; returns max unchanged as
 * an overflow signal (caller must detect return == max and treat
 * the scan as truncated). len == 0 returns 0. */
size_t leptris_text_scan_events(const char* buf, size_t len,
                               LeptrisScanEvent* out, size_t max);

#ifdef __cplusplus
}
#endif

#endif /* LEPTRIS_COMMON_SIMD_TEXT_H */
