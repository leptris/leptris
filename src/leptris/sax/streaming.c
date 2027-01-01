/* lib/src/sax/streaming.c
 *
 * TODO 116 — Streaming SAX state machine.
 *
 * The legacy recursive-descent parser (parser.c) cannot be resumed
 * mid-token: when the recursive call stack is unwound, the parse
 * position lives in call-stack-allocated locals.  We therefore keep
 * leptris_sax_parse() (one-shot) using the recursive path -- that's
 * fast and simple -- and offer the streaming path as an opt-in via
 * leptris_sax_parser_set_streaming(1).
 *
 * Carry-over model
 * ----------------
 * A state that can be interrupted mid-token (name scan, attribute
 * value, comment, CDATA, PI, closing-tag name) uses `carry` to hold
 * the partial bytes.  On the next feed(), the state is re-entered
 * with carry_len > 0; the state treats carry as the prefix of the
 * token and continues scanning into the new input.
 *
 *   carry = [partial bytes from last feed]
 *   new input = [p->pos, p->end)
 *
 * The state scans carry first (it's already in memory), then new
 * input.  When the token completes:
 *   - The full token bytes are copied to the scratch arena
 *     (carry bytes + new-input bytes consumed).
 *   - p->pos advances past the consumed new-input bytes.
 *   - carry is reset.
 *
 * Memory cost: max single-token length.  For typical XML this is the
 * longest attribute value or comment, both bounded by document
 * content (not document size -- a 1 GB stream of <p>text</p> has
 * max token ~4 bytes).
 *
 * State semantics
 * ---------------
 * Each handler returns one of:
 *   SAX_STEP_OK        — progress; dispatcher calls the same state again
 *   SAX_STEP_DONE      — state complete; dispatcher advances state
 *   SAX_STEP_NEED_MORE — ran out of input mid-token; suspend until next feed
 *   SAX_STEP_ERR       — parse error (already reported via handler)
 */

#include "sax_internal.h"
#include "../common/string_view.h"
#include "../common/entities.h"
#include "../common/simd_text.h"
#include "../common/port.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdlib.h>
#include <ctype.h>
#include <stdio.h>

#define SAX_STEP_OK         0
#define SAX_STEP_DONE       1
#define SAX_STEP_NEED_MORE  2
#define SAX_STEP_ERR       -1

/* ============================================================================
 * Chartype table (mirrors parser.c; kept private to avoid coupling)
 * ============================================================================ */

#define SAX_CT_SPACE       1
#define SAX_CT_NAME_START  2
#define SAX_CT_NAME_CHAR   4
#define SAX_CT_QUOTE       16

/* Rows 8..F classify every byte >= 0x80 as name-start + name-char:
 * UTF-8 multibyte sequences are accepted leniently as XML names
 * (issue #801), mirroring the DOM parser's CT_UTF8 handling in
 * common/chartype.c — byte-level acceptance keeps a sequence split
 * across stream chunks scanning without extra state. */
static const unsigned char sxs_chartype[256] = {
    /*       0  1  2  3  4  5  6  7  8  9  A  B  C  D  E  F */
    /* 0 */  0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 0, 0, 1, 0, 0,
    /* 1 */  0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    /* 2 */  1, 0,16, 0, 0, 0, 0,16, 0, 0, 0, 0, 0, 4, 4, 0,
    /* 3 */ 12,12,12,12,12,12,12,12,12,12, 4, 0, 0, 0, 0, 0,
    /* 4 */  0, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6,
    /* 5 */  6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 0, 0, 0, 0, 6,
    /* 6 */  0, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6,
    /* 7 */  6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 0, 0, 0, 0, 0,
    /* 8 */  6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6,
    /* 9 */  6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6,
    /* A */  6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6,
    /* B */  6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6,
    /* C */  6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6,
    /* D */  6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6,
    /* E */  6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6,
    /* F */  6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6,
};

static inline int sxs_is_ws(char c)        { return (sxs_chartype[(unsigned char)c] & SAX_CT_SPACE)      != 0; }
static inline int sxs_is_name_start(char c){ return (sxs_chartype[(unsigned char)c] & SAX_CT_NAME_START) != 0; }
static inline int sxs_is_name_char(char c) { return (sxs_chartype[(unsigned char)c] & SAX_CT_NAME_CHAR)  != 0; }
static inline int sxs_is_quote(char c)     { return (sxs_chartype[(unsigned char)c] & SAX_CT_QUOTE)      != 0; }

/* Forward decl — defined below; many helpers call it on OOM. */
static void sxs_set_error(LeptrisSAXParser* p, const char* msg);

/* Element-frame access: the first SAX_ELEM_INLINE frames live inline in
 * the parser struct; deeper nesting uses elem_stack_ext, allocated on
 * the first push past the inline slots (see sax_internal.h). */
static LEPTRIS_ALWAYS_INLINE SaxElementFrame* sxs_elem_frame_at(
        LeptrisSAXParser* p, size_t idx) {
    return idx < (size_t)SAX_ELEM_INLINE
        ? &p->elem_stack[idx]
        : &p->elem_stack_ext[idx - (size_t)SAX_ELEM_INLINE];
}

static LEPTRIS_ALWAYS_INLINE SaxElementFrame* sxs_elem_top(
        LeptrisSAXParser* p) {
    return p->elem_depth > 0
        ? sxs_elem_frame_at(p, p->elem_depth - 1) : NULL;
}

/* Reserve the frame for the next push (at p->elem_depth). NULL when the
 * heap spill allocation fails. */
static LEPTRIS_ALWAYS_INLINE SaxElementFrame* sxs_elem_frame_push(
        LeptrisSAXParser* p) {
    size_t d = p->elem_depth;
    if (d >= (size_t)SAX_ELEM_INLINE && !p->elem_stack_ext) {
        p->elem_stack_ext = (SaxElementFrame*)malloc(
            (size_t)(LEPTRIS_SAX_MAX_DEPTH - SAX_ELEM_INLINE) *
            sizeof(SaxElementFrame));
        if (!p->elem_stack_ext) return NULL;
    }
    return sxs_elem_frame_at(p, d);
}

/* Position tracking for attribute diagnostics (issue #647): the
 * attribute scans advance line/column per consumed byte; other
 * states leave the counters where the last attribute ended.
 * SKIP_SOURCE_POSITIONS (#1459) freezes the counters — the per-byte
 * accounting is pure error-narration cost. */
static inline void sxs_pos_putc(LeptrisSAXParser* p, char c) {
    if (p->skip_flags & LEPTRIS_PARSE_SKIP_SOURCE_POSITIONS) return;
    if (c == '\n') { p->line++; p->column = 1; }
    else p->column++;
}

static void sxs_set_error(LeptrisSAXParser* p, const char* msg) {
    snprintf(p->error_message, sizeof(p->error_message), "%s", msg);
    p->has_error = 1;
    if (p->handler && p->handler->error) {
        p->handler->error(p->user_data, msg, p->line, p->column);
    }
    p->state = SAX_ST_ERROR;
}

/* #2593: LEPTRIS_PARSE_DROP_WS_TEXT on the SAX feed. The DOM lanes
 * classify a blank run per element (areBlanks, #2511); the streaming
 * feed mirrors that rule — see sxs_step_text_drop_ws. */
static inline int sxs_drop_ws(const LeptrisSAXParser* p) {
    return (p->skip_flags & LEPTRIS_PARSE_DROP_WS_TEXT) != 0;
}

static int sxs_ws_pending_append(LeptrisSAXParser* p, const char* s,
                                 size_t n) {
    if (n == 0) return 0;
    if (p->ws_pending_len + n > p->ws_pending_cap) {
        size_t nc = p->ws_pending_cap ? p->ws_pending_cap : 64;
        while (nc < p->ws_pending_len + n) nc *= 2;
        char* grown = (char*)realloc(p->ws_pending, nc);
        if (!grown) return -1;
        p->ws_pending = grown;
        p->ws_pending_cap = nc;
    }
    memcpy(p->ws_pending + p->ws_pending_len, s, n);
    p->ws_pending_len += n;
    return 0;
}

/* Record a non-text child (element, comment, PI, CDATA) on the open
 * element: suppresses the whitespace-only-element keep rule for any
 * later blank run. */
static inline void sxs_drop_ws_note_child(LeptrisSAXParser* p) {
    if (p->elem_depth > 0) {
        SaxElementFrame* f = sxs_elem_frame_at(p, p->elem_depth - 1);
        f->has_children = 1;
        f->last_child_text = 0;
    }
}

/* Record emitted character data on the open element (libxml2 areBlanks
 * bookkeeping): the first/last-child text flags feed the heuristic.
 * The space state is not touched (#2605: no sticky mixed-content
 * state). */
static inline void sxs_drop_ws_note_text(LeptrisSAXParser* p) {
    if (p->elem_depth > 0) {
        SaxElementFrame* f = sxs_elem_frame_at(p, p->elem_depth - 1);
        if (!f->has_children) f->first_child_text = 1;
        f->has_children = 1;
        f->last_child_text = 1;
    }
}

/* libxml2 areBlanks: blank runs are content in PRESERVE. */
static inline int sxs_space_keeps_blanks(const SaxElementFrame* f) {
    return f->space == SXS_SPACE_PRESERVE;
}

/* #2591/#2605: blank-run decision once the element state is known,
 * given whether the terminating markup starts with "</". Mirrors the
 * DOM parse's areBlanks heuristic: keep in PRESERVE; otherwise keep
 * for a childless element that closes immediately, or after a text
 * child (last or first). CDATA and comments are not text; dropped
 * blanks are not children. */
static inline int sxs_blank_keep(const SaxElementFrame* f, int is_closing) {
    if (sxs_space_keeps_blanks(f)) return 1;
    if (!f->has_children) return is_closing;
    if (f->last_child_text) return 1;
    return f->first_child_text;
}

/* Immediate blank-run decision while scanning (no closing-tag lookahead
 * needed): 1 = keep, 0 = undecided (childless UNSET/DEFAULT element —
 * only a closing tag keeps), -1 = drop (element-only content). */
static inline int sxs_blank_decision(const SaxElementFrame* f) {
    if (sxs_space_keeps_blanks(f)) return 1;
    if (!f->has_children) return 0;
    if (f->last_child_text || f->first_child_text) return 1;
    return -1;
}

/* Space state inherited by a new child element (libxml2 spacePush): the
 * child inherits the parent's state; the child's own xml:space
 * attribute then overrides it when its start tag completes. */
static inline signed char sxs_space_inherit(LeptrisSAXParser* p) {
    if (p->elem_depth == 0) return SXS_SPACE_UNSET;
    return sxs_elem_frame_at(p, p->elem_depth - 1)->space;
}

/* ============================================================================
 * Carry buffer
 * ============================================================================ */

static int sxs_carry_reserve(LeptrisSAXParser* p, size_t extra) {
    if (p->carry_len + extra <= p->carry_cap) return 0;
    size_t new_cap = p->carry_cap ? p->carry_cap : 64;
    while (new_cap < p->carry_len + extra) new_cap *= 2;
    char* grown = (char*)realloc(p->carry, new_cap);
    if (!grown) return -1;
    p->carry = grown;
    p->carry_cap = new_cap;
    return 0;
}

static int sxs_carry_putc(LeptrisSAXParser* p, char c) {
    if (sxs_carry_reserve(p, 1) < 0) return -1;
    p->carry[p->carry_len++] = c;
    return 0;
}

static int sxs_carry_append(LeptrisSAXParser* p, const char* src, size_t n) {
    if (n == 0) return 0;
    if (sxs_carry_reserve(p, n) < 0) return -1;
    memcpy(p->carry + p->carry_len, src, n);
    p->carry_len += n;
    return 0;
}

static void sxs_carry_reset(LeptrisSAXParser* p) { p->carry_len = 0; }

/* ============================================================================
 * Scratch arena (persisted across feed() for element names + attrs)
 * ============================================================================ */

/* Append-only block chain. Issue #625: this buffer previously grew by
 * realloc, which silently invalidated every pointer already handed
 * out — pending_attr_name, the pairs stored in ancestor frames' attr
 * arrays, and names referenced by the recorder/pull layers — whenever
 * nested attr-carrying elements pushed usage across a growth boundary
 * mid-element. Blocks here are allocated once and never moved, so
 * handed-out pointers stay valid for the parser's lifetime. */
static LEPTRIS_NOINLINE const char* sxs_scratch_grow(LeptrisSAXParser* p,
                                                     const char* src,
                                                     size_t n) {
    SaxScratchBlock* b = p->scratch_tail;
    size_t cap = b ? b->cap * 2 : 4096;
    while (cap < n + 1) cap *= 2;
    SaxScratchBlock* nb =
        (SaxScratchBlock*)malloc(sizeof(SaxScratchBlock) + cap);
    if (!nb) return NULL;
    nb->next = NULL;
    nb->cap = cap;
    nb->len = n + 1;
    if (b) b->next = nb;
    else p->scratch = nb;
    p->scratch_tail = nb;
    if (n) memcpy(nb->data, src, n);
    nb->data[n] = '\0';
    return nb->data;
}

/* Short-token copy without a libc memcpy call (#2568): attribute names,
 * attribute values and element names are usually 1-8 bytes, where the
 * PLT call overhead outweighs the copy itself.  The caller guarantees
 * n <= 16 and valid storage for n bytes on both sides. */
static LEPTRIS_ALWAYS_INLINE void sxs_copy_short(char* out, const char* src,
                                                 size_t n) {
    switch (n) {
        case 16: out[15] = src[15]; /* fallthrough */
        case 15: out[14] = src[14]; /* fallthrough */
        case 14: out[13] = src[13]; /* fallthrough */
        case 13: out[12] = src[12]; /* fallthrough */
        case 12: out[11] = src[11]; /* fallthrough */
        case 11: out[10] = src[10]; /* fallthrough */
        case 10: out[9]  = src[9];  /* fallthrough */
        case 9:  out[8]  = src[8];  /* fallthrough */
        case 8:  out[7]  = src[7];  /* fallthrough */
        case 7:  out[6]  = src[6];  /* fallthrough */
        case 6:  out[5]  = src[5];  /* fallthrough */
        case 5:  out[4]  = src[4];  /* fallthrough */
        case 4:  out[3]  = src[3];  /* fallthrough */
        case 3:  out[2]  = src[2];  /* fallthrough */
        case 2:  out[1]  = src[1];  /* fallthrough */
        case 1:  out[0]  = src[0];  /* fallthrough */
        default: break;
    }
}

static LEPTRIS_ALWAYS_INLINE const char* sxs_scratch_append(
    LeptrisSAXParser* p, const char* src, size_t n) {
    SaxScratchBlock* b = p->scratch_tail;
    if (b && b->len + n + 1 <= b->cap) {
        char* out = b->data + b->len;
        if (n <= 16) sxs_copy_short(out, src, n);
        else memcpy(out, src, n);
        out[n] = '\0';
        b->len += n + 1;
        return out;
    }
    return sxs_scratch_grow(p, src, n);
}

/* Materialize the current carry as a NUL-terminated scratch string.
 * Returns NULL on OOM.  Does NOT reset carry (caller does). */
static const char* sxs_scratch_from_carry(LeptrisSAXParser* p) {
    return sxs_scratch_append(p, p->carry, p->carry_len);
}

/* ============================================================================
 * Element stack
 * ============================================================================ */

static int sxs_elem_push(LeptrisSAXParser* p, const char* name, size_t name_len) {
    if (p->elem_depth >= LEPTRIS_SAX_MAX_DEPTH) {
        sxs_set_error(p, "Element nesting too deep");
        return -1;
    }
    SaxElementFrame* f = sxs_elem_frame_push(p);
    if (!f) {
        sxs_set_error(p, "out of memory");
        return -1;
    }
    /* Inline name storage for the common case (names <= 47 bytes);
     * heap only for long ones. The frame is part of the parser, so
     * inline storage survives scratch arena reallocs across feed()
     * calls exactly like the old heap copy did. */
    if (name_len < SAX_NAME_INLINE) {
        if (name_len <= 16) sxs_copy_short(f->name_buf, name, name_len);
        else memcpy(f->name_buf, name, name_len);
        f->name_buf[name_len] = '\0';
        f->name = f->name_buf;
        f->name_heap = NULL;
    } else {
        f->name_heap = (char*)malloc(name_len + 1);
        if (!f->name_heap) {
            sxs_set_error(p, "out of memory");
            return -1;
        }
        memcpy(f->name_heap, name, name_len);
        f->name_heap[name_len] = '\0';
        f->name = f->name_heap;
    }
    f->name_len = name_len;
    f->attrs = f->attrs_inline;
    f->attrs_inline[0] = NULL;  /* empty list is NULL-terminated */
    f->attrs_heap = NULL;
    f->attr_count = 0;
    f->attr_cap = SAX_ATTRS_INLINE;
    f->self_closing = 0;
    f->space = sxs_space_inherit(p);
    f->has_children = 0;
    f->first_child_text = 0;
    f->last_child_text = 0;
    p->elem_depth++;
    return 0;
}

/* One-shot push: the name lives in the append-only scratch arena
 * (parser lifetime) instead of the reusable frame slot, so
 * handler-visible START/END names stay valid for borrowed consumers
 * (pull.c ev_string) even after the stack slot serves a later
 * sibling. */
static int sxs_elem_push_oneshot(LeptrisSAXParser* p, const char* name,
                                 size_t name_len) {
    if (p->elem_depth >= LEPTRIS_SAX_MAX_DEPTH) {
        sxs_set_error(p, "Element nesting too deep");
        return -1;
    }
    SaxElementFrame* f = sxs_elem_frame_push(p);
    if (!f) {
        sxs_set_error(p, "out of memory");
        return -1;
    }
    const char* nm = sxs_scratch_append(p, name, name_len);
    if (!nm) {
        sxs_set_error(p, "out of memory");
        return -1;
    }
    f->name       = (char*)nm;   /* frame only ever reads the name */
    f->name_heap  = NULL;
    f->name_len   = name_len;
    f->attrs      = f->attrs_inline;
    f->attrs_inline[0] = NULL;
    f->attrs_heap = NULL;
    f->attr_count = 0;
    f->attr_cap   = SAX_ATTRS_INLINE;
    f->self_closing = 0;
    f->space = sxs_space_inherit(p);
    f->has_children = 0;
    f->first_child_text = 0;
    f->last_child_text = 0;
    p->elem_depth++;
    return 0;
}

static void sxs_elem_pop(LeptrisSAXParser* p) {
    if (p->elem_depth == 0) return;
    p->elem_depth--;
    SaxElementFrame* f = sxs_elem_frame_at(p, p->elem_depth);
    /* #2604: guard the frees — free(NULL) still takes the libc path,
     * and the plain-element case paid two per popped frame (~6% of a
     * small-doc SAX parse in the profile). */
    if (f->name_heap) {   /* NULL for inline-stored names */
        free(f->name_heap);
        f->name_heap = NULL;
    }
    f->name = NULL;
    f->name_len = 0;
    /* attrs[i] pointers are scratch-owned; do not free individually. */
    if (f->attrs_heap) {  /* NULL while the inline array sufficed */
        free(f->attrs_heap);
        f->attrs_heap = NULL;
    }
    f->attrs = NULL;
    f->attr_count = 0;
    f->attr_cap = 0;
}

/* Append one name/value pair to the top frame's attr list.  Pointers
 * are scratch-owned.  Hot path inside sxs_step_attr_list — always
 * inlined (#2568: a call per attribute was ~9% of the SAX attr scan). */
static LEPTRIS_ALWAYS_INLINE int sxs_elem_add_attr(LeptrisSAXParser* p,
                                                   const char* name,
                                                   const char* value) {
    SaxElementFrame* f = sxs_elem_top(p);
    if (!f) return -1;
    if (f->attr_count * 2 + 2 >= f->attr_cap) {
        size_t new_cap = f->attr_cap < SAX_ATTRS_INLINE
            ? SAX_ATTRS_INLINE * 2
            : f->attr_cap * 2;
        char** grown;
        if (f->attrs == f->attrs_inline) {
            /* Spilling out of the in-frame array: allocate heap and
             * copy (realloc on the frame's fixed array is UB). */
            grown = (char**)malloc((new_cap + 1) * sizeof(char*));
            if (!grown) return -1;
            memcpy(grown, f->attrs_inline,
                   (f->attr_count * 2) * sizeof(char*));
        } else {
            grown = (char**)realloc(f->attrs_heap,
                                    (new_cap + 1) * sizeof(char*));
            if (!grown) return -1;
        }
        f->attrs_heap = grown;
        f->attrs = grown;
        f->attr_cap = new_cap;
    }
    f->attrs[f->attr_count * 2]     = (char*)name;
    f->attrs[f->attr_count * 2 + 1] = (char*)value;
    f->attr_count++;
    f->attrs[f->attr_count * 2] = NULL;  /* NULL terminator */
    return 0;
}/* ============================================================================
 * Event emitters
 * ============================================================================ */

static void sxs_emit_start_document(LeptrisSAXParser* p) {
    if (p->start_emitted) return;
    if (p->handler && p->handler->start_document) {
        p->handler->start_document(p->user_data);
    }
    p->start_emitted = 1;
}

static void sxs_emit_end_document(LeptrisSAXParser* p) {
    if (p->end_emitted) return;
    if (p->handler && p->handler->end_document) {
        p->handler->end_document(p->user_data);
    }
    p->end_emitted = 1;
}

/* #2591: the xml:space override carried by an element's attributes,
 * mirroring the DOM dp_elem_xml_space / libxml2 xmlParseAttribute2:
 * literal qname "xml:space", exact value "preserve" -> PRESERVE or
 * "default" -> DEFAULT. The SAX attribute path has already applied
 * §3.3.3 normalization and reference decoding, so the value seen here
 * is the same decoded value the handler receives. Any other value is
 * ignored (the inherited state stands). Returns SXS_SPACE_UNSET when
 * the element carries no usable xml:space attribute. */
static int sxs_elem_xml_space(const SaxElementFrame* f) {
    if (!f->attrs) return SXS_SPACE_UNSET;
    for (size_t i = 0; i < f->attr_count * 2; i += 2) {
        const char* name = f->attrs[i];
        if (!name || strcmp(name, "xml:space") != 0) continue;
        const char* value = f->attrs[i + 1];
        if (!value) return SXS_SPACE_UNSET;
        if (strcmp(value, "preserve") == 0) return SXS_SPACE_PRESERVE;
        if (strcmp(value, "default") == 0) return SXS_SPACE_DEFAULT;
        return SXS_SPACE_UNSET;
    }
    return SXS_SPACE_UNSET;
}

static LEPTRIS_ALWAYS_INLINE void sxs_emit_start_element(LeptrisSAXParser* p, SaxElementFrame* f) {
    /* The element's attributes are complete here: apply its own
     * xml:space override before any content classification can run
     * (even when no start_element callback is installed). */
    if (sxs_drop_ws(p)) {
        int xs = sxs_elem_xml_space(f);
        if (xs != SXS_SPACE_UNSET) f->space = (signed char)xs;
    }
    if (!p->handler || !p->handler->start_element) return;
    const char** attrs = f->attrs ? (const char**)f->attrs : NULL;
    static const char* empty[1] = {NULL};
    p->handler->start_element(p->user_data, f->name, attrs ? attrs : empty);
}

static LEPTRIS_ALWAYS_INLINE void sxs_emit_end_element(LeptrisSAXParser* p, SaxElementFrame* f) {
    if (p->handler && p->handler->end_element) {
        p->handler->end_element(p->user_data, f->name);
    }
}

/* ============================================================================
 * Input normalization (XML 1.0 §2.11 line ends, §3.3.3 attribute
 * values, internal-subset entity declarations) — issue #801.
 * ============================================================================ */

/* §2.11: collapse literal CRLF and lone CR to LF over [s, s+len).
 * p->pending_cr carries "the previous literal span ended in CR"
 * across a streaming chunk boundary, so an LF opening the next span
 * is absorbed as the second half of the CRLF pair.
 *
 * Returns 1 and a malloc'd collapsed copy (stored in out / out_len) when a CR
 * or pending pair applies; 0 with *out = NULL and *out_len = len
 * when the span is delivered unchanged (zero-copy); -1 on OOM (the
 * caller degrades to the raw span, *out = NULL).  Always updates
 * p->pending_cr to whether the span ENDED on a literal CR. */
static int sxs_eol_collapse(LeptrisSAXParser* p, const char* s, size_t len,
                            char** out, size_t* out_len) {
    int pend = p->pending_cr;
    *out = NULL;
    *out_len = len;
    if (!pend && !memchr(s, '\r', len)) return 0;
    char* buf = (char*)malloc(len + 1);
    if (!buf) { p->pending_cr = 0; return -1; }
    size_t w = 0;
    for (size_t i = 0; i < len; i++) {
        char ch = s[i];
        if (ch == '\r') {
            buf[w++] = '\n';
            pend = 1;
        } else if (ch == '\n') {
            if (pend) pend = 0;         /* CRLF: absorb the LF */
            else buf[w++] = '\n';
        } else {
            pend = 0;
            buf[w++] = ch;
        }
    }
    buf[w] = '\0';
    p->pending_cr = pend;
    *out = buf;
    *out_len = w;
    return 1;
}

/* §3.3.3 attribute-value normalization: literal tab/LF/CR in a CDATA
 * attribute value become a space; a CRLF pair is ONE line end (§2.11
 * first) and therefore ONE space.  Character references are ASCII
 * text at this layer and expand later untouched.  Returns NULL when
 * the value has no literal whitespace (*out_len = len — zero-copy),
 * else a malloc'd NUL-terminated copy. */
static char* sxs_attr_normalize(const char* s, size_t len, size_t* out_len) {
    *out_len = len;
    int has_ws = 0;
    for (size_t i = 0; i < len; i++) {
        char ch = s[i];
        if (ch == '\t' || ch == '\n' || ch == '\r') { has_ws = 1; break; }
    }
    if (!has_ws) return NULL;
    char* buf = (char*)malloc(len + 1);
    if (!buf) return NULL;
    size_t w = 0;
    for (size_t i = 0; i < len; i++) {
        char ch = s[i];
        if (ch == '\r' && i + 1 < len && s[i + 1] == '\n') i++;
        buf[w++] = (ch == '\t' || ch == '\n' || ch == '\r') ? ' ' : ch;
    }
    buf[w] = '\0';
    *out_len = w;
    return buf;
}

/* §2.11 collapse of a body into the scratch arena (NUL-terminated;
 * used for comments, CDATA sections and PI data).  Copies verbatim
 * when CR-free.  NULL on OOM. */
static const char* sxs_scratch_eol(LeptrisSAXParser* p, const char* s,
                                   size_t len) {
    if (!memchr(s, '\r', len)) return sxs_scratch_append(p, s, len);
    char* tmp = (char*)malloc(len + 1);
    if (!tmp) return NULL;
    size_t w = 0;
    for (size_t i = 0; i < len; i++) {
        if (s[i] == '\r') {
            tmp[w++] = '\n';
            if (i + 1 < len && s[i + 1] == '\n') i++;
        } else {
            tmp[w++] = s[i];
        }
    }
    const char* out = sxs_scratch_append(p, tmp, w);
    free(tmp);
    return out;
}

/* ---- Internal-subset general entity declarations ---------------------- */

static int sxs_is_predefined_name(const char* n, size_t len) {
    return (len == 2 && memcmp(n, "lt", 2) == 0) ||
           (len == 2 && memcmp(n, "gt", 2) == 0) ||
           (len == 3 && memcmp(n, "amp", 3) == 0) ||
           (len == 4 && memcmp(n, "apos", 4) == 0) ||
           (len == 4 && memcmp(n, "quot", 4) == 0);
}

/* Record one `<!ENTITY name "value">` declaration.  First declaration
 * of a name wins (XML 1.0 §4.2).  Literal line ends in the value are
 * §2.11-collapsed at capture; character references stay raw for the
 * decoder at expansion time. */
static void sxs_add_entity(LeptrisSAXParser* p, const char* name,
                           size_t name_len, const char* val, size_t val_len) {
    if (name_len == 0) return;
    for (size_t i = 0; i < p->entity_count; i++) {
        if (p->entities[i].name_len == name_len &&
            memcmp(p->entities[i].name, name, name_len) == 0)
            return;
    }
    if (p->entity_count == p->entity_cap) {
        size_t nc = p->entity_cap ? p->entity_cap * 2 : 8;
        SaxInternalEntity* grown = (SaxInternalEntity*)
            realloc(p->entities, nc * sizeof(SaxInternalEntity));
        if (!grown) return;
        p->entities = grown;
        p->entity_cap = nc;
    }
    char* ncopy = (char*)malloc(name_len + 1);
    char* vcopy = (char*)malloc(val_len + 1);
    if (!ncopy || !vcopy) { free(ncopy); free(vcopy); return; }
    memcpy(ncopy, name, name_len);
    ncopy[name_len] = '\0';
    size_t w = 0;
    for (size_t i = 0; i < val_len; i++) {
        if (val[i] == '\r') {
            vcopy[w++] = '\n';
            if (i + 1 < val_len && val[i + 1] == '\n') i++;
        } else {
            vcopy[w++] = val[i];
        }
    }
    vcopy[w] = '\0';
    SaxInternalEntity* e = &p->entities[p->entity_count++];
    e->name = ncopy;
    e->name_len = name_len;
    e->value = vcopy;
    e->value_len = w;
}

/* Capture simple internal general entity declarations from a DOCTYPE
 * internal subset (issue #801): `<!ENTITY name "value">`.  Parameter
 * entities and external (SYSTEM/PUBLIC) entities are skipped;
 * comments and PIs inside the subset are stepped over.  Best-effort:
 * a declaration this scan cannot parse is ignored. */
static void sxs_parse_internal_entities(LeptrisSAXParser* p,
                                        const char* s, size_t len) {
    const char* end = s + len;
    while (s < end) {
        if (*s != '<') { s++; continue; }
        if (end - s >= 4 && s[1] == '!' && s[2] == '-' && s[3] == '-') {
            s += 4;
            while (s + 2 < end &&
                   !(s[0] == '-' && s[1] == '-' && s[2] == '>')) s++;
            s = (s + 2 < end) ? s + 3 : end;
            continue;
        }
        if (end - s >= 2 && s[1] == '?') {
            s += 2;
            while (s + 1 < end && !(s[0] == '?' && s[1] == '>')) s++;
            s = (s + 1 < end) ? s + 2 : end;
            continue;
        }
        if (end - s >= 8 && memcmp(s, "<!ENTITY", 8) == 0 &&
            s + 8 < end && sxs_is_ws(s[8])) {
            const char* d = s + 8;
            while (d < end && sxs_is_ws(*d)) d++;
            if (d < end && *d != '%' && sxs_is_name_start(*d)) {
                const char* ns = d++;
                while (d < end && sxs_is_name_char(*d)) d++;
                size_t nlen = (size_t)(d - ns);
                while (d < end && sxs_is_ws(*d)) d++;
                if (d < end && (*d == '"' || *d == '\'')) {
                    char qc = *d++;
                    const char* vs = d;
                    while (d < end && *d != qc) d++;
                    if (d < end) {
                        size_t vlen = (size_t)(d - vs);
                        d++;  /* closing quote */
                        sxs_add_entity(p, ns, nlen, vs, vlen);
                    }
                }
            }
            /* Skip the rest of the declaration to '>' (quotes hop). */
            while (d < end && *d != '>') {
                if (*d == '"' || *d == '\'') {
                    char qc = *d++;
                    while (d < end && *d != qc) d++;
                    if (d < end) d++;
                } else {
                    d++;
                }
            }
            s = (d < end) ? d + 1 : end;
            continue;
        }
        s++;
    }
}

static int sxs_lookup_entity(LeptrisSAXParser* p, const char* name,
                             size_t name_len, const char** val,
                             size_t* val_len) {
    for (size_t i = 0; i < p->entity_count; i++) {
        if (p->entities[i].name_len == name_len &&
            memcmp(p->entities[i].name, name, name_len) == 0) {
            *val = p->entities[i].value;
            *val_len = p->entities[i].value_len;
            return 1;
        }
    }
    return 0;
}

/* Expand declared internal general entities in [s, s+len) (issue
 * #801).  Only references named by an internal-subset <!ENTITY> are
 * substituted; predefined and numeric references are left to the
 * caller's decoder (a declared name never shadows lt/amp/&#38;).  The
 * substitution is bounded — 8 passes and a 16 MB output cap — so a
 * recursive/cyclic declaration stops cleanly (remaining references
 * stay literal).  Returns NULL when nothing was substituted (*out_len
 * = len — zero-copy), else a malloc'd copy. */
static char* sxs_expand_declared(LeptrisSAXParser* p, const char* s,
                                 size_t len, size_t* out_len) {
    *out_len = len;
    if (p->entity_count == 0 || !memchr(s, '&', len)) return NULL;
    char* cur = NULL;
    const char* src = s;
    size_t cur_len = len;
    int any = 0;
    for (int pass = 0; pass < 8; pass++) {
        size_t cap = cur_len + 64;
        char* out = (char*)malloc(cap);
        if (!out) { free(cur); *out_len = len; return NULL; }
        size_t w = 0;
        int changed = 0;
        int overflow = 0;
        size_t i = 0;
        while (i < cur_len) {
            if (src[i] == '&') {
                size_t j = i + 1;
                while (j < cur_len && j - i <= 129 &&
                       sxs_is_name_char(src[j])) j++;
                if (j > i + 1 && j < cur_len && src[j] == ';') {
                    size_t nlen = j - i - 1;
                    const char* val = NULL;
                    size_t vlen = 0;
                    if (!sxs_is_predefined_name(src + i + 1, nlen) &&
                        sxs_lookup_entity(p, src + i + 1, nlen,
                                          &val, &vlen)) {
                        if (w + vlen > (16u << 20)) { overflow = 1; break; }
                        if (w + vlen + 1 > cap) {
                            size_t nc = cap * 2;
                            while (nc < w + vlen + 1) nc *= 2;
                            char* g = (char*)realloc(out, nc);
                            if (!g) { free(out); free(cur);
                                      *out_len = len; return NULL; }
                            out = g;
                            cap = nc;
                        }
                        memcpy(out + w, val, vlen);
                        w += vlen;
                        i = j + 1;
                        changed = 1;
                        continue;
                    }
                }
            }
            if (w + 1 >= cap) {
                size_t nc = cap * 2;
                if (nc > (16u << 20) + 64) { overflow = 1; break; }
                char* g = (char*)realloc(out, nc);
                if (!g) { free(out); free(cur); *out_len = len; return NULL; }
                out = g;
                cap = nc;
            }
            out[w++] = src[i++];
        }
        if (overflow) { free(out); break; }
        if (!changed) { free(out); break; }
        any = 1;
        free(cur);
        cur = out;
        cur_len = w;
        src = cur;
        if (cur_len > (16u << 20)) break;
    }
    if (!any) { free(cur); *out_len = len; return NULL; }
    *out_len = cur_len;
    return cur;
}

/* Emit a '&'-free literal text span (§2.11 CR collapse, issue #801).
 * `saw_cr` is the scanner's flag; a pending CR from the previous span
 * still forces the collapse pass so its CRLF partner can be absorbed. */
static void sxs_emit_text_literal(LeptrisSAXParser* p, const char* text,
                                  size_t len, int saw_cr) {
    if (!p->handler || !p->handler->characters || len == 0) return;
    if (!saw_cr && !p->pending_cr) {
        p->handler->characters(p->user_data, text, len);
        return;
    }
    char* norm = NULL;
    size_t nlen = len;
    int rc = sxs_eol_collapse(p, text, len, &norm, &nlen);
    if (rc > 0) {
        if (nlen) p->handler->characters(p->user_data, norm, nlen);
        free(norm);
    } else if (rc == 0) {
        if (len) p->handler->characters(p->user_data, text, len);
    } else {
        if (len) p->handler->characters(p->user_data, text, len);
    }
}

static void sxs_emit_characters(LeptrisSAXParser* p, const char* text, size_t len) {
    if (p->handler && p->handler->characters && len > 0) {
        /* XML 1.0 2.4: character data must reach the application
         * with entity/character references expanded. Spans without
         * '&' (the common case) are delivered zero-copy as before;
         * spans containing '&' are decoded into a temporary buffer.
         * §2.11 (issue #801): literal CRLF/CR collapse to LF before
         * references expand — a `&#13;` CR is produced by the decode
         * and survives. */
        char* norm = NULL;
        size_t nlen = len;
        int rc = sxs_eol_collapse(p, text, len, &norm, &nlen);
        const char* src = (rc > 0) ? norm : text;
        size_t slen = (rc > 0) ? nlen : len;
        if (slen == 0) {
            /* The whole span was the LF half of a split CRLF pair. */
            free(norm);
            return;
        }
        if (memchr(src, '&', slen)) {
            size_t elen = slen;
            char* expanded = sxs_expand_declared(p, src, slen, &elen);
            const char* dsrc = expanded ? expanded : src;
            size_t dlen = expanded ? elen : slen;
            LeptrisStringView sv = leptris_sv_from_ptr(dsrc, dlen);
            char* decoded = leptris_decode_entities_view(&sv, NULL);
            if (decoded) {
                p->handler->characters(p->user_data, decoded, strlen(decoded));
                free(decoded);
                free(expanded);
                free(norm);
                return;
            }
            /* Undecodable reference: deliver normalized/raw (matches
             * the pre-expansion behavior). */
            free(expanded);
        }
        p->handler->characters(p->user_data, src, slen);
        free(norm);
    }
}

/* #2593: resolve a held DROP_WS_TEXT blank run against the element's
 * areBlanks decision, now that the markup that ends the run is known.
 * `is_closing` is true when that markup starts with "</" (a run kept
 * only by the whitespace-only-element rule is the element's own
 * closing tag; the DOM rule tests the same two bytes, so a stray close
 * is classified identically before the parser errors on it). */
static void sxs_resolve_pending_ws(LeptrisSAXParser* p, int is_closing) {
    if (p->ws_pending_len == 0) return;
    size_t n = p->ws_pending_len;
    p->ws_pending_len = 0;
    int keep = 0;
    if (p->elem_depth > 0) {
        SaxElementFrame* f = sxs_elem_frame_at(p, p->elem_depth - 1);
        keep = sxs_blank_keep(f, is_closing);
    }
    if (keep) {
        sxs_emit_characters(p, p->ws_pending, n);
        sxs_drop_ws_note_text(p);
    }
}

/* Emit the CDATA section body held in carry. Under DROP_WS_TEXT an
 * empty section still emits cdata("") (#2593): the DOM keeps an empty
 * CDATA child, and a streaming consumer needs the child event to
 * classify the blank runs around it the same way. Without the flag an
 * empty section stays silent — the pre-#2593 behavior. */
static void sxs_emit_cdata(LeptrisSAXParser* p) {
    if (!p->handler || !p->handler->cdata) return;
    if (p->carry_len == 0 && !sxs_drop_ws(p)) return;
    const char* c = sxs_scratch_eol(
        p, p->carry_len ? p->carry : "", p->carry_len);
    if (c) p->handler->cdata(p->user_data, c);
}

/* §3.3.3-normalize a raw attribute-value span, expand declared
 * internal entities, and decode predefined/numeric references; the
 * result is copied into the scratch arena (parser lifetime).  Returns
 * NULL only on OOM. */
static const char* sxs_build_attr_value(LeptrisSAXParser* p,
                                        const char* raw, size_t raw_len) {
    size_t nlen = raw_len;
    char* norm = sxs_attr_normalize(raw, raw_len, &nlen);
    const char* src = norm ? norm : raw;
    size_t slen = norm ? nlen : raw_len;
    char* expanded = NULL;
    if (slen && memchr(src, '&', slen)) {
        size_t elen = slen;
        expanded = sxs_expand_declared(p, src, slen, &elen);
        if (expanded) { src = expanded; slen = elen; }
    }
    const char* out;
    if (slen && memchr(src, '&', slen)) {
        LeptrisStringView sv = leptris_sv_from_ptr(src, slen);
        char* decoded = leptris_decode_entities_view(&sv, NULL);
        if (decoded) {
            out = sxs_scratch_append(p, decoded, strlen(decoded));
            free(decoded);
        } else {
            out = sxs_scratch_append(p, src, slen);
        }
    } else {
        out = sxs_scratch_append(p, src, slen);
    }
    free(expanded);
    free(norm);
    return out;
}

static void sxs_emit_prefix_mappings(LeptrisSAXParser* p, SaxElementFrame* f, int is_start) {
    if (!f->attrs || !p->handler || f->attr_count == 0) return;
    if (is_start ? !p->handler->start_prefix_mapping
                 : !p->handler->end_prefix_mapping)
        return;
    for (size_t i = 0; i < f->attr_count * 2; i += 2) {
        const char* an = f->attrs[i];
        const char* av = f->attrs[i + 1];
        if (strcmp(an, "xmlns") == 0) {
            if (is_start && p->handler->start_prefix_mapping) {
                p->handler->start_prefix_mapping(p->user_data, "", av);
            } else if (!is_start && p->handler->end_prefix_mapping) {
                p->handler->end_prefix_mapping(p->user_data, "");
            }
        } else if (strncmp(an, "xmlns:", 6) == 0) {
            if (is_start && p->handler->start_prefix_mapping) {
                p->handler->start_prefix_mapping(p->user_data, an + 6, av);
            } else if (!is_start && p->handler->end_prefix_mapping) {
                p->handler->end_prefix_mapping(p->user_data, an + 6);
            }
        }
    }
}

/* ============================================================================
 * Forward declarations
 * ============================================================================ */

static int sxs_dispatch(LeptrisSAXParser* p, int is_final);

/* ============================================================================
 * State: SAX_ST_TOPLEVEL
 * Skip leading whitespace, optional <?xml ?> and <!DOCTYPE>, then expect '<'.
 * ============================================================================ */

/* Scan a DOCTYPE declaration starting at q ("<!DOCTYPE...") within
 * [q, end).  Returns the pointer just past the closing '>' or NULL
 * when the input ends before the declaration completes.  Handles
 * quoted literals (which may contain '>', '[' or ']'), comments and
 * PIs inside the internal subset, and a balanced [...] subset
 * (issue #801).  When an internal subset is present, *sub_start /
 * *sub_len receive its [start, end) bounds (inside the brackets). */
static const char* sxs_skip_doctype(const char* q, const char* end,
                                    const char** sub_start,
                                    size_t* sub_len) {
    const char* s = q + 9;
    const char* ss = NULL;
    size_t sl = 0;
    int depth = 0;
    while (s < end) {
        char c = *s;
        if (c == '"' || c == '\'') {
            char qc = c;
            s++;
            while (s < end && *s != qc) s++;
            if (s >= end) return NULL;
            s++;
        } else if (c == '<' && end - s >= 4 &&
                   s[1] == '!' && s[2] == '-' && s[3] == '-') {
            /* comment inside the subset */
            s += 4;
            int closed = 0;
            while (s + 2 < end) {
                if (s[0] == '-' && s[1] == '-' && s[2] == '>') {
                    s += 3;
                    closed = 1;
                    break;
                }
                s++;
            }
            if (!closed) return NULL;
        } else if (c == '<' && end - s >= 2 && s[1] == '?') {
            /* processing instruction inside the subset */
            s += 2;
            int closed = 0;
            while (s + 1 < end) {
                if (s[0] == '?' && s[1] == '>') {
                    s += 2;
                    closed = 1;
                    break;
                }
                s++;
            }
            if (!closed) return NULL;
        } else if (c == '[') {
            if (depth == 0) { ss = s + 1; sl = 0; }
            depth++;
            s++;
        } else if (c == ']' && depth > 0) {
            depth--;
            if (depth == 0 && ss) sl = (size_t)(s - ss);
            s++;
        } else if (c == '>' && depth == 0) {
            if (sub_start) *sub_start = ss;
            if (sub_len) *sub_len = sl;
            return s + 1;
        } else {
            s++;
        }
    }
    return NULL;
}

static int sxs_step_top(LeptrisSAXParser* p, int is_final) {
    /* Leading UTF-8 BOM (issue #801): skip EF BB BF at byte 0 of the
     * document entity.  A partial BOM at a chunk boundary is buffered
     * via carry until the three bytes are available. */
    if (p->at_input_start) {
        size_t avail = (size_t)(p->end - p->pos);
        if (avail < 3 && !is_final) {
            if (avail && sxs_carry_append(p, p->pos, avail) < 0) {
                sxs_set_error(p, "out of memory");
                return SAX_STEP_ERR;
            }
            p->pos = p->end;
            return SAX_STEP_NEED_MORE;
        }
        if (avail >= 3 && (unsigned char)p->pos[0] == 0xEF &&
            (unsigned char)p->pos[1] == 0xBB &&
            (unsigned char)p->pos[2] == 0xBF) {
            p->pos += 3;
        }
        p->at_input_start = 0;
    }

    /* Whitespace run. */
    while (p->pos < p->end && sxs_is_ws(*p->pos)) p->pos++;

    if (p->pos >= p->end) {
        return is_final ? SAX_STEP_DONE : SAX_STEP_NEED_MORE;
    }

    if (*p->pos != '<') {
        sxs_set_error(p, "Expected '<' at top level");
        return SAX_STEP_ERR;
    }

    /* Peek at what follows '<' to dispatch.  Need at least 2 bytes to
     * distinguish element ('<x') from PI ('<?'), comment/DOCTYPE/CDATA
     * ('<!').  For '<!' we need 4 bytes for '<!--' or 9 for '<!DOCTYPE'
     * and '<![CDATA['.  Dispatch progressively so a chunk_size=1 stream
     * doesn't stall at TOPLEVEL waiting for 9 bytes that may never be
     * needed (e.g. for a plain '<r>' root). */
    if (p->end - p->pos < 2 && !is_final) {
        if (sxs_carry_append(p, p->pos, (size_t)(p->end - p->pos)) < 0) {
            sxs_set_error(p, "out of memory");
            return SAX_STEP_ERR;
        }
        p->pos = p->end;
        return SAX_STEP_NEED_MORE;
    }

    const char* q = p->pos;
    size_t avail = (size_t)(p->end - q);
    char kind = (avail >= 2) ? q[1] : '\0';

    /* Element: '<' + name-start. */
    if (kind != '?' && kind != '!') {
        if (avail >= 2 && sxs_is_name_start(kind)) {
            sxs_pos_putc(p, *p->pos); p->pos++;  /* consume '<' */
            p->state = SAX_ST_ELEM_OPEN_NAME;
            sxs_carry_reset(p);
            return SAX_STEP_OK;
        }
        if (avail >= 2) {
            sxs_set_error(p, "Unexpected character after '<'");
            return SAX_STEP_ERR;
        }
        /* avail < 2 only reachable when is_final; fall through to best-effort below. */
    }

    /* PI: '<?' (may also be XML decl if followed by 'xml' + ws/'?'). */
    if (kind == '?') {
        /* Need at least 2 bytes; defer to detailed handler below if we have them. */
    }

    /* Comment / DOCTYPE / CDATA: '<!'. */
    if (kind == '!') {
        /* Need 4 bytes to distinguish '<!--' from '<!D...'/'<![...'. */
        if (avail < 4 && !is_final) {
            if (sxs_carry_append(p, q, avail) < 0) {
                sxs_set_error(p, "out of memory");
                return SAX_STEP_ERR;
            }
            p->pos = p->end;
            return SAX_STEP_NEED_MORE;
        }
        if (avail >= 4 && q[2] == '-' && q[3] == '-') {
            /* Comment.  Detailed handler below. */
        } else {
            /* DOCTYPE or CDATA: need 9 bytes. */
            if (avail < 9 && !is_final) {
                if (sxs_carry_append(p, q, avail) < 0) {
                    sxs_set_error(p, "out of memory");
                    return SAX_STEP_ERR;
                }
                p->pos = p->end;
                return SAX_STEP_NEED_MORE;
            }
        }
    }

    /* <?xml ... ?> — XML declaration.  Only valid at very start. */
    if (avail >= 5 && q[0] == '<' && q[1] == '?' &&
        q[2] == 'x' && q[3] == 'm' && q[4] == 'l' &&
        (avail < 6 || q[5] == ' ' || q[5] == '\t' || q[5] == '\n' || q[5] == '\r' || q[5] == '?')) {
        /* Skip to "?>". */
        const char* found = NULL;
        for (const char* s = q + 5; s + 1 < p->end; s++) {
            if (s[0] == '?' && s[1] == '>') { found = s; break; }
        }
        if (!found) {
            if (is_final) {
                sxs_set_error(p, "Unterminated XML declaration");
                return SAX_STEP_ERR;
            }
            /* Buffer remainder and ask for more. */
            if (sxs_carry_append(p, q, (size_t)(p->end - q)) < 0) {
                sxs_set_error(p, "out of memory");
                return SAX_STEP_ERR;
            }
            p->pos = p->end;
            return SAX_STEP_NEED_MORE;
        }
        p->pos = found + 2;
        sxs_carry_reset(p);
        return SAX_STEP_OK;  /* Stay in TOPLEVEL; may have more decls/misc. */
    }

    /* <!DOCTYPE ... > */
    if (avail >= 9 && memcmp(q, "<!DOCTYPE", 9) == 0) {
        const char* sub_start = NULL;
        size_t sub_len = 0;
        const char* found = sxs_skip_doctype(q, p->end, &sub_start, &sub_len);
        if (!found) {
            if (is_final) {
                sxs_set_error(p, "Unterminated DOCTYPE");
                return SAX_STEP_ERR;
            }
            if (sxs_carry_append(p, q, (size_t)(p->end - q)) < 0) {
                sxs_set_error(p, "out of memory");
                return SAX_STEP_ERR;
            }
            p->pos = p->end;
            return SAX_STEP_NEED_MORE;
        }
        /* Internal subset: capture simple general entity declarations
         * so character data / attribute values can expand them. */
        if (sub_start && sub_len > 0)
            sxs_parse_internal_entities(p, sub_start, sub_len);
        p->pos = found;
        sxs_carry_reset(p);
        return SAX_STEP_OK;
    }

    /* <!-- ... --> (pre-root comment). */
    if (avail >= 4 && memcmp(q, "<!--", 4) == 0) {
        const char* start = q + 4;
        const char* found = NULL;
        for (const char* s = start; s + 2 < p->end; s++) {
            if (s[0] == '-' && s[1] == '-' && s[2] == '>') { found = s; break; }
        }
        if (!found) {
            if (is_final) {
                sxs_set_error(p, "Unterminated comment");
                return SAX_STEP_ERR;
            }
            /* Save what we have so far (the comment body, not the opener)
             * and resume.  We'll need to remember we're mid-comment;
             * since TOPLEVEL doesn't track that, transition to a
             * dedicated state. */
            /* For Phase A simplicity, buffer everything and retry. */
            if (sxs_carry_append(p, q, (size_t)(p->end - q)) < 0) {
                sxs_set_error(p, "out of memory");
                return SAX_STEP_ERR;
            }
            p->pos = p->end;
            return SAX_STEP_NEED_MORE;
        }
        size_t len = (size_t)(found - start);
        if (p->handler && p->handler->comment && len > 0) {
            const char* c = sxs_scratch_eol(p, start, len);
            if (c) p->handler->comment(p->user_data, c);
        }
        p->pos = found + 3;
        sxs_carry_reset(p);
        return SAX_STEP_OK;
    }

    /* <? ... ?> (pre-root PI). */
    if (avail >= 2 && q[0] == '<' && q[1] == '?') {
        /* Find "?>" */
        const char* found = NULL;
        for (const char* s = q + 2; s + 1 < p->end; s++) {
            if (s[0] == '?' && s[1] == '>') { found = s; break; }
        }
        if (!found) {
            if (is_final) {
                sxs_set_error(p, "Unterminated PI");
                return SAX_STEP_ERR;
            }
            if (sxs_carry_append(p, q, (size_t)(p->end - q)) < 0) {
                sxs_set_error(p, "out of memory");
                return SAX_STEP_ERR;
            }
            p->pos = p->end;
            return SAX_STEP_NEED_MORE;
        }
        /* Parse target + data inline. */
        const char* pi_start = q + 2;
        const char* pi_end = found;
        const char* ts = pi_start;
        const char* te = ts;
        while (te < pi_end && !sxs_is_ws(*te)) te++;
        const char* target = sxs_scratch_append(p, ts, (size_t)(te - ts));
        const char* ds = te;
        while (ds < pi_end && sxs_is_ws(*ds)) ds++;
        const char* data = sxs_scratch_eol(p, ds, (size_t)(pi_end - ds));
        if (p->handler && p->handler->processing_instruction) {
            p->handler->processing_instruction(p->user_data, target, data);
        }
        p->pos = found + 2;
        sxs_carry_reset(p);
        return SAX_STEP_OK;
    }

    /* Otherwise: it's an element.  Fall through to ELEM_OPEN_NAME. */
    sxs_pos_putc(p, *p->pos); p->pos++;  /* consume '<' */
    p->state = SAX_ST_ELEM_OPEN_NAME;
    sxs_carry_reset(p);
    return SAX_STEP_OK;
}

/* ============================================================================
 * State: SAX_ST_ELEM_OPEN_NAME
 * Scan the element name; push frame onto elem_stack.
 * ============================================================================ */

static int sxs_step_elem_open_name(LeptrisSAXParser* p, int is_final) {
    if (p->one_shot) {
        /* Slice 1 (TODO.max-perf/2-3): single-feed input never
         * splits a token — validate the name-start byte, scan the
         * name in place, copy ONCE into the frame. The carry+scratch
         * path below makes two more copies plus a per-byte carry
         * call per name byte. Names cannot contain newlines, so one
         * batched column update keeps error positions exact. */
        if (p->pos >= p->end) {
            return is_final ? (sxs_set_error(p, "Expected element name"), SAX_STEP_ERR)
                            : SAX_STEP_NEED_MORE;
        }
        if (!sxs_is_name_start(*p->pos)) {
            sxs_set_error(p, "Expected element name");
            return SAX_STEP_ERR;
        }
        const char* nb = p->pos;
        while (p->pos < p->end && sxs_is_name_char(*p->pos)) p->pos++;
        if ((p->one_shot == 2 ? sxs_elem_push(p, nb, (size_t)(p->pos - nb))
                              : sxs_elem_push_oneshot(p, nb, (size_t)(p->pos - nb))) < 0) {
            return SAX_STEP_ERR;
        }
        p->column += (int)(p->pos - nb);
        p->state = SAX_ST_ATTR_LIST;
        return SAX_STEP_OK;
    }

    /* First byte must be a name-start char. */
    if (p->carry_len == 0) {
        if (p->pos >= p->end) {
            return is_final ? (sxs_set_error(p, "Expected element name"), SAX_STEP_ERR)
                            : SAX_STEP_NEED_MORE;
        }
        if (!sxs_is_name_start(*p->pos)) {
            sxs_set_error(p, "Expected element name");
            return SAX_STEP_ERR;
        }
        if (sxs_carry_putc(p, *p->pos) < 0) {
            sxs_set_error(p, "out of memory");
            return SAX_STEP_ERR;
        }
        sxs_pos_putc(p, *p->pos);
        p->pos++;
    }

    /* Scan name chars into carry. */
    while (p->pos < p->end && sxs_is_name_char(*p->pos)) {
        if (sxs_carry_putc(p, *p->pos) < 0) {
            sxs_set_error(p, "out of memory");
            return SAX_STEP_ERR;
        }
        sxs_pos_putc(p, *p->pos);
        p->pos++;
    }

    if (p->pos >= p->end) {
        /* End of input mid-name.  If is_final, the name is incomplete
         * but we accept it (best effort).  Otherwise suspend. */
        if (!is_final) return SAX_STEP_NEED_MORE;
    }

    /* Materialize name and push frame. */
    const char* name = sxs_scratch_from_carry(p);
    if (!name) {
        sxs_set_error(p, "out of memory");
        return SAX_STEP_ERR;
    }
    if (sxs_elem_push(p, name, p->carry_len) < 0) {
        return SAX_STEP_ERR;
    }
    sxs_carry_reset(p);
    p->state = SAX_ST_ATTR_LIST;
    return SAX_STEP_OK;
}

/* ============================================================================
 * State: SAX_ST_ATTR_LIST
 * Inside opening tag.  Dispatch: whitespace, '/>', '>', or attr name.
 * ============================================================================ */

/* Cheap attribute-name fingerprint for duplicate detection (#2568):
 * length + first/last/middle bytes. A collision falls through to the
 * exact length + byte comparisons, so the verdict is unchanged. */
static LEPTRIS_ALWAYS_INLINE uint32_t sxs_attr_fp(const char* n, size_t len) {
    uint32_t h = (uint32_t)len;
    h = h * 33u + (unsigned char)n[0];
    h = h * 33u + (unsigned char)n[len - 1];
    if (len > 2) h = h * 33u + (unsigned char)n[len >> 1];
    return h;
}

static int sxs_step_attr_list(LeptrisSAXParser* p, int is_final) {
    if (p->one_shot && is_final) {
        const char* pos = p->pos;
        const char* const end = p->end;
        const int track_pos = !(p->skip_flags & LEPTRIS_PARSE_SKIP_SOURCE_POSITIONS);
        const int dup_on = !(p->skip_flags & LEPTRIS_PARSE_SKIP_DUP_DETECTION);
        int line = p->line;
        int col = p->column;
        SaxElementFrame* f = sxs_elem_top(p);
        size_t nl_lens[SAX_ATTRS_INLINE / 2];
        uint32_t nl_fp[SAX_ATTRS_INLINE / 2];

        for (;;) {
            while (pos < end && sxs_is_ws(*pos)) {
                if (track_pos) {
                    if (*pos == '\n') { line++; col = 1; }
                    else col++;
                }
                pos++;
            }
            if (pos >= end) {
                p->pos = pos; p->line = line; p->column = col;
                sxs_set_error(p, "Unterminated opening tag");
                return SAX_STEP_ERR;
            }
            char c = *pos;
            if (c == '>') {
                p->pos = pos + 1;
                p->line = line;
                p->column = col;
                if (f) {
                    sxs_emit_prefix_mappings(p, f, 1);
                    sxs_emit_start_element(p, f);
                    if (p->one_shot == 2 &&
                        (!p->handler || !p->handler->end_prefix_mapping) &&
                        p->scratch && p->scratch == p->scratch_tail) {
                        p->scratch->len = 0;
                    }
                }
                p->state = SAX_ST_ELEM_CONTENT;
                return SAX_STEP_OK;
            }
            if (c == '/') {
                if (pos + 1 < end && pos[1] == '>') {
                    p->pos = pos + 2;
                    p->line = line;
                    p->column = col;
                    if (f) {
                        sxs_emit_prefix_mappings(p, f, 1);
                        sxs_emit_start_element(p, f);
                        sxs_emit_end_element(p, f);
                        sxs_emit_prefix_mappings(p, f, 0);
                    }
                    sxs_elem_pop(p);
                    if (p->one_shot == 2 &&
                        (!p->handler || !p->handler->end_prefix_mapping) &&
                        p->scratch && p->scratch == p->scratch_tail) {
                        p->scratch->len = 0;
                    }
                    p->state = (p->elem_depth == 0)
                        ? SAX_ST_TOPLEVEL : SAX_ST_ELEM_CONTENT;
                    return SAX_STEP_OK;
                }
                p->pos = pos; p->line = line; p->column = col;
                sxs_set_error(p, pos + 1 >= end
                    ? "Unterminated opening tag" : "Expected attribute name");
                return SAX_STEP_ERR;
            }
            if (!sxs_is_name_start(c)) {
                p->pos = pos; p->line = line; p->column = col;
                sxs_set_error(p, "Expected attribute name");
                return SAX_STEP_ERR;
            }
            int attr_line = line;
            int attr_col = col;
            const char* nb = pos++;
            while (pos < end && sxs_is_name_char(*pos)) pos++;
            size_t nlen = (size_t)(pos - nb);
            if (track_pos) col += (int)nlen;

            while (pos < end && sxs_is_ws(*pos)) {
                if (track_pos) {
                    if (*pos == '\n') { line++; col = 1; }
                    else col++;
                }
                pos++;
            }
            if (pos >= end || *pos != '=') {
                p->pos = pos; p->line = line; p->column = col;
                sxs_set_error(p, "Expected '=' after attribute name");
                return SAX_STEP_ERR;
            }
            pos++; /* '=' does not advance column (matches sxs_step_attr_eq) */

            while (pos < end && sxs_is_ws(*pos)) {
                if (track_pos) {
                    if (*pos == '\n') { line++; col = 1; }
                    else col++;
                }
                pos++;
            }
            if (pos >= end) {
                p->pos = pos; p->line = line; p->column = col;
                sxs_set_error(p, "Expected attribute value");
                return SAX_STEP_ERR;
            }
            char quote = *pos;
            if (!sxs_is_quote(quote)) {
                p->pos = pos; p->line = line; p->column = col;
                sxs_set_error(p, "Expected quote for attribute value");
                return SAX_STEP_ERR;
            }
            if (track_pos) col++;
            pos++;

            const char* vb = pos;
            int has_amp = 0;
            int has_ws = 0;
            /* Scan to the closing quote without per-char position
             * accounting; the column/line update is batched below
             * (#2568: attribute value chars are the hot inner loop). */
            while (pos < end && *pos != quote) {
                char vc = *pos;
                has_amp |= (vc == '&');
                has_ws |= (vc == '\t' || vc == '\n' || vc == '\r');
                pos++;
            }
            if (pos >= end) {
                p->pos = pos; p->line = line; p->column = col;
                sxs_set_error(p, "Unterminated attribute value");
                return SAX_STEP_ERR;
            }
            size_t vlen = (size_t)(pos - vb);
            if (track_pos) {
                if (!has_ws) {
                    col += (int)vlen;
                } else {
                    /* '\t' and '\r' do not move the line; only a newline
                     * resets the column. Exact legacy semantics. */
                    for (const char* q = vb; q < pos; q++) {
                        if (*q == '\n') { line++; col = 1; } else col++;
                    }
                }
                col++;
            }
            pos++;

            const char* nm = sxs_scratch_append(p, nb, nlen);
            if (!nm) {
                p->pos = pos; p->line = line; p->column = col;
                sxs_set_error(p, "out of memory");
                return SAX_STEP_ERR;
            }
            /* §3.3.3 / declared-entity / reference decode (issue #801):
             * the fast path skips the extra scans when the value has
             * neither literal whitespace nor '&'. */
            const char* val;
            if (!has_amp && !has_ws) {
                val = sxs_scratch_append(p, vb, vlen);
            } else {
                val = sxs_build_attr_value(p, vb, vlen);
            }
            if (!val) {
                p->pos = pos; p->line = line; p->column = col;
                sxs_set_error(p, "out of memory");
                return SAX_STEP_ERR;
            }

            if (f) {
                uint32_t fp = sxs_attr_fp(nb, nlen);
                if (dup_on && f->attr_count) {
                    size_t cnt = f->attr_count;
                    char** attrs = f->attrs;
                    char first = nb[0];
                    char last = nb[nlen - 1];
                    for (size_t i = 0; i < cnt; i++) {
                        if (i < SAX_ATTRS_INLINE / 2) {
                            if (nl_fp[i] != fp) continue;
                            if (nl_lens[i] != nlen) continue;
                            const char* existing = attrs[i * 2];
                            if (existing[0] != first) continue;
                            if (existing[nlen - 1] != last) continue;
                            if (nlen > 2 &&
                                memcmp(existing + 1, nb + 1, nlen - 2) != 0)
                                continue;
                        } else if (strcmp(attrs[i * 2], nm) != 0) {
                            continue;
                        }
                        char msg[192];
                        snprintf(msg, sizeof(msg), "Attribute %s redefined", nm);
                        if (p->handler && p->handler->error)
                            p->handler->error(p->user_data, msg, attr_line, attr_col);
                        break;
                    }
                }
                if (f->attr_count < SAX_ATTRS_INLINE / 2) {
                    nl_lens[f->attr_count] = nlen;
                    nl_fp[f->attr_count] = fp;
                }
            }
            if (sxs_elem_add_attr(p, nm, val) < 0) {
                p->pos = pos; p->line = line; p->column = col;
                sxs_set_error(p, "out of memory");
                return SAX_STEP_ERR;
            }
        }
    }
    /* Skip whitespace. */
    while (p->pos < p->end && sxs_is_ws(*p->pos)) {
        sxs_pos_putc(p, *p->pos);
        p->pos++;
    }
    if (p->pos >= p->end) {
        return is_final ? (sxs_set_error(p, "Unterminated opening tag"), SAX_STEP_ERR)
                        : SAX_STEP_NEED_MORE;
    }

    char c = *p->pos;

    /* '>' — end of opening tag. */
    if (c == '>') {
        p->pos++;
        SaxElementFrame* f = sxs_elem_top(p);
        if (f) {
            sxs_emit_prefix_mappings(p, f, 1);
            sxs_emit_start_element(p, f);
        }
        p->state = SAX_ST_ELEM_CONTENT;
        return SAX_STEP_OK;
    }

    /* '/>' — self-closing. */
    if (c == '/' && p->pos + 1 < p->end && p->pos[1] == '>') {
        p->pos += 2;
        SaxElementFrame* f = sxs_elem_top(p);
        if (f) {
            sxs_emit_prefix_mappings(p, f, 1);
            sxs_emit_start_element(p, f);
            sxs_emit_end_element(p, f);
            sxs_emit_prefix_mappings(p, f, 0);
        }
        sxs_elem_pop(p);
        /* After self-close, we're back in the parent's content (or top-level
         * if this was the root). */
        if (p->elem_depth == 0) {
            p->state = SAX_ST_TOPLEVEL;  /* Will skip whitespace + finish. */
        } else {
            p->state = SAX_ST_ELEM_CONTENT;
        }
        return SAX_STEP_OK;
    }

    /* '/' at end of input: ambiguous. */
    if (c == '/' && p->pos + 1 >= p->end) {
        return is_final ? (sxs_set_error(p, "Unterminated opening tag"), SAX_STEP_ERR)
                        : SAX_STEP_NEED_MORE;
    }

    /* Attribute name. */
    p->state = SAX_ST_ATTR_NAME;
    sxs_carry_reset(p);
    return SAX_STEP_OK;
}

/* ============================================================================
 * State: SAX_ST_ATTR_NAME
 * Scan attribute name.
 * ============================================================================ */

static int sxs_step_attr_name(LeptrisSAXParser* p, int is_final) {
    if (p->one_shot) {
        /* Slice 1 (TODO.max-perf/2-3): single-feed input never
         * splits the token — scan in place, materialize the name
         * with ONE scratch copy; the carry path below costs a
         * reserve+store call per name byte. */
        if (p->pos >= p->end) {
            return is_final ? (sxs_set_error(p, "Expected attribute name"), SAX_STEP_ERR)
                            : SAX_STEP_NEED_MORE;
        }
        if (!sxs_is_name_start(*p->pos)) {
            sxs_set_error(p, "Expected attribute name");
            return SAX_STEP_ERR;
        }
        p->pending_attr_line = p->line;
        p->pending_attr_column = p->column;
        const char* nb = p->pos;
        while (p->pos < p->end && sxs_is_name_char(*p->pos)) {
            sxs_pos_putc(p, *p->pos);
            p->pos++;
        }
        const char* nm = sxs_scratch_append(p, nb, (size_t)(p->pos - nb));
        if (!nm) { sxs_set_error(p, "out of memory"); return SAX_STEP_ERR; }
        p->pending_attr_name = nm;
        p->state = SAX_ST_ATTR_EQ;
        return SAX_STEP_OK;
    }
    /* Diagnostic point for recoverable errors: the name's start
     * (issue #647) — captured before any byte of the name is
     * consumed, including across chunk-boundary resumes (the first
     * call to reach here with an empty carry). */
    if (p->carry_len == 0) {
        p->pending_attr_line = p->line;
        p->pending_attr_column = p->column;
    }
    if (p->carry_len == 0) {
        if (p->pos >= p->end) {
            return is_final ? (sxs_set_error(p, "Expected attribute name"), SAX_STEP_ERR)
                            : SAX_STEP_NEED_MORE;
        }
        if (!sxs_is_name_start(*p->pos)) {
            sxs_set_error(p, "Expected attribute name");
            return SAX_STEP_ERR;
        }
        if (sxs_carry_putc(p, *p->pos) < 0) {
            sxs_set_error(p, "out of memory");
            return SAX_STEP_ERR;
        }
        sxs_pos_putc(p, *p->pos);
        p->pos++;
    }
    while (p->pos < p->end && sxs_is_name_char(*p->pos)) {
        if (sxs_carry_putc(p, *p->pos) < 0) {
            sxs_set_error(p, "out of memory");
            return SAX_STEP_ERR;
        }
        sxs_pos_putc(p, *p->pos);
        p->pos++;
    }
    if (p->pos >= p->end) {
        if (!is_final) return SAX_STEP_NEED_MORE;
    }

    const char* name = sxs_scratch_from_carry(p);
    if (!name) { sxs_set_error(p, "out of memory"); return SAX_STEP_ERR; }
    /* Stash on the parser; ATTR_VALUE will pair it with the value. */
    p->pending_attr_name = name;
    sxs_carry_reset(p);
    p->state = SAX_ST_ATTR_EQ;
    return SAX_STEP_OK;
}

/* ============================================================================
 * State: SAX_ST_ATTR_EQ
 * Skip whitespace, expect '='.  After '=', transition to ATTR_VALUE_QUOTE.
 * ============================================================================ */

static int sxs_step_attr_eq(LeptrisSAXParser* p, int is_final) {
    while (p->pos < p->end && sxs_is_ws(*p->pos)) {
        sxs_pos_putc(p, *p->pos);
        p->pos++;
    }
    if (p->pos >= p->end) {
        return is_final ? (sxs_set_error(p, "Expected '=' after attribute name"), SAX_STEP_ERR)
                        : SAX_STEP_NEED_MORE;
    }
    if (*p->pos != '=') {
        sxs_set_error(p, "Expected '=' after attribute name");
        return SAX_STEP_ERR;
    }
    p->pos++;
    p->state = SAX_ST_ATTR_VALUE_QUOTE;
    return SAX_STEP_OK;
}

/* ============================================================================
 * State: SAX_ST_ATTR_VALUE_QUOTE
 * Skip whitespace, expect opening quote; transition to ATTR_VALUE.
 * ============================================================================ */

static int sxs_step_attr_value_quote(LeptrisSAXParser* p, int is_final) {
    while (p->pos < p->end && sxs_is_ws(*p->pos)) {
        sxs_pos_putc(p, *p->pos);
        p->pos++;
    }
    if (p->pos >= p->end) {
        return is_final ? (sxs_set_error(p, "Expected attribute value"), SAX_STEP_ERR)
                        : SAX_STEP_NEED_MORE;
    }
    if (!sxs_is_quote(*p->pos)) {
        sxs_set_error(p, "Expected quote for attribute value");
        return SAX_STEP_ERR;
    }
    /* Stash the quote char in carry[0] for ATTR_VALUE. */
    sxs_carry_reset(p);
    if (sxs_carry_putc(p, *p->pos) < 0) {
        sxs_set_error(p, "out of memory");
        return SAX_STEP_ERR;
    }
    sxs_pos_putc(p, *p->pos);
    p->pos++;
    p->state = SAX_ST_ATTR_VALUE;
    return SAX_STEP_OK;
}

/* ============================================================================
 * State: SAX_ST_ATTR_VALUE
 * Inside quoted attribute value.  carry[0] holds the quote char.
 * ============================================================================ */

static int sxs_step_attr_value(LeptrisSAXParser* p, int is_final) {
    char quote = p->carry[0];
    const char* raw;
    size_t raw_len;
    if (p->one_shot) {
        /* Slice 1: scan the value span in place (same position
         * accounting as the carry loop); the span below is
         * materialized with one scratch copy instead of a
         * reserve+store call per value byte. */
        raw = p->pos;
        while (p->pos < p->end && *p->pos != quote) {
            sxs_pos_putc(p, *p->pos);
            p->pos++;
        }
        if (p->pos >= p->end) {
            return is_final ? (sxs_set_error(p, "Unterminated attribute value"), SAX_STEP_ERR)
                            : SAX_STEP_NEED_MORE;
        }
        raw_len = (size_t)(p->pos - raw);
        sxs_pos_putc(p, *p->pos);
        p->pos++;
    } else {
    /* p->carry[1..] may already have value bytes if we resumed mid-value. */
    while (p->pos < p->end && *p->pos != quote) {
        if (sxs_carry_putc(p, *p->pos) < 0) {
            sxs_set_error(p, "out of memory");
            return SAX_STEP_ERR;
        }
        sxs_pos_putc(p, *p->pos);
        p->pos++;
    }
    if (p->pos >= p->end) {
        if (!is_final) return SAX_STEP_NEED_MORE;
        sxs_set_error(p, "Unterminated attribute value");
        return SAX_STEP_ERR;
    }
    /* p->pos points at closing quote. */
    sxs_pos_putc(p, *p->pos);
    p->pos++;
    raw = p->carry + 1;
    raw_len = p->carry_len - 1;
    }
    /* Build value.
     *
     * XML 1.0 §3.3.3 / §2.4 (issue #801): literal tab/LF/CR in a
     * CDATA attribute value collapse to a space (CRLF -> one space),
     * declared internal entities expand, and predefined/numeric
     * references decode — character references after the whitespace
     * normalization, so `&#10;` stays LF. */
    const char* value = sxs_build_attr_value(p, raw, raw_len);
    if (!value) { sxs_set_error(p, "out of memory"); return SAX_STEP_ERR; }

    /* Recoverable well-formedness error (issue #647): a duplicate
     * attribute reports through the error channel with libxml2's
     * message, and the parse CONTINUES — libxml2 --recover keeps
     * every attribute in the event. SKIP_DUP_DETECTION (#1459)
     * drops the linear redefinition scan. */
    if (!(p->skip_flags & LEPTRIS_PARSE_SKIP_DUP_DETECTION)) {
        SaxElementFrame* f = sxs_elem_top(p);
        if (f) {
            for (size_t i = 0; i < f->attr_count; i++) {
                if (strcmp(f->attrs[i * 2], p->pending_attr_name) == 0) {
                    char msg[192];
                    snprintf(msg, sizeof(msg), "Attribute %s redefined",
                             p->pending_attr_name);
                    if (p->handler && p->handler->error)
                        p->handler->error(p->user_data, msg,
                                          p->pending_attr_line,
                                          p->pending_attr_column);
                    break;
                }
            }
        }
    }

    /* Pair pending_attr_name with value, append to top frame's attrs. */
    if (sxs_elem_add_attr(p, p->pending_attr_name, value) < 0) {
        sxs_set_error(p, "out of memory");
        return SAX_STEP_ERR;
    }
    p->pending_attr_name = NULL;
    sxs_carry_reset(p);
    p->state = SAX_ST_ATTR_LIST;
    return SAX_STEP_OK;
}

/* ============================================================================
 * State: SAX_ST_ELEM_CONTENT
 * Between '>' and '</tag>'.  Dispatch: text / child element / comment /
 * CDATA / PI / closing tag.
 * ============================================================================ */

static int sxs_step_elem_content(LeptrisSAXParser* p, int is_final) {
    /* #2593: DROP_WS_TEXT needs the blank-run buffering / areBlanks
     * path below, so the inline one-shot scan (which emits text
     * directly) is skipped while the flag is on. */
    if (p->one_shot && is_final && !sxs_drop_ws(p)) {
        const char* pos = p->pos;
        const char* const end = p->end;
        const int track_pos = !(p->skip_flags & LEPTRIS_PARSE_SKIP_SOURCE_POSITIONS);
        for (;;) {
            if (pos >= end) {
                p->pos = pos;
                sxs_set_error(p, "Unterminated element");
                return SAX_STEP_ERR;
            }
            if (*pos != '<') {
                const char* start = pos;
                int saw_cr = 0;
                /* #2604: SWAR short-span scan before dispatched SIMD.
                 * The scalar byte loop behind this cost ~17% of a
                 * small-doc SAX parse (3 branches per byte + loop
                 * exit mispredicts on 2-24 B runs). 8-byte haszero
                 * words for '<' / '&' / '\r' clear the 2-32 B
                 * pretty-ws and value runs in one or two probes; long
                 * runs fall through to the dispatched SIMD scan. */
                const char* lim = (size_t)(end - pos) < 32 ? end : pos + 32;
                const char* q = pos;
                int hit_lt = 0;
                int hit_special = 0;
                while ((size_t)(lim - q) >= 8) {
                    uint64_t w;
                    memcpy(&w, q, sizeof(w));
                    if (LEPTRIS_HOST_BIG_ENDIAN) w = LEPTRIS_BSWAP64(w);
                    uint64_t x1 = w ^ 0x3C3C3C3C3C3C3C3CULL; /* '<' */
                    uint64_t x2 = w ^ 0x2626262626262626ULL; /* '&' */
                    uint64_t x3 = w ^ 0x0D0D0D0D0D0D0D0DULL; /* '\r' */
                    uint64_t m = (((x1 - 0x0101010101010101ULL) & ~x1) |
                                  ((x2 - 0x0101010101010101ULL) & ~x2) |
                                  ((x3 - 0x0101010101010101ULL) & ~x3)) &
                                 0x8080808080808080ULL;
                    if (m) {
                        const char* hit = q + (LEPTRIS_CTZ64(m) >> 3);
                        if (*hit == '<') { q = hit; hit_lt = 1; }
                        else hit_special = 1;
                        break;
                    }
                    q += 8;
                }
                if (hit_special) {
                    p->pos = pos;
                    p->state = SAX_ST_TEXT;
                    return SAX_STEP_OK;
                }
                if (!hit_lt) {
                    while (q < lim) {
                        char ch = *q;
                        if (ch == '<') { hit_lt = 1; break; }
                        if (ch == '&' || ch == '\r') {
                            /* '&' needs entity decode; '\r' needs §2.11
                             * line-end collapse (issue #801). Both are
                             * handled by the SAX_ST_TEXT state. */
                            p->pos = pos;
                            p->state = SAX_ST_TEXT;
                            return SAX_STEP_OK;
                        }
                        q++;
                    }
                }
                if (hit_lt) {
                    pos = q;
                } else if (q >= end) {
                    pos = end;
                } else {
                    int saw_amp = 0;
                    ptrdiff_t lt_off = leptris_text_scan_run(
                        q, (size_t)(end - q), '<', '&', '\r',
                        &saw_amp, &saw_cr, NULL);
                    if (saw_amp || saw_cr || p->carry_len != 0 ||
                        p->pending_cr) {
                        p->pos = pos;
                        p->state = SAX_ST_TEXT;
                        return SAX_STEP_OK;
                    }
                    pos = (lt_off >= 0) ? (q + lt_off) : end;
                }
                if (p->carry_len != 0 || p->pending_cr) {
                    p->pos = start;
                    p->state = SAX_ST_TEXT;
                    return SAX_STEP_OK;
                }
                size_t tlen = (size_t)(pos - start);
                if (tlen > 0 && p->handler && p->handler->characters) {
                    p->handler->characters(p->user_data, start, tlen);
                }
                if (pos >= end) {
                    p->pos = pos;
                    sxs_set_error(p, "Unterminated element");
                    return SAX_STEP_ERR;
                }
                continue;
            }
            if (end - pos < 2) {
                p->pos = pos;
                sxs_set_error(p, "Unterminated element");
                return SAX_STEP_ERR;
            }
            char kind = pos[1];
            if (kind == '/') {
                SaxElementFrame* f = sxs_elem_top(p);
                if (f && (size_t)(end - pos) >= 3 + f->name_len &&
                    pos[2 + f->name_len] == '>' &&
                    memcmp(pos + 2, f->name, f->name_len) == 0) {
                    pos += 3 + f->name_len;
                    if (track_pos) p->column += (int)f->name_len;
                    sxs_emit_end_element(p, f);
                    if (f->attr_count) sxs_emit_prefix_mappings(p, f, 0);
                    sxs_elem_pop(p);
                    if (p->elem_depth == 0) {
                        p->pos = pos;
                        p->state = SAX_ST_TOPLEVEL;
                        return SAX_STEP_OK;
                    }
                    continue;
                }
                p->pos = pos + 2;
                p->state = SAX_ST_CLOSING_TAG;
                sxs_carry_reset(p);
                return SAX_STEP_OK;
            }
            if (sxs_is_name_start(kind)) {
                if (track_pos) p->column++;
                const char* nb = pos + 1;
                const char* q = nb + 1;
                while (q < end && sxs_is_name_char(*q)) q++;
                size_t nlen = (size_t)(q - nb);
                if ((p->one_shot == 2 ? sxs_elem_push(p, nb, nlen)
                                      : sxs_elem_push_oneshot(p, nb, nlen)) < 0) {
                    p->pos = q;
                    return SAX_STEP_ERR;
                }
                if (track_pos) p->column += (int)nlen;
                if (q < end) {
                    if (*q == '>') {
                        SaxElementFrame* nf = sxs_elem_top(p);
                        if (nf) sxs_emit_start_element(p, nf);
                        pos = q + 1;
                        continue;
                    }
                    if (*q == '/' && q + 1 < end && q[1] == '>') {
                        SaxElementFrame* nf = sxs_elem_top(p);
                        if (nf) {
                            sxs_emit_start_element(p, nf);
                            sxs_emit_end_element(p, nf);
                        }
                        sxs_elem_pop(p);
                        pos = q + 2;
                        if (p->elem_depth == 0) {
                            p->pos = pos;
                            p->state = SAX_ST_TOPLEVEL;
                            return SAX_STEP_OK;
                        }
                        continue;
                    }
                }
                p->pos = q;
                int rc = sxs_step_attr_list(p, 1);
                if (rc != SAX_STEP_OK || p->state != SAX_ST_ELEM_CONTENT)
                    return rc;
                pos = p->pos;
                continue;
            }
            /* '!', '?', or malformed '<': fall through to general handler. */
            p->pos = pos;
            break;
        }
    }
    if (p->pos >= p->end) {
        return is_final ? (sxs_set_error(p, "Unterminated element"), SAX_STEP_ERR)
                        : SAX_STEP_NEED_MORE;
    }

    if (*p->pos == '<') {
        /* Need at least 2 bytes to dispatch ('</', '<!', '<?', '<x'). */
        if (p->end - p->pos < 2) {
            /* A pending CR from the text before this '<' has no LF
             * partner (the next raw byte is '<'): its LF is already
             * emitted. */
            p->pending_cr = 0;
            if (!is_final) {
                if (sxs_carry_append(p, p->pos, (size_t)(p->end - p->pos)) < 0) {
                    sxs_set_error(p, "out of memory");
                    return SAX_STEP_ERR;
                }
                p->pos = p->end;
                return SAX_STEP_NEED_MORE;
            }
            sxs_set_error(p, "Unterminated element");
            return SAX_STEP_ERR;
        }
        char kind = p->pos[1];
        if (sxs_drop_ws(p)) {
            /* #2593: the terminating markup kind is now known —
             * resolve the held blank run (DOM areBlanks rule) and
             * remember that any non-closing markup is a child. */
            sxs_resolve_pending_ws(p, kind == '/');
            if (kind != '/') sxs_drop_ws_note_child(p);
        }
        /* A pending CR from the text before this '<' has no LF partner
         * (the next raw byte is '<'): its LF is already emitted. */
        p->pending_cr = 0;
        if (kind == '/') {
            p->pos += 2;  /* consume '</' */
            p->state = SAX_ST_CLOSING_TAG;
            sxs_carry_reset(p);
            return SAX_STEP_OK;
        }
        if (kind == '!') {
            /* Need 4 bytes for '<!--', 9 for '<![CDATA['. */
            if (p->end - p->pos < 4) {
                if (!is_final) {
                    if (sxs_carry_append(p, p->pos, (size_t)(p->end - p->pos)) < 0) {
                        sxs_set_error(p, "out of memory");
                        return SAX_STEP_ERR;
                    }
                    p->pos = p->end;
                    return SAX_STEP_NEED_MORE;
                }
                sxs_set_error(p, "Unterminated element");
                return SAX_STEP_ERR;
            }
            if (p->pos[2] == '-' && p->pos[3] == '-') {
                p->pos += 4;
                p->state = SAX_ST_COMMENT;
                sxs_carry_reset(p);
                return SAX_STEP_OK;
            }
            /* Not comment; must be CDATA ('<![CDATA['). Need 9 bytes. */
            if (p->end - p->pos < 9) {
                if (!is_final) {
                    if (sxs_carry_append(p, p->pos, (size_t)(p->end - p->pos)) < 0) {
                        sxs_set_error(p, "out of memory");
                        return SAX_STEP_ERR;
                    }
                    p->pos = p->end;
                    return SAX_STEP_NEED_MORE;
                }
                sxs_set_error(p, "Unterminated element");
                return SAX_STEP_ERR;
            }
            if (memcmp(p->pos, "<![CDATA[", 9) == 0) {
                p->pos += 9;
                p->state = SAX_ST_CDATA;
                sxs_carry_reset(p);
                return SAX_STEP_OK;
            }
            sxs_set_error(p, "Unexpected '<!' in content");
            return SAX_STEP_ERR;
        }
        if (kind == '?') {
            p->pos += 2;
            p->state = SAX_ST_PI;
            sxs_carry_reset(p);
            return SAX_STEP_OK;
        }
        /* Child element. */
        sxs_pos_putc(p, *p->pos); p->pos++;  /* consume '<' */
        p->state = SAX_ST_ELEM_OPEN_NAME;
        sxs_carry_reset(p);
        return SAX_STEP_OK;
    }

    /* Text content. */
    p->state = SAX_ST_TEXT;
    sxs_carry_reset(p);
    return SAX_STEP_OK;
}

/* ============================================================================
 * State: SAX_ST_TEXT
 * Scan text content, emit characters() in chunks (no carry for large text).
 * ============================================================================ */

/* #2593/#2591/#2605: DROP_WS_TEXT-aware text step (see
 * sxs_resolve_pending_ws). Mirrors the DOM lanes' areBlanks
 * classification:
 *   - a raw run is blank only when every byte is literal XML
 *     whitespace (" \t\n\r"); '&' (character/entity reference) or any
 *     other byte makes it character data, delivered as usual;
 *   - a blank run is content in PRESERVE state; otherwise it is
 *     emitted only when the element has no children yet and its
 *     terminating markup is the closing tag, or after a text child
 *     (last or first kept child is a text node; there is no sticky
 *     mixed-content state);
 *   - while undecided (childless element in UNSET/DEFAULT), a blank
 *     run is held in ws_pending so a chunk boundary can split neither
 *     the run nor the "<" from its kind byte. Raw bytes are held (not
 *     EOL-collapsed) so a CRLF split across feeds collapses once at
 *     emission. */
static int sxs_step_text_drop_ws(LeptrisSAXParser* p, int is_final) {
    const char* start = p->pos;
    int saw_amp = 0, saw_cr = 0;
    ptrdiff_t lt_off = leptris_text_scan_run(
        p->pos, (size_t)(p->end - p->pos), '<', '&', '\r',
        &saw_amp, &saw_cr, NULL);
    p->pos = (lt_off >= 0) ? (p->pos + lt_off) : p->end;
    size_t len = (size_t)(p->pos - start);

    int all_ws = 1;
    for (size_t i = 0; i < len; i++) {
        char c = start[i];
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r') {
            all_ws = 0;
            break;
        }
    }

    if (len > 0) {
        if (all_ws && p->carry_len == 0) {
            /* Literal blank candidate: classify against the element's
             * space state / areBlanks heuristic. */
            int decision = (p->elem_depth > 0)
                ? sxs_blank_decision(sxs_elem_frame_at(p, p->elem_depth - 1))
                : 0;
            /* A drop verdict needs the raw run to be complete (the scan
             * stopped at '<'). At a chunk boundary the run may continue
             * with '&' or non-whitespace and become character data, in
             * which case the DOM keeps the whole run. */
            if (decision < 0 && p->pos >= p->end) decision = 0;
            if (decision == 0) {
                /* Undecided: childless element in UNSET/DEFAULT (kept
                 * only by a closing tag), or an element-only run cut
                 * at a chunk boundary. Hold until the run ends. */
                if (sxs_ws_pending_append(p, start, len) < 0) {
                    sxs_set_error(p, "out of memory");
                    return SAX_STEP_ERR;
                }
            } else if (decision > 0) {
                /* Guaranteed keep (PRESERVE or a text child). */
                if (p->ws_pending_len > 0) {
                    size_t n = p->ws_pending_len;
                    p->ws_pending_len = 0;
                    sxs_emit_characters(p, p->ws_pending, n);
                }
                sxs_drop_ws_note_text(p);
                sxs_emit_text_literal(p, start, len, saw_cr);
            }
            /* decision < 0: element-only content — drop the run. */
        } else {
            /* Non-blank run (or whitespace continuing an entity-bearing
             * run still in carry): character data. */
            if (p->ws_pending_len > 0) {
                /* The held blank prefix now continues as character
                 * data in the same raw run: the whole run survives. */
                size_t n = p->ws_pending_len;
                p->ws_pending_len = 0;
                sxs_emit_characters(p, p->ws_pending, n);
            }
            sxs_drop_ws_note_text(p);
            if (p->carry_len == 0 && !saw_amp) {
                /* Literal non-blank span (or a blank run in a state
                 * that keeps it): no '&' to decode. */
                sxs_emit_text_literal(p, start, len, saw_cr);
            } else {
                /* Entity-bearing run: same complete-reference
                 * accumulation as the flag-off path. */
                if (sxs_carry_append(p, start, len) < 0) {
                    sxs_set_error(p, "out of memory");
                    return SAX_STEP_ERR;
                }
                const char* pend = p->carry;
                const char* pend_end = p->carry + p->carry_len;
                size_t complete = 0;
                const char* q = pend;
                while (q < pend_end) {
                    const char* amp = (const char*)memchr(
                        q, '&', (size_t)(pend_end - q));
                    if (!amp) {
                        complete = (size_t)(pend_end - pend);
                        break;
                    }
                    const char* semi = (const char*)memchr(
                        amp, ';', (size_t)(pend_end - amp));
                    if (!semi) {
                        complete = (size_t)(amp - pend);
                        break;
                    }
                    q = semi + 1;
                }
                if (q >= pend_end) complete = (size_t)(pend_end - pend);
                if (is_final) complete = (size_t)(pend_end - pend);
                if (complete > 0) {
                    sxs_emit_characters(p, pend, complete);
                    memmove(p->carry, p->carry + complete,
                            p->carry_len - complete);
                    p->carry_len -= complete;
                }
            }
        }
    }

    if (p->pos >= p->end) {
        /* End of input.  If is_final, the element was unterminated. */
        if (is_final) {
            sxs_set_error(p, "Unterminated element");
            return SAX_STEP_ERR;
        }
        return SAX_STEP_NEED_MORE;
    }

    if (p->carry_len > 0) {
        /* p->pos is at '<' but carry still holds an incomplete
         * reference — it can never complete (malformed input).
         * Flush it raw (parity with the flag-off path) so the tag
         * states enter with an empty carry. */
        sxs_emit_characters(p, p->carry, p->carry_len);
        sxs_carry_reset(p);
    }
    /* p->pos points at '<' (a held blank run, if any, stays pending
     * for ELEM_CONTENT to resolve once the markup kind is known). */
    p->pending_cr = 0;
    p->state = SAX_ST_ELEM_CONTENT;
    return SAX_STEP_OK;
}

static int sxs_step_text(LeptrisSAXParser* p, int is_final) {
    if (sxs_drop_ws(p)) return sxs_step_text_drop_ws(p, is_final);
    const char* start = p->pos;
    int saw_amp = 0, saw_cr = 0;
    ptrdiff_t lt_off = leptris_text_scan_run(
        p->pos, (size_t)(p->end - p->pos), '<', '&', '\r',
        &saw_amp, &saw_cr, NULL);
    p->pos = (lt_off >= 0) ? (p->pos + lt_off) : p->end;
    size_t len = (size_t)(p->pos - start);

    if (p->carry_len == 0 && !saw_amp) {
        /* Fast path: one-pass SIMD scan proved no '&' before '<' —
         * deliver directly without sxs_emit_characters's redundant
         * memchr.  §2.11 (issue #801): a run with no CR and no pending
         * CR-from-the-previous-chunk is zero-copy; otherwise collapse. */
        if (len > 0 && p->handler && p->handler->characters) {
            sxs_emit_text_literal(p, start, len, saw_cr);
        }
    } else {
        /* Entity references must not be split across chunk
         * boundaries. Accumulate into carry, deliver only up to the
         * last COMPLETE reference, hold any incomplete tail for the
         * next feed. A reference split across feeds would otherwise
         * arrive as raw bytes on either side and never decode. */
        if (sxs_carry_append(p, start, len) < 0) {
            sxs_set_error(p, "out of memory");
            return SAX_STEP_ERR;
        }
        const char* pend = p->carry;
        const char* pend_end = p->carry + p->carry_len;
        size_t complete = 0;
        const char* q = pend;
        while (q < pend_end) {
            const char* amp = (const char*)memchr(q, '&',
                                                  (size_t)(pend_end - q));
            if (!amp) { complete = (size_t)(pend_end - pend); break; }
            const char* semi = (const char*)memchr(amp, ';',
                                                   (size_t)(pend_end - amp));
            if (!semi) { complete = (size_t)(amp - pend); break; }
            q = semi + 1;
        }
        if (q >= pend_end) complete = (size_t)(pend_end - pend);
        /* On the final feed there is no next chunk: flush the tail
         * too (decode falls back to raw for anything malformed). */
        if (is_final) complete = (size_t)(pend_end - pend);
        if (complete > 0) {
            sxs_emit_characters(p, pend, complete);
            memmove(p->carry, p->carry + complete,
                    p->carry_len - complete);
            p->carry_len -= complete;
        }
    }

    if (p->pos >= p->end) {
        /* End of input.  If is_final, the element was unterminated --
         * that's an error, but we've already emitted the text. */
        if (is_final) {
            sxs_set_error(p, "Unterminated element");
            return SAX_STEP_ERR;
        }
        return SAX_STEP_NEED_MORE;
    }

    if (p->carry_len > 0) {
        /* p->pos is at '<' but carry still holds an incomplete
         * reference — it can never complete (malformed input).
         * Flush it raw (parity with the one-shot lenient path) so
         * the tag states enter with an empty carry. */
        sxs_emit_characters(p, p->carry, p->carry_len);
        sxs_carry_reset(p);
    }
    /* p->pos points at '<': a trailing CR's LF is already emitted, and
     * the next raw byte is '<' (never a CRLF partner). */
    p->pending_cr = 0;
    p->state = SAX_ST_ELEM_CONTENT;
    return SAX_STEP_OK;
}

/* ============================================================================
 * State: SAX_ST_CLOSING_TAG
 * Inside '</'.  Scan name, match against top of elem_stack, skip '>'.
 * ============================================================================ */

static int sxs_step_closing_tag_finish(LeptrisSAXParser* p,
                                       SaxElementFrame* f, int is_final);

static int sxs_step_closing_tag(LeptrisSAXParser* p, int is_final) {
    if (p->one_shot) {
        /* Slice 1: scan the closing name in place and compare
         * against the frame directly — no carry copy at all. */
        if (p->pos >= p->end) {
            return is_final ? (sxs_set_error(p, "Expected closing tag name"), SAX_STEP_ERR)
                            : SAX_STEP_NEED_MORE;
        }
        if (!sxs_is_name_start(*p->pos)) {
            sxs_set_error(p, "Expected closing tag name");
            return SAX_STEP_ERR;
        }
        const char* nb = p->pos;
        while (p->pos < p->end && sxs_is_name_char(*p->pos)) p->pos++;
        SaxElementFrame* f = sxs_elem_top(p);
        if (!f) {
            sxs_set_error(p, "Closing tag without matching open");
            return SAX_STEP_ERR;
        }
        if ((size_t)(p->pos - nb) != f->name_len ||
            memcmp(nb, f->name, f->name_len) != 0) {
            sxs_set_error(p, "Mismatched closing tag");
            return SAX_STEP_ERR;
        }
        p->column += (int)(p->pos - nb);
        return sxs_step_closing_tag_finish(p, f, is_final);
    }

    /* Name. */
    if (p->carry_len == 0) {
        if (p->pos >= p->end) {
            return is_final ? (sxs_set_error(p, "Expected closing tag name"), SAX_STEP_ERR)
                            : SAX_STEP_NEED_MORE;
        }
        if (!sxs_is_name_start(*p->pos)) {
            sxs_set_error(p, "Expected closing tag name");
            return SAX_STEP_ERR;
        }
        sxs_carry_putc(p, *p->pos);
        p->pos++;
    }
    while (p->pos < p->end && sxs_is_name_char(*p->pos)) {
        sxs_carry_putc(p, *p->pos);
        p->pos++;
    }
    if (p->pos >= p->end) {
        if (!is_final) return SAX_STEP_NEED_MORE;
    }
    /* Match against top of stack. */
    SaxElementFrame* f = sxs_elem_top(p);
    if (!f) {
        sxs_set_error(p, "Closing tag without matching open");
        return SAX_STEP_ERR;
    }
    if (p->carry_len != f->name_len ||
        memcmp(p->carry, f->name, f->name_len) != 0) {
        sxs_set_error(p, "Mismatched closing tag");
        return SAX_STEP_ERR;
    }
    sxs_carry_reset(p);
    return sxs_step_closing_tag_finish(p, f, is_final);
}

/* Shared tail of </name>: skip ws + '>', emit end_element + prefix
 * mappings, pop the frame, resume content. */
static int sxs_step_closing_tag_finish(LeptrisSAXParser* p,
                                       SaxElementFrame* f, int is_final) {
    /* Skip whitespace + '>'. */
    while (p->pos < p->end && sxs_is_ws(*p->pos)) p->pos++;
    if (p->pos >= p->end) {
        return is_final ? (sxs_set_error(p, "Unterminated closing tag"), SAX_STEP_ERR)
                        : SAX_STEP_NEED_MORE;
    }
    if (*p->pos != '>') {
        sxs_set_error(p, "Expected '>' after closing tag name");
        return SAX_STEP_ERR;
    }
    p->pos++;

    /* Emit end_element + prefix mappings. */
    sxs_emit_end_element(p, f);
    sxs_emit_prefix_mappings(p, f, 0);
    sxs_elem_pop(p);

    /* After closing, back to content (or top-level if root just closed). */
    if (p->elem_depth == 0) {
        p->state = SAX_ST_TOPLEVEL;
    } else {
        p->state = SAX_ST_ELEM_CONTENT;
    }
    return SAX_STEP_OK;
}

/* ============================================================================
 * State: SAX_ST_COMMENT (body content)
 * Scan to '-->', emit comment event.
 * ============================================================================ */

static int sxs_step_comment(LeptrisSAXParser* p, int is_final) {
    /* Boundary: `-->` straddling carry and new input. */
    if (p->carry_len >= 2 && p->pos < p->end &&
        p->carry[p->carry_len - 2] == '-' &&
        p->carry[p->carry_len - 1] == '-' &&
        *p->pos == '>') {
        p->carry_len -= 2;
        p->pos++;
        if (p->carry_len > 0) {
            const char* c = sxs_scratch_eol(p, p->carry, p->carry_len);
            if (c && p->handler && p->handler->comment) {
                p->handler->comment(p->user_data, c);
            }
        }
        sxs_carry_reset(p);
        p->state = (p->elem_depth > 0) ? SAX_ST_ELEM_CONTENT : SAX_ST_TOPLEVEL;
        return SAX_STEP_OK;
    }
    if (p->carry_len >= 1 && p->pos + 1 < p->end &&
        p->carry[p->carry_len - 1] == '-' &&
        p->pos[0] == '-' && p->pos[1] == '>') {
        p->carry_len -= 1;
        p->pos += 2;
        if (p->carry_len > 0) {
            const char* c = sxs_scratch_eol(p, p->carry, p->carry_len);
            if (c && p->handler && p->handler->comment) {
                p->handler->comment(p->user_data, c);
            }
        }
        sxs_carry_reset(p);
        p->state = (p->elem_depth > 0) ? SAX_ST_ELEM_CONTENT : SAX_ST_TOPLEVEL;
        return SAX_STEP_OK;
    }

    while (p->pos + 2 < p->end) {
        if (p->pos[0] == '-' && p->pos[1] == '-' && p->pos[2] == '>') {
            if (p->carry_len > 0) {
                const char* c = sxs_scratch_eol(p, p->carry, p->carry_len);
                if (c && p->handler && p->handler->comment) {
                    p->handler->comment(p->user_data, c);
                }
            }
            p->pos += 3;
            sxs_carry_reset(p);
            p->state = (p->elem_depth > 0) ? SAX_ST_ELEM_CONTENT : SAX_ST_TOPLEVEL;
            return SAX_STEP_OK;
        }
        if (sxs_carry_putc(p, *p->pos) < 0) {
            sxs_set_error(p, "out of memory");
            return SAX_STEP_ERR;
        }
        p->pos++;
    }
    while (p->pos < p->end) {
        if (sxs_carry_putc(p, *p->pos) < 0) {
            sxs_set_error(p, "out of memory");
            return SAX_STEP_ERR;
        }
        p->pos++;
    }
    if (is_final) {
        sxs_set_error(p, "Unterminated comment");
        return SAX_STEP_ERR;
    }
    return SAX_STEP_NEED_MORE;
}

/* ============================================================================
 * State: SAX_ST_CDATA
 * Scan to ']]>', emit cdata event.
 *
 * Boundary handling: the closing `]]>` may straddle carry and new input
 * (a `]` at end of one chunk + `]>` at start of the next).  Before the
 * normal scan, check whether the last 1-2 bytes of carry + the first
 * 1-2 bytes of input form `]]>`.
 * ============================================================================ */

static int sxs_step_cdata(LeptrisSAXParser* p, int is_final) {
    /* Boundary check: does `]]>` straddle carry and new input? */
    if (p->carry_len >= 2 && p->pos < p->end &&
        p->carry[p->carry_len - 2] == ']' &&
        p->carry[p->carry_len - 1] == ']' &&
        *p->pos == '>') {
        p->carry_len -= 2;  /* strip trailing ']]' from body */
        p->pos++;           /* consume '>' */
        sxs_emit_cdata(p);
        sxs_carry_reset(p);
        p->state = (p->elem_depth > 0) ? SAX_ST_ELEM_CONTENT : SAX_ST_TOPLEVEL;
        return SAX_STEP_OK;
    }
    if (p->carry_len >= 1 && p->pos + 1 < p->end &&
        p->carry[p->carry_len - 1] == ']' &&
        p->pos[0] == ']' && p->pos[1] == '>') {
        p->carry_len -= 1;  /* strip trailing ']' from body */
        p->pos += 2;        /* consume ']>' */
        sxs_emit_cdata(p);
        sxs_carry_reset(p);
        p->state = (p->elem_depth > 0) ? SAX_ST_ELEM_CONTENT : SAX_ST_TOPLEVEL;
        return SAX_STEP_OK;
    }

    /* Normal scan within new input. */
    while (p->pos + 2 < p->end) {
        if (p->pos[0] == ']' && p->pos[1] == ']' && p->pos[2] == '>') {
            sxs_emit_cdata(p);
            p->pos += 3;
            sxs_carry_reset(p);
            p->state = (p->elem_depth > 0) ? SAX_ST_ELEM_CONTENT : SAX_ST_TOPLEVEL;
            return SAX_STEP_OK;
        }
        if (sxs_carry_putc(p, *p->pos) < 0) {
            sxs_set_error(p, "out of memory");
            return SAX_STEP_ERR;
        }
        p->pos++;
    }
    /* Trailing 0-2 bytes might be start of `]]>`; save them. */
    while (p->pos < p->end) {
        if (sxs_carry_putc(p, *p->pos) < 0) {
            sxs_set_error(p, "out of memory");
            return SAX_STEP_ERR;
        }
        p->pos++;
    }
    if (is_final) {
        sxs_set_error(p, "Unterminated CDATA");
        return SAX_STEP_ERR;
    }
    return SAX_STEP_NEED_MORE;
}

/* ============================================================================
 * State: SAX_ST_PI
 * Scan to '?>', parse target + data, emit PI event.
 * ============================================================================ */

static int sxs_step_pi(LeptrisSAXParser* p, int is_final) {
    /* Boundary: `?>` straddling carry and new input. */
    if (p->carry_len >= 1 && p->pos < p->end &&
        p->carry[p->carry_len - 1] == '?' && *p->pos == '>') {
        p->carry_len -= 1;  /* strip trailing '?' */
        p->pos++;           /* consume '>' */
        const char* ts = p->carry;
        const char* te = ts;
        while (te < p->carry + p->carry_len && !sxs_is_ws(*te)) te++;
        const char* target = sxs_scratch_append(p, ts, (size_t)(te - ts));
        const char* ds = te;
        while (ds < p->carry + p->carry_len && sxs_is_ws(*ds)) ds++;
        const char* data = sxs_scratch_eol(p, ds, (size_t)(p->carry + p->carry_len - ds));
        if (p->handler && p->handler->processing_instruction) {
            p->handler->processing_instruction(p->user_data, target, data);
        }
        sxs_carry_reset(p);
        p->state = (p->elem_depth > 0) ? SAX_ST_ELEM_CONTENT : SAX_ST_TOPLEVEL;
        return SAX_STEP_OK;
    }

    /* Drain until '?>'. */
    while (p->pos + 1 < p->end) {
        if (p->pos[0] == '?' && p->pos[1] == '>') {
            /* Parse target + data from carry. */
            const char* ts = p->carry;
            const char* te = ts;
            while (te < p->carry + p->carry_len && !sxs_is_ws(*te)) te++;
            const char* target = sxs_scratch_append(p, ts, (size_t)(te - ts));
            const char* ds = te;
            while (ds < p->carry + p->carry_len && sxs_is_ws(*ds)) ds++;
            const char* data = sxs_scratch_eol(p, ds, (size_t)(p->carry + p->carry_len - ds));
            if (p->handler && p->handler->processing_instruction) {
                p->handler->processing_instruction(p->user_data, target, data);
            }
            p->pos += 2;
            sxs_carry_reset(p);
            p->state = (p->elem_depth > 0) ? SAX_ST_ELEM_CONTENT : SAX_ST_TOPLEVEL;
            return SAX_STEP_OK;
        }
        if (sxs_carry_putc(p, *p->pos) < 0) {
            sxs_set_error(p, "out of memory");
            return SAX_STEP_ERR;
        }
        p->pos++;
    }
    while (p->pos < p->end) {
        if (sxs_carry_putc(p, *p->pos) < 0) {
            sxs_set_error(p, "out of memory");
            return SAX_STEP_ERR;
        }
        p->pos++;
    }
    if (is_final) {
        sxs_set_error(p, "Unterminated PI");
        return SAX_STEP_ERR;
    }
    return SAX_STEP_NEED_MORE;
}

/* ============================================================================
 * Dispatcher
 * ============================================================================ */

static int sxs_dispatch(LeptrisSAXParser* p, int is_final) {
    for (;;) {
        int rc;
        switch (p->state) {
            case SAX_ST_TOPLEVEL:        rc = sxs_step_top(p, is_final); break;
            case SAX_ST_ELEM_OPEN_NAME:  rc = sxs_step_elem_open_name(p, is_final); break;
            case SAX_ST_ATTR_LIST:       rc = sxs_step_attr_list(p, is_final); break;
            case SAX_ST_ATTR_NAME:       rc = sxs_step_attr_name(p, is_final); break;
            case SAX_ST_ATTR_EQ:         rc = sxs_step_attr_eq(p, is_final); break;
            case SAX_ST_ATTR_VALUE_QUOTE: rc = sxs_step_attr_value_quote(p, is_final); break;
            case SAX_ST_ATTR_VALUE:      rc = sxs_step_attr_value(p, is_final); break;
            case SAX_ST_ELEM_CONTENT:    rc = sxs_step_elem_content(p, is_final); break;
            case SAX_ST_TEXT:            rc = sxs_step_text(p, is_final); break;
            case SAX_ST_CLOSING_TAG:     rc = sxs_step_closing_tag(p, is_final); break;
            case SAX_ST_COMMENT:         rc = sxs_step_comment(p, is_final); break;
            case SAX_ST_CDATA:           rc = sxs_step_cdata(p, is_final); break;
            case SAX_ST_PI:              rc = sxs_step_pi(p, is_final); break;
            case SAX_ST_DONE:            return 0;
            case SAX_ST_ERROR:           return -1;
            default:
                sxs_set_error(p, "Internal: unknown state");
                return -1;
        }

        if (rc == SAX_STEP_ERR) return -1;
        if (rc == SAX_STEP_NEED_MORE) return 0;  /* Suspend; more input coming. */

        /* OK or DONE: keep dispatching.  TOPLEVEL termination: when
         * elem_depth returns to 0 and we're in TOPLEVEL with no more
         * input, we're done. */
        if (p->state == SAX_ST_TOPLEVEL && p->elem_depth == 0 &&
            p->start_emitted && p->pos >= p->end) {
            if (is_final) {
                sxs_emit_end_document(p);
                p->state = SAX_ST_DONE;
                return 0;
            }
            return 0;
        }
    }
    /* unreachable */
}

/* ============================================================================
 * Public entry points (called from parser.c)
 * ============================================================================ */

/* Called from leptris_sax_parser_feed when streaming flag is set.
 *
 * Appends new chunk to input_buf (we still need a contiguous buffer
 * for pointer-based scanning), then resumes the state machine.
 *
 * Returns 0 on success / suspended, -1 on parse error. */
int leptris_sax_streaming_feed(LeptrisSAXParser* p,
                              const char* xml, size_t len,
                              int is_final) {
    /* Emit start_document on the very first chunk. */
    sxs_emit_start_document(p);

    /* One-shot final feed with no prior buffered bytes: scan the caller's
     * buffer directly without copying into input_buf. */
    if (p->one_shot && is_final && p->input_len == 0 && p->carry_len == 0) {
        p->pos = xml;
        p->end = xml + len;
        int rc = sxs_dispatch(p, 1);
        if (rc == 0 && p->state == SAX_ST_TOPLEVEL &&
            p->elem_depth == 0 && p->pos >= p->end && !p->end_emitted) {
            sxs_emit_end_document(p);
            p->state = SAX_ST_DONE;
        }
        return rc;
    }

    /* If the previous step stashed partial bytes in carry because
     * there weren't enough to disambiguate (TOPLEVEL needs up to 9
     * for "<![CDATA[", ELEM_CONTENT needs up to 9 for the same in
     * body position), prepend them to the new input so the
     * dispatcher sees a contiguous stream.  Carry is otherwise used
     * as "in-progress token" by ATTR_NAME, ATTR_VALUE, COMMENT body,
     * etc. and must NOT be touched. */
    if (p->carry_len > 0 &&
        (p->state == SAX_ST_TOPLEVEL || p->state == SAX_ST_ELEM_CONTENT)) {
        if (p->input_len + p->carry_len + len > p->input_cap) {
            size_t need = p->input_len + p->carry_len + len;
            size_t new_cap = p->input_cap ? p->input_cap : 256;
            while (new_cap < need) new_cap *= 2;
            char* grown = (char*)realloc(p->input_buf, new_cap);
            if (!grown) { sxs_set_error(p, "out of memory"); return -1; }
            p->input_buf = grown;
            p->input_cap = new_cap;
        }
        /* Shift existing unscanned bytes right by carry_len. */
        if (p->input_len > 0) {
            memmove(p->input_buf + p->carry_len,
                    p->input_buf,
                    p->input_len);
        }
        memcpy(p->input_buf, p->carry, p->carry_len);
        p->input_len += p->carry_len;
        sxs_carry_reset(p);
    }

    /* Append the new chunk. */
    if (len > 0) {
        if (p->input_len + len > p->input_cap) {
            size_t new_cap = p->input_cap ? p->input_cap : 256;
            while (new_cap < p->input_len + len) new_cap *= 2;
            char* grown = (char*)realloc(p->input_buf, new_cap);
            if (!grown) {
                sxs_set_error(p, "out of memory");
                return -1;
            }
            p->input_buf = grown;
            p->input_cap = new_cap;
        }
        memcpy(p->input_buf + p->input_len, xml, len);
        p->input_len += len;
    }

    /* Resume from consumed_offset; pos..end covers unscanned bytes. */
    p->pos = p->input_buf + p->consumed_offset;
    p->end = p->input_buf + p->input_len;

    int rc = sxs_dispatch(p, is_final);

    /* Save the new consumed offset; compact the buffer so the next
     * feed starts at offset 0. */
    size_t consumed = (size_t)(p->pos - p->input_buf);
    size_t remaining = p->input_len - consumed;
    if (consumed > 0 && remaining > 0) {
        memmove(p->input_buf, p->pos, remaining);
    }
    p->input_len = remaining;
    p->consumed_offset = 0;

    /* Detect end-of-stream: dispatch said OK and we're back in
     * TOPLEVEL with no open elements and no buffered input. */
    if (rc == 0 && is_final && p->state == SAX_ST_TOPLEVEL &&
        p->elem_depth == 0 && p->input_len == 0 && !p->end_emitted) {
        sxs_emit_end_document(p);
        p->state = SAX_ST_DONE;
    }

    return rc;
}

/* Called from leptris_sax_parser_free to release streaming resources. */
void leptris_sax_streaming_reset(LeptrisSAXParser* p) {
    while (p->elem_depth > 0) sxs_elem_pop(p);
    sxs_carry_reset(p);
    if (p->carry) { free(p->carry); p->carry = NULL; }
    p->carry_cap = 0;
    for (size_t i = 0; i < p->entity_count; i++) {
        free(p->entities[i].name);
        free(p->entities[i].value);
    }
    if (p->entities) { free(p->entities); p->entities = NULL; }
    p->entity_count = 0;
    p->entity_cap = 0;
    p->pending_cr = 0;
    if (p->ws_pending) { free(p->ws_pending); p->ws_pending = NULL; }
    p->ws_pending_len = 0;
    p->ws_pending_cap = 0;
    /* scratch is freed by parser.c's free path. */
}

LEPTRIS_API int leptris_sax_parser_set_streaming(LeptrisSAXParser* parser, int streaming) {
    if (!parser) return -1;
    parser->streaming = streaming ? 1 : 0;
    return 0;
}

LEPTRIS_API void leptris_sax_parser_set_one_shot(LeptrisSAXParser* parser,
                                                 int one_shot) {
    if (parser) parser->one_shot = one_shot;
}

/* Lane-18 Door A opt-outs on the streaming path (#1459). Flags are
 * LEPTRIS_PARSE_SKIP_*; 0 (the create default) changes nothing. */
LEPTRIS_API void leptris_sax_parser_set_skip_flags(LeptrisSAXParser* parser,
                                                   unsigned flags) {
    if (parser) parser->skip_flags = flags;
}
