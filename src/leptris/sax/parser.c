/**
 * @file sax/parser.c
 * @brief SAX parser — public API surface
 *
 * TODO 116 Phase C: the recursive-descent parser that used to live
 * here is gone.  All parsing — one-shot (`leptris_sax_parse`) and
 * incremental (`leptris_sax_parser_feed`) — goes through the explicit
 * state machine in streaming.c.
 *
 * This file is now: struct layout (in sax_internal.h, shared with
 * streaming.c), parser lifecycle (create / free), feed dispatch, and
 * the one-shot convenience wrapper.  All parsing logic is in
 * streaming.c.
 */

#include "../../include/leptris/sax/sax.h"
#include "sax_internal.h"
#include "../leptris_internal.h"
#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#include <stdio.h>

/* Streaming state machine — implemented in streaming.c. */
int  leptris_sax_streaming_feed(LeptrisSAXParser* p,
                               const char* xml, size_t len, int is_final);
void leptris_sax_streaming_reset(LeptrisSAXParser* p);

/* Field initialization shared by the heap parser (leptris_sax_parser_create)
 * and the stack-resident one-shot parser (leptris_sax_parse). The one-shot
 * entry used to malloc/free the ~100 KB parser struct on every call; with
 * the element stack inline for the first SAX_ELEM_INLINE frames (see
 * sax_internal.h) the struct fits on the C stack, so the one-shot path
 * pays no allocator traffic at all. */
static void sxs_parser_init(LeptrisSAXParser* parser,
                            LeptrisSAXHandler* handler, void* user_data) {
    parser->handler = handler;
    parser->user_data = user_data;
    parser->pos = NULL;
    parser->end = NULL;
    parser->line = 1;
    parser->column = 1;
    parser->has_error = 0;
    parser->skip_flags = 0;
    parser->error_message[0] = '\0';
    parser->scratch = NULL;
    parser->scratch_tail = NULL;
    parser->input_buf = NULL;
    parser->input_len = 0;
    parser->input_cap = 0;
    parser->state = SAX_ST_TOPLEVEL;
    parser->elem_depth = 0;
    parser->elem_stack_ext = NULL;
    parser->carry = NULL;
    parser->carry_len = 0;
    parser->carry_cap = 0;
    parser->consumed_offset = 0;
    parser->pending_attr_name = NULL;
    parser->streaming = 1;  /* TODO 116 Phase B: streaming is the default. */
    parser->one_shot = 0;
    parser->start_emitted = 0;
    parser->end_emitted = 0;
    parser->pending_cr = 0;
    parser->at_input_start = 1;
    parser->entities = NULL;
    parser->entity_count = 0;
    parser->entity_cap = 0;
    parser->ws_pending = NULL;
    parser->ws_pending_len = 0;
    parser->ws_pending_cap = 0;
}

/* Release every streaming resource the parser owns (the parser struct
 * itself is caller-owned: heap for create(), stack for one-shot). */
static void sxs_parser_cleanup(LeptrisSAXParser* parser) {
    leptris_sax_streaming_reset(parser);
    if (parser->input_buf) { free(parser->input_buf); parser->input_buf = NULL; }
    while (parser->scratch) {
        SaxScratchBlock* nb = parser->scratch->next;
        free(parser->scratch);
        parser->scratch = nb;
    }
    parser->scratch_tail = NULL;
    if (parser->elem_stack_ext) {
        free(parser->elem_stack_ext);
        parser->elem_stack_ext = NULL;
    }
}

/* ============================================================================
 * One-shot parse — convenience wrapper around the streaming state machine.
 * ============================================================================ */

LEPTRIS_API int leptris_sax_parse(const char* xml, size_t len,
                     LeptrisSAXHandler* handler,
                     void* user_data) {
    if (!xml || len == 0 || !handler) return -1;

    LeptrisSAXParser parser;
    sxs_parser_init(&parser, handler, user_data);
    /* one_shot == 2: callback-only one-shot (leptris_sax_parse) —
     * element names use inline frame buffers and attr scratch resets
     * after start_element when end_prefix_mapping is unused. pull.c
     * sets one_shot == 1 and retains scratch for parser lifetime. */
    parser.one_shot = 2;

    int rc = leptris_sax_parser_feed(&parser, xml, len, 1);
    int has_error = parser.has_error;
    sxs_parser_cleanup(&parser);

    return (rc == 0 && !has_error) ? 0 : -1;
}

/* ============================================================================
 * Parser lifecycle
 * ============================================================================ */

LEPTRIS_API LeptrisSAXParser* leptris_sax_parser_create(LeptrisSAXHandler* handler, void* user_data) {
    if (!handler) return NULL;

    LeptrisSAXParser* parser = (LeptrisSAXParser*)malloc(sizeof(LeptrisSAXParser));
    if (!parser) return NULL;
    sxs_parser_init(parser, handler, user_data);
    return parser;
}

LEPTRIS_API int leptris_sax_parser_feed(LeptrisSAXParser* parser,
                            const char* xml,
                            size_t len,
                            int is_final) {
    if (!parser || !xml) return -1;
    return leptris_sax_streaming_feed(parser, xml, len, is_final);
}

LEPTRIS_API void leptris_sax_parser_free(LeptrisSAXParser* parser) {
    if (parser) {
        sxs_parser_cleanup(parser);
        free(parser);
    }
}
