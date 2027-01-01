/* lib/src/sax/sax_internal.h
 *
 * Internal SAX parser layout.  Both the recursive parser
 * (parser.c) and the streaming state machine (streaming.c) need
 * the same struct; keeping it here avoids re-declaration drift
 * and gives the streaming implementation a clean place to add
 * fields without touching the existing parser.
 *
 * Public consumers never see this header.
 */
#ifndef LEPTRIS_SAX_INTERNAL_H
#define LEPTRIS_SAX_INTERNAL_H

#include "../../include/leptris/sax/sax.h"
#include <stddef.h>

/* Hard cap on element nesting for the explicit element-name stack
 * (TODO 116).  Same number as the recursive parser's depth guard.
 * At ~32 B per frame + name + attrs this caps streaming memory at
 * ~8 KB for the stack alone. */
#ifndef LEPTRIS_SAX_MAX_DEPTH
#define LEPTRIS_SAX_MAX_DEPTH 256
#endif

/* One block of the scratch arena. Individually malloc'd, chained, and
 * never resized — handed-out pointers stay valid for the parser's
 * lifetime (issue #625). */
typedef struct SaxScratchBlock {
    struct SaxScratchBlock* next;
    size_t cap;
    size_t len;
    char data[];
} SaxScratchBlock;

/* One element frame on the explicit nesting stack (TODO 116). */
#define SAX_NAME_INLINE 48u   /* names <= 47 bytes: no allocation */
#define SAX_ATTRS_INLINE 36u  /* up to 17 attributes + NULL inline */

/* Inline element-stack slots embedded in the parser struct. The
 * one-shot entry (leptris_sax_parse) places the parser on the C stack;
 * embedding the full LEPTRIS_SAX_MAX_DEPTH frames (~100 KB) turned every
 * call into a large malloc/free pair. 16 frames cover every realistic
 * document nesting; deeper documents spill to elem_stack_ext (heap),
 * allocated on the first push past the inline slots. */
#define SAX_ELEM_INLINE 16

/* #2591/#2593/#2605: DROP_WS_TEXT blank classification space state —
 * the libxml2 areBlanks `space` stack (spacePush / spacePop), mirroring
 * the DOM lanes' DP_SPACE_* constants:
 *   UNSET    inherited default: element-content heuristic.
 *   DEFAULT  explicit xml:space="default": heuristic.
 *   PRESERVE xml:space="preserve": blank runs are always content;
 *            descendants inherit it until overridden.
 * There is no sticky mixed-content state (#2605): the heuristic keeps
 * a blank run only as a childless element's closing content, after a
 * text child, or when the first kept child is text. */
#define SXS_SPACE_UNSET    (-1)
#define SXS_SPACE_DEFAULT  0
#define SXS_SPACE_PRESERVE 1

typedef struct SaxElementFrame {
    /* Name storage: inline for the common short-name case (round 14:
     * the per-element malloc+free this replaces measured ~10% of SAX
     * parse, not the "under 1%" the old comment claimed). Long names
     * take name_heap; either way `name` points at valid storage for
     * the element's LIFO lifetime. */
    char   name_buf[SAX_NAME_INLINE];
    char*  name_heap;      /* NULL unless name_len >= SAX_NAME_INLINE */
    char*  name;           /* name_buf or name_heap, NUL-terminated */
    size_t name_len;
    /* Flat array of [name, value, name, value, ...] terminated by NULL.
     * Value pointers are scratch-owned; the ARRAY is inline for up to
     * SAX_ATTRS_INLINE entries, heap beyond. */
    char*  attrs_inline[SAX_ATTRS_INLINE];
    char** attrs_heap;     /* NULL while the inline array suffices */
    char** attrs;          /* attrs_inline or attrs_heap */
    size_t attr_count;
    size_t attr_cap;
    int    self_closing;   /* Already emitted start+end (empty element). */
    /* #2593/#2591/#2605: DROP_WS_TEXT classification state (DOM
     * areBlanks parity). `space` is the libxml2 space state
     * (SXS_SPACE_*): inherited at element push, then overridden by
     * the element's own xml:space attribute when its start tag
     * completes. has_children / first_child_text / last_child_text
     * carry the areBlanks heuristic: a blank run is kept only in
     * PRESERVE, in a childless element that closes immediately, or
     * after a text child (last or first). */
    signed char space;
    unsigned char has_children;
    unsigned char first_child_text;
    unsigned char last_child_text;
} SaxElementFrame;

/* One internal-subset general entity declaration (issue #801):
 * `<!ENTITY name "value">`.  name/value are malloc-owned copies. */
typedef struct SaxInternalEntity {
    char*  name;
    size_t name_len;
    char*  value;
    size_t value_len;
} SaxInternalEntity;

/* Streaming state machine states (TODO 116).  See streaming.c for
 * the transition table and per-state contracts. */
typedef enum {
    SAX_ST_TOPLEVEL,         /* Pre-root: skipping XML decl/DOCTYPE/misc. */
    SAX_ST_ELEM_OPEN_NAME,   /* Just past '<', scanning element name. */
    SAX_ST_ATTR_LIST,        /* Inside opening tag: attrs / whitespace / '>'. */
    SAX_ST_ATTR_NAME,        /* Scanning attribute name. */
    SAX_ST_ATTR_EQ,          /* Between name and '=', skipping whitespace. */
    SAX_ST_ATTR_VALUE_QUOTE, /* Past '=', skipping whitespace, expecting quote. */
    SAX_ST_ATTR_VALUE,       /* Inside quoted attribute value. */
    SAX_ST_ELEM_CONTENT,     /* Between '>' and '</tag>': dispatch text/child. */
    SAX_ST_TEXT,             /* Scanning text content, emitting characters(). */
    SAX_ST_CLOSING_TAG,      /* Inside '</tag>'. */
    SAX_ST_COMMENT,          /* Inside '<!-- ... -->'. */
    SAX_ST_CDATA,            /* Inside '<![CDATA[ ... ]]>'. */
    SAX_ST_PI,               /* Inside '<?...?>'. */
    SAX_ST_DONE,
    SAX_ST_ERROR
} SaxState;

/* Internal parser layout.  Shared by parser.c (legacy one-shot path)
 * and streaming.c (TODO 116 state machine).  Fields are documented
 * where the meaning is non-obvious. */
struct LeptrisSAXParser {
    /* Handler + scratch arena.  These are the "hot" members used on
     * every callback -- keep them at the front so they share a cache
     * line. */
    LeptrisSAXHandler* handler;
    void* user_data;

    /* Stream view: pos, end.  For legacy one-shot this is the
     * complete input; for streaming feeds it's [start, accum_end). */
    const char* pos;
    const char* end;
    int line;
    int column;
    int has_error;
    char error_message[256];

    /* Lane-18 Door A opt-outs (#1459): LEPTRIS_PARSE_SKIP_*
     * consumers on the streaming path — 0 (the default) keeps the
     * duplicate-attribute scan and per-byte position accounting. */
    unsigned skip_flags;

    /* Scratch arena (TODO 102). Block chain: every string handed to
     * callbacks (element/attr names, attr values, comments, PI data)
     * lives until parser free. Blocks are appended as needed and
     * NEVER moved or reallocated — a single realloc-growing buffer
     * invalidated the attr pointers parked in element frames and
     * pending_attr_name (issue #625). Persisted across feed() calls
     * so element-name pointers remain valid until the matching end
     * tag. */
    SaxScratchBlock* scratch;
    SaxScratchBlock* scratch_tail;

    /* Legacy incremental buffering (TODO 89).  When streaming == 0,
     * feed() accumulates here and parses once is_final is set. */
    char*  input_buf;
    size_t input_len;
    size_t input_cap;
    int    document_started;
    int    document_ended;

    /* ----- TODO 116 streaming additions ----- */

    /* Explicit state.  SAVED across feed() calls so the parser can
     * be resumed mid-token. */
    SaxState state;

    /* Explicit element-name stack.  Bounded by LEPTRIS_SAX_MAX_DEPTH;
     * inline for the first SAX_ELEM_INLINE frames, heap beyond. */
    SaxElementFrame elem_stack[SAX_ELEM_INLINE];
    SaxElementFrame* elem_stack_ext;
    size_t elem_depth;

    /* Per-token carry-over.  When a token (attr name, attr value,
     * comment, CDATA, PI target/data, closing tag name) might
     * straddle a chunk boundary, the partial bytes are buffered
     * here.  Cleared when the token completes. */
    char*  carry;
    size_t carry_len;
    size_t carry_cap;

    /* How many bytes of input_buf have already been scanned.  On
     * each feed(), new bytes are appended to input_buf, then
     * pos = input_buf + consumed_offset, end = input_buf + input_len.
     * After dispatch, consumed_offset = pos - input_buf.  This lets
     * the state machine resume mid-token without re-scanning. */
    size_t consumed_offset;

    /* Pending attribute name (between ATTR_NAME and ATTR_VALUE).
     * Scratch-owned pointer; valid only while state == ATTR_EQ or
     * ATTR_VALUE. */
    const char* pending_attr_name;
    /* Position of the pending attribute's NAME — the diagnostic
     * point for recoverable errors (issue #647, libxml2 points at
     * the duplicate). */
    int pending_attr_line;
    int pending_attr_column;

    /* Feature flag: 0 = legacy buffering (default), 1 = streaming
     * state machine. */
    int    streaming;

    /* One-shot parse (TODO.max-perf/2-3 slice 1): the whole input
     * arrives in a single feed and stays alive for the parser's
     * lifetime (pull buffer mode). Tokens can never straddle a
     * chunk boundary, so name scans run in place with one direct
     * copy into the frame instead of carry+scratch+frame. */
    int    one_shot;

    /* Emitted start_document once we've committed to parsing --
     * used to avoid emitting twice across feed() calls. */
    int    start_emitted;
    int    end_emitted;

    /* §2.11 line-end normalization state (issue #801): set when the
     * last emitted literal character-data byte was a CR, so an LF
     * opening the next span is the second half of a CRLF pair and
     * is absorbed (a chunk boundary can split the pair). */
    int    pending_cr;

    /* Leading UTF-8 BOM skip (issue #801): still at byte 0 of the
     * document entity. Cleared once the BOM decision is made. */
    int    at_input_start;

    /* Internal-subset general entity declarations (issue #801):
     * `<!ENTITY name "value">` captured from a DOCTYPE internal
     * subset so SAX character data and attribute values can expand
     * them. Names/values are malloc-owned; freed by
     * leptris_sax_streaming_reset. */
    SaxInternalEntity* entities;
    size_t entity_count;
    size_t entity_cap;

    /* #2593: DROP_WS_TEXT pending blank run. While the flag is set, a
     * raw whitespace-only text span is held here until the terminating
     * markup is known (the per-element areBlanks decision needs both
     * the element's space/children state and whether the next markup
     * is the closing tag; a chunk boundary can split the run or the
     * '<' from its kind byte). Raw bytes are kept (not collapsed) so a
     * CRLF split across feeds collapses at emission. Freed by
     * leptris_sax_streaming_reset. Unused while the flag is off. */
    char*  ws_pending;
    size_t ws_pending_len;
    size_t ws_pending_cap;
};

#endif /* LEPTRIS_SAX_INTERNAL_H */
